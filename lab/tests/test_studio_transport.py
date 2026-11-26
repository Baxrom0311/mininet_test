"""Studio native Linux transport and legacy WSL import lifecycle regression.

Native commands execute in a local Bash sandbox; SSH/SFTP are test doubles.
No simulator, real SSH login or privileged network operation is started.
"""

import io
import json
from pathlib import Path
import re
import shlex
import shutil
import subprocess
import tarfile
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import patch

from studio import config
from studio.api import RunManager
from studio.remote import ssh_command, wsl_command


class SFTP:
    def __init__(self, *, archive=None, fail=False):
        self.archive = archive
        self.fail = fail
        self.closed = False
        self.downloads = []

    def get(self, source, destination):
        self.downloads.append(source)
        if self.fail:
            Path(destination).write_bytes(b"partial download")
            raise OSError("interrupted SFTP")
        shutil.copyfile(self.archive or source, destination)

    def close(self):
        self.closed = True


class SSH:
    def __init__(self, *, wsl=False, archive=None, fail_download=False):
        self.wsl = wsl
        self.commands = []
        self.closed = False
        self.sftp = SFTP(archive=archive, fail=fail_download)

    def exec_command(self, command, timeout=30):
        self.commands.append(command)
        if self.wsl:
            match = re.search(r"printf %s ([A-Za-z0-9+/=]+)", command)
            if not match:
                raise AssertionError("missing encoded WSL payload")
            import base64
            script = base64.b64decode(match[1]).decode()
            output = b"TAR_OK\n" if script.startswith("tar ") else b"CP_OK\n" if script.startswith("cp ") else b""
            return None, io.BytesIO(output), io.BytesIO()
        result = subprocess.run(["bash", "-c", command], capture_output=True, timeout=timeout)
        return None, io.BytesIO(result.stdout), io.BytesIO(result.stderr)

    def open_sftp(self):
        return self.sftp

    def close(self):
        self.closed = True


class StudioTransportTests(unittest.TestCase):
    def test_linux_payload_survives_quotes_unicode_and_newlines(self):
        value = "repo with spaces; $(echo unsafe) 'quoted' — Oʻzbekcha\nsecond line"
        command = ssh_command({"ssh_transport": "linux"}, "printf '%s' " + shlex.quote(value))
        result = subprocess.run(["bash", "-c", command], capture_output=True, text=True, timeout=10)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout, value)
        self.assertNotIn("wsl", shlex.split(command))

    def test_linux_command_preserves_failure_exit_status(self):
        command = ssh_command({"ssh_transport": "linux"}, "exit 17")
        self.assertEqual(subprocess.run(["bash", "-c", command], timeout=10).returncode, 17)

    def test_legacy_transport_keeps_windows_argv_and_distro(self):
        import base64
        cfg = {"wsl_distro": "Ubuntu with spaces"}
        argv = wsl_command(cfg["wsl_distro"], "printf '%s' 'hello world'")
        self.assertEqual(argv[:6], ["wsl", "-d", "Ubuntu with spaces", "--", "bash", "-lc"])
        payload = argv[-1].split()[2]
        self.assertEqual(base64.b64decode(payload).decode(), "printf '%s' 'hello world'")
        command = ssh_command(cfg, "echo ok")
        self.assertTrue(command.startswith('wsl -d "Ubuntu with spaces" -- bash -lc '))

    def test_invalid_transport_and_missing_wsl_distro_fail_clearly(self):
        for cfg in [{"ssh_transport": "unknown"}, {"ssh_transport": "wsl", "wsl_distro": ""}]:
            with self.subTest(cfg=cfg), self.assertRaises(ValueError):
                ssh_command(cfg, "echo ok")

    def test_exec_closes_connection_on_success_and_failure(self):
        manager = RunManager(lambda: {})
        client = SSH()
        with patch.object(manager, "_ssh", return_value=client):
            self.assertEqual(manager._exec_script({"ssh_transport": "linux"}, "echo studio-ok"),
                             ("studio-ok\n", ""))
        self.assertTrue(client.closed)
        client = SSH()
        with patch.object(manager, "_ssh", return_value=client), \
                patch.object(client, "exec_command", side_effect=OSError("connection lost")):
            with self.assertRaises(OSError):
                manager._exec_script({"ssh_transport": "linux"}, "echo ok")
        self.assertTrue(client.closed)

    def test_unknown_transport_never_opens_ssh(self):
        manager = RunManager(lambda: {})
        with patch.object(manager, "_ssh") as connect:
            result = manager.test({"ssh_transport": "unknown"})
        self.assertFalse(result["ok"])
        connect.assert_not_called()


