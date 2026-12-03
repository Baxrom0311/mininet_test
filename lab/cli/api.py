"""Cisco IOS CLI REST and WebSocket API Integration.

Provides:
- WebSocket `/ws/device/{dev_id}/cli`: interactive terminal sessions with keystrokes,
  execution, prompt returns, '?' context help, and tab completion.
- REST `/api/device/{dev_id}/cli/exec`: POST endpoint executing one or more Cisco commands
  and returning output, prompt, and device state.
"""

from __future__ import annotations

import json
import re
import secrets
from typing import TYPE_CHECKING, Any, Dict, List, Optional, Union

from fastapi import APIRouter, Body, HTTPException, Request, WebSocket, WebSocketDisconnect
from pydantic import BaseModel, Field

from lab.web_security import same_origin

if TYPE_CHECKING:
    from lab.cli.cisco_ios import CiscoIOSEmulator


def __getattr__(name: str) -> Any:
    if name in ("CiscoIOSEmulator", "PromptMode"):
        from lab.cli import cisco_ios
        return getattr(cisco_ios, name)
    raise AttributeError(f"module {__name__!r} has no attribute {name!r}")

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

        from lab.cli.cisco_ios import CiscoIOSEmulator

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
    token = getattr(request.app.state, "token", None) if hasattr(request.app, "state") else None
    if not _is_authorized(request, token):
        raise HTTPException(status_code=401, detail="Unauthorized")
    emu = cli_manager.get_or_create(dev_id, request.app)
    return {
        "device": dev_id,
        "prompt": emu.get_prompt(),
        "mode": emu.mode.value,
    }


