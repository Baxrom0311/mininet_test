"""Post-run hook (called once from engines/manager.py): probes + result schema + seeds + trace digest."""

from lab.opnet.framework.probes import apply_probes
from lab.opnet.framework.seeds import seed_record
from lab.opnet.framework.trace import trace_digest

RESULT_SCHEMA = 2     # 1 = legacy results without this field


def finalize_run(res, scenario):
    if not isinstance(res, dict) or res.get("status") == "error":
        return res
    res["result_schema"] = RESULT_SCHEMA
    res["seeds"] = seed_record(scenario, res.get("engine"))
    res["trace_sha256"] = trace_digest(res)        # computed BEFORE probes thin the series
    apply_probes(res, scenario)
    return res
