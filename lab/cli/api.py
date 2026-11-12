"""Cisco IOS CLI REST and WebSocket API Integration.

Provides:
- WebSocket `/ws/device/{dev_id}/cli`: interactive terminal sessions with keystrokes,
  execution, prompt returns, '?' context help, and tab completion.
- REST `/api/device/{dev_id}/cli/exec`: POST endpoint executing one or more Cisco commands
  and returning output, prompt, and device state.
"""

from __future__ import annotations

import asyncio
import json
import re
import secrets
from typing import Any, Dict, List, Optional, Union

from fastapi import APIRouter, Body, HTTPException, Request, WebSocket, WebSocketDisconnect
from fastapi.responses import JSONResponse
from pydantic import BaseModel, Field

from lab.cli.cisco_ios import CiscoIOSEmulator, PromptMode
from lab.web_security import same_origin

COOKIE = "netlab_token"

cli_router = APIRouter(tags=["cisco-cli"])


class CLIExecRequest(BaseModel):
    command: Optional[str] = Field(default=None, description="Single command or newline-separated commands")
    commands: Optional[List[str]] = Field(default=None, description="List of commands to execute sequentially")
    cmd: Optional[str] = Field(default=None, description="Alias for command")


class CLIManager:
    """Manages active Cisco IOSEmulator sessions per device."""

    def __init__(self):
        self.sessions: Dict[str, CiscoIOSEmulator] = {}

    def get_or_create(self, dev_id: str, app: Optional[Any] = None) -> CiscoIOSEmulator:
        if dev_id in self.sessions:
            return self.sessions[dev_id]

        # Check if NetLab driver has active project device data
        if app and hasattr(app, "state") and hasattr(app.state, "driver"):
            driver = getattr(app.state, "driver", None)
            if driver and hasattr(driver, "project") and isinstance(driver.project, dict):
                devices = driver.project.get("devices") or {}
                if dev_id in devices:
                    emu = CiscoIOSEmulator.from_device_dict(devices[dev_id])
                    self.sessions[dev_id] = emu
                    return emu

        emu = CiscoIOSEmulator(hostname=dev_id)
        self.sessions[dev_id] = emu
        return emu

    def set_emulator(self, dev_id: str, emu: CiscoIOSEmulator) -> None:
        self.sessions[dev_id] = emu

    def sync_device(self, dev_id: str, app: Optional[Any] = None) -> Optional[Dict[str, Any]]:
        emu = self.sessions.get(dev_id)
        if not emu:
            return None

        if app and hasattr(app, "state") and hasattr(app.state, "driver"):
            driver = getattr(app.state, "driver", None)
            if driver and hasattr(driver, "project") and isinstance(driver.project, dict):
                devices = driver.project.get("devices") or {}
                if dev_id in devices:
                    return emu.sync_to_device_dict(devices[dev_id])

        return emu.sync_to_device_dict()

    def reset(self, dev_id: Optional[str] = None) -> None:
        if dev_id:
            self.sessions.pop(dev_id, None)
        else:
            self.sessions.clear()


cli_manager = CLIManager()


def _is_authorized(request_or_ws: Union[Request, WebSocket], token: Optional[str]) -> bool:
    if not token:
        return True
    t = request_or_ws.cookies.get(COOKIE) or request_or_ws.query_params.get("token")
    return bool(t) and secrets.compare_digest(t, token)


@cli_router.post("/api/device/{dev_id}/cli/exec")
async def cli_exec(dev_id: str, request: Request, body: CLIExecRequest = Body(...)):
    """Executes one or more Cisco IOS commands and returns output and prompt."""
    token = getattr(request.app.state, "token", None) if hasattr(request.app, "state") else None
    if not _is_authorized(request, token):
        raise HTTPException(status_code=401, detail="Unauthorized")

    emu = cli_manager.get_or_create(dev_id, request.app)

    # Determine command list
    raw_commands: List[str] = []
    if body.commands:
        raw_commands.extend(body.commands)
    target_cmd = body.command if body.command is not None else body.cmd
    if target_cmd is not None:
        # Support multi-line command strings
        for line in target_cmd.splitlines():
            raw_commands.append(line)

    if not raw_commands:
        return {
            "device": dev_id,
            "output": "",
            "prompt": emu.get_prompt(),
            "mode": emu.mode.value,
            "results": [],
        }

    results = []
    output_parts = []
    for c in raw_commands:
        res = emu.execute(c)
        results.append({
            "command": c,
            "output": res["output"],
            "prompt": res["prompt"],
            "mode": res["mode"],
        })
        if res["output"]:
            output_parts.append(res["output"])

    # Synchronize state back into active NetLab project
    cli_manager.sync_device(dev_id, request.app)

    combined_output = "\n".join(output_parts)
    return {
        "device": dev_id,
        "output": combined_output,
        "prompt": emu.get_prompt(),
        "mode": emu.mode.value,
        "results": results,
    }


