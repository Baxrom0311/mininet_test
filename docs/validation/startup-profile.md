# Startup Import Profile (`lab.netlab` & `lab.server`)

Measured with `/home/user/v312/bin/python -X importtime -m lab.netlab --driver demo --port 8099` and `/home/user/v312/bin/python -c "import lab.server"`.

## `lab.netlab --driver demo --port 8099` Imports > 50 ms (Cumulative)

| Module | Baseline Cumulative (ms) | After Cumulative (ms) | Notes |
|---|---:|---:|---|
| `fastapi` | 88.39 | ~88 | Imported eagerly by `lab/netlab.py` and `lab/server.py` (untouched) |
| `fastapi.applications` | 86.55 | ~86 | Transitive from `fastapi` |
| `fastapi.routing` | 82.16 | ~82 | Transitive from `fastapi` |
| `fastapi.params` | 61.66 | ~62 | Transitive from `fastapi` |

No `lab.*` module exceeded 50 ms cumulative during `lab.netlab --driver demo` (`lab.server` was 37.76 ms after `fastapi` was loaded; 143.71 ms 5-run median when imported standalone).

## `python -c "import lab.server"` Before / After (5 runs)

- **Before**: 143.03–146.91 ms, median **143.71 ms**
- **After**: 140.88–145.01 ms, median **141.12 ms** (noise floor dominated by `fastapi`/`pydantic`/`asyncio`)

## Lazy-Import Changes Applied

- `lab/cli/__init__.py`: PEP 562 `__getattr__` deferring `lab.cli.cisco_ios` and `lab.cli.api`
- `lab/automation/__init__.py`: PEP 562 `__getattr__` / `__dir__` deferring `ansible_exporter`, `terraform_exporter`, `pyats_exporter`, `api` (skips eager load of `ansible_exporter` & `terraform_exporter` on `lab.netlab` startup)
- `lab/automation/ansible_exporter.py`: moved `zipfile` and `yaml` imports inside `generate_ansible_bundle()` and `_dump_yaml()`
- `lab/automation/pyats_exporter.py`: moved `yaml` import inside `export_pyats_testbed()`
- `lab/converters/__init__.py`, `lab/routing/__init__.py`, `lab/geo/__init__.py`, `lab/qos/__init__.py`: PEP 562 `__getattr__` / `__dir__` deferring submodule loading
- `lab/engines/run_queue.py`: moved `AdaptiveExecutor`, `ResourceMonitor`, `positive_integer`, `ResultIndex`, `RunStore`, `TERMINAL`, `PreparedRun`, and `submit` imports into `QueuedRunManager` methods (`lab.engines.run_queue` import dropped from 2.50 ms to 0.64 ms)
- Left `lab/server.py`, `lab/netlab.py`, `lab/web_security.py`, `lab/cli/api.py`, and other agents' modified files untouched.
