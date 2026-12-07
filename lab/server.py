"""NetLab backend: FastAPI (REST) + WebSocket (hodisalar, terminallar) + statik UI.

    python3 -m lab.netlab --driver demo           # Mininet'siz
    sudo python3 -m lab.netlab --driver real      # Mininet/OVS/FRR/BMv2

Xavfsizlik: real driver qurilmalarga root terminal beradi. Shuning uchun server
standart holatda faqat 127.0.0.1 da tinglaydi; boshqa manzilda ishga
tushirilsa token majburiy (cookie orqali tekshiriladi).
"""

import asyncio
from contextlib import asynccontextmanager
import glob
import json
import os
import re
import secrets
import tempfile
import time
from typing import Annotated, Any, Dict, List, Optional, Union

from fastapi import Body, FastAPI, HTTPException, Query, Request, WebSocket, WebSocketDisconnect
from fastapi.responses import HTMLResponse, JSONResponse, RedirectResponse, Response
from fastapi.staticfiles import StaticFiles
from pydantic import BaseModel, ConfigDict, Field, StrictBool, StrictInt, ValidationError, field_validator

from lab.drivers.base import DriverError, EventBus, p4_compile_standalone, p4_pipeline_from_json
from lab.engines.run_queue import QueuedRunManager as RunManager
from lab.web_security import host_allowed, is_cross_site_fetch, same_origin
from lab.cli.api import cli_router
from lab.model import (APP_TYPES, DEVICE_TYPES, EVENT_ACTIONS, FRR_DAEMONS, PROJECT_VERSION, empty_project,
                       ifname, link_ports, validate_project, validate_scenario)
from lab.server_roles import (
    SERVER_ROLES,
    apply_server_role,
    get_server_services,
    process_http_request,
    process_dns_query,
    log_syslog_message,
    get_syslog_logs,
    process_tftp_transfer,
    process_aaa_auth,
)

LAB_DIR = os.path.dirname(os.path.abspath(__file__))
REPO_DIR = os.path.dirname(LAB_DIR)
WEB_DIR = os.path.join(LAB_DIR, "web")                 # klassik (vanilla JS) UI -> /classic
WEB_REACT_DIR = os.path.join(LAB_DIR, "web-react")     # React + shadcn UI (lab/ui dan yig'ilgan) -> /
SHARED_CSS = os.path.join(REPO_DIR, "studio", "web", "css")
PROJECTS_DIR = os.path.join(LAB_DIR, "projects")
EXAMPLES_DIR = os.path.join(LAB_DIR, "examples")
TEMPLATES_DIR = os.path.join(LAB_DIR, "templates")
PROJ_NAME_RE = re.compile(r"^[A-Za-z0-9_\-]{1,40}\Z")
COOKIE = "netlab_token"
MAX_BODY_BYTES = 10 * 1024 * 1024  # 10 MiB DoS cap


def _safe_resolve_under(base_dir: str, rel_path: str, *, reject_symlink: bool = True) -> str:
    """Resolve rel_path under base_dir and reject symlinks or path traversal outside root."""
    base_resolved = os.path.realpath(base_dir)
    raw_target = os.path.join(base_resolved, rel_path)
    if reject_symlink and os.path.islink(raw_target):
        raise HTTPException(400, "Symlink yo'liga ruxsat berilmaydi")
    resolved = os.path.realpath(raw_target)
    try:
        inside = os.path.commonpath([base_resolved, resolved]) == base_resolved and resolved != base_resolved
    except ValueError:
        inside = False
    if not inside:
        raise HTTPException(400, "Yo'l ruxsat etilgan katalogdan tashqarida")
    return resolved


def _safe_filename(raw: Any, default: str = "download") -> str:
    """Sanitize a filename for safe inclusion in Content-Disposition headers."""
    name = os.path.basename(str(raw or "").strip())
    name = re.sub(r"[^A-Za-z0-9._-]+", "_", name).strip("._-")
    return name[:100] or default


def _validate_body_or_400(model_cls: type[BaseModel], data: Any) -> BaseModel:
    """Validate request dict using Pydantic model, raising ValueError (HTTP 400) on error."""
    try:
        return model_cls.model_validate(data)
    except ValidationError as exc:
        raise ValueError(str(exc)) from exc

# ───────────── Pydantic request validation models ─────────────
_VALID_HTTP_METHODS = {"GET", "HEAD", "POST", "PUT", "PATCH", "DELETE", "OPTIONS"}
_VALID_SYSLOG_SEVERITIES = set(range(8))  # 0..7
_VALID_TFTP_ACTIONS = {"GET", "PUT"}
_VALID_FW_ACTIONS = {"evaluate", "validate", "add", "generate"}
_VALID_FW_SYNTAX = {"both", "iptables", "nftables"}
_VALID_FW_POLICIES = {"drop", "accept", "reject"}
_VALID_SDWAN_STATUSES = {"up", "degraded", "down"}
_VALID_DUPLEX_MODES = {"full", "half", "auto"}


def _check_enum(value: str, allowed: set[str], field_name: str) -> str:
    norm = value.strip().lower()
    if norm not in allowed:
        raise ValueError(f"{field_name} must be one of {sorted(allowed)}")
    return norm


class NetPingBody(BaseModel):
    src: str = Field(..., min_length=1, max_length=64, description="Source device name")
    dst: str = Field(..., min_length=1, max_length=64, description="Destination device name")
    count: int = Field(3, ge=1, le=100, description="Packet count (1–100)")
    timeout: float = Field(2.0, ge=0.1, le=30.0, allow_inf_nan=False, description="Timeout in seconds (0.1–30)")


class NetTracerouteBody(BaseModel):
    src: str = Field(..., min_length=1, max_length=64)
    dst: str = Field(..., min_length=1, max_length=64)


class SyslogBody(BaseModel):
    source: str = Field("client", min_length=1, max_length=128)
    severity: int = Field(6, ge=0, le=7, description="Syslog severity 0=EMERG .. 7=DEBUG")
    facility: str = Field("SYS", min_length=1, max_length=32)
    message: str = Field("", max_length=4096)


class HttpRequestBody(BaseModel):
    url: str = Field("/", min_length=1, max_length=2048)
    method: str = Field("GET", min_length=1, max_length=16)
    body: Optional[Any] = Field(None)
    headers: Optional[Dict[str, Any]] = Field(None)
    client_ip: str = Field("127.0.0.1", min_length=1, max_length=64)

    def model_post_init(self, __context):
        if self.method.upper() not in _VALID_HTTP_METHODS:
            raise ValueError(f"method must be one of {sorted(_VALID_HTTP_METHODS)}")


class DnsQueryBody(BaseModel):
    domain: str = Field("", max_length=253)
    qtype: str = Field("A", min_length=1, max_length=16)
    client_ip: str = Field("127.0.0.1", min_length=1, max_length=64)


class TftpTransferBody(BaseModel):
    action: str = Field("GET", min_length=1, max_length=8)
    filename: str = Field("", max_length=256)
    data: Optional[Any] = Field(None)
    client_ip: str = Field("127.0.0.1", min_length=1, max_length=64)

    def model_post_init(self, __context):
        if self.action.upper() not in _VALID_TFTP_ACTIONS:
            raise ValueError(f"action must be one of {sorted(_VALID_TFTP_ACTIONS)}")


class AAAAuthBody(BaseModel):
    username: str = Field("", max_length=128)
    password: str = Field("", max_length=256)
    client_ip: str = Field("127.0.0.1", min_length=1, max_length=64)
    secret: Optional[str] = Field(None, max_length=256)


class PortToggleBody(BaseModel):
    up: Optional[bool] = None


class PortConfigBody(BaseModel):
    model_config = ConfigDict(extra="allow")

    bw: Optional[Union[int, float, str]] = None
    delay: Optional[Union[int, float, str]] = None
    loss: Optional[Union[int, float, str]] = None
    jitter: Optional[Union[int, float, str]] = None
    queue: Optional[Union[int, str]] = None
    medium: Optional[str] = Field(None, min_length=1, max_length=32)
    qdisc: Optional[str] = Field(None, min_length=1, max_length=32)

    @field_validator("bw")
    @classmethod
    def _validate_bw(cls, v):
        if isinstance(v, (int, float)) and not (0 < float(v) <= 1_000_000):
            raise ValueError("bw must be > 0 and <= 1_000_000")
        if isinstance(v, str) and len(v) > 32:
            raise ValueError("bw string too long")
        return v

    @field_validator("loss")
    @classmethod
    def _validate_loss(cls, v):
        if isinstance(v, (int, float)) and not (0.0 <= float(v) <= 100.0):
            raise ValueError("loss must be between 0 and 100")
        if isinstance(v, str) and len(v) > 32:
            raise ValueError("loss string too long")
        return v

    @field_validator("queue")
    @classmethod
    def _validate_queue(cls, v):
        if isinstance(v, int) and not (1 <= v <= 1_000_000):
            raise ValueError("queue must be between 1 and 1_000_000")
        if isinstance(v, str) and len(v) > 32:
            raise ValueError("queue string too long")
        return v


class PortHardwareBody(BaseModel):
    model_config = ConfigDict(extra="allow")

    mtu: Optional[int] = Field(None, ge=68, le=65535)
    mac: Optional[str] = Field(None, min_length=1, max_length=32)
    duplex: Optional[str] = Field(None, min_length=1, max_length=16)
    speed: Optional[Union[int, float, str]] = None
    transceiver: Optional[str] = Field(None, max_length=64)
    cable_type: Optional[str] = Field(None, max_length=64)
    cable_length_m: Optional[float] = Field(None, ge=0.0, le=100_000.0, allow_inf_nan=False)
    eee: Optional[bool] = None
    mdix: Optional[str] = Field(None, max_length=16)
    loopback: Optional[str] = Field(None, max_length=32)
    ber: Optional[Union[str, float]] = None
    cable_fault: Optional[str] = Field(None, max_length=64)

    @field_validator("duplex")
    @classmethod
    def _validate_duplex(cls, v: Optional[str]) -> Optional[str]:
        if v is not None and v.strip().lower() not in _VALID_DUPLEX_MODES:
            raise ValueError(f"duplex must be one of {sorted(_VALID_DUPLEX_MODES)}")
        return v

    @field_validator("speed")
    @classmethod
    def _validate_speed(cls, v):
        if isinstance(v, (int, float)) and not (0 < float(v) <= 10_000_000):
            raise ValueError("speed must be > 0 and <= 10_000_000")
        return v


class DeviceServicesBody(BaseModel):
    model_config = ConfigDict(extra="allow")

    services: Optional[Dict[str, Any]] = None
    role: Optional[str] = Field(None, min_length=1, max_length=64)


class DeviceServicesPresetBody(BaseModel):
    role: Optional[str] = Field(None, min_length=1, max_length=64)
    preset: Optional[str] = Field(None, min_length=1, max_length=64)


class NetCaptureBody(BaseModel):
    on: bool = True


class ClusterExecBody(BaseModel):
    devices: Optional[Union[str, List[Annotated[str, Field(min_length=1, max_length=64)]]]] = None
    command: str = Field("", max_length=1024)
    timeout: float = Field(5.0, ge=0.1, le=120.0, allow_inf_nan=False)
    group: Optional[str] = Field(None, min_length=1, max_length=64)


class LayoutRequestBody(BaseModel):
    project: Optional[Dict[str, Any]] = None
    layout_type: Optional[str] = Field(None, min_length=1, max_length=32)
    type: Optional[str] = Field(None, min_length=1, max_length=32)
    coords: Optional[Dict[str, Any]] = None
    new_coords: Optional[Dict[str, Any]] = None
    options: Optional[Dict[str, Any]] = None
    direction: Optional[str] = Field(None, min_length=1, max_length=8)
    iterations: Optional[int] = Field(None, ge=1, le=5000)
    width: Optional[int] = Field(None, ge=50, le=20_000)
    height: Optional[int] = Field(None, ge=50, le=20_000)
    radius: Optional[int] = Field(None, ge=10, le=10_000)

    @field_validator("options")
    @classmethod
    def _validate_options(cls, opts: Optional[Dict[str, Any]]) -> Optional[Dict[str, Any]]:
        if not opts:
            return opts
        bounds = {"iterations": (1, 5000), "width": (50, 20_000), "height": (50, 20_000), "radius": (10, 10_000)}
        for k, (lo, hi) in bounds.items():
            if k in opts and opts[k] is not None:
                val = int(opts[k])
                if not (lo <= val <= hi):
                    raise ValueError(f"options.{k} must be between {lo} and {hi}")
        return opts


class P4CompileBody(BaseModel):
    source: str = Field("", max_length=200_000)


class P4RuntimeBody(BaseModel):
    commands: Union[str, List[str]] = Field("")


class SDNProbeBody(BaseModel):
    ip: str = Field("127.0.0.1", min_length=1, max_length=253)
    port: int = Field(6653, ge=1, le=65535)
    timeout: float = Field(2.0, ge=0.05, le=30.0, allow_inf_nan=False)


class SDNValidateBody(BaseModel):
    code: str = Field("", max_length=200_000)


class RoutingLpmBody(BaseModel):
    target_ip: str = Field(..., min_length=1, max_length=64)
    routes: Optional[List[Dict[str, Any]]] = Field(None, max_length=10_000)
    device: Optional[str] = Field(None, min_length=1, max_length=64)


class FabricEcmpHashBody(BaseModel):
    src_ip: str = Field("10.0.0.1", min_length=1, max_length=64)
    dst_ip: str = Field("10.0.0.2", min_length=1, max_length=64)
    proto: Union[str, int] = Field("tcp")
    src_port: int = Field(0, ge=0, le=65535)
    dst_port: int = Field(0, ge=0, le=65535)
    num_paths: int = Field(1, ge=1, le=1024)
    seed: int = Field(0, ge=0, le=4294967295)
    symmetric: bool = False

    @field_validator("proto")
    @classmethod
    def _validate_proto(cls, v: Union[str, int]) -> Union[str, int]:
        if isinstance(v, bool):
            raise ValueError("proto must be a protocol name or IP protocol number")
        if isinstance(v, int) and not (0 <= v <= 255):
            raise ValueError("proto number must be 0..255")
        if isinstance(v, str) and not (1 <= len(v) <= 16):
            raise ValueError("proto name length must be 1..16")
        return v


class FabricValidateBody(BaseModel):
    model_config = ConfigDict(extra="allow")

    spec: Optional[Dict[str, Any]] = None


class IpamVlsmCalculateBody(BaseModel):
    root_cidr: str = Field(..., min_length=1, max_length=64)
    subnets: Optional[List[Dict[str, Any]]] = Field(None, max_length=4096)
    subnets_spec: Optional[List[Dict[str, Any]]] = Field(None, max_length=4096)


class IpamPlanBody(BaseModel):
    model_config = ConfigDict(extra="allow")

    allocations: Optional[Union[Dict[str, Any], List[Dict[str, Any]]]] = None
    plan: Optional[Union[Dict[str, Any], List[Dict[str, Any]]]] = None
    subnets: Optional[Union[Dict[str, Any], List[Dict[str, Any]]]] = None
    project: Optional[Dict[str, Any]] = None


class AnalyzeSlaBody(BaseModel):
    run: Optional[Dict[str, Any]] = None
    project: Optional[str] = Field(None, min_length=1, max_length=64)
    run_id: Optional[str] = Field(None, min_length=1, max_length=128)
    sla: Optional[Dict[str, Any]] = None
    sla_spec: Optional[Dict[str, Any]] = None
    spec: Optional[Dict[str, Any]] = None
    rules: Optional[Dict[str, Any]] = None
    min_throughput_bps: Optional[float] = Field(None, ge=0.0, allow_inf_nan=False)
    min_throughput: Optional[float] = Field(None, ge=0.0, allow_inf_nan=False)
    max_delay_ms: Optional[float] = Field(None, ge=0.0, le=600_000.0, allow_inf_nan=False)
    max_delay: Optional[float] = Field(None, ge=0.0, le=600_000.0, allow_inf_nan=False)
    max_jitter_ms: Optional[float] = Field(None, ge=0.0, le=600_000.0, allow_inf_nan=False)
    max_jitter: Optional[float] = Field(None, ge=0.0, le=600_000.0, allow_inf_nan=False)
    max_loss_pct: Optional[float] = Field(None, ge=0.0, le=100.0, allow_inf_nan=False)
    max_loss: Optional[float] = Field(None, ge=0.0, le=100.0, allow_inf_nan=False)
    min_mos: Optional[float] = Field(None, ge=0.0, le=5.0, allow_inf_nan=False)
    target_compliance_pct: Optional[float] = Field(None, ge=0.0, le=100.0, allow_inf_nan=False)