@cli_router.get("/api/device/{dev_id}/cli/state")
async def cli_get_state(dev_id: str, request: Request):
    """Returns device state, running config, and synchronized NetLab device dict."""
    token = getattr(request.app.state, "token", None) if hasattr(request.app, "state") else None
    if not _is_authorized(request, token):
        raise HTTPException(status_code=401, detail="Unauthorized")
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
async def cli_reset_session(dev_id: str, request: Request):
    """Resets the emulator session for this device."""
    token = getattr(request.app.state, "token", None) if hasattr(request.app, "state") else None
    if not _is_authorized(request, token):
        raise HTTPException(status_code=401, detail="Unauthorized")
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
    if not _is_authorized(ws, token):
        await ws.close(code=4401)
        return
    # Brauzer har doim Origin yuboradi; bo'sh Origin bilan cross-site himoyani aylanib o'tib bo'lmaydi
    origin = ws.headers.get("origin")
    if not origin or not same_origin(origin, ws.url):
        await ws.close(code=1008, reason="Origin denied")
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

            if not text_data:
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

                # 6. Control operations via JSON
                msg_type = str(msg_dict.get("type") or msg_dict.get("action") or "").lower()
                if msg_type in ("ctrl_c", "cancel") or msg_dict.get("key") == "\x03":
                    line_buffer = ""
                    await ws.send_json({
                        "type": "ctrl_c",
                        "prompt": emu.get_prompt(),
                        "mode": emu.mode.value,
                        "line": "",
                    })
                    continue

                if msg_type in ("ctrl_z", "end") or msg_dict.get("key") == "\x1a":
                    from lab.cli.cisco_ios import PromptMode
                    emu.mode = PromptMode.PRIV_EXEC
                    emu.current_intf = None
                    line_buffer = ""
                    cli_manager.sync_device(dev_id, ws.app)
                    await ws.send_json({
                        "type": "ctrl_z",
                        "prompt": emu.get_prompt(),
                        "mode": emu.mode.value,
                        "line": "",
                    })
                    continue

                if msg_type in ("ctrl_u", "clear_line") or msg_dict.get("key") == "\x15":
                    line_buffer = ""
                    await ws.send_json({
                        "type": "ctrl_u",
                        "prompt": emu.get_prompt(),
                        "mode": emu.mode.value,
                        "line": "",
                    })
                    continue

                if msg_type in ("ctrl_w", "delete_word") or msg_dict.get("key") == "\x17":
                    if line_buffer:
                        trimmed = line_buffer.rstrip(" ")
                        if not trimmed:
                            line_buffer = ""
                        else:
                            last_space = trimmed.rfind(" ")
                            if last_space == -1:
                                line_buffer = ""
                            else:
                                line_buffer = line_buffer[:last_space + 1]
                    await ws.send_json({
                        "type": "ctrl_w",
                        "prompt": emu.get_prompt(),
                        "mode": emu.mode.value,
                        "line": line_buffer,
                    })
                    continue

                # 7. xterm.js input wrapper: {"t": "in", "d": "..."}
                if msg_dict.get("t") == "in":
                    text_data = str(msg_dict.get("d", ""))

            if not text_data:
                continue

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
                        prompt_str = res["prompt"] if res["prompt"].endswith(" ") else f"{res['prompt']} "
                        if res["output"]:
                            formatted_out = res["output"].replace("\r\n", "\n").replace("\n", "\r\n")
                            outputs.append(f"\r\n{formatted_out}\r\n{prompt_str}")
                        else:
                            outputs.append(f"\r\n{prompt_str}")
                    else:
                        # Remainder after the last newline
                        if segment:
                            line_buffer = segment
                            outputs.append(segment)
                if outputs:
                    await ws.send_text("".join(outputs))
                continue

            # Ignore ANSI terminal escape sequences (e.g. arrow keys)
            if text_data.startswith("\x1b"):
                continue

            # Fast path for regular text without control keys or newlines
            if not any(ch in text_data for ch in ("\r", "\n", "?", "\t", "\x08", "\x7f", "\x03", "\x1a", "\x15", "\x17")):
                line_buffer += text_data
                await ws.send_text(text_data)
                continue

            # Process character-by-character for keystrokes and control codes
            for char in text_data:
                # Help character '?'
                if char == "?":
                    help_items = emu.context_help(line_buffer)
                    lines = [""]
                    for item in help_items:
                        lines.append(f"  {item['command']:<22} {item['description']}")
                    prompt_str = emu.get_prompt()
                    if not prompt_str.endswith(" "):
                        prompt_str += " "
                    lines.append(f"{prompt_str}{line_buffer}")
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
                        prompt_str = emu.get_prompt()
                        if not prompt_str.endswith(" "):
                            prompt_str += " "
                        lines.append(f"{prompt_str}{line_buffer}")
                        await ws.send_text("\r\n".join(lines))

                # Backspace / delete
                elif char in ("\x08", "\x7f"):
                    if line_buffer:
                        line_buffer = line_buffer[:-1]
                        await ws.send_text("\b \b")

                # Ctrl+C (clear current line)
                elif char == "\x03":
                    line_buffer = ""
                    prompt_str = emu.get_prompt()
                    if not prompt_str.endswith(" "):
                        prompt_str += " "
                    await ws.send_text(f"\r\n{prompt_str}")

                # Ctrl+Z (return to PRIV_EXEC mode)
                elif char == "\x1a":
                    from lab.cli.cisco_ios import PromptMode
                    emu.mode = PromptMode.PRIV_EXEC
                    emu.current_intf = None
                    line_buffer = ""
                    cli_manager.sync_device(dev_id, ws.app)
                    prompt_str = emu.get_prompt()
                    if not prompt_str.endswith(" "):
                        prompt_str += " "
                    await ws.send_text(f"\r\n{prompt_str}")

                # Ctrl+U (clear entire line buffer)
                elif char == "\x15":
                    if line_buffer:
                        chars_to_delete = len(line_buffer)
                        line_buffer = ""
                        await ws.send_text("\b \b" * chars_to_delete)

                # Ctrl+W (delete last word)
                elif char == "\x17":
                    if line_buffer:
                        trimmed = line_buffer.rstrip(" ")
                        if not trimmed:
                            chars_to_delete = len(line_buffer)
                            line_buffer = ""
                        else:
                            last_space = trimmed.rfind(" ")
                            if last_space == -1:
                                chars_to_delete = len(line_buffer)
                                line_buffer = ""
                            else:
                                new_buffer = line_buffer[:last_space + 1]
                                chars_to_delete = len(line_buffer) - len(new_buffer)
                                line_buffer = new_buffer
                        if chars_to_delete > 0:
                            await ws.send_text("\b \b" * chars_to_delete)

                # Ignore non-printable control characters
                elif ord(char) < 32:
                    continue

                # Regular character
                else:
                    line_buffer += char
                    await ws.send_text(char)

    except (WebSocketDisconnect, RuntimeError, ValueError):
        pass
    finally:
        cli_manager.sync_device(dev_id, ws.app)
