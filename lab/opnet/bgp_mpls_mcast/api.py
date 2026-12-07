"""REST API for the OPNET bgp-mpls-mcast slice.

GET  /api/opnet/bgp-mpls-mcast/catalog        statistic catalog + not-possible feature list
POST /api/opnet/bgp-mpls-mcast/preview        {bgp?, mpls?, pim?, ...} -> generated FRR/Linux config (no side effects)
GET  /api/opnet/bgp-mpls-mcast/stats/{router} live OPNET-named statistics (source: measured) from a running router
"""

from __future__ import annotations

from typing import Any, Callable, Dict

from fastapi import APIRouter, Body, HTTPException, Query

from lab.opnet.bgp_mpls_mcast import mcast_ext, mpls, stats


def build_router(get_driver: Callable[[], Any]) -> APIRouter:
    r = APIRouter(prefix="/api/opnet/bgp-mpls-mcast", tags=["opnet-bgp-mpls-mcast"])

    @r.get("/catalog")
    def catalog():
        return {"statistics": stats.CATALOG, "not_possible": {**mpls.NOT_POSSIBLE, **mcast_ext.NOT_POSSIBLE}}

    @r.post("/preview")
    def preview(body: Dict[str, Any] = Body(...)):
        from lab.bgp import frr_config as bgp_frr_config
        from lab.mcast import frr_config_lines
        out: Dict[str, Any] = {"source": "generated"}
        try:
            if body.get("bgp"):
                out["bgp"] = bgp_frr_config(body["bgp"])
            if body.get("pim"):
                out["pim"] = frr_config_lines("preview", {"pim": body["pim"]}, body.get("interfaces") or [])
            if body.get("mpls"):
                dev = {"type": "router", "config": {"mpls": body["mpls"], "bgp": body.get("bgp") or {}}}
                out["mpls"] = mpls.render_all("preview", dev, body.get("interfaces") or [])
        except (ValueError, KeyError, TypeError) as exc:
            raise HTTPException(status_code=400, detail=str(exc)) from exc
        return out

    @r.get("/stats/{router}")
    def router_stats(router: str, tcpdump_seconds: int = Query(0, ge=0, le=30)):
        drv = get_driver()
        fn = getattr(drv, "opnet_stats", None)
        if fn is None:
            raise HTTPException(status_code=501, detail="live statistics need the real Mininet driver (demo driver has no FRR counters)")
        try:
            return {"router": router, "samples": fn(router, tcpdump_seconds)}
        except Exception as exc:  # DriverError and friends -> 400 like sibling endpoints
            raise HTTPException(status_code=400, detail=str(exc)) from exc

    return r