class TelemetryDissectBody(BaseModel):
    hex: Optional[str] = Field(None, max_length=200_000)
    base64: Optional[str] = Field(None, max_length=200_000)


class PduInspectBody(BaseModel):
    model_config = ConfigDict(extra="allow")

    packet: Optional[Dict[str, Any]] = None
    device: str = Field("Router", min_length=1, max_length=64)
    device_type: str = Field("router", min_length=1, max_length=64)


class TelemetryCompareStreamsBody(BaseModel):
    stream_a: str = Field("", max_length=128)
    stream_b: str = Field("", max_length=128)
    label_a: str = Field("Oqim A", min_length=1, max_length=128)
    label_b: str = Field("Oqim B", min_length=1, max_length=128)


class TelemetrySimulateBody(BaseModel):
    src_ip: str = Field("10.0.1.10", min_length=1, max_length=64)
    src_port: int = Field(45678, ge=1, le=65535)
    dst_ip: str = Field("10.0.2.20", min_length=1, max_length=64)
    dst_port: int = Field(80, ge=1, le=65535)
    steps: int = Field(10)
    has_loss: bool = False
    algo: str = Field("cubic", min_length=1, max_length=32)


class PcapExportBody(BaseModel):
    model_config = ConfigDict(extra="allow")

    packets: List[Dict[str, Any]] = Field(default_factory=list, max_length=10_000)
    packet: Optional[Dict[str, Any]] = None
    filename: str = Field("netlab_export.pcap", min_length=1, max_length=128)


class SecurityAttackSimulateBody(BaseModel):
    model_config = ConfigDict(extra="allow")

    attack_type: str = Field(..., min_length=1, max_length=64)
    target_port: Optional[int] = Field(None, ge=1, le=65535)
    port: Optional[int] = Field(None, ge=1, le=65535)
    pps: Optional[int] = Field(None, ge=1, le=10_000_000)
    request_pps: Optional[int] = Field(None, ge=1, le=10_000_000)
    duration_s: Optional[float] = Field(None, gt=0.0, le=86400.0, allow_inf_nan=False)
    backlog_size: Optional[int] = Field(None, ge=1, le=1_000_000)
    pipe_capacity_mbps: Optional[float] = Field(None, gt=0.0, le=1_000_000.0, allow_inf_nan=False)
    connections: Optional[int] = Field(None, ge=1, le=1_000_000)
    header_interval_s: Optional[float] = Field(None, gt=0.0, le=3600.0, allow_inf_nan=False)
    server_max_connections: Optional[int] = Field(None, ge=1, le=1_000_000)


class FirewallRulesBody(BaseModel):
    action: str = Field("evaluate", min_length=1, max_length=32)
    packet: Optional[Dict[str, Any]] = None
    rules: List[Any] = Field(default_factory=list, max_length=1000)
    default_policy: str = Field("drop", min_length=1, max_length=16)
    syntax: str = Field("both", min_length=1, max_length=16)
    default_input: str = Field("drop", min_length=1, max_length=16)
    default_forward: str = Field("drop", min_length=1, max_length=16)
    default_output: str = Field("accept", min_length=1, max_length=16)
    port_forwards: List[Dict[str, Any]] = Field(default_factory=list, max_length=500)
    nat_rules: List[Dict[str, Any]] = Field(default_factory=list, max_length=500)

    @field_validator("action")
    @classmethod
    def _val_action(cls, v: str) -> str:
        return _check_enum(v, _VALID_FW_ACTIONS, "action")

    @field_validator("syntax")
    @classmethod
    def _val_syntax(cls, v: str) -> str:
        return _check_enum(v, _VALID_FW_SYNTAX, "syntax")

    @field_validator("default_policy", "default_input", "default_forward", "default_output")
    @classmethod
    def _val_policy(cls, v: str) -> str:
        return _check_enum(v, _VALID_FW_POLICIES, "policy")


class FirewallGenerateBody(BaseModel):
    dmz_preset: Optional[bool] = None
    lan_subnet: str = Field("10.0.1.0/24", min_length=1, max_length=64)
    dmz_subnet: str = Field("10.0.2.0/24", min_length=1, max_length=64)
    wan_if: str = Field("eth0", min_length=1, max_length=32)
    wan_ip: str = Field("203.0.113.1", min_length=1, max_length=64)
    published_services: Optional[List[Any]] = Field(None, max_length=256)
    syntax: str = Field("both", min_length=1, max_length=16)
    default_input: str = Field("drop", min_length=1, max_length=16)
    default_forward: str = Field("drop", min_length=1, max_length=16)
    default_output: str = Field("accept", min_length=1, max_length=16)
    rules: List[Any] = Field(default_factory=list, max_length=1000)
    port_forwards: List[Dict[str, Any]] = Field(default_factory=list, max_length=500)
    nat_rules: List[Dict[str, Any]] = Field(default_factory=list, max_length=500)

    @field_validator("syntax")
    @classmethod
    def _val_syntax(cls, v: str) -> str:
        return _check_enum(v, _VALID_FW_SYNTAX, "syntax")

    @field_validator("default_input", "default_forward", "default_output")
    @classmethod
    def _val_policy(cls, v: str) -> str:
        return _check_enum(v, _VALID_FW_POLICIES, "policy")


class IdsMatchBody(BaseModel):
    packet: Dict[str, Any]
    payload: Optional[str] = Field(None, max_length=65536)


class P4IntSimulateBody(BaseModel):
    path: List[Annotated[str, Field(min_length=1, max_length=64)]] = Field(
        default_factory=lambda: ["s1", "s2", "s3"], min_length=1, max_length=64
    )
    flow_id: str = Field("flow-p4-tcp", min_length=1, max_length=128)
    base_hop_latency_us: float = Field(12.0, ge=0.0, le=1_000_000.0, allow_inf_nan=False)
    burst_switch: Optional[str] = Field(None, min_length=1, max_length=64)
    burst_size_pkts: int = Field(0, ge=0, le=1_000_000)
    traffic_load_pct: float = Field(30.0, ge=0.0, le=100.0, allow_inf_nan=False)


class P4IntDecodeBody(BaseModel):
    hex: str = Field(..., min_length=1, max_length=200_000)


class SdwanSteerBody(BaseModel):
    app_class: str = Field("voip", min_length=1, max_length=32)


class SdwanImpairBody(BaseModel):
    tunnel_id: str = Field(..., min_length=1, max_length=64)
    add_latency_ms: float = Field(0.0, ge=0.0, le=60_000.0, allow_inf_nan=False)
    add_loss_pct: float = Field(0.0, ge=0.0, le=100.0, allow_inf_nan=False)
    set_status: Optional[str] = Field(None, min_length=1, max_length=32)

    @field_validator("set_status")
    @classmethod
    def _val_status(cls, v: Optional[str]) -> Optional[str]:
        return _check_enum(v, _VALID_SDWAN_STATUSES, "set_status") if v is not None else None


class SdwanEvaluateBody(BaseModel):
    simulate_impairment: Optional[SdwanImpairBody] = None
    traffic_class: Optional[str] = Field(None, min_length=1, max_length=32)


class VxlanEncapBody(BaseModel):
    vni: int = Field(10010, ge=1, le=16_777_215)
    src_mac: str = Field("00:aa:bb:11:22:33", min_length=1, max_length=32)
    dst_mac: str = Field("00:aa:bb:44:55:66", min_length=1, max_length=32)
    src_vtep_ip: str = Field("198.51.100.1", min_length=1, max_length=64)


class VxlanConfigureBody(BaseModel):
    vni: int = Field(100, ge=1, le=16_777_215)
    src_vtep: str = Field("10.0.0.1", min_length=1, max_length=64)
    dst_vtep: str = Field("10.0.0.2", min_length=1, max_length=64)
    udp_port: int = Field(4789, ge=1, le=65535)


class WireguardHandshakeBody(BaseModel):
    public_key: Optional[str] = Field(None, min_length=1, max_length=128)


class WireguardPeerBody(BaseModel):
    public_key: str = Field(..., min_length=1, max_length=128)
    endpoint: str = Field("198.51.100.10:51820", min_length=1, max_length=128)
    allowed_ips: Union[str, List[Annotated[str, Field(min_length=1, max_length=64)]]] = Field(
        default_factory=lambda: ["10.50.2.0/24"]
    )
    persistent_keepalive_s: Optional[int] = Field(None, ge=0, le=65535)
    persistent_keepalive: Optional[int] = Field(None, ge=0, le=65535)


class TwinWhatIfBody(BaseModel):
    model_config = ConfigDict(extra="allow")

    topology: Optional[Dict[str, Any]] = None


class TwinSurgeBody(BaseModel):
    multiplier: float = Field(2.0, gt=0.0, le=1000.0, allow_inf_nan=False)


class TwinLinkDownBody(BaseModel):
    link_id: str = Field(..., min_length=1, max_length=128)


class EducationGradeBody(BaseModel):
    lab_id: str = Field(..., min_length=1, max_length=128)
    submission: Optional[Dict[str, Any]] = None
    topology: Optional[Dict[str, Any]] = None


class EducationGuidedStepBody(BaseModel):
    lab_id: str = Field(..., min_length=1, max_length=128)
    step_id: str = Field(..., min_length=1, max_length=128)
    project: Optional[Dict[str, Any]] = None
    submission: Optional[Dict[str, Any]] = None
    topology: Optional[Dict[str, Any]] = None


class EducationCertificateBody(BaseModel):
    student_name: str = Field("Talaba", min_length=1, max_length=128)
    lab_id: str = Field(..., min_length=1, max_length=128)
    score: float = Field(100.0, ge=0.0, le=10_000.0, allow_inf_nan=False)
    max_score: float = Field(100.0, gt=0.0, le=10_000.0, allow_inf_nan=False)


class ChaosStartBody(BaseModel):
    preset: Optional[str] = Field(None, min_length=1, max_length=64)
    scenario: Optional[str] = Field(None, min_length=1, max_length=64)
    type: Optional[str] = Field(None, min_length=1, max_length=64)
    params: Dict[str, Any] = Field(default_factory=dict)


class ChaosStopBody(BaseModel):
    job_id: Optional[str] = Field(None, min_length=1, max_length=128)


class InternetDnsTraceBody(BaseModel):
    domain: Optional[str] = Field(None, min_length=1, max_length=253)
    qtype: Optional[str] = Field(None, min_length=1, max_length=16)


class InternetBgpPathBody(BaseModel):
    source_as: Optional[int] = Field(None, ge=1, le=4294967295)
    dest_as: Optional[int] = Field(None, ge=1, le=4294967295)
    prefix: Optional[str] = Field(None, min_length=1, max_length=50)


class InternetSubseaCalcBody(BaseModel):
    city_a: Optional[str] = Field(None, min_length=1, max_length=128)
    city_b: Optional[str] = Field(None, min_length=1, max_length=128)


class InternetPacketJourneyBody(BaseModel):
    url: Optional[str] = Field(None, min_length=1, max_length=2048)
    client_geo: Optional[str] = Field(None, min_length=1, max_length=128)


class InternetMiniInternetBody(BaseModel):
    start: bool = False


class ProjectSaveBody(BaseModel):
    model_config = ConfigDict(extra="allow")

    name: Optional[str] = Field(None, max_length=128)
    version: Optional[int] = Field(None, ge=1, le=100)
    devices: Optional[Dict[str, Any]] = None
    links: Optional[Dict[str, Any]] = None
    scenarios: Optional[Dict[str, Any]] = None


class ProjectEnvelopeBody(BaseModel):
    project: Dict[str, Any]


class NetLinkPatchBody(BaseModel):
    params: Optional[Dict[str, Any]] = None
    up: Optional[StrictBool] = None


class ScenarioValidateBody(BaseModel):
    project: Optional[Any] = None
    scenario: Optional[Union[str, Dict[str, Any]]] = None


class RunStartBody(BaseModel):
    project: Dict[str, Any]
    scenario: Optional[str] = Field(None, min_length=1, max_length=128)
    engine: str = Field("analytic", min_length=1, max_length=32)


class StudyStartBody(BaseModel):
    project: Dict[str, Any]
    scenario: Optional[str] = Field(None, min_length=1, max_length=128)
    engine: str = Field("analytic", min_length=1, max_length=32)
    param: Dict[str, Any] = Field(default_factory=dict)
    values: List[Any] = Field(default_factory=list, max_length=1000)
    param2: Optional[Dict[str, Any]] = None
    values2: Optional[List[Any]] = Field(None, max_length=1000)


class ExperimentStartBody(BaseModel):
    project: Dict[str, Any]
    scenario: Optional[str] = Field(None, min_length=1, max_length=128)
    engine: str = Field("analytic", min_length=1, max_length=32)
    repetitions: StrictInt = Field(10, ge=2, le=500)
    seed: StrictInt = Field(1, ge=0, le=2_147_483_647)


class CampaignBody(BaseModel):
    model_config = ConfigDict(extra="allow")

    project: Dict[str, Any]
    scenario: Optional[str] = Field(None, min_length=1, max_length=128)
    engine: str = Field("analytic", min_length=1, max_length=32)
    param: Dict[str, Any]
    values: List[Any] = Field(..., min_length=1, max_length=8)
    repetitions: StrictInt = Field(3, ge=2, le=25)
    seed: StrictInt = Field(1, ge=0, le=2_147_483_647)
    start_s: Optional[float] = Field(None, ge=0.0, le=86400.0, allow_inf_nan=False)
    end_s: Optional[float] = Field(None, ge=0.0, le=86400.0, allow_inf_nan=False)


class ExperimentCompareBody(BaseModel):
    project: str = Field(..., min_length=1, max_length=64)
    baseline_id: str = Field(..., min_length=1, max_length=64)
    candidate_id: str = Field(..., min_length=1, max_length=64)
    start_s: Optional[float] = Field(None, ge=0.0, le=86400.0, allow_inf_nan=False)
    end_s: Optional[float] = Field(None, ge=0.0, le=86400.0, allow_inf_nan=False)


class TopogenBody(BaseModel):
    model_config = ConfigDict(extra="allow")

    kind: str = Field(..., min_length=1, max_length=32)


class TrafficImportBody(BaseModel):
    model_config = ConfigDict(extra="allow")

    project: Dict[str, Any]
    csv: Optional[str] = Field(None, max_length=5_000_000)
    mode: Optional[str] = Field(None, min_length=1, max_length=32)
    duration: Optional[float] = Field(None, gt=0.0, le=86400.0, allow_inf_nan=False)

    @field_validator("duration", mode="before")
    @classmethod
    def _reject_bool_duration(cls, v):
        if isinstance(v, bool):
            raise ValueError("duration must be a number, not bool")
        return v


class SurvivabilityBody(BaseModel):
    project: Dict[str, Any]
    scenario: Union[str, Dict[str, Any]]
    targets: str = Field("both", min_length=1, max_length=16)
    order: Optional[StrictInt] = Field(1, ge=1, le=2)
    max_cases: Optional[StrictInt] = Field(2000, ge=1, le=20_000)
    include_hosts: bool = False
    exclude_access: bool = False
    srlg: Optional[Any] = None

    @field_validator("targets")
    @classmethod
    def _val_targets(cls, v: str) -> str:
        if v not in ("links", "devices", "both"):
            raise ValueError("targets: links | devices | both")
        return v


