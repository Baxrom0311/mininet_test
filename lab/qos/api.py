"""FastAPI router for Cisco Modular QoS CLI (MQC) Engine."""

from __future__ import annotations

import json
from typing import Any, Dict, List, Optional, Union
from fastapi import APIRouter, Depends, HTTPException, Request
from pydantic import BaseModel, Field, ValidationError, field_validator

from lab.qos.mqc_engine import (
    ClassMap,
    PolicyMap,
    get_qos_engine,
)
from lab.web_security import require_mutation_auth

qos_router = APIRouter(prefix="/api/qos", tags=["qos"])
MAX_QOS_BODY_BYTES = 2 * 1024 * 1024


# Pydantic models for request bodies
class AttachPolicyRequest(BaseModel):
    device: str = Field(..., min_length=1, max_length=64, description="Device name (e.g. R1)")
    interface: str = Field(..., min_length=1, max_length=128, description="Interface name (e.g. GigabitEthernet0/1)")
    direction: str = Field("output", min_length=1, max_length=16, description="Traffic direction: 'input' or 'output'")
    policy_name: Optional[str] = Field(None, min_length=1, max_length=128, description="Name of registered PolicyMap")
    policy: Optional[Union[str, Dict[str, Any]]] = Field(None, description="Policy name or full PolicyMap object")

    @field_validator("direction")
    @classmethod
    def _validate_direction(cls, v: str) -> str:
        norm = v.strip().lower()
        if norm not in ("input", "output"):
            raise ValueError(f"direction must be 'input' or 'output', got '{v}'")
        return norm


class SimulateRequest(BaseModel):
    device: str = Field("R1", min_length=1, max_length=64, description="Device name")
    interface: str = Field("GigabitEthernet0/1", min_length=1, max_length=128, description="Interface name")
    voip_count: int = Field(50, ge=0, le=100_000, description="Number of VoIP (EF) packets")
    video_count: int = Field(50, ge=0, le=100_000, description="Number of Video (AF41) packets")
    be_count: int = Field(50, ge=0, le=100_000, description="Number of Best-Effort (default) packets")


class ProcessPacketRequest(BaseModel):
    device: str = Field("R1", min_length=1, max_length=64, description="Device name")
    interface: str = Field("GigabitEthernet0/1", min_length=1, max_length=128, description="Interface name")
    direction: str = Field("output", min_length=1, max_length=16, description="input or output")
    packet: Dict[str, Any] = Field(..., description="Packet payload containing dscp, protocol, size, etc.")

    @field_validator("direction")
    @classmethod
    def _validate_direction(cls, v: str) -> str:
        norm = v.strip().lower()
        if norm not in ("input", "output"):
            raise ValueError(f"direction must be 'input' or 'output', got '{v}'")
        return norm

    @field_validator("packet")
    @classmethod
    def _validate_packet(cls, pkt: Dict[str, Any]) -> Dict[str, Any]:
        for size_key in ("size", "length", "bytes"):
            if size_key in pkt and pkt[size_key] is not None:
                try:
                    sz = int(pkt[size_key])
                except (TypeError, ValueError) as exc:
                    raise ValueError(f"packet.{size_key} must be an integer") from exc
                if not (0 <= sz <= 65535):
                    raise ValueError(f"packet.{size_key} must be between 0 and 65535")
        return pkt


class ClassMapRequest(BaseModel):
    name: str = Field(..., min_length=1, max_length=128)
    match_type: str = Field("match-all", min_length=1, max_length=32)
    rules: List[Union[str, Dict[str, Any]]] = Field(default_factory=list, max_length=256)
    description: str = Field("", max_length=512)

    @field_validator("match_type")
    @classmethod
    def _validate_match_type(cls, v: str) -> str:
        norm = v.strip().lower()
        if norm not in ("match-all", "match-any"):
            raise ValueError("match_type must be 'match-all' or 'match-any'")
        return norm


class PolicyClassSpec(BaseModel):
    class_name: str = Field(..., min_length=1, max_length=128)
    priority: Optional[Union[bool, int, float]] = None
    bandwidth_percent: Optional[float] = Field(None, ge=0.0, le=100.0, allow_inf_nan=False)
    police: Optional[Dict[str, Any]] = None
    random_detect: Optional[Union[bool, Dict[str, Any]]] = None
    set_dscp: Optional[Union[int, str]] = None
    set_precedence: Optional[Union[int, str]] = None
    queue_limit: Optional[int] = Field(None, ge=1, le=1_000_000)


class PolicyMapRequest(BaseModel):
    name: str = Field(..., min_length=1, max_length=128)
    description: str = Field("", max_length=512)
    classes: List[PolicyClassSpec] = Field(default_factory=list, max_length=256)
    class_maps: List[ClassMapRequest] = Field(default_factory=list, max_length=256)


# ─────────────────────────────────────────────────────────────────────────────
# Endpoints
# ─────────────────────────────────────────────────────────────────────────────

@qos_router.get("/policies")
async def get_policies() -> Dict[str, Any]:
    """Return all registered class-maps and policy-maps."""
    engine = get_qos_engine()
    return {
        "status": "ok",
        "class_maps": [cm.to_dict() for cm in engine.class_maps.values()],
        "policy_maps": [pm.to_dict() for pm in engine.policy_maps.values()],
        "attached_policies": [
            {
                "device": key[0],
                "interface": key[1],
                "direction": key[2],
                "policy": pm.name,
            }
            for key, pm in engine.attached_policies.items()
        ],
    }


