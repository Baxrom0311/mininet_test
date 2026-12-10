"""Concurrent saves and failed writes must not corrupt saved projects."""

from concurrent.futures import ThreadPoolExecutor
import copy
import json
import os
from pathlib import Path
import tempfile
import threading
import unittest
from unittest.mock import patch

from fastapi.testclient import TestClient

from lab.model import empty_project
from lab.server import create_app


class ProjectSaveTests(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        root = Path(directory.name)
        self.projects = root / "projects"
        for target, path in (("lab.server.PROJECTS_DIR", self.projects),
                             ("lab.engines.manager.RESULTS_DIR", root / "results")):
            setting = patch(target, str(path))
            setting.start()
            self.addCleanup(setting.stop)
        self.client = TestClient(create_app("demo", token="test"), raise_server_exceptions=False)
        self.client.__enter__()
        self.addCleanup(self.client.__exit__, None, None, None)
        self.client.cookies.set("netlab_token", "test")
        self.path = self.projects / "draft.json"
        self.original = empty_project("draft")
        self.original["note"] = "old saved project"
        self.path.write_text(json.dumps(self.original), encoding="utf-8")

    def put(self, project, name="draft"):
        return self.client.put(f"/api/projects/{name}", json=project)

    def assert_original_preserved(self):
        self.assertEqual(json.loads(self.path.read_text(encoding="utf-8")), self.original)
        self.assertEqual(sorted(p.name for p in self.projects.iterdir()), ["draft.json"])
        self.assertEqual(self.client.get("/api/projects/draft").json(), self.original)

    def test_parallel_saves_both_succeed_and_publish_one_complete_request(self):
        first = copy.deepcopy(self.original)
        first["note"] = "first: " + "a" * 16000
        second = copy.deepcopy(self.original)
        second["note"] = "ikkinchi: " + "oʻzbekcha" * 16000
        barrier = threading.Barrier(2, timeout=10)
        replace = os.replace

        def synchronized_replace(source, destination):
            if Path(destination) == self.path:
                barrier.wait()
            return replace(source, destination)

        with patch("lab.server.os.replace", side_effect=synchronized_replace):
            with ThreadPoolExecutor(max_workers=2) as pool:
                responses = list(pool.map(self.put, [first, second]))
        self.assertEqual([r.status_code for r in responses], [200, 200],
                         [r.text for r in responses])
        saved = self.client.get("/api/projects/draft")
        self.assertEqual(saved.status_code, 200)
        self.assertIn(saved.json(), [first, second])
        self.assertEqual(sorted(p.name for p in self.projects.iterdir()), ["draft.json"])

    def test_partial_write_failure_preserves_saved_project_and_cleans_draft(self):
        def disk_full(project, stream, **kwargs):
            stream.write('{"incomplete":')
            raise OSError("simulated disk full")

        with patch("lab.server.json.dump", side_effect=disk_full):
            response = self.put(empty_project("replacement"))
        self.assertEqual(response.status_code, 500)
        self.assert_original_preserved()

    def test_replace_failure_preserves_saved_project_and_cleans_draft(self):
        replace = os.replace

        def denied(source, destination):
            if Path(destination) == self.path:
                raise PermissionError("simulated replace failure")
            return replace(source, destination)

        with patch("lab.server.os.replace", side_effect=denied):
            response = self.put(empty_project("replacement"))
        self.assertEqual(response.status_code, 500)
        self.assert_original_preserved()

    def test_failed_first_save_publishes_neither_project_nor_partial_file(self):
        with patch("lab.server.json.dump", side_effect=TypeError("simulated serialization error")):
            response = self.put(empty_project("new"), "new")
        self.assertEqual(response.status_code, 500)
        self.assertEqual(self.client.get("/api/projects/new").status_code, 404)
        self.assert_original_preserved()

    def test_unicode_draft_keeps_url_name_and_validation_warning_contract(self):
        project = empty_project("body-name")
        project["note"] = "Oʻzbekcha loyiha — tarmoq 🌐"
        project["devices"] = {"r1": {"id": 1, "type": "unsupported", "config": {}}}
        response = self.put(project)
        self.assertEqual(response.status_code, 200, response.text)
        self.assertTrue(response.json()["ok"])
        self.assertTrue(response.json()["warnings"])
        saved = self.client.get("/api/projects/draft").json()
        self.assertEqual(saved["name"], "draft")
        self.assertEqual(saved["note"], project["note"])
        self.assertEqual(sorted(p.name for p in self.projects.iterdir()), ["draft.json"])


if __name__ == "__main__":
    unittest.main()