class RunLabelBody(BaseModel):
    label: Optional[str] = Field("", max_length=256)


class ReportCompareBody(BaseModel):
    project: str = Field(..., min_length=1, max_length=64)
    run_ids: List[Annotated[str, Field(min_length=1, max_length=128)]] = Field(..., min_length=1, max_length=20)


class ReportLatexBody(BaseModel):
    run: Optional[Dict[str, Any]] = None
    runs: Optional[List[Dict[str, Any]]] = Field(None, min_length=1, max_length=20)
    project: Optional[str] = Field(None, min_length=1, max_length=64)
    run_ids: Optional[List[Annotated[str, Field(min_length=1, max_length=128)]]] = Field(None, min_length=1, max_length=20)
    run_id: Optional[str] = Field(None, min_length=1, max_length=128)
    id: Optional[str] = Field(None, min_length=1, max_length=128)


def _topology_options(body):
    # Preserve form clients' omitted-value convention for known options. Unknown
    # keys reach the generator's schema check instead of being silently dropped.
    from lab.topogen_plan import DEFAULTS
    optional = set().union(*DEFAULTS.values(), {"ipv6"})
    return {key: value for key, value in body.items()
            if key != "kind" and not (key in optional and value in (None, ""))}


def _read_templates():
    out = {"p4": {}, "sdn": {}}
    for kind, ext in (("p4", "*.p4"), ("sdn", "*.py")):
        base_dir = os.path.realpath(os.path.join(TEMPLATES_DIR, kind))
        for path in sorted(glob.glob(os.path.join(base_dir, ext))):
            if os.path.islink(path):
                continue
            resolved = os.path.realpath(path)
            if os.path.commonpath([base_dir, resolved]) != base_dir:
                continue
            with open(resolved) as f:
                out[kind][os.path.splitext(os.path.basename(resolved))[0]] = f.read()
    return out


