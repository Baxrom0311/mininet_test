"""Project validation and support matrix for the IGP slice (no web dependencies)."""

from . import eigrp_cfg, igrp, isis_cfg, ospf_cfg, profiles, rip_cfg

SUPPORT = {
    "ospf": {"status": "done", "note": "v2: areas, stub/NSSA, ranges, virtual links, timers, auth; "
             "'Periodic' SPF style / MIN_LS_INTERVAL not expressible"},
    "isis": {"status": "done", "note": "levels, metrics, DIS priority, CSNP/PSNP, LSP timers"},
    "rip": {"status": "done", "note": "v1/v2, split horizon, timers, default-information"},
    "ripng": {"status": "partial", "note": "needs ripngd; IPv6 data plane untested on CI"},
    "eigrp": {"status": "partial", "note": "FRR eigrpd: IPv4 classic mode only; config tested as text, "
              "runtime not verified on FRR 8/10 in this slice"},
    "igrp": igrp.SUPPORT,
}


def validate_project(project):
    """Aggregate validation errors for all IGP attributes of every router in ``project``."""
    errors = []
    for name, dev in ((project or {}).get("devices") or {}).items():
        cfg = (dev or {}).get("config") or {}
        if (dev or {}).get("type") != "router":
            continue
        ifaces = cfg.get("interfaces") or {}
        if cfg.get("ospf"):
            errors += [f"{name}: {e}" for e in ospf_cfg.validate(cfg["ospf"], ifaces)]
        if cfg.get("isis") and isinstance(cfg["isis"], dict):
            errors += [f"{name}: {e}" for e in isis_cfg.validate(cfg["isis"])]
        if cfg.get("rip") and isinstance(cfg["rip"], dict):
            errors += [f"{name}: {e}" for e in rip_cfg.validate_rip(cfg["rip"])]
        if cfg.get("ripng") is not None:
            errors += [f"{name}: {e}" for e in rip_cfg.validate_ripng(cfg["ripng"])]
        if cfg.get("eigrp"):
            errors += [f"{name}: {e}" for e in eigrp_cfg.validate(cfg["eigrp"])]
        if cfg.get("igrp"):
            errors.append(f"{name}: IGRP is not supported by FRR; use 'emulated-by-eigrp' "
                          f"(see /api/opnet/igp/support)")
    return errors


def extra_config(project, name, protocol):
    dev = ((project or {}).get("devices") or {}).get(name)
    fn = {"ospf": ospf_cfg.extra_config, "isis": isis_cfg.extra_config,
          "rip": rip_cfg.rip_extra_config, "ripng": rip_cfg.ripng_config,
          "eigrp": eigrp_cfg.frr_config}[protocol]
    return fn(dev) if dev else ""
