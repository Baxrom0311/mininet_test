"""MininetDriver._kill o'z jarayon guruhini hech qachon o'ldirmasligi kerak."""
import os
import subprocess
import sys
import time
import unittest

from lab.drivers.mininet_driver import MininetDriver


@unittest.skipUnless(hasattr(os, "killpg"), "POSIX kerak")
class OwnChildPgidTests(unittest.TestCase):
    def _spawn(self, **kw):
        p = subprocess.Popen([sys.executable, "-c", "import time; time.sleep(30)"], **kw)
        self.addCleanup(lambda: (p.kill(), p.wait()))
        return p

    def test_child_in_our_group_has_no_pgid(self):
        p = self._spawn()
        self.assertIsNone(MininetDriver._own_child_pgid(p))

    def test_child_in_own_session_returns_its_pgid(self):
        p = self._spawn(start_new_session=True)
        self.assertEqual(MininetDriver._own_child_pgid(p), p.pid)

    def test_missing_pid_is_safe(self):
        class Dummy:
            pid = 0
        self.assertIsNone(MininetDriver._own_child_pgid(Dummy()))
        self.assertIsNone(MininetDriver._own_child_pgid(object()))

    def test_kill_same_group_child_does_not_signal_us(self):
        p = self._spawn()
        MininetDriver._kill(p)
        self.assertIsNotNone(p.poll())  # bola o'ldi, biz tirikmiz

    def test_kill_session_child(self):
        p = self._spawn(start_new_session=True)
        MininetDriver._kill(p)
        time.sleep(0.1)
        self.assertIsNotNone(p.poll())


if __name__ == "__main__":
    unittest.main()
