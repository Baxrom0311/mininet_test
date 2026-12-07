"""Optional environment capture for the reproducibility record (OPNET `op_ver` idea).

Every field is best-effort: a missing tool yields None, never an exception. Kept OUT of
reproducibility.comparison_key so old runs stay comparable. Docker image digests are not captured.
"""

from functools import lru_cache
import platform
import subprocess

_PROBES = {
    "mininet": ["mn", "--version"],
    "ovs": ["ovs-vsctl", "--version"],
    "frr": ["vtysh", "-c", "show version"],
}


def _first_line(argv, run=subprocess.run):
    try:
        out = run(argv, capture_output=True, text=True, timeout=3)
    except (OSError, subprocess.SubprocessError, ValueError):
        return None
    text = (getattr(out, "stdout", "") or "").strip() or (getattr(out, "stderr", "") or "").strip()
    if getattr(out, "returncode", 1) != 0 and not text:
        return None
    return text.splitlines()[0][:200] if text else None


def capture_environment(run=subprocess.run):
    env = {name: _first_line(argv, run) for name, argv in _PROBES.items()}
    env["kernel"] = platform.release() or None
    return env


@lru_cache(maxsize=1)
def cached_environment():
    return capture_environment()
