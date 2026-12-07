"""REST API: /api/opnet/ip/* (plan = dry-run argv + analytic previews; apply = run on live real driver)."""
from __future__ import annotations

from typing import Any, Dict, List, Optional

from fastapi import APIRouter, Depends, HTTPException, Request
from pydantic import BaseModel, Field

from lab.web_security import require_mutation_auth
from lab.opnet.ip_services import cpu_model, ip_stats, nat, qdisc, route_policy

opnet_ip_router = APIRouter(prefix="/api/opnet/ip", tags=["opnet-ip"])


def _bad(fn, *a, **kw):
    try:
        return fn(*a, **kw)
    except (ValueError, KeyError, TypeError) as e:
        raise HTTPException(400, str(e))


class QdiscReq(BaseModel):
    dev: str = Field(..., max_length=15)
    scheme: str = "fifo"
    spec: Dict[str, Any] = Field(default_factory=dict)
    node: Optional[str] = Field(None, max_length=8, description="device name; with apply=true runs on the live network")
    apply: bool = False


class RibReq(BaseModel):
    candidates: List[Dict[str, Any]] = Field(max_length=5000)
    overrides: Optional[Dict[str, int]] = None
    lookup: Optional[str] = None


class RedistReq(BaseModel):
    target: str
    rules: List[Dict[str, Any]] = Field(max_length=50)
    ribs: Optional[Dict[str, List[Dict[str, Any]]]] = None


class PolicyReq(BaseModel):
    policies: List[Dict[str, Any]] = Field(max_length=100)
    flow: Optional[Dict[str, Any]] = None
    node: Optional[str] = Field(None, max_length=8)
    apply: bool = False


class NatReq(BaseModel):
    rules: List[Dict[str, Any]] = Field(max_length=100)
    node: Optional[str] = Field(None, max_length=8)
    apply: bool = False


class CpuReq(BaseModel):
    offered_pps: float = Field(..., ge=0, le=1e10)
    forwarding_rate_pps: float = Field(..., gt=0, le=1e10)
    memory_bytes: Optional[int] = Field(None, ge=1, le=1 << 40)
    avg_pkt_bytes: int = Field(1000, ge=20, le=65535)


class TextReq(BaseModel):
    text: str = Field("", max_length=1_000_000)
    after: Optional[str] = Field(None, max_length=1_000_000)


def _apply(request: Request, node: str, argvs: List[List[str]]):
    drv = request.app.state.driver
    if not hasattr(drv, "apply_argvs") or not getattr(drv, "running", False):
        raise HTTPException(409, "apply needs the real driver with a running network")
    return drv.apply_argvs(node, argvs)


@opnet_ip_router.get("/qdisc/schemes")
def schemes():
    return {"schemes": [{"opnet": s, "linux": qdisc.SCHEME_TC[s]} for s in qdisc.SCHEMES],
            "note": "wfq->sfq is an approximation (hashed per-flow fairness, not weighted)"}


@opnet_ip_router.post("/qdisc/plan", dependencies=[Depends(require_mutation_auth)])
def qdisc_plan(req: QdiscReq, request: Request):
    argvs = _bad(qdisc.build_tc, req.dev, req.scheme, req.spec)
    res = {"scheme": req.scheme, "linux": qdisc.SCHEME_TC[req.scheme], "argv": argvs, "applied": False}
    if req.apply:
        if not req.node:
            raise HTTPException(400, "node required with apply")
        res["result"] = _apply(request, req.node, argvs)
        res["applied"] = True
    return res


@opnet_ip_router.post("/routes/select")
def routes_select(req: RibReq):
    r = _bad(route_policy.select_rib, req.candidates, req.overrides)
    if req.lookup:
        r["lookup"] = _bad(route_policy.lookup, r["rib"], req.lookup)
    return r


@opnet_ip_router.post("/routes/redistribute")
def routes_redistribute(req: RedistReq):
    res = {"commands": _bad(route_policy.redistribute_commands, req.target, req.rules)}
    if req.ribs is not None:
        res["preview"] = _bad(route_policy.redistribute_preview, req.ribs, req.rules, req.target)
    return res


@opnet_ip_router.post("/routes/policy", dependencies=[Depends(require_mutation_auth)])
def routes_policy(req: PolicyReq, request: Request):
    argvs = _bad(route_policy.policy_routing_argv, req.policies)
    res = {"argv": argvs, "applied": False}
    if req.flow:
        res["decision"] = _bad(route_policy.policy_decide, req.policies, req.flow)
    if req.apply:
        if not req.node:
            raise HTTPException(400, "node required with apply")
        res["result"] = _apply(request, req.node, argvs)
        res["applied"] = True
    return res


@opnet_ip_router.post("/nat/plan", dependencies=[Depends(require_mutation_auth)])
def nat_plan(req: NatReq, request: Request):
    argvs = _bad(nat.nat_argv, req.rules)
    res = {"argv": argvs, "applied": False}
    if req.apply:
        if not req.node:
            raise HTTPException(400, "node required with apply")
        res["result"] = _apply(request, req.node, argvs)
        res["applied"] = True
    return res


@opnet_ip_router.post("/cpu")
def cpu(req: CpuReq):
    return _bad(cpu_model.router_view, req.offered_pps, req.forwarding_rate_pps, req.memory_bytes, req.avg_pkt_bytes)


@opnet_ip_router.post("/stats/ping")
def stats_ping(req: TextReq):
    return ip_stats.ping_ip_stats(req.text)


@opnet_ip_router.post("/stats/dropped")
def stats_dropped(req: TextReq):
    before = ip_stats.parse_snmp_ip(req.text)
    after = ip_stats.parse_snmp_ip(req.after) if req.after else None
    return ip_stats.traffic_dropped(before, after)
