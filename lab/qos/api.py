"""FastAPI router for Cisco Modular QoS CLI (MQC) Engine."""

from __future__ import annotations

from typing import Any, Dict, List, Optional, Union
from fastapi import APIRouter, HTTPException, Query, Request
from pydantic import BaseModel, Field

from lab.qos.mqc_engine import (
    ClassMap,
    MatchRule,
    PolicyClass,
    PolicyMap,
    QoSEngine,
    get_qos_engine,
)

qos_router = APIRouter(prefix="/api/qos", tags=["qos"])


# Pydantic models for request bodies
class AttachPolicyRequest(BaseModel):
    device: str = Field(..., description="Device name (e.g. R1)")
    interface: str = Field(..., description="Interface name (e.g. GigabitEthernet0/1)")
    direction: str = Field("output", description="Traffic direction: 'input' or 'output'")
    policy_name: Optional[str] = Field(None, description="Name of registered PolicyMap")
    policy: Optional[Union[str, Dict[str, Any]]] = Field(None, description="Policy name or full PolicyMap object")


class SimulateRequest(BaseModel):
    device: str = Field("R1", description="Device name")
    interface: str = Field("GigabitEthernet0/1", description="Interface name")
    voip_count: int = Field(50, description="Number of VoIP (EF) packets")
    video_count: int = Field(50, description="Number of Video (AF41) packets")
    be_count: int = Field(50, description="Number of Best-Effort (default) packets")


class ProcessPacketRequest(BaseModel):
    device: str = Field("R1", description="Device name")
    interface: str = Field("GigabitEthernet0/1", description="Interface name")
    direction: str = Field("output", description="input or output")
    packet: Dict[str, Any] = Field(..., description="Packet payload containing dscp, protocol, size, etc.")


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


@qos_router.post("/policy")
async def register_policy(request: Request) -> Dict[str, Any]:
    """Register or update a PolicyMap (and any included ClassMaps)."""
    engine = get_qos_engine()
    try:
        body = await request.json()
    except Exception as exc:
        raise HTTPException(status_code=400, detail=f"Invalid JSON payload: {exc}") from exc

    if not isinstance(body, dict):
        raise HTTPException(status_code=400, detail="Expected a JSON object for policy definition")

    # If payload is wrapped in {"policy": ...}
    policy_data = body.get("policy", body)

    # Optional nested or sibling class-maps registration
    class_maps_data = body.get("class_maps") or policy_data.get("class_maps", [])
    if isinstance(class_maps_data, list):
        for cm_item in class_maps_data:
            if isinstance(cm_item, dict) and "name" in cm_item:
                engine.register_class_map(ClassMap.from_dict(cm_item))

    # Parse and register PolicyMap
    if "name" not in policy_data:
        raise HTTPException(status_code=400, detail="PolicyMap must have a 'name' field")

    policy_map = PolicyMap.from_dict(policy_data)
    engine.register_policy_map(policy_map)

    return {
        "status": "ok",
        "message": f"PolicyMap '{policy_map.name}' registered successfully",
        "policy": policy_map.to_dict(),
    }


@qos_router.post("/class-map")
async def register_class_map(request: Request) -> Dict[str, Any]:
    """Register or update a standalone ClassMap."""
    engine = get_qos_engine()
    try:
        body = await request.json()
    except Exception as exc:
        raise HTTPException(status_code=400, detail=f"Invalid JSON payload: {exc}") from exc

    if not isinstance(body, dict) or "name" not in body:
        raise HTTPException(status_code=400, detail="ClassMap must have a 'name' field")

    cmap = ClassMap.from_dict(body)
    engine.register_class_map(cmap)
    return {
        "status": "ok",
        "message": f"ClassMap '{cmap.name}' registered successfully",
        "class_map": cmap.to_dict(),
    }


@qos_router.post("/attach")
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


@qos_router.post("/simulate")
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


@qos_router.post("/process")
async def process_packet(req: ProcessPacketRequest) -> Dict[str, Any]:
    """Process a single packet through the QoS engine."""
    engine = get_qos_engine()
    return engine.process_packet(
        device=req.device,
        interface=req.interface,
        direction=req.direction,
        packet=req.packet,
    )


@qos_router.delete("/stats/{device}/{interface:path}")
async def reset_interface_stats(device: str, interface: str) -> Dict[str, Any]:
    """Reset statistics for a specific device interface."""
    engine = get_qos_engine()
    engine.reset_stats(device, interface)
    return {"status": "ok", "message": f"Stats reset for {device} {interface}"}