@qos_router.post("/policy", dependencies=[Depends(require_mutation_auth)])
async def register_policy(request: Request) -> Dict[str, Any]:
    """Register or update a PolicyMap (and any included ClassMaps)."""
    engine = get_qos_engine()
    raw_cl = request.headers.get("content-length")
    if raw_cl is not None:
        try:
            if int(raw_cl) > MAX_QOS_BODY_BYTES:
                raise HTTPException(status_code=413, detail="Request body too large")
        except ValueError as exc:
            raise HTTPException(status_code=400, detail="Invalid Content-Length") from exc
    chunks = []
    total = 0
    async for chunk in request.stream():
        total += len(chunk)
        if total > MAX_QOS_BODY_BYTES:
            raise HTTPException(status_code=413, detail="Request body too large")
        chunks.append(chunk)
    try:
        body = json.loads(b"".join(chunks).decode("utf-8"))
    except Exception as exc:
        raise HTTPException(status_code=400, detail=f"Invalid JSON payload: {exc}") from exc

    if not isinstance(body, dict):
        raise HTTPException(status_code=400, detail="Expected a JSON object for policy definition")

    # If payload is wrapped in {"policy": ...}
    policy_data = body.get("policy", body)
    if not isinstance(policy_data, dict):
        raise HTTPException(status_code=422, detail="'policy' must be a JSON object")

    # Optional nested or sibling class-maps registration
    raw_class_maps = body.get("class_maps") or policy_data.get("class_maps", [])
    if isinstance(raw_class_maps, list):
        for cm_item in raw_class_maps:
            if isinstance(cm_item, dict):
                try:
                    cm_req = ClassMapRequest.model_validate(cm_item)
                except ValidationError as exc:
                    raise HTTPException(status_code=422, detail=exc.errors()) from exc
                engine.register_class_map(ClassMap.from_dict(cm_req.model_dump()))

    try:
        validated = PolicyMapRequest.model_validate(policy_data)
    except ValidationError as exc:
        raise HTTPException(status_code=422, detail=exc.errors()) from exc

    policy_map = PolicyMap.from_dict(validated.model_dump())
    engine.register_policy_map(policy_map)

    return {
        "status": "ok",
        "message": f"PolicyMap '{policy_map.name}' registered successfully",
        "policy": policy_map.to_dict(),
    }


@qos_router.post("/class-map", dependencies=[Depends(require_mutation_auth)])
async def register_class_map(req: ClassMapRequest) -> Dict[str, Any]:
    """Register or update a standalone ClassMap."""
    engine = get_qos_engine()
    cmap = ClassMap.from_dict(req.model_dump())
    engine.register_class_map(cmap)
    return {
        "status": "ok",
        "message": f"ClassMap '{cmap.name}' registered successfully",
        "class_map": cmap.to_dict(),
    }


@qos_router.post("/attach", dependencies=[Depends(require_mutation_auth)])
async def attach_policy(req: AttachPolicyRequest) -> Dict[str, Any]:
    """Attach a policy to an interface."""
    engine = get_qos_engine()
    policy_target = req.policy_name or req.policy
    if not policy_target:
        raise HTTPException(status_code=400, detail="Missing policy or policy_name in request")

    try:
        if isinstance(policy_target, dict):
            pm = PolicyMap.from_dict(policy_target)
            engine.register_policy_map(pm)
            policy_name = pm.name
            attached = engine.attach_policy(req.device, req.interface, req.direction, pm)
        else:
            policy_name = str(policy_target)
            attached = engine.attach_policy(req.device, req.interface, req.direction, policy_name)
    except Exception as exc:
        raise HTTPException(status_code=400, detail=str(exc)) from exc

    return {
        "status": "attached",
        "device": req.device,
        "interface": req.interface,
        "direction": req.direction.lower(),
        "policy": attached.name,
    }


@qos_router.get("/stats/{device}/{interface:path}")
async def get_interface_stats(device: str, interface: str) -> Dict[str, Any]:
    """Return interface QoS statistics (conform/exceed/violate byte counts, drops, LLQ latency)."""
    engine = get_qos_engine()
    return engine.get_interface_stats(device, interface)


@qos_router.post("/simulate", dependencies=[Depends(require_mutation_auth)])
async def simulate_burst(req: Optional[SimulateRequest] = None) -> Dict[str, Any]:
    """Simulate a burst of VoIP (EF), Video (AF41), and Best-Effort packets through the QoS engine."""
    engine = get_qos_engine()
    device = req.device if req else "R1"
    interface = req.interface if req else "GigabitEthernet0/1"
    voip_count = req.voip_count if req else 50
    video_count = req.video_count if req else 50
    be_count = req.be_count if req else 50

    results = engine.simulate_traffic(
        device=device,
        interface=interface,
        voip_count=voip_count,
        video_count=video_count,
        be_count=be_count,
    )
    return results


@qos_router.post("/process", dependencies=[Depends(require_mutation_auth)])
async def process_packet(req: ProcessPacketRequest) -> Dict[str, Any]:
    """Process a single packet through the QoS engine."""
    engine = get_qos_engine()
    return engine.process_packet(
        device=req.device,
        interface=req.interface,
        direction=req.direction,
        packet=req.packet,
    )


@qos_router.delete("/stats/{device}/{interface:path}", dependencies=[Depends(require_mutation_auth)])
async def reset_interface_stats(device: str, interface: str) -> Dict[str, Any]:
    """Reset statistics for a specific device interface."""
    engine = get_qos_engine()
    engine.reset_stats(device, interface)
    return {"status": "ok", "message": f"Stats reset for {device} {interface}"}
