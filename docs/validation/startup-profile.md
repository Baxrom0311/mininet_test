# Startup Import Profile (`lab.server`)

Measured with `/home/user/v312/bin/python -X importtime -c "import lab.server" 2> ~/imp.txt` (453 imported modules, baseline cumulative `lab.server` import time **145.22 ms**, 5-run median **147.52 ms**).

## Top 10 Heaviest Imports (Cumulative)

| # | Module | Cumulative (us) | Cumulative (ms) | Self (us) | Self (ms) |
|---:|---|---:|---:|---:|---:|
| 1 | `lab.server` | 145,219 | 145.22 | 14,483 | 14.48 |
| 2 | `fastapi` | 94,597 | 94.60 | 79 | 0.08 |
| 3 | `fastapi.applications` | 89,449 | 89.45 | 1,039 | 1.04 |
| 4 | `fastapi.routing` | 84,933 | 84.93 | 3,531 | 3.53 |
| 5 | `fastapi.params` | 63,592 | 63.59 | 1,229 | 1.23 |
| 6 | `fastapi.exceptions` | 37,490 | 37.49 | 5,967 | 5.97 |
| 7 | `fastapi.openapi.models` | 24,701 | 24.70 | 21,526 | 21.53 |
| 8 | `asyncio` | 18,894 | 18.89 | 132 | 0.13 |
| 9 | `asyncio.base_events` | 17,422 | 17.42 | 375 | 0.38 |
| 10 | `lab.cli.api` | 11,940 | 11.94 | 9 | 0.01 |

## Top 10 Heaviest Imports (Self Time)

| # | Module | Self (us) | Self (ms) | Cumulative (us) | Cumulative (ms) |
|---:|---|---:|---:|---:|---:|
| 1 | `fastapi.openapi.models` | 21,526 | 21.53 | 24,701 | 24.70 |
| 2 | `lab.server` | 14,483 | 14.48 | 145,219 | 145.22 |
| 3 | `fastapi.exceptions` | 5,967 | 5.97 | 37,490 | 37.49 |
| 4 | `pydantic_core.core_schema` | 4,074 | 4.07 | 5,123 | 5.12 |
| 5 | `annotated_types` | 3,714 | 3.71 | 3,714 | 3.71 |
| 6 | `fastapi.routing` | 3,531 | 3.53 | 84,933 | 84.93 |
| 7 | `pydantic.types` | 3,098 | 3.10 | 3,098 | 3.10 |
| 8 | `lab.cli.api` | 2,048 | 2.05 | 10,894 | 10.89 |
| 9 | `pydantic._internal._decorators` | 1,679 | 1.68 | 2,279 | 2.28 |
| 10 | `pydantic.functional_validators` | 1,572 | 1.57 | 1,572 | 1.57 |

## Safe Leaf Lazy-Import Optimization

- Deferred eager loading of `lab.cli.cisco_ios` (~0.99 ms) via PEP 562 `__getattr__` in `lab/cli/__init__.py` and on-demand import in `lab/cli/api.py` (only loaded when `CiscoIOSEmulator` or `PromptMode` is accessed).
- Left `lab/server.py`, `lab/netlab.py`, `lab/engines/run_queue.py`, and test-patched module-level symbols untouched.
- Verification: `lab.cli.cisco_ios` is no longer in `sys.modules` after `import lab.server` or `import lab.cli`; 5-run `import lab.server` median changed from **147.52 ms** (range 147.13–174.01 ms) to **148.52 ms** (range 143.99–154.56 ms, noise floor dominated by `fastapi`/`pydantic`/`asyncio`).