def create_app(driver_name="demo", token=None, allowed_hosts=None, max_body_bytes: int = MAX_BODY_BYTES):
    """allowed_hosts: ruxsat etilgan Host sarlavhalari to'plami (DNS rebinding himoyasi).
    Token yo'q rejimda (--no-token) avtomatik qo'yiladi; token bo'lsa kerak emas."""
    from lab.telemetry.manager import TelemetryManager

    bus = EventBus()
    if driver_name == "real":
        from lab.drivers.mininet_driver import MininetDriver
        driver = MininetDriver(bus)
    else:
        from lab.drivers.demo_driver import DemoDriver
        driver = DemoDriver(bus)

    runs = RunManager(bus, driver)
    telemetry_manager = TelemetryManager(driver, bus)
    from lab.chaos import ChaosManager
    chaos_manager = ChaosManager(driver, bus)
    os.makedirs(PROJECTS_DIR, exist_ok=True)

    @asynccontextmanager
    async def lifespan(_app: FastAPI):
        bus.bind_loop(asyncio.get_running_loop())
        telemetry_manager.start_polling(asyncio.get_running_loop())
        try:
            yield
        finally:
            await telemetry_manager.aclose()
            runs.close()
            try:
                chaos_manager.emergency_stop_all()
            except Exception:
                pass
            try:
                driver.stop()
            except Exception:  # noqa: BLE001
                pass

    app = FastAPI(title="NetLab", docs_url="/api/docs", redoc_url=None, lifespan=lifespan)
    app.state.driver = driver
    app.state.bus = bus
    app.state.token = token
    app.state.runs = runs
    app.state.chaos_manager = chaos_manager
    app.state.allowed_hosts = frozenset(h.lower() for h in allowed_hosts) if allowed_hosts else None
    app.state.max_body_bytes = max_body_bytes
    app.state.telemetry = telemetry_manager
    app.include_router(cli_router)
    from lab.opnet.igp.api import router as opnet_igp_router
    app.include_router(opnet_igp_router)

    # ───────────── token himoyasi ─────────────
    def _authorized(cookies, query):
        if not app.state.token:
            return True
        t = cookies.get(COOKIE) or query.get("token")
        return bool(t) and secrets.compare_digest(t, app.state.token)

    @app.middleware("http")
    async def _auth(request: Request, call_next):
        if request.method not in ("GET", "HEAD", "OPTIONS"):
            if is_cross_site_fetch(request.headers) or not same_origin(request.headers.get("origin"), request.url):
                return JSONResponse({"error": "Origin denied"}, status_code=403)
        # DNS rebinding himoyasi: token yo'q rejimda Host sarlavhasi tekshiriladi
        if not app.state.token and not host_allowed(request.headers, app.state.allowed_hosts):
            return JSONResponse({"error": "Invalid Host header"}, status_code=400)
        if app.state.token:
            q = request.query_params
            if q.get("token") and secrets.compare_digest(q.get("token"), app.state.token):
                if request.method in ("POST", "PUT", "PATCH"):
                    cap = app.state.max_body_bytes
                    raw_cl = request.headers.get("content-length")
                    if raw_cl is not None:
                        try:
                            cl = int(raw_cl)
                        except ValueError:
                            return JSONResponse({"error": "Invalid Content-Length"}, status_code=400)
                        if cl < 0 or cl > cap:
                            return JSONResponse({"error": "Request body too large"}, status_code=413)
                    chunks = []
                    total = 0
                    async for chunk in request.stream():
                        total += len(chunk)
                        if total > cap:
                            return JSONResponse({"error": "Request body too large"}, status_code=413)
                        chunks.append(chunk)
                    request._body = b"".join(chunks)
                resp = RedirectResponse(url=request.url.path) if request.url.path == "/" else await call_next(request)
                resp.set_cookie(COOKIE, app.state.token, httponly=True, samesite="strict", secure=request.url.scheme == "https")
                return resp
            if not _authorized(request.cookies, q):
                return JSONResponse({"error": "token kerak: http://host:port/?token=..."}, status_code=401)
        if request.method in ("POST", "PUT", "PATCH"):
            cap = app.state.max_body_bytes
            raw_cl = request.headers.get("content-length")
            if raw_cl is not None:
                try:
                    cl = int(raw_cl)
                except ValueError:
                    return JSONResponse({"error": "Invalid Content-Length"}, status_code=400)
                if cl < 0 or cl > cap:
                    return JSONResponse({"error": "Request body too large"}, status_code=413)
            chunks = []
            total = 0
            async for chunk in request.stream():
                total += len(chunk)
                if total > cap:
                    return JSONResponse({"error": "Request body too large"}, status_code=413)
                chunks.append(chunk)
            request._body = b"".join(chunks)
        return await call_next(request)

    @app.exception_handler(DriverError)
    async def _driver_error(_req, exc):
        return JSONResponse({"error": str(exc)}, status_code=400)

    @app.exception_handler(ValueError)
    async def _value_error(_req, exc):
        return JSONResponse({"error": str(exc)}, status_code=400)

    # ───────────── ma'lumot ─────────────
    @app.get("/api/info")
    def info():
        from lab import wifi as W
        wifi_model = {"mcs": W.MCS, "width_mult": {str(k): v for k, v in W.WIDTH_MULT.items()},
                      "efficiency": W.EFFICIENCY, "ref_loss": {str(k): v for k, v in W.REF_LOSS.items()},
                      "min_rssi": W.MIN_RSSI, "exponent": W.EXPONENT, "ap_defaults": W.AP_DEFAULTS,
                      "standards": W.STANDARDS, "channels": W.CHANNELS}
        from lab import apps as A
        from lab.model import APP_TYPES
        app_models = {"types": list(APP_TYPES) + list(A.MODEL_TYPES),
                      "codecs": {k: {"label": v["label"], "payload": v["payload"]} for k, v in A.CODECS.items()},
                      "defaults": {"voip": {"codec": "g711"}, "http": {"page": "500KB", "think": 5},
                                   "ftp": {"file": "10MB", "direction": "download"},
                                   "video": {"quality": "720p", "target_buffer": 20.0},
                                   "http3": {"streams": 4, "rate": "4Mbps"}}}
        return {**driver.info(), "device_types": DEVICE_TYPES, "frr_daemons": FRR_DAEMONS, "wifi": wifi_model,
                "app_models": app_models, "project_version": PROJECT_VERSION, "status": driver.status()}

    @app.get("/api/resources")
    def resources():
        return runs.resource_status()

    @app.get("/api/templates")
    def templates():
        return _read_templates()

    # ───────────── loyihalar ─────────────
    def _proj_path(name, examples=False):
        if not isinstance(name, str) or not PROJ_NAME_RE.fullmatch(name):
            raise HTTPException(400, "Loyiha nomi: harf/raqam/_/- (1-40)")
        return _safe_resolve_under(EXAMPLES_DIR if examples else PROJECTS_DIR, f"{name}.json")

    @app.get("/api/projects")
    def list_projects():
        def ls(d, example):
            out = []
            base_resolved = os.path.realpath(d)
            for p in sorted(glob.glob(os.path.join(base_resolved, "*.json"))):
                if os.path.islink(p):
                    continue
                resolved = os.path.realpath(p)
                if os.path.commonpath([base_resolved, resolved]) != base_resolved:
                    continue
                n = os.path.splitext(os.path.basename(resolved))[0]
                out.append({"name": n, "example": example, "mtime": os.path.getmtime(resolved)})
            return out
        return {"projects": ls(PROJECTS_DIR, False), "examples": ls(EXAMPLES_DIR, True)}

    @app.get("/api/projects/{name}")
    def get_project(name: str, example: bool = False):
        path = _proj_path(name, example)
        if not os.path.exists(path):
            raise HTTPException(404, "topilmadi")
        with open(path) as f:
            return json.load(f)

    @app.put("/api/projects/{name}")
    def save_project(name: str, body: ProjectSaveBody):
        project = body.model_dump()
        project["name"] = name
        errors = validate_project(project)
        path = _proj_path(name)
        # Concurrent saves need separate drafts on the destination filesystem.
        # A failed write/replace must leave the saved project intact and no draft.
        with tempfile.TemporaryDirectory(prefix=f".{name}-", dir=PROJECTS_DIR) as directory:
            tmp = os.path.join(directory, "project.json")
            with open(tmp, "w", encoding="utf-8") as f:
                json.dump(project, f, indent=2, ensure_ascii=False)
            os.replace(tmp, path)
        return {"ok": True, "warnings": errors}

    @app.delete("/api/projects/{name}")
    def delete_project(name: str):
        path = _proj_path(name)
        if os.path.exists(path):
            os.remove(path)
        return {"ok": True}

    @app.post("/api/validate")
    def validate(project: Dict[str, Any] = Body(...)):
        return {"errors": validate_project(project)}

    @app.get("/api/new")
    def new_project(name: str = "untitled"):
        return empty_project(name)

    # ───────────── tarmoq ─────────────
    @app.get("/api/net/status")
    def net_status():
        return driver.status()

    @app.get("/api/net/project")
    def net_project():
        """Ishlayotgan tarmoq loyihasi (sahifa qayta yuklanganda UI shu bilan sinxronlanadi)."""
        return {"running": driver.running, "project": driver.project}

    @app.post("/api/net/start")
    def net_start(body: Dict[str, Any] = Body(...)):
        parsed = _validate_body_or_400(ProjectEnvelopeBody, body)
        return driver.start(parsed.project)

    @app.post("/api/net/stop")
    def net_stop():
        return driver.stop()

    @app.post("/api/net/device/{name}")
    def net_add_device(name: str, body: Dict[str, Any] = Body(...)):
        parsed = _validate_body_or_400(ProjectEnvelopeBody, body)
        return driver.add_device(parsed.project, name)

    @app.delete("/api/net/device/{name}")
    def net_remove_device(name: str):
        return driver.remove_device(name)

    @app.put("/api/net/device/{name}/config")
    def net_device_config(name: str, body: Dict[str, Any] = Body(...)):
        parsed = _validate_body_or_400(ProjectEnvelopeBody, body)
        return driver.apply_device_config(parsed.project, name)

    @app.post("/api/net/link/{lid}")
    def net_add_link(lid: str, body: Dict[str, Any] = Body(...)):
        parsed = _validate_body_or_400(ProjectEnvelopeBody, body)
        return driver.add_link(parsed.project, lid)

    @app.delete("/api/net/link/{lid}")
    def net_remove_link(lid: str):
        return driver.remove_link(lid)

    @app.patch("/api/net/link/{lid}")
    def net_update_link(lid: str, body: Dict[str, Any] = Body(...)):
        parsed = _validate_body_or_400(NetLinkPatchBody, body)
        return driver.update_link(lid, params=parsed.params, up=parsed.up)

    @app.get("/api/net/inspect/{name}")
    def net_inspect(name: str):
        return driver.inspect(name)

    @app.post("/api/device/{name}/port/{port}/toggle")
    @app.post("/api/net/device/{name}/port/{port}/toggle")
    def device_port_toggle(name: str, port: str, body: PortToggleBody = Body(default_factory=PortToggleBody)):
        if hasattr(driver, "port_toggle"):
            return driver.port_toggle(name, port, up=body.up)
        if not driver.project:
            raise HTTPException(400, "Tarmoq ishga tushirilmagan")
        p_num = int(str(port).lower().replace("eth", ""))
        ports = link_ports(driver.project, name)
        if p_num not in ports:
            raise HTTPException(404, f"Port {port} {name} qurilmasida topilmadi")
        lid, peer, pp = ports[p_num]
        l = driver.project["links"].get(lid)
        current_up = l.get("up") is not False if l else True
        new_up = body.up if body.up is not None else not current_up
        driver.update_link(lid, up=new_up)
        return {"ok": True, "device": name, "port": p_num, "link_id": lid, "up": new_up, "peer": peer, "peer_port": pp}

    @app.post("/api/device/{name}/port/{port}/ping-test")
    @app.post("/api/net/device/{name}/port/{port}/ping-test")
    def device_port_ping_test(name: str, port: str):
        if hasattr(driver, "port_ping_test"):
            return driver.port_ping_test(name, port)
        if not driver.project:
            raise HTTPException(400, "Tarmoq ishga tushirilmagan")
        p_num = int(str(port).lower().replace("eth", ""))
        ports = link_ports(driver.project, name)
        if p_num not in ports:
            raise HTTPException(404, f"Port {port} {name} qurilmasida topilmadi")
        lid, peer, pp = ports[p_num]
        l = driver.project["links"].get(lid)
        if not l or l.get("up") is False:
            return {
                "ok": False,
                "rtt_ms": None,
                "loss": 100,
                "tx_pkts": 4,
                "rx_pkts": 0,
                "peer": peer,
                "peer_port": pp,
                "link_id": lid,
                "output": f"PING across {ifname(name, p_num)} -> {peer} (link DOWN)\n4 packets transmitted, 0 received, 100% packet loss\n"
            }
        lp = l.get("params") or {}
        delay_str = lp.get("delay", "1ms")
        from lab.drivers.demo_driver import _ms
        base_delay_ms = _ms(delay_str) or 1.0
        rtt_ms = 1.05 if abs(base_delay_ms - 1.0) < 1e-4 else round(base_delay_ms * 1.05, 2)
        output = (
            f"PING {peer} ({ifname(peer, pp)}) from {ifname(name, p_num)}: 56 data bytes\n"
            f"64 bytes from {peer}: icmp_seq=1 ttl=64 time={rtt_ms:.2f} ms\n"
            f"64 bytes from {peer}: icmp_seq=2 ttl=64 time={rtt_ms + 0.02:.2f} ms\n"
            f"64 bytes from {peer}: icmp_seq=3 ttl=64 time={rtt_ms - 0.01:.2f} ms\n"
            f"64 bytes from {peer}: icmp_seq=4 ttl=64 time={rtt_ms + 0.01:.2f} ms\n\n"
            f"--- {peer} ping statistics ---\n"
            f"4 packets transmitted, 4 received, 0% packet loss, time 3004ms\n"
            f"rtt min/avg/max/mdev = {rtt_ms - 0.01:.3f}/{rtt_ms:.3f}/{rtt_ms + 0.02:.3f}/0.015 ms\n"
        )
        return {
            "ok": True,
            "rtt_ms": rtt_ms,
            "loss": 0,
            "tx_pkts": 4,
            "rx_pkts": 4,
            "peer": peer,
            "peer_port": pp,
            "link_id": lid,
            "output": output
        }

    @app.post("/api/device/{name}/port/{port}/config")
    @app.post("/api/net/device/{name}/port/{port}/config")
    def device_port_config(name: str, port: str, body: PortConfigBody):
        payload = body.model_dump(exclude_unset=True)
        if hasattr(driver, "port_config"):
            return driver.port_config(name, port, payload)
        if not driver.project:
            raise HTTPException(400, "Tarmoq ishga tushirilmagan")
        p_num = int(str(port).lower().replace("eth", ""))
        ports = link_ports(driver.project, name)
        if p_num not in ports:
            raise HTTPException(404, f"Port {port} {name} qurilmasida topilmadi")
        lid, peer, pp = ports[p_num]
        l = driver.project["links"].get(lid)
        if not l:
            raise HTTPException(404, f"Kabel topilmadi: {lid}")
        current_params = dict(l.get("params") or {})
        for k in ("bw", "delay", "loss", "jitter", "queue", "medium", "qdisc"):
            if k in payload and payload[k] is not None:
                current_params[k] = payload[k]
        driver.update_link(lid, params=current_params)
        return {
            "ok": True,
            "device": name,
            "port": p_num,
            "link_id": lid,
            "params": driver.project["links"][lid]["params"],
            "peer": peer,
            "peer_port": pp
        }

    @app.post("/api/device/{name}/port/{port}/hardware")
    @app.post("/api/net/device/{name}/port/{port}/hardware")
    def device_port_hardware_post(name: str, port: str, body: PortHardwareBody = Body(default_factory=PortHardwareBody)):
        payload = body.model_dump(exclude_unset=True)
        if hasattr(driver, "port_hardware_config"):
            return driver.port_hardware_config(name, port, payload)
        if not driver.project:
            raise HTTPException(400, "Tarmoq ishga tushirilmagan")
        if name not in driver.project.get("devices", {}):
            raise HTTPException(404, f"Qurilma topilmadi: {name}")
        p_num = int(str(port).lower().replace("eth", ""))
        ports = link_ports(driver.project, name)
        if p_num not in ports:
            raise HTTPException(404, f"Port {port} {name} qurilmasida topilmadi")
        dev = driver.project["devices"][name]
        hw = dev.setdefault("config", {}).setdefault("hardware", {}).setdefault(str(p_num), {})
        hw.update(payload)
        lid, peer, pp = ports[p_num]
        return {
            "ok": True,
            "device": name,
            "port": p_num,
            "link_id": lid,
            "hardware": hw,
            "peer": peer,
            "peer_port": pp
        }

    @app.get("/api/device/{name}/port/{port}/hardware")
    @app.get("/api/net/device/{name}/port/{port}/hardware")
    def device_port_hardware_get(name: str, port: str):
        if hasattr(driver, "get_port_hardware"):
            return driver.get_port_hardware(name, port)
        if not driver.project:
            raise HTTPException(400, "Tarmoq ishga tushirilmagan")
        if name not in driver.project.get("devices", {}):
            raise HTTPException(404, f"Qurilma topilmadi: {name}")
        p_num = int(str(port).lower().replace("eth", ""))
        ports = link_ports(driver.project, name)
        if p_num not in ports:
            raise HTTPException(404, f"Port {port} {name} qurilmasida topilmadi")
        dev = driver.project["devices"][name]
        hw = (dev.get("config") or {}).get("hardware", {}).get(str(p_num), {})
        lid, peer, pp = ports[p_num]
        return {
            "ok": True,
            "device": name,
            "port": p_num,
            "link_id": lid,
            "hardware": hw,
            "peer": peer,
            "peer_port": pp
        }

    # ───────────── Server Roles & Multi-Service Engine ─────────────
    def _get_device_services_cfg(name: str):
        if not driver.project:
            raise HTTPException(400, "Tarmoq ishga tushirilmagan")
        dev = driver.project.get("devices", {}).get(name)
        if not dev:
            raise HTTPException(404, f"Qurilma {name} topilmadi")
        cfg = dev.setdefault("config", {})
        if not cfg.get("services") and not cfg.get("server_role"):
            role = "multi" if dev.get("type") == "server" else "custom"
            if dev.get("type") == "server":
                apply_server_role(cfg, role)
        return dev, cfg

    @app.get("/api/device/{name}/services")
    @app.get("/api/net/device/{name}/services")
    def get_device_services(name: str):
        _dev, cfg = _get_device_services_cfg(name)
        return get_server_services(cfg)

    @app.post("/api/device/{name}/services")
    @app.post("/api/net/device/{name}/services")
    def update_device_services(name: str, body: DeviceServicesBody):
        _dev, cfg = _get_device_services_cfg(name)
        raw_body = body.model_dump(exclude_unset=True)
        services_data = body.services if body.services is not None else raw_body
        cfg["services"] = services_data
        if "role" in services_data:
            cfg["server_role"] = services_data["role"]
        driver.apply_device_config(driver.project, name)
        return {"ok": True, "device": name, "services": get_server_services(cfg)}

    @app.post("/api/device/{name}/services/preset")
    @app.post("/api/net/device/{name}/services/preset")
    @app.post("/api/device/{name}/preset")
    @app.post("/api/net/device/{name}/preset")
    def set_device_services_preset(name: str, body: DeviceServicesPresetBody):
        _dev, cfg = _get_device_services_cfg(name)
        role = body.role or body.preset
        if not role or role.lower() not in SERVER_ROLES:
            raise HTTPException(400, f"Noto'g'ri server roli: {role}. Ruxsat etilgan: {list(SERVER_ROLES.keys())}")
        apply_server_role(cfg, role.lower())
        driver.apply_device_config(driver.project, name)
        return {"ok": True, "device": name, "role": role.lower(), "services": get_server_services(cfg)}

    @app.post("/api/device/{name}/services/http/request")
    @app.post("/api/net/device/{name}/services/http/request")
    @app.post("/api/device/{name}/http/request")
    @app.post("/api/net/device/{name}/http/request")
    def device_http_request(name: str, body: HttpRequestBody):
        _dev, cfg = _get_device_services_cfg(name)
        return process_http_request(cfg, url=body.url, method=body.method, body=body.body, headers=body.headers, client_ip=body.client_ip)

    @app.post("/api/device/{name}/services/dns/query")
    @app.post("/api/net/device/{name}/services/dns/query")
    @app.post("/api/device/{name}/dns/query")
    @app.post("/api/net/device/{name}/dns/query")
    def device_dns_query(name: str, body: DnsQueryBody):
        _dev, cfg = _get_device_services_cfg(name)
        return process_dns_query(cfg, domain=body.domain, qtype=body.qtype, client_ip=body.client_ip)

    @app.post("/api/device/{name}/services/syslog/send")
    @app.post("/api/net/device/{name}/services/syslog/send")
    @app.post("/api/device/{name}/syslog/send")
    @app.post("/api/net/device/{name}/syslog/send")
    def device_syslog_send(name: str, body: SyslogBody):
        _dev, cfg = _get_device_services_cfg(name)
        entry = log_syslog_message(cfg, source=body.source, severity=body.severity, facility=body.facility, message=body.message)
        return {"ok": True, "entry": entry}

    @app.get("/api/device/{name}/services/syslog/logs")
    @app.get("/api/net/device/{name}/services/syslog/logs")
    @app.get("/api/device/{name}/syslog/logs")
    @app.get("/api/net/device/{name}/syslog/logs")
    def device_syslog_logs(
        name: str,
        min_severity: Optional[int] = None,
        facility: Optional[str] = None,
        source: Optional[str] = None,
    ):
        _dev, cfg = _get_device_services_cfg(name)
        logs = get_syslog_logs(cfg, min_severity=min_severity, facility=facility, source=source)
        return {"ok": True, "device": name, "logs": logs}

    @app.post("/api/device/{name}/services/tftp/transfer")
    @app.post("/api/net/device/{name}/services/tftp/transfer")
    @app.post("/api/device/{name}/tftp/transfer")
    @app.post("/api/net/device/{name}/tftp/transfer")
    def device_tftp_transfer(name: str, body: TftpTransferBody):
        _dev, cfg = _get_device_services_cfg(name)
        return process_tftp_transfer(cfg, action=body.action, filename=body.filename, data=body.data, client_ip=body.client_ip)

    @app.post("/api/device/{name}/services/aaa/auth")
    @app.post("/api/net/device/{name}/services/aaa/auth")
    @app.post("/api/device/{name}/aaa/auth")
    @app.post("/api/net/device/{name}/aaa/auth")
    def device_aaa_auth(name: str, body: AAAAuthBody):
        _dev, cfg = _get_device_services_cfg(name)
        return process_aaa_auth(cfg, username=body.username, password=body.password, client_ip=body.client_ip, secret=body.secret)

    @app.post("/api/net/capture")
    def net_capture(body: NetCaptureBody):
        driver.set_capture(body.on)
        return driver.status()

    @app.post("/api/net/ping")
    def net_ping(body: NetPingBody):
        src = body.src
        dst = body.dst
        count = body.count
        timeout = body.timeout
        if not hasattr(driver, "ping"):
            raise HTTPException(400, "Joriy drayver ping funksiyasini qo'llab-quvvatlamaydi")
        return driver.ping(src, dst, count=count, timeout=timeout)

    @app.post("/api/net/traceroute")
    def net_traceroute(body: NetTracerouteBody):
        src = body.src
        dst = body.dst
        if not hasattr(driver, "traceroute"):
            raise HTTPException(400, "Joriy drayver traceroute funksiyasini qo'llab-quvvatlamaydi")
        return driver.traceroute(src, dst)

    # Multi-Device Cluster CLI & Broadcast Runner
    @app.post("/api/net/cluster/exec")
    def net_cluster_exec(body: ClusterExecBody):
        from lab.cluster_cli import exec_cluster_command, get_device_groups
        devices = body.devices
        if not devices and body.group:
            groups = get_device_groups(driver)
            devices = groups.get(body.group, [])
        return exec_cluster_command(driver, devices=devices, command=body.command, timeout=body.timeout)

    @app.get("/api/net/cluster/presets")
    def net_cluster_presets():
        from lab.cluster_cli import DIAGNOSTIC_PRESETS
        return DIAGNOSTIC_PRESETS

    @app.get("/api/net/cluster/groups")
    def net_cluster_groups():
        from lab.cluster_cli import get_device_groups
        return get_device_groups(driver)

    # Topology Auto-Layout & Force-Directed Physics Engine
    @app.post("/api/net/layout/apply")
    def net_layout_apply(body: LayoutRequestBody):
        from lab.layout import apply_layout, hierarchical_layout, force_directed_layout, circular_layout
        project = body.project
        if not project:
            raise HTTPException(400, "'project' obyekti ko'rsatilishi shart")

        layout_type = body.layout_type or body.type
        coords = body.coords or body.new_coords
        opts = body.options or {}

        if not coords and layout_type:
            lt = layout_type.lower().strip()
            if lt in ("hierarchical", "layered", "hierarchy", "layer"):
                direction = str(opts.get("direction") or body.direction or "TB")
                coords = hierarchical_layout(project, direction=direction)
            elif lt in ("force", "force_directed", "force-directed", "physics", "fr"):
                iterations = int(opts.get("iterations") or body.iterations or 120)
                width = int(opts.get("width") or body.width or 1200)
                height = int(opts.get("height") or body.height or 800)
                coords = force_directed_layout(project, iterations=iterations, width=width, height=height)
            elif lt in ("circular", "circle", "ring", "halqa"):
                radius = int(opts.get("radius") or body.radius or 320)
                coords = circular_layout(project, radius=radius)
            else:
                raise HTTPException(400, f"Noma'lum layout turi: {layout_type}")

        if not coords:
            raise HTTPException(400, "'coords' yoki 'layout_type' ko'rsatilishi shart")

        updated_project = apply_layout(project, coords)
        return {
            "ok": True,
            "project": updated_project,
            "coords": coords,
            "count": len(coords),
        }

    @app.post("/api/net/layout/calculate")
    def net_layout_calculate(body: LayoutRequestBody):
        from lab.layout import hierarchical_layout, force_directed_layout, circular_layout
        project = body.project
        if not project:
            raise HTTPException(400, "'project' obyekti ko'rsatilishi shart")

        layout_type = (body.layout_type or body.type or "hierarchical").lower().strip()
        opts = body.options or {}

        if layout_type in ("hierarchical", "layered", "hierarchy", "layer"):
            direction = str(opts.get("direction") or body.direction or "TB")
            coords = hierarchical_layout(project, direction=direction)
        elif layout_type in ("force", "force_directed", "force-directed", "physics", "fr"):
            iterations = int(opts.get("iterations") or body.iterations or 120)
            width = int(opts.get("width") or body.width or 1200)
            height = int(opts.get("height") or body.height or 800)
            coords = force_directed_layout(project, iterations=iterations, width=width, height=height)
        elif layout_type in ("circular", "circle", "ring", "halqa"):
            radius = int(opts.get("radius") or body.radius or 320)
            coords = circular_layout(project, radius=radius)
        else:
            raise HTTPException(400, f"Noma'lum layout turi: {layout_type}")

        return {
            "ok": True,
            "layout_type": layout_type,
            "coords": coords,
            "count": len(coords),
        }

    # P4
    @app.post("/api/p4/compile")
    def p4_compile(body: P4CompileBody):
        """Tarmoqsiz kompilyatsiya + pipeline ko'rinishi (p4c bo'lmasa — manba tahlili)."""
        src = body.source
        res = p4_compile_standalone(src, os.path.join("/tmp", "netlab-compile"))
        if res["ok"]:
            res["pipeline"] = p4_pipeline_from_json(res["json_path"])
        else:
            from lab.drivers.demo_driver import parse_p4_outline
            res["pipeline"] = parse_p4_outline(src)
            res["outline_only"] = True
        res.pop("json_path", None)
        return res

    @app.post("/api/net/p4/{name}/load")
    def p4_load(name: str, body: Dict[str, Any] = Body(...)):
        parsed = _validate_body_or_400(ProjectEnvelopeBody, body)
        res = driver.p4_load(parsed.project, name)
        if res.get("ok") and res.get("json_path"):
            res["pipeline"] = p4_pipeline_from_json(res["json_path"])
        res.pop("json_path", None)
        return res

    @app.post("/api/net/p4/{name}/runtime")
    def p4_runtime(name: str, body: P4RuntimeBody):
        return driver.p4_runtime(name, body.commands)

    # SDN
    @app.post("/api/net/sdn/{cname}/restart")
    def sdn_restart(cname: str, body: Dict[str, Any] = Body(...)):
        parsed = _validate_body_or_400(ProjectEnvelopeBody, body)
        return driver.controller_restart(parsed.project, cname)

    @app.get("/api/net/sdn/{cname}/log")
    def sdn_log(cname: str):
        return {"log": driver.controller_log(cname)}

    @app.post("/api/net/sdn/probe")
    def sdn_probe(body: SDNProbeBody):
        """Test TCP connection to an OpenFlow controller (IP:Port) with latency measurement."""
        import socket
        import time
        ip = body.ip.strip()
        port = body.port
        timeout = body.timeout
        t0 = time.perf_counter()
        reachable = False
        err = None
        try:
            with socket.create_connection((ip, port), timeout=timeout):
                reachable = True
        except Exception as e:
            err = str(e)
        rtt_ms = round((time.perf_counter() - t0) * 1000, 2)
        return {
            "ok": True,
            "ip": ip,
            "port": port,
            "reachable": reachable,
            "rtt_ms": rtt_ms,
            "error": err if not reachable else None,
        }

    @app.post("/api/net/sdn/validate")
    def sdn_validate_code(body: SDNValidateBody):
        """Validate Python syntax for Ryu/POX controller scripts."""
        import ast
        try:
            ast.parse(body.code)
            return {"ok": True, "valid": True}
        except SyntaxError as e:
            return {
                "ok": True,
                "valid": False,
                "line": e.lineno,
                "offset": e.offset,
                "error": f"Qator {e.lineno}: {e.msg}",
            }

    # FRR
    @app.get("/api/net/frr/{name}/running-config")
    def frr_running(name: str):
        return {"config": driver.frr_running_config(name)}

    # ───────────── Routing Table & LPM (Longest Prefix Match) & Fabric ─────────────
    @app.get("/api/routing/routes/{name}")
    def routing_device_routes(name: str):
        from lab.routing_lpm import get_device_routes
        proj = getattr(driver, "project", None)
        routes = get_device_routes(proj, driver, name)
        return {"device": name, "routes": routes, "count": len(routes)}

    @app.post("/api/routing/lpm")
    def routing_solve_lpm(body: RoutingLpmBody):
        from lab.routing_lpm import get_device_routes, solve_lpm
        routes = body.routes
        if routes is None and body.device:
            proj = getattr(driver, "project", None)
            routes = get_device_routes(proj, driver, body.device)
        elif routes is None:
            routes = []
        return solve_lpm(routes, body.target_ip)

    @app.post("/api/fabric/ecmp/hash")
    def fabric_ecmp_hash(body: FabricEcmpHashBody):
        from lab.fabric import hash_5tuple
        return hash_5tuple(
            src_ip=body.src_ip,
            dst_ip=body.dst_ip,
            proto=body.proto,
            src_port=body.src_port,
            dst_port=body.dst_port,
            num_paths=body.num_paths,
            seed=body.seed,
            symmetric=body.symmetric,
        )

    @app.post("/api/fabric/validate")
    def fabric_validate(body: FabricValidateBody):
        from lab.fabric import validate_spine_leaf_fabric
        spec = body.spec if body.spec is not None else body.model_dump(exclude_unset=True)
        return validate_spine_leaf_fabric(spec)

    # ───────────── Subnet & VLSM Addressing Studio (IPAM) ─────────────
    @app.post("/api/ipam/vlsm/calculate")
    def ipam_vlsm_calculate(body: IpamVlsmCalculateBody):
        from lab.ipam import calculate_vlsm
        subnets_spec = body.subnets or body.subnets_spec or []
        try:
            return calculate_vlsm(body.root_cidr, subnets_spec)
        except ValueError as exc:
            raise HTTPException(400, str(exc))

    @app.post("/api/ipam/vlsm/apply")
    def ipam_vlsm_apply(body: IpamPlanBody):
        from lab.ipam import apply_ip_plan
        allocations = body.allocations or body.plan or body.subnets
        if not allocations:
            raise HTTPException(400, "allocations yoki plan kiritilishi shart")
        project = body.project
        if project is None:
            project = getattr(driver, "project", None)
        if not project:
            raise HTTPException(400, "Loyiha (project) topilmadi")
        return apply_ip_plan(project, allocations)

    @app.post("/api/ipam/export/cisco")
    def ipam_export_cisco(body: IpamPlanBody):
        from lab.ipam import export_cisco_ios
        allocations = body.allocations or body.plan or body.subnets or body.model_dump(exclude_none=True)
        return {"config": export_cisco_ios(allocations)}

    @app.post("/api/ipam/export/csv")
    def ipam_export_csv(body: IpamPlanBody):
        from lab.ipam import export_csv
        allocations = body.allocations or body.plan or body.subnets or body.model_dump(exclude_none=True)
        return Response(content=export_csv(allocations), media_type="text/csv")

    @app.get("/api/ipam/suggest")
    def ipam_suggest():
        from lab.ipam import suggest_subnets_for_project
        project = getattr(driver, "project", None)
        return {"suggestions": suggest_subnets_for_project(project or {})}

    # ───────────── ssenariylar va natijalar (OPNET: DES -> Results -> Compare) ─────────────
    @app.get("/api/engines")
    def engines():
        return {"engines": runs.engines(), "app_types": APP_TYPES, "event_actions": EVENT_ACTIONS}

    @app.post("/api/scenario/validate")
    def scenario_validate(body: Dict[str, Any] = Body(...)):
        parsed = _validate_body_or_400(ScenarioValidateBody, body)
        project = parsed.project
        errors = validate_project(project)
        if not errors:
            from lab.project_shape import project_for_execution
            errors = validate_scenario(project_for_execution(project), parsed.scenario)
        return {"errors": errors}

    @app.post("/api/traffic/import")
    def traffic_import(body: Dict[str, Any] = Body(...)):
        from lab.traffic import import_matrix
        _validate_body_or_400(TrafficImportBody, body)
        return import_matrix(body.get("project"), body)

    @app.post("/api/scenario/preflight")
    def scenario_preflight(body: Dict[str, Any] = Body(...)):
        return runs.preflight(body.get("project"), body.get("scenario"), body.get("engine", "analytic"))

    @app.post("/api/runs")
    def run_start(body: Dict[str, Any] = Body(...)):
        parsed = _validate_body_or_400(RunStartBody, body)
        return runs.start(parsed.project, parsed.scenario, parsed.engine)

    @app.post("/api/runs/{project}/{run_id}/cancel")
    def run_cancel(project: str, run_id: str):
        try:
            return runs.cancel(project, run_id)
        except FileNotFoundError:
            raise HTTPException(404, "run not found")

    @app.post("/api/studies")
    def study_start(body: Dict[str, Any] = Body(...)):
        parsed = _validate_body_or_400(StudyStartBody, body)
        return runs.start_study(parsed.project, parsed.scenario, parsed.engine,
                                parsed.param, parsed.values,
                                parsed.param2, parsed.values2)

    @app.get("/api/studies/{project}/{study_id}")
    def study_status(project: str, study_id: str):
        from lab.engines.study_status import status
        try:
            return status(runs, project, study_id)
        except FileNotFoundError:
            raise HTTPException(404, "tadqiqot topilmadi")

    @app.post("/api/studies/{project}/{study_id}/cancel")
    def study_cancel(project: str, study_id: str):
        from lab.engines.study_status import cancel
        try:
            return cancel(runs, project, study_id)
        except FileNotFoundError:
            raise HTTPException(404, "tadqiqot topilmadi")

    @app.post("/api/experiments")
    def experiment_start(body: Dict[str, Any] = Body(...)):
        parsed = _validate_body_or_400(ExperimentStartBody, body)
        return runs.start_experiment(parsed.project, parsed.scenario, parsed.engine,
                                     parsed.repetitions, parsed.seed)

    @app.post("/api/campaigns/preview")
    def campaign_preview(body: Dict[str, Any] = Body(...)):
        _validate_body_or_400(CampaignBody, body)
        return runs.campaigns.preview(body)

    @app.post("/api/campaigns")
    def campaign_start(body: Dict[str, Any] = Body(...)):
        _validate_body_or_400(CampaignBody, body)
        return runs.campaigns.start(body)

    def _campaign_call(method, project, cid):
        try:
            return method(project, cid)
        except FileNotFoundError:
            raise HTTPException(404, "campaign not found")

    @app.get("/api/campaigns/{project}")
    def campaign_list(project: str, limit: int = 100, offset: int = 0):
        return runs.campaigns.store.list(project, limit, offset)

    @app.get("/api/campaigns/{project}/{cid}")
    def campaign_get(project: str, cid: str):
        return _campaign_call(runs.campaigns.status, project, cid)

    @app.post("/api/campaigns/{project}/{cid}/cancel")
    def campaign_cancel(project: str, cid: str):
        return _campaign_call(runs.campaigns.cancel, project, cid)

    @app.get("/api/campaigns/{project}/{cid}/report.json")
    def campaign_json(project: str, cid: str, compact: bool = False):
        report = _campaign_call(runs.campaigns.analysis, project, cid)[1]
        if compact:
            from lab.campaign_report import compact_report
            report = compact_report(report)
        return report

    @app.get("/api/campaigns/{project}/{cid}/report.html")
    def campaign_html(project: str, cid: str):
        from lab.campaign_report import campaign_report
        report = _campaign_call(runs.campaigns.analysis, project, cid)[1]
        return _html(campaign_report(report), f"{_safe_filename(cid, 'campaign')}.html")

    @app.get("/api/campaigns/{project}/{cid}/export.zip")
    def campaign_zip(project: str, cid: str):
        from lab.campaign_report import campaign_bundle
        plan, report, cohorts = _campaign_call(runs.campaigns.analysis, project, cid)
        safe_cid = _safe_filename(cid, "campaign")
        return Response(campaign_bundle(plan, report, cohorts), media_type="application/zip",
                        headers={"Content-Disposition": f'attachment; filename="{safe_cid}.zip"'})

    def _experiment_runs(project, experiment_id):
        if not isinstance(experiment_id, str) or not re.fullmatch(r"[A-Za-z0-9_-]{1,60}", experiment_id):
            raise ValueError("invalid experiment_id")
        rs = [runs.get(project, r["run_id"]) for r in runs.list(project, experiment_id=experiment_id)]
        if not rs:
            raise HTTPException(404, "experiment not found")
        from lab.experiment_inputs import validate_cohort
        validate_cohort(rs)
        rs.sort(key=lambda r: r["replication_index"])
        return rs

    def _experiment(project, experiment_id, start_s=None, end_s=None):
        rs = _experiment_runs(project, experiment_id)
        from lab.experiments import summarize
        return rs, summarize(rs, start_s=start_s, end_s=end_s)

    def _comparison(body):
        from lab.experiment_comparison import compare
        parsed = _validate_body_or_400(ExperimentCompareBody, body)
        baseline = _experiment_runs(parsed.project, parsed.baseline_id)
        candidate = _experiment_runs(parsed.project, parsed.candidate_id)
        result = compare(baseline, candidate, start_s=parsed.start_s, end_s=parsed.end_s)
        return baseline, candidate, result

    @app.post("/api/experiments/compare")
    def experiment_compare(body: Dict[str, Any] = Body(...)):
        return _comparison(body)[2]

    @app.post("/api/experiments/compare/report.html")
    def experiment_compare_html(body: Dict[str, Any] = Body(...)):
        from lab.experiment_comparison_report import comparison_report
        return _html(comparison_report(_comparison(body)[2]), "experiment-comparison.html")

    @app.post("/api/experiments/compare/export.zip")
    def experiment_compare_zip(body: Dict[str, Any] = Body(...)):
        from lab.experiment_comparison_report import comparison_bundle
        baseline, candidate, result = _comparison(body)
        return Response(comparison_bundle(baseline, candidate, result), media_type="application/zip",
                        headers={"Content-Disposition": 'attachment; filename="experiment-comparison.zip"'})

    @app.get("/api/experiments/{project}/{experiment_id}")
    def experiment_get(project: str, experiment_id: str, start_s: float | None = None, end_s: float | None = None):
        return _experiment(project, experiment_id, start_s, end_s)[1]

    @app.get("/api/experiments/{project}/{experiment_id}/report.html")
    def experiment_html(project: str, experiment_id: str, start_s: float | None = None, end_s: float | None = None):
        from lab.report import experiment_report
        return _html(experiment_report(_experiment(project, experiment_id, start_s, end_s)[1]),
                     f"{_safe_filename(experiment_id, 'experiment')}.html")

    @app.get("/api/experiments/{project}/{experiment_id}/export.zip")
    def experiment_zip(project: str, experiment_id: str, start_s: float | None = None, end_s: float | None = None):
        from lab.report import experiment_bundle
        rs, summary = _experiment(project, experiment_id, start_s, end_s)
        safe_eid = _safe_filename(experiment_id, "experiment")
        return Response(experiment_bundle(rs, summary), media_type="application/zip",
                        headers={"Content-Disposition": f'attachment; filename="{safe_eid}.zip"'})

    @app.post("/api/topogen")
    def topogen(body: Dict[str, Any] = Body(...)):
        """Topologiya generatori (ring | star | tree | campus) -> loyiha JSON (saqlanmaydi)."""
        from lab.topogen import generate
        _validate_body_or_400(TopogenBody, body)
        p = generate(body.get("kind"), **_topology_options(body))
        errs = validate_project(p)
        if errs:
            raise ValueError("; ".join(errs[:5]))
        return p

    @app.post("/api/topogen/plan")
    def topogen_plan(body: Dict[str, Any] = Body(...)):
        """Count nodes, links and applications without allocating a topology."""
        from lab.topogen import plan
        _validate_body_or_400(TopogenBody, body)
        return plan(body.get("kind"), **_topology_options(body))

    @app.post("/api/analysis/survivability")
    def survivability(body: Dict[str, Any] = Body(...)):
        """Nosozliklar ta'siri (N-1; order=2 — N-2 juftliklar; srlg — umumiy xavf guruhlari) + sig'im
        rejasi — analitik model, sinxron (N-1 bir necha soniya, N-2 o'nlab soniyagacha)."""
        from lab.survivability import analyze
        parsed = _validate_body_or_400(SurvivabilityBody, body)
        project = parsed.project
        errs = validate_project(project)
        if errs:
            raise ValueError("; ".join(errs[:5]))
        sc = parsed.scenario
        sc_obj = (project.get("scenarios") or {}).get(sc) if isinstance(sc, str) else sc
        if not sc_obj:
            raise ValueError(f"ssenariy '{sc}' yo'q")
        errs = validate_scenario(project, sc_obj)
        if errs:
            raise ValueError("; ".join(errs[:5]))
        order = parsed.order if parsed.order is not None else 1
        max_cases = parsed.max_cases if parsed.max_cases is not None else 2000
        rep = analyze(project, sc_obj, parsed.targets, include_hosts=parsed.include_hosts,
                      order=order, srlg=parsed.srlg, max_cases=max_cases,
                      exclude_access=parsed.exclude_access)
        rep["scenario"] = sc if isinstance(sc, str) else rep.get("scenario")
        return rep

    @app.post("/api/analysis/survivability/report")
    def survivability_report_html(body: Dict[str, Any] = Body(...)):
        from lab.report import survivability_report
        return _html(survivability_report(survivability(body)), "survivability.html")

    @app.post("/api/analysis/sla")
    def analyze_sla(body: AnalyzeSlaBody):
        """SLA (Service Level Agreement) muvofiqlik tahlili."""
        from lab.apps import evaluate_sla

        run_obj = body.run
        if run_obj is None:
            if not body.project or not body.run_id:
                raise HTTPException(400, "project va run_id yoki run obyekti berilishi kerak")
            try:
                run_obj = runs.get(body.project, body.run_id)
            except FileNotFoundError:
                raise HTTPException(404, "natija topilmadi")

        sla_spec = body.sla or body.sla_spec or body.spec or body.rules
        if sla_spec is None:
            raw = body.model_dump(exclude_none=True)
            candidate_keys = {"min_throughput_bps", "min_throughput", "max_delay_ms", "max_delay",
                              "max_jitter_ms", "max_jitter", "max_loss_pct", "max_loss", "min_mos",
                              "target_compliance_pct"}
            sla_spec = {k: raw[k] for k in candidate_keys if k in raw}

        return evaluate_sla(run_obj, sla_spec)

    @app.get("/api/runs/{project}")
    def run_list(project: str, limit: int | None = None, offset: int = 0, status: str | None = None,
                 engine: str | None = None, study_id: str | None = None, experiment_id: str | None = None):
        filters = {"status": status, "engine": engine, "study_id": study_id, "experiment_id": experiment_id}
        if limit is None and offset == 0 and all(v is None for v in filters.values()):
            return {"runs": runs.list(project)}
        return runs.page(project, 100 if limit is None else limit, offset, **filters)

    @app.post("/api/runs/{project}/reindex")
    def run_reindex(project: str):
        return runs.reindex(project)

    @app.get("/api/results/{project}/invalid")
    def invalid_results(project: str, limit: int = 100, offset: int = 0):
        return runs.invalid_results(project, limit, offset)

    @app.get("/api/runs/{project}/{run_id}")
    def run_get(project: str, run_id: str):
        try:
            return runs.get(project, run_id)
        except FileNotFoundError:
            raise HTTPException(404, "natija topilmadi")

    @app.patch("/api/runs/{project}/{run_id}")
    def run_label(project: str, run_id: str, body: RunLabelBody):
        return runs.update_label(project, run_id, body.label or "")

    @app.delete("/api/runs/{project}/{run_id}")
    def run_delete(project: str, run_id: str):
        runs.delete(project, run_id)
        return {"ok": True}

    # ───────────── hisobotlar (lab/report.py): mustaqil HTML + CSV zip ─────────────
    def _run_or_404(project, run_id):
        try:
            return runs.get(project, run_id)
        except FileNotFoundError:
            raise HTTPException(404, "natija topilmadi")

    def _html(doc, fname):
        safe_fname = _safe_filename(fname, "report.html")
        return HTMLResponse(doc, headers={"Content-Disposition": f'inline; filename="{safe_fname}"'})

    @app.get("/api/runs/{project}/{run_id}/report.html")
    def run_report_html(project: str, run_id: str):
        from lab.report import run_report
        return _html(run_report(_run_or_404(project, run_id)), f"{_safe_filename(run_id, 'run')}.html")

    @app.get("/api/runs/{project}/{id}/report.tex")
    def run_report_tex(project: str, id: str):
        from lab.report_latex import generate_run_latex
        safe_id_name = _safe_filename(id, "report")
        return Response(generate_run_latex(_run_or_404(project, id)), media_type="application/x-tex",
                        headers={"Content-Disposition": f'attachment; filename="{safe_id_name}.tex"'})

    @app.get("/api/runs/{project}/{run_id}/report.tex", include_in_schema=False)
    def run_report_tex_alias(project: str, run_id: str):
        from lab.report_latex import generate_run_latex
        safe_id_name = _safe_filename(run_id, "report")
        return Response(generate_run_latex(_run_or_404(project, run_id)), media_type="application/x-tex",
                        headers={"Content-Disposition": f'attachment; filename="{safe_id_name}.tex"'})

    @app.get("/api/runs/{project}/{run_id}/window")
    def run_window(project: str, run_id: str, start_s: float | None = None, end_s: float | None = None):
        from lab.analysis_windows import analyze
        return analyze(_run_or_404(project, run_id), start_s, end_s)

    @app.get("/api/runs/{project}/{run_id}/export.zip")
    def run_export_zip(project: str, run_id: str):
        from lab.report import csv_bundle
        data = csv_bundle(_run_or_404(project, run_id))
        safe_id_name = _safe_filename(run_id, "run")
        return Response(data, media_type="application/zip",
                        headers={"Content-Disposition": f'attachment; filename="{safe_id_name}.zip"'})

    @app.post("/api/reports/compare")
    def report_compare(body: Dict[str, Any] = Body(...)):
        from lab.report import compare_report
        parsed = _validate_body_or_400(ReportCompareBody, body)
        return _html(compare_report([_run_or_404(parsed.project, rid) for rid in parsed.run_ids]), "solishtirish.html")

    @app.post("/api/reports/latex")
    def report_latex(body: Dict[str, Any] = Body(...)):
        from lab.report_latex import generate_run_latex, generate_comparison_latex
        parsed = _validate_body_or_400(ReportLatexBody, body)

        # Direct run payload
        if parsed.run is not None:
            run = parsed.run
            fname = f"{_safe_filename(run.get('run_id'), 'report')}.tex"
            return Response(generate_run_latex(run), media_type="application/x-tex",
                            headers={"Content-Disposition": f'attachment; filename="{fname}"'})

        # Direct runs array
        if parsed.runs is not None:
            target_runs = parsed.runs
            if len(target_runs) == 1:
                fname = f"{_safe_filename(target_runs[0].get('run_id'), 'report')}.tex"
                return Response(generate_run_latex(target_runs[0]), media_type="application/x-tex",
                                headers={"Content-Disposition": f'attachment; filename="{fname}"'})
            return Response(generate_comparison_latex(target_runs), media_type="application/x-tex",
                            headers={"Content-Disposition": 'attachment; filename="solishtirish.tex"'})

        # Project and run_ids or run_id or id
        project = parsed.project
        ids = parsed.run_ids
        if ids is None and parsed.run_id is not None:
            ids = [parsed.run_id]
        if ids is None and parsed.id is not None:
            ids = [parsed.id]
        if not project or not isinstance(ids, list) or not (1 <= len(ids) <= 20):
            raise ValueError("run_ids: 1..20 ta natija")

        target_runs = [_run_or_404(project, rid) for rid in ids]
        if len(target_runs) == 1:
            doc = generate_run_latex(target_runs[0])
            fname = f"{_safe_filename(ids[0], 'report')}.tex"
        else:
            doc = generate_comparison_latex(target_runs)
            fname = "solishtirish.tex"

        return Response(doc, media_type="application/x-tex",
                        headers={"Content-Disposition": f'attachment; filename="{fname}"'})

    @app.get("/api/studies/{project}/{study_id}/report.html")
    def study_report_html(project: str, study_id: str):
        from lab.report import study_report
        from lab.engines.study_status import status
        rows = runs.list(project, study_id=study_id)
        rs = []
        for row in rows:
            try:
                rs.append(runs.get(project, row["run_id"]))
            except FileNotFoundError:
                pass  # A concurrent deletion remains visible through the surviving rows' planned count.
        if not rs:
            raise HTTPException(404, "tadqiqot natijalari topilmadi")
        try:
            state = status(runs, project, study_id)
        except FileNotFoundError:
            raise HTTPException(404, "tadqiqot natijalari topilmadi")
        return _html(study_report(rs, state), f"{_safe_filename(study_id, 'study')}.html")

    # ───────────── Telemetriya: L4 Observatory ─────────────
    @app.get("/api/telemetry/streams")
    @app.get("/api/telemetry/l4/streams")
    def telemetry_streams():
        return {"streams": telemetry_manager.get_active_streams()}

    @app.get("/api/telemetry/stream/{stream_id:path}")
    @app.get("/api/telemetry/l4/streams/{stream_id:path}")
    def telemetry_stream_detail(stream_id: str):
        from urllib.parse import unquote
        detail = telemetry_manager.get_stream_detail(stream_id)
        if not detail and ("%" in stream_id or "+" in stream_id):
            detail = telemetry_manager.get_stream_detail(unquote(stream_id))
        if not detail:
            raise HTTPException(404, f"Oqim '{stream_id}' topilmadi")
        return detail

    @app.get("/api/telemetry/stats")
    @app.get("/api/telemetry/l4/stats")
    def telemetry_stats():
        return telemetry_manager.get_global_stats()

    @app.get("/api/telemetry/drops")
    @app.get("/api/telemetry/l4/drops")
    def telemetry_drops(limit: int = 50):
        safe_limit = max(1, min(int(limit), 1000))
        return {"drops": telemetry_manager.get_recent_drops(limit=safe_limit)}

    @app.get("/api/telemetry/queues")
    @app.get("/api/telemetry/l4/queues")
    def telemetry_queues(dev: Optional[str] = None, bloat_only: bool = False):
        queues = telemetry_manager.get_queues(dev=dev)
        if not queues and not getattr(telemetry_manager, "_running", False):
            telemetry_manager.poll_once()
            queues = telemetry_manager.get_queues(dev=dev)
        if bloat_only:
            queues = [q for q in queues if q.get("bufferbloat_detected")]
        return {
            "queues": queues,
            "bufferbloat": telemetry_manager.get_bufferbloat_report(),
            "summary": telemetry_manager.get_queue_summary(),
        }

    @app.get("/api/telemetry/bufferbloat")
    @app.get("/api/telemetry/l4/bufferbloat")
    def telemetry_bufferbloat():
        return telemetry_manager.get_bufferbloat_report()

    @app.get("/api/telemetry/queue/{dev:path}")
    @app.get("/api/telemetry/l4/queues/{dev:path}")
    def telemetry_queue_detail(dev: str):
        queues = telemetry_manager.get_queues(dev=dev)
        if not queues:
            raise HTTPException(404, f"Interfeys '{dev}' navbat telemetriyasi topilmadi")
        history = telemetry_manager.get_queue_history(dev=dev)
        return {
            "dev": dev,
            "latest": queues,
            "history": history,
        }

    @app.get("/api/dataplane/health")
    @app.get("/api/net/dataplane/health")
    def dataplane_health():
        drv_st = driver.status()
        q_summary = telemetry_manager.get_queue_summary()
        bloat = telemetry_manager.get_bufferbloat_report()
        g_stats = telemetry_manager.get_global_stats()
        return {
            "status": "ok",
            "healthy": True,
            "driver": drv_st,
            "queues": q_summary,
            "bufferbloat": bloat.get("summary", {}),
            "telemetry": g_stats,
        }

    @app.post("/api/telemetry/dissect")
    @app.post("/api/telemetry/l4/dissect")
    def telemetry_dissect(body: TelemetryDissectBody):
        raw_hex = body.hex
        raw_b64 = body.base64
        if raw_hex is not None:
            clean_hex = raw_hex.strip()
            if clean_hex.lower().startswith("0x"):
                clean_hex = clean_hex[2:]
            clean_hex = re.sub(r"\s+", "", clean_hex)
            if not clean_hex:
                raise HTTPException(400, "Bo'sh hex ma'lumot")
            try:
                raw_bytes = bytes.fromhex(clean_hex)
            except ValueError as e:
                raise HTTPException(400, f"Noto'g'ri hex format: {e}")
        elif raw_b64 is not None:
            clean_b64 = raw_b64.strip()
            if not clean_b64:
                raise HTTPException(400, "Bo'sh base64 ma'lumot")
            import base64
            try:
                raw_bytes = base64.b64decode(clean_b64)
            except Exception as e:
                raise HTTPException(400, f"Noto'g'ri base64 format: {e}")
        else:
            raise HTTPException(400, "'hex' yoki 'base64' maydoni kerak")
        return telemetry_manager.dissect_raw(raw_bytes)

    @app.post("/api/pdu/inspect")
    def pdu_inspect(body: PduInspectBody):
        pkt = body.packet if body.packet is not None else body.model_dump(exclude={"device", "device_type", "packet"})
        return telemetry_manager.inspect_pdu(pkt, device_name=body.device, device_type=body.device_type)

    # ───────────── OPNET Workloads & SLA & LaTeX Hisobot ─────────────
    @app.get("/api/telemetry/l4/workloads/voip")
    def telemetry_workload_voip(
        delay_ms: float = 30.0,
        jitter_ms: float = 2.0,
        loss_pct: float = 0.0,
        codec: str = "G.711",
    ):
        return telemetry_manager.evaluate_voip_call(
            delay_ms=delay_ms, jitter_ms=jitter_ms, loss_pct=loss_pct, codec=codec
        )

    @app.get("/api/telemetry/l4/workloads/video")
    def telemetry_workload_video():
        return telemetry_manager.get_video_streaming_stats()

    @app.get("/api/telemetry/l4/sla")
    def telemetry_sla():
        return telemetry_manager.get_sla_report()

    @app.get("/api/telemetry/l4/report/latex")
    def telemetry_latex_report(title: str = "NetLab Research Evaluation Report"):
        latex = telemetry_manager.export_latex_report(title=title)
        return Response(content=latex, media_type="text/plain; charset=utf-8")

    # ───────────── A/B Telemetriya & Protokol Solishtirish ─────────────
    @app.get("/api/telemetry/l4/compare/algorithms")
    def telemetry_compare_algorithms(
        algo_a: str = "cubic",
        algo_b: str = "bbr",
        bottleneck_mbps: float = 20.0,
        rtt_ms: float = 30.0,
        loss_pct: float = 1.0,
    ):
        return telemetry_manager.compare_algorithms(
            algo_a=algo_a,
            algo_b=algo_b,
            bottleneck_bps=bottleneck_mbps * 1e6,
            base_rtt_ms=rtt_ms,
            loss_pct=loss_pct,
        )

    @app.get("/api/telemetry/l4/compare/queues")
    def telemetry_compare_queues(
        qdisc_a: str = "pfifo_fast",
        qdisc_b: str = "fq_codel",
        link_mbps: float = 10.0,
        load_pct: float = 120.0,
    ):
        return telemetry_manager.compare_queuing(
            qdisc_a=qdisc_a,
            qdisc_b=qdisc_b,
            link_bps=link_mbps * 1e6,
            load_pct=load_pct,
        )

    @app.post("/api/telemetry/l4/compare/streams")
    def telemetry_compare_streams(body: TelemetryCompareStreamsBody):
        return telemetry_manager.compare_streams(body.stream_a, body.stream_b, label_a=body.label_a, label_b=body.label_b)

    @app.post("/api/telemetry/simulate")
    def telemetry_simulate(body: TelemetrySimulateBody):
        from lab.telemetry import TCPInfoCollector
        steps = max(1, min(body.steps, 200))

        for step in range(steps):
            is_loss = body.has_loss and (step == steps // 2 or (steps > 7 and step == 7))
            sample = TCPInfoCollector.simulate_sample(
                body.src_ip, body.src_port, body.dst_ip, body.dst_port, step, has_loss=is_loss, algo=body.algo
            )
            telemetry_manager.ingest_tcp_sample({**sample.to_dict(), "source": "model"})
            if getattr(telemetry_manager, "queue_tracker", None):
                try:
                    telemetry_manager.queue_tracker.simulate_step(float(step))
                except Exception:
                    pass
        return {"ok": True, "stream_id": f"{body.src_ip}:{body.src_port}->{body.dst_ip}:{body.dst_port}", "steps": steps}

    @app.get("/api/telemetry/pcap/download")
    def telemetry_pcap_download(stream_id: Optional[str] = None, limit: int = Query(500, ge=1, le=1000)):
        from lab.telemetry.pcap_exporter import export_packets_to_pcap

        safe_limit = max(1, min(int(limit), 5000))
        packets = []
        if stream_id:
            detail = telemetry_manager.get_stream_detail(stream_id)
            if detail is None:
                raise HTTPException(404, "Telemetry stream not found")
            if "samples" in detail:
                for s in detail["samples"][-safe_limit:]:
                    packets.append({
                        "src_ip": s.get("src_ip", "10.0.0.1"),
                        "dst_ip": s.get("dst_ip", "10.0.0.2"),
                        "sport": s.get("src_port", 10000),
                        "dport": s.get("dst_port", 80),
                        "proto": "TCP",
                        "seq": s.get("bytes_acked", 1000),
                        "ack": s.get("bytes_acked", 1000) + 1460,
                        "ts": s.get("timestamp", time.time()),
                        "payload": f"NetLab Telemetry cwnd={s.get('snd_cwnd', 10)}".encode("utf-8"),
                    })
        else:
            for stream in telemetry_manager.get_active_streams():
                sid = stream["stream_id"]
                detail = telemetry_manager.get_stream_detail(sid) or {}
                for s in detail.get("samples", [])[-50:]:
                    packets.append({
                        "src_ip": s.get("src_ip", "10.0.0.1"),
                        "dst_ip": s.get("dst_ip", "10.0.0.2"),
                        "sport": s.get("src_port", 10000),
                        "dport": s.get("dst_port", 80),
                        "proto": "TCP",
                        "seq": s.get("bytes_acked", 1000),
                        "ack": s.get("bytes_acked", 1000) + 1460,
                        "ts": s.get("timestamp", time.time()),
                        "payload": f"NetLab Frame {sid}".encode("utf-8"),
                    })
        pcap_data = export_packets_to_pcap(packets[-limit:])
        return Response(
            content=pcap_data,
            media_type="application/vnd.tcpdump.pcap",
            headers={"Content-Disposition": 'attachment; filename="netlab_capture.pcap"'},
        )

    @app.post("/api/telemetry/pcap/export")
    def telemetry_pcap_export(body: PcapExportBody):
        from lab.telemetry.pcap_exporter import export_packets_to_pcap
        packets = body.packets
        if not packets and body.packet is not None:
            packets = [body.packet]
        if not packets:
            packets = [body.model_dump(exclude={"packets", "packet", "filename"})]
        pcap_data = export_packets_to_pcap(packets)
        safe_name = os.path.basename(body.filename).replace('"', "").replace("\r", "").replace("\n", "") or "netlab_export.pcap"
        if not safe_name.endswith(".pcap"):
            safe_name += ".pcap"
        return Response(
            content=pcap_data,
            media_type="application/vnd.tcpdump.pcap",
            headers={"Content-Disposition": f'attachment; filename="{safe_name}"'},
        )

    @app.get("/metrics")
    @app.get("/api/telemetry/metrics")
    def telemetry_prometheus_metrics():
        from lab.telemetry.prometheus_exporter import generate_metrics
        proj = driver.project if getattr(driver, "project", None) else {}
        metrics_text = generate_metrics(proj, driver=driver, telemetry=telemetry_manager)
        return Response(content=metrics_text, media_type="text/plain; version=0.0.4; charset=utf-8")

    @app.get("/api/telemetry/pcap/link/{lid}")
    def telemetry_link_pcap_download(lid: str):
        from lab.pcap_exporter import export_link_pcap
        proj = driver.project if getattr(driver, "project", None) else {}
        pcap_data = export_link_pcap(proj, driver=driver, lid=lid)
        safe_lid = _safe_filename(lid, "link")
        return Response(
            content=pcap_data,
            media_type="application/vnd.tcpdump.pcap",
            headers={"Content-Disposition": f'attachment; filename="link_{safe_lid}.pcap"'},
        )

    def _load_project_or_empty(name: str) -> Dict[str, Any]:
        _proj_path(name)  # validate name format strictly (400 on traversal/bad chars)
        try:
            return get_project(name, example=False)
        except HTTPException as exc:
            if exc.status_code != 404:
                raise
            try:
                return get_project(name, example=True)
            except HTTPException as exc2:
                if exc2.status_code != 404:
                    raise
                return empty_project(name)

    @app.get("/api/automation/ansible")
    @app.get("/api/projects/{name}/export/ansible.zip")
    def export_project_ansible(name: Optional[str] = None):
        from lab.automation.ansible_exporter import generate_ansible_bundle
        if name is not None:
            proj = _load_project_or_empty(name)
        else:
            proj = getattr(driver, "project", None) or empty_project("untitled")
        bundle = generate_ansible_bundle(proj)
        pname = _safe_filename(proj.get("name", name or "netlab"), "netlab")
        return Response(
            content=bundle,
            media_type="application/zip",
            headers={"Content-Disposition": f'attachment; filename="{pname}_ansible.zip"'},
        )

    @app.get("/api/automation/terraform")
    @app.get("/api/projects/{name}/export/terraform.tf")
    def export_project_terraform(name: Optional[str] = None):
        from lab.automation.terraform_exporter import generate_terraform_hcl
        if name is not None:
            proj = _load_project_or_empty(name)
        else:
            proj = getattr(driver, "project", None) or empty_project("untitled")
        hcl = generate_terraform_hcl(proj)
        pname = _safe_filename(proj.get("name", name or "netlab"), "netlab")
        return Response(
            content=hcl,
            media_type="text/plain; charset=utf-8",
            headers={"Content-Disposition": f'attachment; filename="{pname}_topology.tf"'},
        )


    # ───────────── Xavfsizlik: Conntrack, Attack Simulator, IDS Ogohlantirishlari ─────────────
    @app.get("/api/security/conntrack")
    def security_conntrack(
        proto: Optional[str] = None,
        state: Optional[str] = None,
        search: Optional[str] = None,
        limit: int = 100,
        mode: Optional[str] = None,
    ):
        from lab.security import conntrack_engine
        safe_limit = max(1, min(int(limit), 1000))
        if mode == "system" and os.path.exists("/proc/net/nf_conntrack"):
            try:
                with open("/proc/net/nf_conntrack", "r") as f:
                    entries = conntrack_engine.parse_proc_conntrack(f.read())
                    return {
                        "connections": [e.to_dict() for e in entries[:safe_limit]],
                        "summary": {
                            "total_connections": len(entries),
                            "tcp_established": sum(1 for e in entries if e.tcp_state == "ESTABLISHED"),
                            "tcp_syn_half_open": sum(1 for e in entries if e.tcp_state in ("SYN_SENT", "SYN_RECV")),
                            "udp_active": sum(1 for e in entries if e.proto == "udp"),
                            "icmp_active": sum(1 for e in entries if e.proto == "icmp"),
                            "nat_translations": sum(1 for e in entries if e.nat and e.nat.enabled),
                        },
                        "source": "system",
                    }
            except Exception:
                pass

        if conntrack_engine.count == 0 or mode == "synthetic":
            conntrack_engine.generate_synthetic_entries(count=15)

        filters = {}
        if proto:
            filters["proto"] = proto
        if state:
            filters["state"] = state
        if search:
            filters["search"] = search

        connections = conntrack_engine.get_active_connections(filters)[:safe_limit]
        return {
            "connections": connections,
            "summary": conntrack_engine.get_summary_stats(),
            "source": "engine",
        }

    @app.post("/api/security/attack/simulate")
    def security_attack_simulate(body: SecurityAttackSimulateBody):
        from lab.security import attack_simulator
        attack_type = body.attack_type.strip()
        if not attack_type:
            raise HTTPException(400, "'attack_type' ko'rsatilishi shart (syn_flood, udp_reflection, slowloris, arp_spoof)")
        try:
            result = attack_simulator.simulate(attack_type, body.model_dump(exclude_none=True))
            return {"ok": True, "result": result}
        except ValueError as e:
            raise HTTPException(400, str(e))
        except Exception as e:
            raise HTTPException(500, f"Hujum simulyatsiyasida xatolik: {e}")

    @app.get("/api/security/alerts")
    def security_alerts(
        severity: Optional[str] = None,
        attack_type: Optional[str] = None,
        limit: int = 50,
    ):
        from lab.security import alert_manager
        safe_limit = max(1, min(int(limit), 500))
        alerts = alert_manager.get_alerts(severity=severity, attack_type=attack_type, limit=safe_limit)
        return {
            "alerts": alerts,
            "stats": alert_manager.get_summary_stats(),
        }

    def _build_firewall_output(body) -> dict:
        from lab.security.firewall_generator import FirewallGenerator
        try:
            if getattr(body, "dmz_preset", None):
                generator = FirewallGenerator.create_dmz_preset(
                    lan_subnet=body.lan_subnet,
                    dmz_subnet=body.dmz_subnet,
                    wan_if=body.wan_if,
                    wan_ip=body.wan_ip,
                    published_services=body.published_services,
                )
            else:
                generator = FirewallGenerator(
                    default_input=body.default_input,
                    default_forward=body.default_forward,
                    default_output=body.default_output,
                )
            for r in body.rules:
                generator.add_rule(r)
            for pf in body.port_forwards:
                generator.add_port_forward(**pf)
            for nr in body.nat_rules:
                generator.add_nat(**nr)
        except (TypeError, ValueError, KeyError) as exc:
            raise HTTPException(400, f"Firewall qoidasi noto'g'ri: {exc}") from exc
        return {
            "ok": True,
            "iptables": generator.generate_iptables() if body.syntax in ("both", "iptables") else None,
            "nftables": generator.generate_nftables() if body.syntax in ("both", "nftables") else None,
        }

    @app.post("/api/security/firewall/rules")
    def security_firewall_rules(body: FirewallRulesBody):
        from lab.security import conntrack_engine
        action = body.action

        if action == "evaluate":
            if not body.packet:
                raise HTTPException(400, "'packet' obyekti berilishi shart")
            eval_result = conntrack_engine.evaluate_stateful_firewall(
                body.packet, body.rules, default_policy=body.default_policy
            )
            return {"ok": True, "evaluation": eval_result}

        elif action in ("validate", "add"):
            valid_rules = []
            errors = []
            for idx, r in enumerate(body.rules):
                if not isinstance(r, dict):
                    errors.append(f"Qoida #{idx+1} lug'at bo'lishi kerak")
                    continue
                valid_rules.append(r)
            return {"ok": len(errors) == 0, "rules_count": len(valid_rules), "errors": errors, "rules": valid_rules}

        elif action == "generate":
            return _build_firewall_output(body)

    @app.post("/api/security/firewall/generate")
    def security_firewall_generate(body: FirewallGenerateBody):
        return _build_firewall_output(body)

    @app.get("/api/security/ids/rules")
    def security_ids_rules():
        from lab.security import ids_engine
        return {
            "ok": True,
            "rules": ids_engine.get_rules(),
            "count": len(ids_engine.rules),
        }

    @app.post("/api/security/ids/match")
    def security_ids_match(body: IdsMatchBody):
        from lab.security import ids_engine
        if not body.packet:
            raise HTTPException(400, "'packet' lug'ati talab qilinadi")
        alerts = ids_engine.match_packet(body.packet, payload=body.payload)
        return {
            "ok": True,
            "matched": len(alerts) > 0,
            "alerts": alerts,
        }

    # ───────────── P4 INT (In-Band Network Telemetry) Endpoints ─────────────
    @app.get("/api/telemetry/p4/int/reports")
    def p4_int_reports(limit: int = 50, flow_id: Optional[str] = None):
        from lab.telemetry.int_collector import int_telemetry_collector
        safe_limit = max(1, min(int(limit), 500))
        return {
            "reports": int_telemetry_collector.get_reports(limit=safe_limit, flow_id=flow_id)
        }

    @app.post("/api/telemetry/p4/int/simulate")
    def p4_int_simulate(body: P4IntSimulateBody):
        from lab.telemetry.int_collector import int_simulator
        header, report = int_simulator.simulate_path(
            path=body.path,
            flow_id=body.flow_id,
            base_hop_latency_us=body.base_hop_latency_us,
            burst_switch=body.burst_switch,
            burst_size_pkts=body.burst_size_pkts,
            traffic_load_pct=body.traffic_load_pct,
        )
        return {
            "ok": True,
            "header": header.to_dict(),
            "report": report.to_dict(),
        }

    @app.get("/api/telemetry/p4/int/bottlenecks")
    def p4_int_bottlenecks():
        from lab.telemetry.int_collector import int_telemetry_collector
        return int_telemetry_collector.get_bottleneck_analysis()

    @app.post("/api/telemetry/p4/int/decode")
    def p4_int_decode(body: P4IntDecodeBody):
        from lab.telemetry.int_collector import INTHeader
        try:
            raw = bytes.fromhex(body.hex.replace(" ", "").replace("0x", ""))
            hdr = INTHeader.decode(raw)
            return {"ok": True, "header": hdr.to_dict()}
        except Exception as e:
            raise HTTPException(400, f"INT dekodlashda xatolik: {e}")

    # ───────────── Faza 9: Multi-Cloud Overlay & SD-WAN Endpoints ─────────────
    @app.get("/api/overlay/sdwan/tunnels")
    def overlay_sdwan_tunnels():
        from lab.overlay import sdwan_router
        return sdwan_router.get_status()

    @app.post("/api/overlay/sdwan/steer")
    def overlay_sdwan_steer(body: SdwanSteerBody):
        from lab.overlay import TrafficClass, sdwan_router
        app_class_str = body.app_class.lower()
        try:
            app_class = TrafficClass(app_class_str)
        except ValueError:
            raise HTTPException(400, f"Noto'g'ri app_class '{app_class_str}'. Ruxsat etilgan: {[c.value for c in TrafficClass]}")
        return sdwan_router.select_path(app_class)

    @app.post("/api/overlay/sdwan/impair")
    def overlay_sdwan_impair(body: SdwanImpairBody):
        from lab.overlay import sdwan_router
        try:
            return sdwan_router.inject_tunnel_impairment(
                tunnel_id=body.tunnel_id,
                add_latency_ms=body.add_latency_ms,
                add_loss_pct=body.add_loss_pct,
                set_status=body.set_status,
            )
        except ValueError as e:
            raise HTTPException(404, str(e))

    @app.get("/api/overlay/vxlan/status")
    def overlay_vxlan_status():
        from lab.overlay import vxlan_engine
        return vxlan_engine.get_summary()

    @app.post("/api/overlay/vxlan/encap")
    def overlay_vxlan_encap(body: VxlanEncapBody):
        from lab.overlay import vxlan_engine
        return vxlan_engine.encapsulate_packet(
            vni=body.vni,
            src_mac=body.src_mac,
            dst_mac=body.dst_mac,
            src_vtep_ip=body.src_vtep_ip,
            payload_bytes=b"VXLAN_INNER_PAYLOAD",
        )

    @app.get("/api/overlay/wireguard/status")
    def overlay_wireguard_status():
        from lab.overlay import wireguard_engine
        return wireguard_engine.get_status()

    @app.post("/api/overlay/wireguard/handshake")
    def overlay_wireguard_handshake(body: WireguardHandshakeBody = Body(default_factory=WireguardHandshakeBody)):
        from lab.overlay import wireguard_engine
        public_key = body.public_key
        if not public_key:
            # Agar peer mavjud bo'lmasa namuna qo'shamiz
            if not wireguard_engine.peers:
                from lab.overlay.wireguard_vpn import Curve25519Key
                wireguard_engine.add_peer(
                    public_key=Curve25519Key.generate_keypair()[1],
                    endpoint="198.51.100.2:51820",
                    allowed_ips=["10.50.1.0/24"],
                )
            public_key = list(wireguard_engine.peers.keys())[0]
        try:
            return wireguard_engine.initiate_handshake(public_key)
        except ValueError as e:
            raise HTTPException(404, str(e))

    @app.get("/api/overlay/vxlan/tunnels")
    def overlay_vxlan_tunnels():
        from lab.overlay import vxlan_engine
        summary = vxlan_engine.get_summary()
        return {
            "ok": True,
            "total_tunnels": summary["total_tunnels"],
            "tunnels": summary["tunnels"],
            "vteps": summary["vteps"],
            "evpn_summary": {
                "type2_routes_count": summary["total_evpn_type2_routes"],
                "type5_routes_count": summary["total_evpn_type5_routes"],
            },
            "topology": summary.get("topology"),
        }

    @app.post("/api/overlay/vxlan/configure")
    def overlay_vxlan_configure(body: VxlanConfigureBody):
        from lab.overlay import vxlan_engine
        tunnel = vxlan_engine.configure_tunnel(
            vni=body.vni,
            src_vtep=body.src_vtep,
            dst_vtep=body.dst_vtep,
            udp_port=body.udp_port,
        )
        return {
            "ok": True,
            "message": f"VXLAN VNI {body.vni} tuneli muvaffaqiyatli sozlandi",
            "tunnel": tunnel,
        }

    @app.get("/api/overlay/wireguard/peers")
    def overlay_wireguard_peers():
        from lab.overlay import wireguard_engine
        status = wireguard_engine.get_status()
        return {
            "ok": True,
            "interface": status["interface"],
            "public_key": status["public_key"],
            "listen_port": status["listen_port"],
            "mtu": status["mtu"],
            "total_peers": status["total_peers"],
            "peers": status["peers"],
            "ipsec_comparison": status.get("ipsec_comparison"),
        }

    @app.post("/api/overlay/wireguard/peer")
    def overlay_wireguard_add_peer(body: WireguardPeerBody):
        from lab.overlay import wireguard_engine
        from lab.overlay.wireguard_vpn import Curve25519Key
        if not Curve25519Key.validate_key(body.public_key):
            raise HTTPException(400, "'public_key' 32 baytli base64 Curve25519 kaliti bo'lishi kerak")
        allowed_ips = [body.allowed_ips] if isinstance(body.allowed_ips, str) else body.allowed_ips
        keepalive = body.persistent_keepalive_s if body.persistent_keepalive_s is not None else (
            body.persistent_keepalive if body.persistent_keepalive is not None else 25
        )
        peer = wireguard_engine.add_peer(
            public_key=body.public_key,
            endpoint=body.endpoint,
            allowed_ips=allowed_ips,
            persistent_keepalive_s=keepalive,
        )
        return {
            "ok": True,
            "message": "WireGuard peer muvaffaqiyatli qo'shildi/yangilandi",
            "peer": peer.to_dict(),
        }

    @app.get("/api/overlay/sdwan/paths")
    def overlay_sdwan_paths():
        from lab.overlay import sdwan_manager
        status = sdwan_manager.get_status()
        return {
            "ok": True,
            "total_paths": status["total_tunnels"],
            "paths": status["tunnels"],
            "recent_failovers": status["recent_failovers"],
        }

    @app.post("/api/overlay/sdwan/evaluate")
    def overlay_sdwan_evaluate(body: SdwanEvaluateBody = Body(default_factory=SdwanEvaluateBody)):
        from lab.overlay import sdwan_manager
        impair = body.simulate_impairment
        if impair is not None:
            sdwan_manager.inject_tunnel_impairment(
                tunnel_id=impair.tunnel_id,
                add_latency_ms=impair.add_latency_ms,
                add_loss_pct=impair.add_loss_pct,
                set_status=impair.set_status,
            )
        if body.traffic_class:
            decision = sdwan_manager.select_path(body.traffic_class)
            return {
                "ok": True,
                "traffic_class": body.traffic_class,
                "decision": decision,
                "all_paths": sdwan_manager.get_status()["tunnels"],
            }
        return {
            "ok": True,
            **sdwan_manager.evaluate_all(),
        }

    # ───────────── Faza 10: Network Digital Twin & NetAcad Auto-Grader Endpoints ─────────────
    @app.get("/api/twin/topology")
    def twin_topology():
        from lab.twin import what_if_analyzer
        return what_if_analyzer.get_topology_status()

    @app.get("/api/twin/scenarios")
    def twin_scenarios():
        from lab.twin import PREDEFINED_SCENARIOS
        return {"scenarios": PREDEFINED_SCENARIOS}

    @app.post("/api/twin/what_if")
    def twin_what_if(body: TwinWhatIfBody):
        from lab.twin import WhatIfAnalyzer, what_if_analyzer
        payload = body.model_dump(exclude_none=True)
        if body.topology:
            analyzer = WhatIfAnalyzer.from_project_dict(body.topology)
            report = analyzer.evaluate(payload)
        else:
            report = what_if_analyzer.evaluate(payload)
        return report.to_dict()

    @app.post("/api/twin/what-if/surge")
    def twin_what_if_surge(body: TwinSurgeBody):
        from lab.twin import what_if_analyzer
        return what_if_analyzer.simulate_traffic_multiplier(multiplier=body.multiplier)

    @app.post("/api/twin/what-if/link-down")
    def twin_what_if_link_down(body: TwinLinkDownBody):
        from lab.twin import what_if_analyzer
        try:
            return what_if_analyzer.simulate_link_failure(link_id=body.link_id)
        except ValueError as e:
            raise HTTPException(404, str(e))

    @app.get("/api/twin/what-if/worst-case")
    def twin_what_if_worst_case():
        from lab.twin import what_if_analyzer
        return {
            "rankings": what_if_analyzer.rank_worst_case_failures()
        }

    @app.get("/api/education/labs")
    def education_labs():
        from lab.education import list_available_labs
        return {
            "labs": list_available_labs()
        }

    @app.get("/api/education/rubrics")
    def education_rubrics():
        from lab.education import LAB_RUBRICS, list_available_labs
        return {
            "rubrics": LAB_RUBRICS,
            "labs": list_available_labs(),
        }

    @app.get("/api/education/rubrics/{lab_id}")
    def education_rubric_detail(lab_id: str):
        from lab.education import NetAcadGrader
        rubric = NetAcadGrader.find_rubric(lab_id)
        if not rubric:
            raise HTTPException(404, f"Rubric for lab '{lab_id}' not found")
        return rubric

    @app.post("/api/education/grade")
    def education_grade(body: EducationGradeBody):
        from lab.education import auto_grader
        submission = body.submission if body.submission is not None else body.topology
        report = auto_grader.grade(lab_id=body.lab_id, topology=submission)
        res = report.to_dict()
        res["ok"] = True
        res["report"] = report.to_dict()
        return res

    # ───────────── Guided Interactive Labs & Auto-Scorer ─────────────
    @app.get("/api/education/guided/labs")
    def education_guided_labs():
        from lab.education.interactive_runner import get_guided_labs_catalog
        return {
            "ok": True,
            "labs": get_guided_labs_catalog(),
        }

    @app.post("/api/education/guided/check")
    def education_guided_check(body: EducationGuidedStepBody):
        from lab.education.interactive_runner import check_lab_step
        submission = body.project or body.submission or body.topology
        if not submission and hasattr(driver, "project") and isinstance(driver.project, dict):
            submission = driver.project

        return check_lab_step(project=submission, driver=driver, lab_id=body.lab_id, step_id=body.step_id)

    @app.post("/api/education/guided/autofix")
    def education_guided_autofix(body: EducationGuidedStepBody):
        from lab.education.interactive_runner import apply_step_autofix, check_lab_step
        submission = body.project or body.submission or body.topology
        if submission is None and hasattr(driver, "project") and isinstance(driver.project, dict):
            submission = driver.project

        fix_res = apply_step_autofix(project=submission, lab_id=body.lab_id, step_id=body.step_id)
        step_res = check_lab_step(project=fix_res.get("project"), driver=driver, lab_id=body.lab_id, step_id=body.step_id)
        fix_res["step_result"] = step_res
        return fix_res

    @app.post("/api/education/guided/certificate")
    def education_guided_certificate(body: EducationCertificateBody):
        from lab.education.interactive_runner import generate_certificate
        cert = generate_certificate(
            student_name=body.student_name, lab_id=body.lab_id, score=body.score, max_score=body.max_score
        )
        return {
            "ok": True,
            "certificate": cert,
        }

    # ───────────── Network Chaos Engineering (Chaos Monkey) ─────────────
    @app.get("/api/chaos/presets")
    def get_chaos_presets():
        return chaos_manager.get_presets()

    @app.get("/api/chaos/status")
    def get_chaos_status():
        return chaos_manager.status()

    @app.post("/api/chaos/start")
    def start_chaos_preset(body: ChaosStartBody):
        preset = body.preset or body.scenario or body.type
        if not preset:
            raise HTTPException(400, "Xaos ssenariysi (preset) ko'rsatilmadi")
        try:
            return chaos_manager.start_preset(preset, body.params)
        except ValueError as e:
            raise HTTPException(400, str(e))
        except Exception as e:
            raise HTTPException(500, f"Xaosni ishga tushirishda xatolik: {e}")

    @app.post("/api/chaos/stop")
    def stop_chaos(body: Optional[ChaosStopBody] = Body(None)):
        job_id = body.job_id if body else None
        if job_id and job_id != "all":
            return chaos_manager.stop_job(job_id)
        return chaos_manager.emergency_stop_all()

    async def _ws_guard(ws: WebSocket) -> bool:
        if not _authorized(ws.cookies, ws.query_params):
            await ws.close(code=4401)
            return False
        if not app.state.token and not host_allowed(ws.headers, app.state.allowed_hosts):
            await ws.close(code=1008, reason="Invalid Host header")
            return False
        if is_cross_site_fetch(ws.headers) or not same_origin(ws.headers.get("origin"), ws.url):
            await ws.close(code=1008, reason="Origin denied")
            return False
        return True

    @app.websocket("/ws/telemetry")
    async def ws_telemetry(ws: WebSocket):
        if not await _ws_guard(ws):
            return
        await ws.accept()
        try:
            telemetry_manager.bind_loop(asyncio.get_running_loop())
        except Exception:
            pass
        q = telemetry_manager.subscribe()
        streams = await asyncio.to_thread(telemetry_manager.get_active_streams)
        await ws.send_json({"type": "init", "streams": streams})

        async def pump():
            try:
                while True:
                    ev = await q.get()
                    batch = [ev]
                    while not q.empty() and len(batch) < 50:
                        batch.append(q.get_nowait())
                    await ws.send_text(json.dumps(batch if len(batch) > 1 else ev, default=str))
            except Exception:
                pass

        task = asyncio.create_task(pump())
        try:
            while True:
                await ws.receive_text()
        except Exception:
            pass
        finally:
            task.cancel()
            await asyncio.gather(task, return_exceptions=True)
            telemetry_manager.unsubscribe(q)
            try:
                await ws.close()
            except Exception:
                pass

    # ───────────── WebSocket: hodisalar ─────────────
    @app.websocket("/ws/events")
    async def ws_events(ws: WebSocket):
        if not await _ws_guard(ws):
            return
        await ws.accept()
        q = bus.subscribe()
        await ws.send_json({"type": "state", **driver.status()})

        async def pump():
            while True:
                ev = await q.get()
                batch = [ev]
                # packet hodisalarini to'plab yuborish (kamroq kadr)
                while not q.empty() and len(batch) < 200:
                    batch.append(q.get_nowait())
                await ws.send_text(json.dumps(batch if len(batch) > 1 else ev, default=str))

        task = asyncio.create_task(pump())
        try:
            while True:
                await ws.receive_text()   # ping/keepalive
        except WebSocketDisconnect:
            pass
        finally:
            task.cancel()
            bus.unsubscribe(q)

    # ───────────── WebSocket: terminal ─────────────
    @app.websocket("/ws/term/{name}")
    async def ws_term(ws: WebSocket, name: str, shell: str = "default"):
        if not await _ws_guard(ws):
            return
        await ws.accept()
        loop = asyncio.get_running_loop()
        try:
            term = await loop.run_in_executor(None, driver.open_terminal, name, shell)
        except DriverError as e:
            await ws.send_bytes(f"\r\n\x1b[31m{e}\x1b[0m\r\n".encode())
            await ws.close()
            return
        q = asyncio.Queue()
        term.on_output = lambda data: loop.call_soon_threadsafe(q.put_nowait, data)
        term.on_exit = lambda: loop.call_soon_threadsafe(q.put_nowait, None)
        term.start()

        async def pump():
            while True:
                data = await q.get()
                if data is None:
                    await ws.send_bytes(b"\r\n\x1b[2m[sessiya tugadi]\x1b[0m\r\n")
                    await ws.close()
                    return
                while not q.empty():
                    nxt = q.get_nowait()
                    if nxt is None:
                        q.put_nowait(None)
                        break
                    data += nxt
                await ws.send_bytes(data)

        task = asyncio.create_task(pump())
        try:
            while True:
                msg = json.loads(await ws.receive_text())
                if msg.get("t") == "in":
                    term.write(msg.get("d", "").encode())
                elif msg.get("t") == "resize":
                    term.resize(int(msg.get("cols", 80)), int(msg.get("rows", 24)))
        except (WebSocketDisconnect, RuntimeError, ValueError):
            pass
        finally:
            task.cancel()
            term.close()

    # ───────────── Converters (Cisco Packet Tracer / CML / GNS3) ─────────────
    from lab.converters.api import converters_router
    app.include_router(converters_router)

    # ───────────── Automation (pyATS / Genie Testbed Exporter) ─────────────
    from lab.automation.api import automation_router
    app.include_router(automation_router)

    # ───────────── Cisco Modular QoS CLI (MQC) Engine ─────────────
    from lab.qos.api import qos_router
    app.include_router(qos_router)

    # ───────────── OPNET IP-layer / services port (queueing, NAT, route policy, IP stats) ─────────────
    from lab.opnet.ip_services.api import opnet_ip_router
    app.include_router(opnet_ip_router)

    # ───────────── Segment Routing (SRv6/SR-MPLS) & BGP Looking Glass ─────────────
    from lab.routing.api import routing_router
    app.include_router(routing_router)

    # ───────────── OPNET port: L2 / WAN / wireless link catalog & analytic models ─────────────
    from lab.opnet.l2_wan_wireless.api import l2wan_router
    app.include_router(l2wan_router)
    # ───────────── OPNET transport/application/traffic models ─────────────
    from lab.opnet.transport_apps.api import transport_apps_router
    app.include_router(transport_apps_router)
    # ───────────── OPNET slice: BGP policy / MPLS / multicast ─────────────
    from lab.opnet.bgp_mpls_mcast.api import build_router as opnet_bmm_router
    app.include_router(opnet_bmm_router(lambda: app.state.driver))

    # ───────────── Geo Physics, Global Fiber & BGP Anycast ─────────────
    from lab.geo.api import geo_router
    app.include_router(geo_router)

    # ───────────── Global Internet Observatory & Architecture Engine ─────────────
    from lab.engines.internet_observatory import (
        get_observatory_info,
        trace_dns,
        calculate_bgp_path,
        calculate_subsea_latency,
        trace_packet_journey,
        generate_mini_internet_project,
    )

    @app.get("/api/internet/info")
    def api_internet_info():
        return get_observatory_info()

    @app.post("/api/internet/dns-trace")
    def api_internet_dns_trace(request: Request, body: Optional[InternetDnsTraceBody] = Body(None)):
        domain = (body.domain if body else None) or request.query_params.get("domain") or "uztelecom.uz"
        qtype = (body.qtype if body else None) or request.query_params.get("qtype") or "A"
        return trace_dns(domain, qtype)

    @app.post("/api/internet/bgp-path")
    def api_internet_bgp_path(request: Request, body: Optional[InternetBgpPathBody] = Body(None)):
        src = (body.source_as if body else None) or request.query_params.get("source_as") or 2852
        dst = (body.dest_as if body else None) or request.query_params.get("dest_as") or 15169
        prefix = (body.prefix if body else None) or request.query_params.get("prefix")
        return calculate_bgp_path(int(src), int(dst), prefix)

    @app.post("/api/internet/subsea-calc")
    def api_internet_subsea_calc(request: Request, body: Optional[InternetSubseaCalcBody] = Body(None)):
        city_a = (body.city_a if body else None) or request.query_params.get("city_a") or "Tashkent"
        city_b = (body.city_b if body else None) or request.query_params.get("city_b") or "Frankfurt"
        return calculate_subsea_latency(city_a, city_b)

    @app.post("/api/internet/packet-journey")
    def api_internet_packet_journey(request: Request, body: Optional[InternetPacketJourneyBody] = Body(None)):
        url = (body.url if body else None) or request.query_params.get("url") or "https://www.google.com"
        client_geo = (body.client_geo if body else None) or request.query_params.get("client_geo") or "Tashkent"
        return trace_packet_journey(url, client_geo)

    @app.post("/api/internet/mini-internet")
    def api_internet_mini_internet(request: Request, body: Optional[InternetMiniInternetBody] = Body(None)):
        proj = generate_mini_internet_project()

        # Save to projects directory
        os.makedirs(PROJECTS_DIR, exist_ok=True)
        proj_path = _safe_resolve_under(PROJECTS_DIR, "mini_internet.json")
        try:
            with open(proj_path, "w", encoding="utf-8") as f:
                json.dump(proj, f, indent=2, ensure_ascii=False)
        except Exception:
            pass

        start = body.start if body else False
        if start:
            driver = getattr(request.app.state, "driver", None)
            if driver:
                try:
                    if getattr(driver, "running", False):
                        driver.stop()
                    driver.start(proj)
                except Exception:
                    pass

        return {
            "ok": True,
            "project": proj,
            "message": "Mini-Internet topologiyasi muvaffaqiyatli yuklandi",
        }

    from lab.opnet.framework.api import register as register_opnet_framework
    register_opnet_framework(app)     # statistics registry, diff, lint, matrix, effective-config, trace diff

    # ───────────── statik UI ─────────────
    if os.path.isdir(SHARED_CSS):
        app.mount("/shared", StaticFiles(directory=SHARED_CSS), name="shared")
    app.mount("/classic", StaticFiles(directory=WEB_DIR, html=True), name="classic")
    root_dir = WEB_REACT_DIR if os.path.exists(os.path.join(WEB_REACT_DIR, "index.html")) else WEB_DIR
    app.mount("/", StaticFiles(directory=root_dir, html=True), name="web")
    return app