@cli_router.get("/api/device/{dev_id}/cli/prompt")
async def cli_get_prompt(dev_id: str, request: Request):
    """Returns current CLI prompt and mode."""
    emu = cli_manager.get_or_create(dev_id, request.app)
    return {
        "device": dev_id,
        "prompt": emu.get_prompt(),
        "mode": emu.mode.value,
    }


@cli_router.get("/api/device/{dev_id}/cli/state")
async def cli_get_state(dev_id: str, request: Request):
    """Returns device state, running config, and synchronized NetLab device dict."""
    emu = cli_manager.get_or_create(dev_id, request.app)
    device_dict = cli_manager.sync_device(dev_id, request.app)
    return {
        "device": dev_id,
        "prompt": emu.get_prompt(),
        "mode": emu.mode.value,
        "running_config": emu.get_running_config(),
        "device_data": device_dict,
    }


@cli_router.post("/api/device/{dev_id}/cli/reset")
async def cli_reset_session(dev_id: str):
    """Resets the emulator session for this device."""
    cli_manager.reset(dev_id)
    return {"status": "ok", "device": dev_id}


KNOWN_COMMAND_STARTS = (
    "en", "enable", "dis", "disable", "conf", "config", "configure",
    "sh", "show", "int", "interface", "router", "ip", "no", "exit", "end",
    "hostname", "ping", "wr", "write", "copy", "desc", "description",
)


