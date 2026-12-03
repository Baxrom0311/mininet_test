"""Execute installer control flow with all privileged commands replaced by stubs.

Only the root guard and absolute output destinations are mapped into the sandbox.
No package installation, ownership changes or network configuration is performed.
"""

import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest


STUB = r'''import json
import os
from pathlib import Path
import sys

command = Path(sys.argv[0]).name
args = sys.argv[1:]
with open(os.environ["INSTALL_TEST_LOG"], "a") as stream:
    stream.write(json.dumps({"command": command, "args": args, "cwd": os.getcwd()}) + "\n")
if command == "id":
    groups = {"root": "root", "user": "research", "analyst": "labgroup"}
    group = groups.get(args[-1])
    if group is None:
        sys.exit(1)
    print(group)
elif command == "apt-get":
    if "mininet" in args and os.environ.get("INSTALL_TEST_FALLBACK") == "1":
        sys.exit(1)
elif command == "git":
    if os.environ.get("INSTALL_TEST_CLONE_FAIL") == "1":
        sys.exit(7)
    destination = Path(args[-1])
    (destination / "util").mkdir(parents=True)
    (destination / "util/install.sh").write_text(
        '#!/bin/bash\nsource-install-marker "$@"\nexit "${INSTALL_TEST_SOURCE_STATUS:-0}"\n')
elif command == "pip3" and "-r" in args:
    if not Path(args[args.index("-r") + 1]).is_file():
        sys.exit(8)
elif command in {"ovs-vsctl", "mn", "python3", "iperf3"}:
    print("stub version")
'''


class LightInstallerTests(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name)
        self.repo = self.root / "checkout with spaces"
        (self.repo / "docker").mkdir(parents=True)
        (self.repo / "docker/requirements.txt").write_text("networkx\n")
        self.bin = self.root / "bin"
        self.bin.mkdir()
        self.log = self.root / "commands.jsonl"
        for name in ["id", "apt-get", "git", "pip3", "systemctl", "chown", "sysctl",
                     "ovs-vsctl", "mn", "python3", "iperf3", "source-install-marker"]:
            path = self.bin / name
            path.write_text("#!" + sys.executable + "\n" + STUB)
            path.chmod(0o700)
        self.tmp = self.root / "build"
        self.tmp.mkdir()
        self.data = self.root / "data"
        self.sysctl = self.root / "sysctl.conf"
        source = Path(__file__).resolve().parents[2] / "install_light.sh"
        script = source.read_text()
        self.assertIn('"$EUID"', script)
        # Tests run unprivileged even when the invoking test runner is root.
        script = script.replace('"$EUID"', '"${INSTALL_TEST_EUID:-0}"')
        script = script.replace("/data", str(self.data))
        script = script.replace("/etc/sysctl.d/99-mininet.conf", str(self.sysctl))
        (self.repo / "install_light.sh").write_text(script)
        self.env = dict(os.environ, PATH=str(self.bin) + ":" + os.environ["PATH"],
                        TMPDIR=str(self.tmp), INSTALL_TEST_LOG=str(self.log))
        for name in ["SUDO_USER", "NETLAB_DATA_USER", "INSTALL_TEST_EUID", "INSTALL_TEST_FALLBACK",
                     "INSTALL_TEST_CLONE_FAIL", "INSTALL_TEST_SOURCE_STATUS"]:
            self.env.pop(name, None)

    def install(self, **env):
        result = subprocess.run(["bash", "install_light.sh"], cwd=self.repo,
                                env={**self.env, **env}, capture_output=True, text=True, timeout=30)
        self.calls = [json.loads(line) for line in self.log.read_text().splitlines()] if self.log.exists() else []
        return result

    def calls_for(self, name):
        return [call for call in self.calls if call["command"] == name]

    def assert_owner(self, owner):
        calls = self.calls_for("chown")
        self.assertEqual(len(calls), 1)
        self.assertEqual(calls[0]["args"], ["--", owner, str(self.data),
                         *(str(self.data / name) for name in ["pcap", "stats", "flows", "datasets"])])

    def assert_requirements(self):
        calls = [call for call in self.calls_for("pip3") if "-r" in call["args"]]
        self.assertEqual(len(calls), 1)
        self.assertEqual(calls[0]["args"][-1], str(self.repo / "docker/requirements.txt"))
        self.assertEqual(calls[0]["cwd"], str(self.repo))

    def test_apt_install_assigns_sudo_user_primary_group_without_recursive_chown(self):
        result = self.install(SUDO_USER="user")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assert_owner("user:research")
        self.assert_requirements()
        self.assertEqual(self.calls_for("git"), [])
        self.assertTrue(self.sysctl.is_file())

    def test_source_fallback_preserves_relative_invocation_and_removes_checkout(self):
        result = self.install(SUDO_USER="user", INSTALL_TEST_FALLBACK="1")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assert_requirements()
        self.assert_owner("user:research")
        self.assertEqual(len(self.calls_for("source-install-marker")), 1)
        self.assertEqual(list(self.tmp.iterdir()), [])

    def test_explicit_owner_overrides_sudo_user(self):
        result = self.install(SUDO_USER="user", NETLAB_DATA_USER="analyst")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assert_owner("analyst:labgroup")

    def test_direct_root_install_has_no_ubuntu_account_dependency(self):
        result = self.install()
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assert_owner("root:root")

    def test_invalid_owner_stops_before_system_changes(self):
        result = self.install(NETLAB_DATA_USER="missing-user")
        self.assertNotEqual(result.returncode, 0)
        self.assertEqual([call["command"] for call in self.calls], ["id"])
        self.assertFalse(self.data.exists())
        self.assertFalse(self.sysctl.exists())

    def test_failed_fallback_cleans_private_checkout_and_stops_installation(self):
        for failure in [{"INSTALL_TEST_CLONE_FAIL": "1"}, {"INSTALL_TEST_SOURCE_STATUS": "9"}]:
            with self.subTest(failure=failure):
                self.log.unlink(missing_ok=True)
                result = self.install(INSTALL_TEST_FALLBACK="1", **failure)
                self.assertNotEqual(result.returncode, 0)
                self.assertEqual(list(self.tmp.iterdir()), [])
                self.assertEqual(self.calls_for("pip3"), [])
                self.assertEqual(self.calls_for("chown"), [])

    def test_root_guard_precedes_any_system_commands(self):
        result = self.install(INSTALL_TEST_EUID="1000")
        self.assertNotEqual(result.returncode, 0)
        self.assertEqual(self.calls, [])


if __name__ == "__main__":
    unittest.main()