class StudioConfigTests(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.path = Path(directory.name) / "config.json"
        setting = patch("studio.config._CONFIG_PATH", str(self.path))
        setting.start()
        self.addCleanup(setting.stop)

    def test_new_config_defaults_to_native_linux(self):
        self.assertEqual(config.load_config()["ssh_transport"], "linux")

    def test_legacy_config_preserves_wsl_after_unrelated_save(self):
        self.path.write_text(json.dumps({"ssh_host": "legacy", "wsl_distro": "Ubuntu-24.04"}))
        self.assertEqual(config.load_config()["ssh_transport"], "wsl")
        saved = config.save_config({"theme": "light"})
        self.assertEqual(saved["ssh_transport"], "wsl")
        self.assertEqual(saved["ssh_host"], "legacy")

    def test_native_selection_round_trips_and_invalid_mode_does_not_overwrite(self):
        config.save_config({"ssh_transport": "linux"})
        self.assertEqual(config.load_config()["ssh_transport"], "linux")
        original = self.path.read_text()
        with self.assertRaises(ValueError):
            config.save_config({"ssh_transport": "bad"})
        self.assertEqual(self.path.read_text(), original)


class StudioImportTests(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory(prefix="studio transfer ")
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name)
        self.data = self.root / "remote data's folder"
        (self.data / "datasets").mkdir(parents=True)
        (self.data / "datasets/metadata.json").write_text('{"run": "current"}')
        (self.data / "datasets/flows.csv").write_text("source,destination\nh1,h2\n")
        self.cfg = {"ssh_transport": "linux", "ssh_user": "user", "results_dir": str(self.root / "results")}
        self.rid = "run_" + "a" * 32
        self.manager = RunManager(lambda: self.cfg)
        self.manager._runs[self.rid] = {"state": "done", "_cfg": self.cfg, "topology": "campus",
                                         "routing": "ospf", "seed": 42}
        setting = patch("studio.api.RemoteJob", return_value=SimpleNamespace(data=str(self.data)))
        setting.start()
        self.addCleanup(setting.stop)
        self.dest = self.root / "results" / f"campus_ospf_seed42_{self.rid}" / "datasets"

    def imported(self, client):
        with patch.object(self.manager, "_ssh", return_value=client):
            return self.manager.import_results(self.rid)

    def assert_clean(self, client):
        self.assertTrue(client.closed)
        self.assertTrue(client.sftp.closed)
        self.assertEqual(list(self.dest.parent.glob(".studio-import-*")), [])
        for source in client.sftp.downloads:
            if source.startswith("/tmp/"):
                self.assertFalse(Path(source).exists(), source)

    def test_linux_import_reads_direct_sftp_path_and_removes_archives(self):
        client = SSH()
        result = self.imported(client)
        self.assertTrue(result["ok"], result)
        self.assertEqual(json.loads((self.dest / "metadata.json").read_text()), {"run": "current"})
        self.assertEqual((self.dest / "flows.csv").read_text(), "source,destination\nh1,h2\n")
        self.assertTrue(client.sftp.downloads[0].startswith("/tmp/studio_ds_"))
        self.assertFalse(any("/mnt/c" in command or "C:/" in command for command in client.commands))
        self.assert_clean(client)

    def test_legacy_wsl_import_keeps_windows_staging_and_cleans_both_paths(self):
        self.cfg.pop("ssh_transport")
        self.cfg["wsl_distro"] = "Ubuntu-24.04"
        archive = self.root / "wsl.tar.gz"
        with tarfile.open(archive, "w:gz") as tar:
            tar.add(self.data / "datasets", arcname="datasets")
        client = SSH(wsl=True, archive=archive)
        result = self.imported(client)
        self.assertTrue(result["ok"], result)
        self.assertTrue(client.sftp.downloads[0].startswith("C:/Users/user/studio_ds_"))
        import base64
        scripts = [base64.b64decode(re.search(r"printf %s ([A-Za-z0-9+/=]+)", c)[1]).decode()
                   for c in client.commands]
        self.assertIn("/mnt/c/Users/user/", scripts[1])
        self.assertTrue(scripts[-1].startswith("rm -f -- /tmp/"))
        self.assertIn("/mnt/c/Users/user/", scripts[-1])
        self.assert_clean(client)

    def test_download_failure_closes_connections_and_removes_partial_archive(self):
        client = SSH(fail_download=True)
        result = self.imported(client)
        self.assertFalse(result["ok"])
        self.assertIn("interrupted SFTP", result["error"])
        self.assert_clean(client)
        self.assertEqual(list(self.dest.iterdir()), [])

    def test_missing_remote_dataset_returns_error_and_closes_connection(self):
        shutil.rmtree(self.data / "datasets")
        client = SSH()
        result = self.imported(client)
        self.assertFalse(result["ok"])
        self.assertIn("datasets", result["error"])
        self.assertTrue(client.closed)
        self.assertEqual(client.sftp.downloads, [])
        # The remote tar command may create an empty archive before failing.
        command = client.commands[-1]
        self.assertTrue(command.startswith("bash -lc "))

    def test_repeated_imports_use_different_archives_and_update_dataset(self):
        first = SSH()
        self.assertTrue(self.imported(first)["ok"])
        (self.data / "datasets/metadata.json").write_text('{"run": "updated"}')
        second = SSH()
        self.assertTrue(self.imported(second)["ok"])
        self.assertNotEqual(first.sftp.downloads, second.sftp.downloads)
        self.assertEqual(json.loads((self.dest / "metadata.json").read_text()), {"run": "updated"})
        self.assert_clean(first)
        self.assert_clean(second)

    def test_unsafe_archive_members_are_rejected_before_extraction(self):
        for name, kind in [("datasets/../../outside.txt", "file"), ("/tmp/outside.txt", "file"),
                           ("datasets/link", "symlink")]:
            with self.subTest(name=name):
                archive = self.root / "bad.tar.gz"
                with tarfile.open(archive, "w:gz") as tar:
                    info = tarfile.TarInfo(name)
                    if kind == "symlink":
                        info.type = tarfile.SYMTYPE
                        info.linkname = "/etc/passwd"
                        tar.addfile(info)
                    else:
                        info.size = 4
                        tar.addfile(info, io.BytesIO(b"data"))
                client = SSH(archive=archive)
                result = self.imported(client)
                self.assertFalse(result["ok"], result)
                self.assertIn("xavfli", result["error"])
                self.assert_clean(client)
                self.assertEqual(list(self.dest.iterdir()), [])


if __name__ == "__main__":
    unittest.main()
