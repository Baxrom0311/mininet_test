"""Tests for Cisco IOS Interactive Terminal WebSocket interaction.

Covers:
- Strict command execution on Enter (\\r, \\n, \\r\\n) only (no premature execution).
- Line buffer commitment and command execution.
- Keyboard shortcuts:
  * Backspace (\\x08, \\x7f)
  * Ctrl+C (\\x03 - cancel/clear line)
  * Ctrl+Z (\\x1a - exit config modes to PRIV_EXEC)
  * Ctrl+U (\\x15 - clear line buffer)
  * Ctrl+W (\\x17 - delete last word)
- Context help '?' without executing or altering buffer.
- Tab auto-completion (inline diff completion and candidate lists).
- JSON protocol equivalents for control operations.
"""

import unittest
from fastapi.testclient import TestClient

from lab.cli.api import cli_manager
from lab.cli.cisco_ios import PromptMode
from lab.server import create_app


class TestCiscoTerminalWebSocket(unittest.TestCase):
    def setUp(self):
        self.app = create_app()
        self.client = TestClient(self.app)

    def test_ws_no_premature_execution_without_enter(self):
        """Commands must NEVER execute until Enter (\\r, \\n) is sent."""
        cli_manager.reset("R-Term1")
        with self.client.websocket_connect("/ws/device/R-Term1/cli", headers={"origin": "http://testserver"}) as ws:
            # Type "enable" without newline
            ws.send_text("enable")
            # Should just echo "enable", NOT execute or switch prompt
            echoed = ws.receive_text()
            self.assertEqual(echoed, "enable")

            emu = cli_manager.get_or_create("R-Term1")
            self.assertEqual(emu.mode, PromptMode.USER_EXEC)

            # Now send Enter
            ws.send_text("\r")
            reply = ws.receive_text()
            self.assertIn("R-Term1#", reply)
            self.assertEqual(emu.mode, PromptMode.PRIV_EXEC)

    def test_ws_enter_commit_and_empty_enter(self):
        """Enter commits line_buffer to emu.execute() and returns output and prompt."""
        cli_manager.reset("R-Term2")
        with self.client.websocket_connect("/ws/device/R-Term2/cli", headers={"origin": "http://testserver"}) as ws:
            # Empty enter produces newline and prompt
            ws.send_text("\r")
            reply = ws.receive_text()
            self.assertEqual(reply.strip(), "R-Term2>")

            # Enable
            ws.send_text("en\r\n")
            reply_en = ws.receive_text()
            self.assertIn("R-Term2#", reply_en)

            # Show version with newline
            ws.send_text("show version\r")
            reply_ver = ws.receive_text()
            self.assertIn("Cisco IOS Software", reply_ver)
            self.assertIn("R-Term2#", reply_ver)

    def test_ws_backspace_handling(self):
        """Backspace (\\x7f or \\x08) deletes one char and sends backspace escape."""
        cli_manager.reset("R-Term3")
        with self.client.websocket_connect("/ws/device/R-Term3/cli", headers={"origin": "http://testserver"}) as ws:
            # Backspace on empty buffer does nothing
            ws.send_text("\x7f")

            # Type 'e', 'n', 'a', 'x'
            ws.send_text("e")
            self.assertEqual(ws.receive_text(), "e")
            ws.send_text("n")
            self.assertEqual(ws.receive_text(), "n")
            ws.send_text("a")
            self.assertEqual(ws.receive_text(), "a")
            ws.send_text("x")  # typo
            self.assertEqual(ws.receive_text(), "x")

            # Backspace typo
            ws.send_text("\x7f")
            self.assertEqual(ws.receive_text(), "\b \b")

            # Correct with 'b', 'l', 'e'
            ws.send_text("ble")
            self.assertEqual(ws.receive_text(), "ble")

            # Press Enter
            ws.send_text("\r")
            reply = ws.receive_text()
            self.assertIn("R-Term3#", reply)

    def test_ws_ctrl_c_cancels_line(self):
        """Ctrl+C (\\x03) clears line buffer and reprints prompt on new line."""
        cli_manager.reset("R-Term4")
        with self.client.websocket_connect("/ws/device/R-Term4/cli", headers={"origin": "http://testserver"}) as ws:
            ws.send_text("show ip interface brief")
            self.assertEqual(ws.receive_text(), "show ip interface brief")

            # Press Ctrl+C
            ws.send_text("\x03")
            reply = ws.receive_text()
            self.assertIn("R-Term4>", reply)

            # Press Enter on empty buffer -> just prompt, command was not executed
            ws.send_text("\r")
            reply2 = ws.receive_text()
            self.assertEqual(reply2.strip(), "R-Term4>")

    def test_ws_ctrl_z_returns_to_priv_exec(self):
        """Ctrl+Z (\\x1a) exits any configuration mode back to PRIV_EXEC (Router#)."""
        cli_manager.reset("R-Term5")
        with self.client.websocket_connect("/ws/device/R-Term5/cli", headers={"origin": "http://testserver"}) as ws:
            # Move into interface configuration mode
            ws.send_text("enable\r\nconfigure terminal\r\ninterface GigabitEthernet0/0\r\n")
            reply = ws.receive_text()
            self.assertIn("config-if", reply)

            emu = cli_manager.get_or_create("R-Term5")
            self.assertEqual(emu.mode, PromptMode.CONFIG_IF)

            # Press Ctrl+Z
            ws.send_text("\x1a")
            reply_z = ws.receive_text()
            self.assertIn("R-Term5#", reply_z)
            self.assertEqual(emu.mode, PromptMode.PRIV_EXEC)
            self.assertIsNone(emu.current_intf)

    def test_ws_ctrl_u_clears_entire_line(self):
        """Ctrl+U (\\x15) deletes all characters in line_buffer and erases them on terminal."""
        cli_manager.reset("R-Term6")
        with self.client.websocket_connect("/ws/device/R-Term6/cli", headers={"origin": "http://testserver"}) as ws:
            ws.send_text("configure terminal")
            self.assertEqual(ws.receive_text(), "configure terminal")

            # Press Ctrl+U
            ws.send_text("\x15")
            erased = ws.receive_text()
            # Should send 18 backspaces "\b \b"
            self.assertEqual(erased, "\b \b" * len("configure terminal"))

            # Type 'enable\r'
            ws.send_text("enable\r")
            reply = ws.receive_text()
            self.assertIn("R-Term6#", reply)

    def test_ws_ctrl_w_deletes_last_word(self):
        """Ctrl+W (\\x17) deletes the last word from line_buffer."""
        cli_manager.reset("R-Term7")
        with self.client.websocket_connect("/ws/device/R-Term7/cli", headers={"origin": "http://testserver"}) as ws:
            # Type "show ip int"
            ws.send_text("show ip int")
            self.assertEqual(ws.receive_text(), "show ip int")

            # Press Ctrl+W to delete "int"
            ws.send_text("\x17")
            erased = ws.receive_text()
            self.assertEqual(erased, "\b \b" * len("int"))

            # Press Ctrl+W to delete "ip " (includes the trailing space and 'ip')
            ws.send_text("\x17")
            erased2 = ws.receive_text()
            self.assertEqual(erased2, "\b \b" * len(" ip"))

            # Complete with "version\r"
            ws.send_text("version\r")
            reply = ws.receive_text()
            self.assertIn("Cisco IOS Software", reply)

    def test_ws_context_help_and_tab_completion(self):
        """'?' shows context help, Tab auto-completes unique words or lists candidates."""
        cli_manager.reset("R-Term8")
        with self.client.websocket_connect("/ws/device/R-Term8/cli", headers={"origin": "http://testserver"}) as ws:
            # Question mark at empty prompt
            ws.send_text("?")
            help_text = ws.receive_text()
            self.assertIn("enable", help_text)
            self.assertIn("ping", help_text)
            self.assertIn("show", help_text)
            self.assertIn("R-Term8>", help_text)

            # Tab completion: 'en' -> 'enable '
            ws.send_text("en")
            self.assertEqual(ws.receive_text(), "en")
            ws.send_text("\t")
            tab_diff = ws.receive_text()
            self.assertEqual(tab_diff, "able ")

            # Press Enter to execute 'enable '
            ws.send_text("\r")
            reply = ws.receive_text()
            self.assertIn("R-Term8#", reply)

            # In PRIV_EXEC, 'conf' tab completes to 'configure '
            ws.send_text("conf")
            self.assertEqual(ws.receive_text(), "conf")
            ws.send_text("\t")
            self.assertEqual(ws.receive_text(), "igure ")

    def test_ws_json_control_actions(self):
        """JSON protocol supports ctrl_c, ctrl_z, ctrl_u, and ctrl_w."""
        cli_manager.reset("R-Term9")
        with self.client.websocket_connect("/ws/device/R-Term9/cli", headers={"origin": "http://testserver"}) as ws:
            ws.send_json({"command": "enable"})
            self.assertEqual(ws.receive_json()["prompt"], "R-Term9#")

            ws.send_json({"command": "configure terminal"})
            self.assertEqual(ws.receive_json()["prompt"], "R-Term9(config)#")

            # Ctrl+Z JSON action
            ws.send_json({"type": "ctrl_z"})
            resp = ws.receive_json()
            self.assertEqual(resp["type"], "ctrl_z")
            self.assertEqual(resp["prompt"], "R-Term9#")

            # Ctrl+C JSON action
            ws.send_json({"type": "ctrl_c"})
            self.assertEqual(ws.receive_json()["type"], "ctrl_c")


if __name__ == "__main__":
    unittest.main()