@cli_router.websocket("/ws/device/{dev_id}/cli")
async def ws_device_cli(ws: WebSocket, dev_id: str):
    """Interactive Cisco IOS CLI WebSocket session.

    Handles keystrokes, command executions, context-sensitive '?' help,
    and tab auto-completion. Supports both raw terminal streams and JSON protocols.
    """
    token = getattr(ws.app.state, "token", None) if hasattr(ws.app, "state") else None
    if ws.headers.get("origin") and not same_origin(ws.headers.get("origin"), ws.url):
        await ws.close(code=1008, reason="Origin denied")
        return
    if not _is_authorized(ws, token):
        await ws.close(code=4401)
        return

    await ws.accept()
    emu = cli_manager.get_or_create(dev_id, ws.app)
    line_buffer = ""

    try:
        while True:
            raw_msg = await ws.receive()
            if raw_msg.get("type") == "websocket.disconnect":
                break

            text_data = raw_msg.get("text")
            bytes_data = raw_msg.get("bytes")
            if text_data is None and bytes_data is not None:
                try:
                    text_data = bytes_data.decode("utf-8")
                except UnicodeDecodeError:
                    text_data = ""

            if text_data is None:
                continue

            # Check if payload is structured JSON
            is_json = False
            msg_dict: Dict[str, Any] = {}
            trimmed = text_data.strip()
            if trimmed.startswith("{") and trimmed.endswith("}"):
                try:
                    msg_dict = json.loads(trimmed)
                    if isinstance(msg_dict, dict):
                        is_json = True
                except Exception:
                    is_json = False

            if is_json:
                # 1. Direct Command Execution
                if "command" in msg_dict or "cmd" in msg_dict:
                    cmd_to_run = msg_dict.get("command") if "command" in msg_dict else msg_dict.get("cmd")
                    res = emu.execute(str(cmd_to_run or ""))
                    cli_manager.sync_device(dev_id, ws.app)
                    line_buffer = ""
                    await ws.send_json({
                        "type": "exec",
                        "command": cmd_to_run,
                        "output": res["output"],
                        "prompt": res["prompt"],
                        "mode": res["mode"],
                    })
                    continue

                # 2. Multi-command Execution
                if "commands" in msg_dict and isinstance(msg_dict["commands"], list):
                    exec_results = []
                    output_parts = []
                    for c in msg_dict["commands"]:
                        res = emu.execute(str(c))
                        exec_results.append({
                            "command": c,
                            "output": res["output"],
                            "prompt": res["prompt"],
                            "mode": res["mode"],
                        })
                        if res["output"]:
                            output_parts.append(res["output"])
                    cli_manager.sync_device(dev_id, ws.app)
                    line_buffer = ""
                    await ws.send_json({
                        "type": "exec",
                        "output": "\n".join(output_parts),
                        "prompt": emu.get_prompt(),
                        "mode": emu.mode.value,
                        "results": exec_results,
                    })
                    continue

                # 3. Context Help '?'
                if msg_dict.get("type") == "help" or msg_dict.get("action") == "help" or msg_dict.get("key") == "?":
                    query_line = msg_dict.get("line") if "line" in msg_dict else line_buffer
                    help_items = emu.context_help(str(query_line or ""))
                    lines = [""]
                    for item in help_items:
                        lines.append(f"  {item['command']:<22} {item['description']}")
                    formatted = "\r\n".join(lines)
                    await ws.send_json({
                        "type": "help",
                        "line": query_line,
                        "help": help_items,
                        "output": formatted,
                        "prompt": emu.get_prompt(),
                        "mode": emu.mode.value,
                    })
                    continue

                # 4. Tab Auto-Completion
                if msg_dict.get("type") in ("tab", "complete") or msg_dict.get("action") in ("tab", "complete") or msg_dict.get("key") == "\t":
                    query_line = msg_dict.get("line") if "line" in msg_dict else line_buffer
                    completed, candidates = emu.complete(str(query_line or ""))
                    line_buffer = completed
                    await ws.send_json({
                        "type": "completion",
                        "line": query_line,
                        "completed": completed,
                        "candidates": candidates,
                        "prompt": emu.get_prompt(),
                        "mode": emu.mode.value,
                    })
                    continue

                # 5. Prompt query
                if msg_dict.get("type") in ("prompt", "get_prompt") or msg_dict.get("action") == "prompt":
                    await ws.send_json({
                        "type": "prompt",
                        "prompt": emu.get_prompt(),
                        "mode": emu.mode.value,
                    })
                    continue

                # 6. xterm.js input wrapper: {"t": "in", "d": "..."}
                if msg_dict.get("t") == "in":
                    text_data = str(msg_dict.get("d", ""))

            # Handle raw text commands or multi-char strings with newlines
            if any(ch in text_data for ch in ("\r", "\n")):
                # Split and execute line-by-line
                raw_lines = re.split(r"\r\n|\r|\n", text_data)
                outputs = []
                for idx, segment in enumerate(raw_lines):
                    if idx < len(raw_lines) - 1:
                        cmd_to_run = (line_buffer + segment).strip()
                        line_buffer = ""
                        res = emu.execute(cmd_to_run)
                        cli_manager.sync_device(dev_id, ws.app)
                        if res["output"]:
                            outputs.append(f"\r\n{res['output']}\r\n{res['prompt']} ")
                        else:
                            outputs.append(f"\r\n{res['prompt']} ")
                    else:
                        # Remainder after the last newline
                        if segment:
                            line_buffer = segment
                            outputs.append(segment)
                if outputs:
                    await ws.send_text("".join(outputs))
                continue

            # Check if entire string is a complete command without newline
            if len(text_data) > 1 and not any(ch in text_data for ch in ("?", "\t", "\x08", "\x7f")):
                first_token = text_data.strip().split()[0].lower() if text_data.strip() else ""
                if first_token in KNOWN_COMMAND_STARTS:
                    cmd_to_run = (line_buffer + text_data).strip()
                    line_buffer = ""
                    res = emu.execute(cmd_to_run)
                    cli_manager.sync_device(dev_id, ws.app)
                    if res["output"]:
                        out_msg = f"\r\n{res['output']}\r\n{res['prompt']} "
                    else:
                        out_msg = f"\r\n{res['prompt']} "
                    await ws.send_text(out_msg)
                    continue

            # Process character-by-character for keystrokes
            for char in text_data:
                # Help character '?'
                if char == "?":
                    help_items = emu.context_help(line_buffer)
                    lines = [""]
                    for item in help_items:
                        lines.append(f"  {item['command']:<22} {item['description']}")
                    lines.append(f"{emu.get_prompt()}{line_buffer}")
                    await ws.send_text("\r\n".join(lines))

                # Tab completion '\t'
                elif char == "\t":
                    completed, candidates = emu.complete(line_buffer)
                    if completed != line_buffer:
                        diff = completed[len(line_buffer):]
                        line_buffer = completed
                        await ws.send_text(diff)
                    elif candidates:
                        lines = [""]
                        for c in candidates:
                            lines.append(f"  {c}")
                        lines.append(f"{emu.get_prompt()}{line_buffer}")
                        await ws.send_text("\r\n".join(lines))

                # Backspace / delete
                elif char in ("\x08", "\x7f"):
                    if line_buffer:
                        line_buffer = line_buffer[:-1]
                        await ws.send_text("\b \b")

                # Ctrl+C
                elif char == "\x03":
                    line_buffer = ""
                    await ws.send_text(f"\r\n{emu.get_prompt()} ")

                # Ctrl+Z
                elif char == "\x1a":
                    emu.mode = PromptMode.PRIV_EXEC
                    emu.current_intf = None
                    line_buffer = ""
                    await ws.send_text(f"\r\n{emu.get_prompt()} ")

                # Regular character
                else:
                    line_buffer += char
                    await ws.send_text(char)

    except (WebSocketDisconnect, RuntimeError, ValueError):
        pass
    finally:
        cli_manager.sync_device(dev_id, ws.app)
