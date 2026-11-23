"""NetLab backend: FastAPI (REST) + WebSocket (hodisalar, terminallar) + statik UI.

    python3 -m lab.netlab --driver demo           # Mininet'siz
    sudo python3 -m lab.netlab --driver real      # Mininet/OVS/FRR/BMv2

Xavfsizlik: real driver qurilmalarga root terminal beradi. Shuning uchun server
standart holatda faqat 127.0.0.1 da tinglaydi; boshqa manzilda ishga
tushirilsa token majburiy (cookie orqali tekshiriladi).
"""

import asyncio
from contextlib import asynccontextmanager, nullcontext
import glob
import json
import os
import re
import secrets
import time
from typing import Any, Dict, Optional

from fastapi import Body, FastAPI, HTTPException, Request, WebSocket, WebSocketDisconnect
from fastapi.responses import HTMLResponse, JSONResponse, RedirectResponse, Response
from fastapi.staticfiles import StaticFiles

from lab.drivers.base import DriverError, EventBus, p4_compile_standalone, p4_pipeline_from_json
from lab.engines.run_queue import QueuedRunManager as RunManager
from lab.web_security import same_origin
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
PROJ_NAME_RE = re.compile(r"^[A-Za-z0-9_\-]{1,40}$")
COOKIE = "netlab_token"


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
        for path in sorted(glob.glob(os.path.join(TEMPLATES_DIR, kind, ext))):
            with open(path) as f:
                out[kind][os.path.splitext(os.path.basename(path))[0]] = f.read()
    return out


def create_app(driver_name="demo", token=None):
    bus = EventBus()
    if driver_name == "real":
        from lab.drivers.mininet_driver import MininetDriver
        driver = MininetDriver(bus)
    else:
        from lab.drivers.demo_driver import DemoDriver
        driver = DemoDriver(bus)

    runs = RunManager(bus, driver)
    from lab.chaos import ChaosManager
    chaos_manager = ChaosManager(driver, bus)
    os.makedirs(PROJECTS_DIR, exist_ok=True)

    @asynccontextmanager
    async def lifespan(_app: FastAPI):
        bus.bind_loop(asyncio.get_running_loop())
        yield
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
    app.include_router(cli_router)

    # ───────────── token himoyasi ─────────────
    def _authorized(cookies, query):
        if not app.state.token:
            return True
        t = cookies.get(COOKIE) or query.get("token")
        return bool(t) and secrets.compare_digest(t, app.state.token)

    @app.middleware("http")
    async def _auth(request: Request, call_next):
        if request.method not in ("GET", "HEAD", "OPTIONS") and not same_origin(request.headers.get("origin"), request.url):
            return JSONResponse({"error": "Origin denied"}, status_code=403)
        if not app.state.token:
            return await call_next(request)
        q = request.query_params
        if q.get("token") and secrets.compare_digest(q.get("token"), app.state.token):
            resp = RedirectResponse(url=request.url.path) if request.url.path == "/" else await call_next(request)
            resp.set_cookie(COOKIE, app.state.token, httponly=True, samesite="strict", secure=request.url.scheme == "https")
            return resp
        if not _authorized(request.cookies, q):
            return JSONResponse({"error": "token kerak: http://host:port/?token=..."}, status_code=401)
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
        if not PROJ_NAME_RE.match(name or ""):
            raise HTTPException(400, "Loyiha nomi: harf/raqam/_/- (1-40)")
        return os.path.join(EXAMPLES_DIR if examples else PROJECTS_DIR, f"{name}.json")

    @app.get("/api/projects")
    def list_projects():
        def ls(d, example):
            out = []
            for p in sorted(glob.glob(os.path.join(d, "*.json"))):
                n = os.path.splitext(os.path.basename(p))[0]
                out.append({"name": n, "example": example, "mtime": os.path.getmtime(p)})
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
    def save_project(name: str, project: dict = Body(...)):
        project["name"] = name
        errors = validate_project(project)
        path = _proj_path(name)
        tmp = path + ".tmp"
        with open(tmp, "w") as f:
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
    def validate(project: dict = Body(...)):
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
    def net_start(project: dict = Body(..., embed=True)):
        return driver.start(project)

    @app.post("/api/net/stop")
    def net_stop():
        return driver.stop()

    @app.post("/api/net/device/{name}")
    def net_add_device(name: str, project: dict = Body(..., embed=True)):
        return driver.add_device(project, name)

    @app.delete("/api/net/device/{name}")
    def net_remove_device(name: str):
        return driver.remove_device(name)

    @app.put("/api/net/device/{name}/config")
    def net_device_config(name: str, project: dict = Body(..., embed=True)):
        return driver.apply_device_config(project, name)

    @app.post("/api/net/link/{lid}")
    def net_add_link(lid: str, project: dict = Body(..., embed=True)):
        return driver.add_link(project, lid)

    @app.delete("/api/net/link/{lid}")
    def net_remove_link(lid: str):
        return driver.remove_link(lid)

    @app.patch("/api/net/link/{lid}")
    def net_update_link(lid: str, body: dict = Body(...)):
        return driver.update_link(lid, params=body.get("params"), up=body.get("up"))

    @app.get("/api/net/inspect/{name}")
    def net_inspect(name: str):
        return driver.inspect(name)

    @app.post("/api/device/{name}/port/{port}/toggle")
    @app.post("/api/net/device/{name}/port/{port}/toggle")
    def device_port_toggle(name: str, port: str, body: dict = Body(default={})):
        if hasattr(driver, "port_toggle"):
            return driver.port_toggle(name, port, up=body.get("up"))
        if not driver.project:
            raise HTTPException(400, "Tarmoq ishga tushirilmagan")
        p_num = int(str(port).lower().replace("eth", ""))
        ports = link_ports(driver.project, name)
        if p_num not in ports:
            raise HTTPException(404, f"Port {port} {name} qurilmasida topilmadi")
        lid, peer, pp = ports[p_num]
        l = driver.project["links"].get(lid)
        current_up = l.get("up") is not False if l else True
        new_up = body["up"] if "up" in body else not current_up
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
    def device_port_config(name: str, port: str, body: dict = Body(...)):
        if hasattr(driver, "port_config"):
            return driver.port_config(name, port, body)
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
            if k in body:
                current_params[k] = body[k]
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
    def device_port_hardware_post(name: str, port: str, body: dict = Body(default={})):
        if hasattr(driver, "port_hardware_config"):
            return driver.port_hardware_config(name, port, body)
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
        hw.update(body)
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
    def update_device_services(name: str, body: dict = Body(...)):
        _dev, cfg = _get_device_services_cfg(name)
        services_data = body.get("services") if "services" in body and isinstance(body.get("services"), dict) else body
        cfg["services"] = services_data
        if "role" in services_data:
            cfg["server_role"] = services_data["role"]
        driver.apply_device_config(driver.project, name)
        return {"ok": True, "device": name, "services": get_server_services(cfg)}

    @app.post("/api/device/{name}/services/preset")
    @app.post("/api/net/device/{name}/services/preset")
    @app.post("/api/device/{name}/preset")
    @app.post("/api/net/device/{name}/preset")
    def set_device_services_preset(name: str, body: dict = Body(...)):
        _dev, cfg = _get_device_services_cfg(name)
        role = body.get("role") or body.get("preset")
        if not role or str(role).lower() not in SERVER_ROLES:
            raise HTTPException(400, f"Noto'g'ri server roli: {role}. Ruxsat etilgan: {list(SERVER_ROLES.keys())}")
        apply_server_role(cfg, str(role).lower())
        driver.apply_device_config(driver.project, name)
        return {"ok": True, "device": name, "role": str(role).lower(), "services": get_server_services(cfg)}

    @app.post("/api/device/{name}/services/http/request")
    @app.post("/api/net/device/{name}/services/http/request")
    @app.post("/api/device/{name}/http/request")
    @app.post("/api/net/device/{name}/http/request")
    def device_http_request(name: str, body: dict = Body(...)):
        _dev, cfg = _get_device_services_cfg(name)
        url = body.get("url", "/")
        method = body.get("method", "GET")
        req_body = body.get("body")
        headers = body.get("headers")
        client_ip = body.get("client_ip", "127.0.0.1")
        return process_http_request(cfg, url=url, method=method, body=req_body, headers=headers, client_ip=client_ip)

    @app.post("/api/device/{name}/services/dns/query")
    @app.post("/api/net/device/{name}/services/dns/query")
    @app.post("/api/device/{name}/dns/query")
    @app.post("/api/net/device/{name}/dns/query")
    def device_dns_query(name: str, body: dict = Body(...)):
        _dev, cfg = _get_device_services_cfg(name)
        domain = body.get("domain", "")
        qtype = body.get("qtype", "A")
        client_ip = body.get("client_ip", "127.0.0.1")
        return process_dns_query(cfg, domain=domain, qtype=qtype, client_ip=client_ip)

    @app.post("/api/device/{name}/services/syslog/send")
    @app.post("/api/net/device/{name}/services/syslog/send")
    @app.post("/api/device/{name}/syslog/send")
    @app.post("/api/net/device/{name}/syslog/send")
    def device_syslog_send(name: str, body: dict = Body(...)):
        _dev, cfg = _get_device_services_cfg(name)
        source = body.get("source", "client")
        severity = body.get("severity", 6)
        facility = body.get("facility", "SYS")
        message = body.get("message", "")
        entry = log_syslog_message(cfg, source=source, severity=severity, facility=facility, message=message)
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
    def device_tftp_transfer(name: str, body: dict = Body(...)):
        _dev, cfg = _get_device_services_cfg(name)
        action = body.get("action", "GET")
        filename = body.get("filename", "")
        data = body.get("data")
        client_ip = body.get("client_ip", "127.0.0.1")
        return process_tftp_transfer(cfg, action=action, filename=filename, data=data, client_ip=client_ip)

    @app.post("/api/device/{name}/services/aaa/auth")
    @app.post("/api/net/device/{name}/services/aaa/auth")
    @app.post("/api/device/{name}/aaa/auth")
    @app.post("/api/net/device/{name}/aaa/auth")
    def device_aaa_auth(name: str, body: dict = Body(...)):
        _dev, cfg = _get_device_services_cfg(name)
        username = body.get("username", "")
        password = body.get("password", "")
        client_ip = body.get("client_ip", "127.0.0.1")
        secret = body.get("secret")
        return process_aaa_auth(cfg, username=username, password=password, client_ip=client_ip, secret=secret)

    @app.post("/api/net/capture")
    def net_capture(body: dict = Body(...)):
        driver.set_capture(body.get("on", True))
        return driver.status()

    @app.post("/api/net/ping")
    def net_ping(body: dict = Body(...)):
        src = body.get("src")
        dst = body.get("dst")
        count = int(body.get("count", 3))
        timeout = float(body.get("timeout", 2.0))
        if not src or not dst:
            raise HTTPException(400, "src va dst ko'rsatilishi shart")
        if not hasattr(driver, "ping"):
            raise HTTPException(400, "Joriy drayver ping funksiyasini qo'llab-quvvatlamaydi")
        return driver.ping(src, dst, count=count, timeout=timeout)

    @app.post("/api/net/traceroute")
    def net_traceroute(body: dict = Body(...)):
        src = body.get("src")
        dst = body.get("dst")
        if not src or not dst:
            raise HTTPException(400, "src va dst ko'rsatilishi shart")
        if not hasattr(driver, "traceroute"):
            raise HTTPException(400, "Joriy drayver traceroute funksiyasini qo'llab-quvvatlamaydi")
        return driver.traceroute(src, dst)

    # Multi-Device Cluster CLI & Broadcast Runner
    @app.post("/api/net/cluster/exec")
    def net_cluster_exec(body: dict = Body(...)):
        from lab.cluster_cli import exec_cluster_command, get_device_groups
        devices = body.get("devices")
        command = body.get("command", "")
        timeout = float(body.get("timeout", 5.0))
        group = body.get("group")
        if not devices and group:
            groups = get_device_groups(driver)
            devices = groups.get(group, [])
        return exec_cluster_command(driver, devices=devices, command=command, timeout=timeout)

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
    def net_layout_apply(body: dict = Body(...)):
        from lab.layout import apply_layout, hierarchical_layout, force_directed_layout, circular_layout
        if not isinstance(body, dict):
            raise HTTPException(400, "JSON tana kerak")
        project = body.get("project")
        if not project or not isinstance(project, dict):
            raise HTTPException(400, "'project' obyekti ko'rsatilishi shart")

        layout_type = body.get("layout_type") or body.get("type")
        coords = body.get("coords") or body.get("new_coords")
        opts = body.get("options") or {}

        if not coords and layout_type:
            lt = str(layout_type).lower().strip()
            if lt in ("hierarchical", "layered", "hierarchy", "layer"):
                direction = opts.get("direction") or body.get("direction") or "TB"
                coords = hierarchical_layout(project, direction=direction)
            elif lt in ("force", "force_directed", "force-directed", "physics", "fr"):
                iterations = int(opts.get("iterations") or body.get("iterations") or 120)
                width = int(opts.get("width") or body.get("width") or 1200)
                height = int(opts.get("height") or body.get("height") or 800)
                coords = force_directed_layout(project, iterations=iterations, width=width, height=height)
            elif lt in ("circular", "circle", "ring", "halqa"):
                radius = int(opts.get("radius") or body.get("radius") or 320)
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
    def net_layout_calculate(body: dict = Body(...)):
        from lab.layout import hierarchical_layout, force_directed_layout, circular_layout
        if not isinstance(body, dict):
            raise HTTPException(400, "JSON tana kerak")
        project = body.get("project")
        if not project or not isinstance(project, dict):
            raise HTTPException(400, "'project' obyekti ko'rsatilishi shart")

        layout_type = str(body.get("layout_type") or body.get("type") or "hierarchical").lower().strip()
        opts = body.get("options") or {}

        if layout_type in ("hierarchical", "layered", "hierarchy", "layer"):
            direction = opts.get("direction") or body.get("direction") or "TB"
            coords = hierarchical_layout(project, direction=direction)
        elif layout_type in ("force", "force_directed", "force-directed", "physics", "fr"):
            iterations = int(opts.get("iterations") or body.get("iterations") or 120)
            width = int(opts.get("width") or body.get("width") or 1200)
            height = int(opts.get("height") or body.get("height") or 800)
            coords = force_directed_layout(project, iterations=iterations, width=width, height=height)
        elif layout_type in ("circular", "circle", "ring", "halqa"):
            radius = int(opts.get("radius") or body.get("radius") or 320)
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
    def p4_compile(body: dict = Body(...)):
        """Tarmoqsiz kompilyatsiya + pipeline ko'rinishi (p4c bo'lmasa — manba tahlili)."""
        src = body.get("source", "")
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
    def p4_load(name: str, project: dict = Body(..., embed=True)):
        res = driver.p4_load(project, name)
        if res.get("ok") and res.get("json_path"):
            res["pipeline"] = p4_pipeline_from_json(res["json_path"])
        res.pop("json_path", None)
        return res

    @app.post("/api/net/p4/{name}/runtime")
    def p4_runtime(name: str, body: dict = Body(...)):
        return driver.p4_runtime(name, body.get("commands", ""))

    # SDN
    @app.post("/api/net/sdn/{cname}/restart")
    def sdn_restart(cname: str, project: dict = Body(..., embed=True)):
        return driver.controller_restart(project, cname)

    @app.get("/api/net/sdn/{cname}/log")
    def sdn_log(cname: str):
        return {"log": driver.controller_log(cname)}

    @app.post("/api/net/sdn/probe")
    def sdn_probe(body: dict = Body(...)):
        """Test TCP connection to an OpenFlow controller (IP:Port) with latency measurement."""
        import socket
        import time
        ip = str(body.get("ip") or "127.0.0.1").strip()
        port = int(body.get("port") or 6653)
        timeout = float(body.get("timeout") or 2.0)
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
    def sdn_validate_code(body: dict = Body(...)):
        """Validate Python syntax for Ryu/POX controller scripts."""
        import ast
        code = str(body.get("code") or "")
        try:
            ast.parse(code)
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
    def routing_solve_lpm(body: dict = Body(...)):
        from lab.routing_lpm import get_device_routes, solve_lpm
        target_ip = body.get("target_ip")
        if not target_ip:
            raise HTTPException(400, "target_ip kiritilishi shart")
        routes = body.get("routes")
        dev = body.get("device")
        if routes is None and dev:
            proj = getattr(driver, "project", None)
            routes = get_device_routes(proj, driver, dev)
        elif routes is None:
            routes = []
        return solve_lpm(routes, target_ip)

    @app.post("/api/fabric/ecmp/hash")
    def fabric_ecmp_hash(body: dict = Body(...)):
        from lab.fabric import hash_5tuple
        return hash_5tuple(
            src_ip=body.get("src_ip", "10.0.0.1"),
            dst_ip=body.get("dst_ip", "10.0.0.2"),
            proto=body.get("proto", "tcp"),
            src_port=int(body.get("src_port", 0)),
            dst_port=int(body.get("dst_port", 0)),
            num_paths=int(body.get("num_paths", 1)),
            seed=int(body.get("seed", 0)),
            symmetric=bool(body.get("symmetric", False)),
        )

    @app.post("/api/fabric/validate")
    def fabric_validate(body: dict = Body(...)):
        from lab.fabric import validate_spine_leaf_fabric
        spec = body.get("spec") or body
        return validate_spine_leaf_fabric(spec)

    # ───────────── Subnet & VLSM Addressing Studio (IPAM) ─────────────
    @app.post("/api/ipam/vlsm/calculate")
    def ipam_vlsm_calculate(body: dict = Body(...)):
        from lab.ipam import calculate_vlsm
        root_cidr = body.get("root_cidr")
        if not root_cidr:
            raise HTTPException(400, "root_cidr ko'rsatilishi shart (masalan '10.0.0.0/16')")
        subnets_spec = body.get("subnets") or body.get("subnets_spec") or []
        try:
            return calculate_vlsm(root_cidr, subnets_spec)
        except ValueError as exc:
            raise HTTPException(400, str(exc))

    @app.post("/api/ipam/vlsm/apply")
    def ipam_vlsm_apply(body: dict = Body(...)):
        from lab.ipam import apply_ip_plan
        allocations = body.get("allocations") or body.get("plan") or body.get("subnets")
        if not allocations:
            raise HTTPException(400, "allocations yoki plan kiritilishi shart")
        project = body.get("project")
        if project is None:
            project = getattr(driver, "project", None)
        if not project:
            raise HTTPException(400, "Loyiha (project) topilmadi")
        return apply_ip_plan(project, allocations)

    @app.post("/api/ipam/export/cisco")
    def ipam_export_cisco(body: dict = Body(...)):
        from lab.ipam import export_cisco_ios
        allocations = body.get("allocations") or body.get("plan") or body.get("subnets") or body
        return {"config": export_cisco_ios(allocations)}

    @app.post("/api/ipam/export/csv")
    def ipam_export_csv(body: dict = Body(...)):
        from lab.ipam import export_csv
        allocations = body.get("allocations") or body.get("plan") or body.get("subnets") or body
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
    def scenario_validate(body: dict = Body(...)):
        project = body.get("project")
        errors = validate_project(project)
        if not errors:
            from lab.project_shape import project_for_execution
            errors = validate_scenario(project_for_execution(project), body.get("scenario"))
        return {"errors": errors}

    @app.post("/api/traffic/import")
    def traffic_import(body: dict = Body(...)):
        from lab.traffic import import_matrix
        return import_matrix(body.get("project"), body)

    @app.post("/api/scenario/preflight")
    def scenario_preflight(body: dict = Body(...)):
        return runs.preflight(body.get("project"), body.get("scenario"), body.get("engine", "analytic"))

    @app.post("/api/runs")
    def run_start(body: dict = Body(...)):
        return runs.start(body.get("project") or {}, body.get("scenario"), body.get("engine", "analytic"))

    @app.post("/api/runs/{project}/{run_id}/cancel")
    def run_cancel(project: str, run_id: str):
        try:
            return runs.cancel(project, run_id)
        except FileNotFoundError:
            raise HTTPException(404, "run not found")

    @app.post("/api/studies")
    def study_start(body: dict = Body(...)):
        return runs.start_study(body.get("project") or {}, body.get("scenario"), body.get("engine", "analytic"),
                                body.get("param") or {}, body.get("values") or [],
                                body.get("param2") or None, body.get("values2") or None)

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
    def experiment_start(body: dict = Body(...)):
        return runs.start_experiment(body.get("project") or {}, body.get("scenario"), body.get("engine", "analytic"),
                                     body.get("repetitions", 10), body.get("seed", 1))

    @app.post("/api/campaigns/preview")
    def campaign_preview(body: dict = Body(...)):
        return runs.campaigns.preview(body)

    @app.post("/api/campaigns")
    def campaign_start(body: dict = Body(...)):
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
        return _html(campaign_report(report), f"{cid}.html")

    @app.get("/api/campaigns/{project}/{cid}/export.zip")
    def campaign_zip(project: str, cid: str):
        from lab.campaign_report import campaign_bundle
        plan, report, cohorts = _campaign_call(runs.campaigns.analysis, project, cid)
        return Response(campaign_bundle(plan, report, cohorts), media_type="application/zip",
                        headers={"Content-Disposition": f'attachment; filename="{cid}.zip"'})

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
        baseline = _experiment_runs(body.get("project"), body.get("baseline_id"))
        candidate = _experiment_runs(body.get("project"), body.get("candidate_id"))
        result = compare(baseline, candidate, start_s=body.get("start_s"), end_s=body.get("end_s"))
        return baseline, candidate, result

    @app.post("/api/experiments/compare")
    def experiment_compare(body: dict = Body(...)):
        return _comparison(body)[2]

    @app.post("/api/experiments/compare/report.html")
    def experiment_compare_html(body: dict = Body(...)):
        from lab.experiment_comparison_report import comparison_report
        return _html(comparison_report(_comparison(body)[2]), "experiment-comparison.html")

    @app.post("/api/experiments/compare/export.zip")
    def experiment_compare_zip(body: dict = Body(...)):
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
        return _html(experiment_report(_experiment(project, experiment_id, start_s, end_s)[1]), f"{experiment_id}.html")

    @app.get("/api/experiments/{project}/{experiment_id}/export.zip")
    def experiment_zip(project: str, experiment_id: str, start_s: float | None = None, end_s: float | None = None):
        from lab.report import experiment_bundle
        rs, summary = _experiment(project, experiment_id, start_s, end_s)
        return Response(experiment_bundle(rs, summary), media_type="application/zip",
                        headers={"Content-Disposition": f'attachment; filename="{experiment_id}.zip"'})

    @app.post("/api/topogen")
    def topogen(body: dict = Body(...)):
        """Topologiya generatori (ring | star | tree | campus) -> loyiha JSON (saqlanmaydi)."""
        from lab.topogen import generate
        p = generate(body.get("kind"), **_topology_options(body))
        errs = validate_project(p)
        if errs:
            raise ValueError("; ".join(errs[:5]))
        return p

    @app.post("/api/topogen/plan")
    def topogen_plan(body: dict = Body(...)):
        """Count nodes, links and applications without allocating a topology."""
        from lab.topogen import plan
        return plan(body.get("kind"), **_topology_options(body))

    @app.post("/api/analysis/survivability")
    def survivability(body: dict = Body(...)):
        """Nosozliklar ta'siri (N-1; order=2 — N-2 juftliklar; srlg — umumiy xavf guruhlari) + sig'im
        rejasi — analitik model, sinxron (N-1 bir necha soniya, N-2 o'nlab soniyagacha)."""
        from lab.survivability import analyze
        project = body.get("project") or {}
        errs = validate_project(project)
        if errs:
            raise ValueError("; ".join(errs[:5]))
        sc = body.get("scenario")
        sc_obj = (project.get("scenarios") or {}).get(sc) if isinstance(sc, str) else sc
        if not sc_obj:
            raise ValueError(f"ssenariy '{sc}' yo'q")
        errs = validate_scenario(project, sc_obj)
        if errs:
            raise ValueError("; ".join(errs[:5]))
        targets = body.get("targets", "both")
        if targets not in ("links", "devices", "both"):
            raise ValueError("targets: links | devices | both")
        try:
            order = int(body.get("order") or 1)
            max_cases = int(body.get("max_cases") or 2000)
        except (TypeError, ValueError):
            raise ValueError("order / max_cases butun son bo'lsin")
        if order not in (1, 2) or not 1 <= max_cases <= 20000:
            raise ValueError("order: 1 | 2; max_cases 1..20000")
        rep = analyze(project, sc_obj, targets, include_hosts=bool(body.get("include_hosts")),
                      order=order, srlg=body.get("srlg"), max_cases=max_cases,
                      exclude_access=bool(body.get("exclude_access")))
        rep["scenario"] = sc if isinstance(sc, str) else rep.get("scenario")
        return rep

    @app.post("/api/analysis/survivability/report")
    def survivability_report_html(body: dict = Body(...)):
        from lab.report import survivability_report
        return _html(survivability_report(survivability(body)), "survivability.html")

    @app.post("/api/analysis/sla")
    def analyze_sla(body: dict = Body(...)):
        """SLA (Service Level Agreement) muvofiqlik tahlili."""
        from lab.apps import evaluate_sla

        run_obj = body.get("run")
        if run_obj is None:
            project = body.get("project")
            run_id = body.get("run_id")
            if not project or not run_id:
                raise HTTPException(400, "project va run_id yoki run obyekti berilishi kerak")
            try:
                run_obj = runs.get(project, run_id)
            except FileNotFoundError:
                raise HTTPException(404, "natija topilmadi")

        if not isinstance(run_obj, dict):
            raise HTTPException(400, "run obyekti noto'g'ri formatda")

        sla_spec = body.get("sla") or body.get("sla_spec") or body.get("spec") or body.get("rules")
        if sla_spec is None:
            candidate_keys = {"min_throughput_bps", "min_throughput", "max_delay_ms", "max_delay",
                              "max_jitter_ms", "max_jitter", "max_loss_pct", "max_loss", "min_mos",
                              "target_compliance_pct"}
            if any(k in body for k in candidate_keys):
                sla_spec = {k: body[k] for k in candidate_keys if k in body}
            else:
                sla_spec = {}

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
    def run_label(project: str, run_id: str, body: dict = Body(...)):
        return runs.update_label(project, run_id, body.get("label", ""))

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
        return HTMLResponse(doc, headers={"Content-Disposition": f'inline; filename="{fname}"'})

    @app.get("/api/runs/{project}/{run_id}/report.html")
    def run_report_html(project: str, run_id: str):
        from lab.report import run_report
        return _html(run_report(_run_or_404(project, run_id)), f"{run_id}.html")

    @app.get("/api/runs/{project}/{id}/report.tex")
    def run_report_tex(project: str, id: str):
        from lab.report_latex import generate_run_latex
        return Response(generate_run_latex(_run_or_404(project, id)), media_type="application/x-tex",
                        headers={"Content-Disposition": f'attachment; filename="{id}.tex"'})

    @app.get("/api/runs/{project}/{run_id}/report.tex", include_in_schema=False)
    def run_report_tex_alias(project: str, run_id: str):
        from lab.report_latex import generate_run_latex
        return Response(generate_run_latex(_run_or_404(project, run_id)), media_type="application/x-tex",
                        headers={"Content-Disposition": f'attachment; filename="{run_id}.tex"'})

    @app.get("/api/runs/{project}/{run_id}/window")
    def run_window(project: str, run_id: str, start_s: float | None = None, end_s: float | None = None):
        from lab.analysis_windows import analyze
        return analyze(_run_or_404(project, run_id), start_s, end_s)

    @app.get("/api/runs/{project}/{run_id}/export.zip")
    def run_export_zip(project: str, run_id: str):
        from lab.report import csv_bundle
        data = csv_bundle(_run_or_404(project, run_id))
        return Response(data, media_type="application/zip",
                        headers={"Content-Disposition": f'attachment; filename="{run_id}.zip"'})

    @app.post("/api/reports/compare")
    def report_compare(body: dict = Body(...)):
        from lab.report import compare_report
        project, ids = body.get("project"), body.get("run_ids") or []
        if not isinstance(ids, list) or not (1 <= len(ids) <= 20):
            raise ValueError("run_ids: 1..20 ta natija")
        return _html(compare_report([_run_or_404(project, rid) for rid in ids]), "solishtirish.html")

    @app.post("/api/reports/latex")
    def report_latex(body: dict = Body(...)):
        from lab.report_latex import generate_run_latex, generate_comparison_latex
        if not isinstance(body, dict):
            raise ValueError("so'rov tanasi lug'at bo'lishi kerak")

        # Direct run payload
        if "run" in body and isinstance(body["run"], dict):
            run = body["run"]
            fname = f"{run.get('run_id', 'report')}.tex"
            return Response(generate_run_latex(run), media_type="application/x-tex",
                            headers={"Content-Disposition": f'attachment; filename="{fname}"'})

        # Direct runs array
        if "runs" in body and isinstance(body["runs"], list):
            target_runs = body["runs"]
            if not target_runs:
                raise ValueError("runs: kamida bitta natija kerak")
            if len(target_runs) == 1:
                return Response(generate_run_latex(target_runs[0]), media_type="application/x-tex",
                                headers={"Content-Disposition": f'attachment; filename="{target_runs[0].get("run_id", "report")}.tex"'})
            return Response(generate_comparison_latex(target_runs), media_type="application/x-tex",
                            headers={"Content-Disposition": 'attachment; filename="solishtirish.tex"'})

        # Project and run_ids or run_id or id
        project = body.get("project")
        ids = body.get("run_ids")
        if ids is None and "run_id" in body:
            ids = [body["run_id"]]
        if ids is None and "id" in body:
            ids = [body["id"]]
        if not isinstance(ids, list) or not (1 <= len(ids) <= 20):
            raise ValueError("run_ids: 1..20 ta natija")

        target_runs = [_run_or_404(project, rid) for rid in ids]
        if len(target_runs) == 1:
            doc = generate_run_latex(target_runs[0])
            fname = f"{ids[0]}.tex"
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
        return _html(study_report(rs, state), f"{study_id}.html")

    # ───────────── Telemetriya: L4 Observatory ─────────────
    @app.get("/api/telemetry/streams")
    @app.get("/api/telemetry/l4/streams")
    def telemetry_streams():
        from lab.telemetry import telemetry_manager
        return {"streams": telemetry_manager.get_active_streams()}

    @app.get("/api/telemetry/stream/{stream_id:path}")
    @app.get("/api/telemetry/l4/streams/{stream_id:path}")
    def telemetry_stream_detail(stream_id: str):
        from urllib.parse import unquote
        from lab.telemetry import telemetry_manager
        detail = telemetry_manager.get_stream_detail(stream_id)
        if not detail and ("%" in stream_id or "+" in stream_id):
            detail = telemetry_manager.get_stream_detail(unquote(stream_id))
        if not detail:
            raise HTTPException(404, f"Oqim '{stream_id}' topilmadi")
        return detail

    @app.get("/api/telemetry/stats")
    @app.get("/api/telemetry/l4/stats")
    def telemetry_stats():
        from lab.telemetry import telemetry_manager
        return telemetry_manager.get_global_stats()

    @app.get("/api/telemetry/drops")
    @app.get("/api/telemetry/l4/drops")
    def telemetry_drops(limit: int = 50):
        from lab.telemetry import telemetry_manager
        safe_limit = max(1, min(int(limit), 1000))
        return {"drops": telemetry_manager.get_recent_drops(limit=safe_limit)}

    @app.get("/api/telemetry/queues")
    @app.get("/api/telemetry/l4/queues")
    def telemetry_queues(dev: Optional[str] = None, bloat_only: bool = False):
        from lab.telemetry import telemetry_manager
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
        from lab.telemetry import telemetry_manager
        return telemetry_manager.get_bufferbloat_report()

    @app.get("/api/telemetry/queue/{dev:path}")
    @app.get("/api/telemetry/l4/queues/{dev:path}")
    def telemetry_queue_detail(dev: str):
        from lab.telemetry import telemetry_manager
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
        from lab.telemetry import telemetry_manager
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
    def telemetry_dissect(body: dict):
        from lab.telemetry import telemetry_manager
        if not isinstance(body, dict):
            raise HTTPException(400, "JSON body lug'at (dict) bo'lishi kerak")
        raw_hex = body.get("hex")
        raw_b64 = body.get("base64")
        if raw_hex is not None:
            clean_hex = str(raw_hex).strip()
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
            clean_b64 = str(raw_b64).strip()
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
    def pdu_inspect(body: dict):
        from lab.telemetry import telemetry_manager
        if not isinstance(body, dict):
            body = {}
        pkt = body.get("packet") if isinstance(body.get("packet"), dict) else body
        device = str(body.get("device") or "Router")
        dev_type = str(body.get("device_type") or "router")
        return telemetry_manager.inspect_pdu(pkt, device_name=device, device_type=dev_type)

    # ───────────── OPNET Workloads & SLA & LaTeX Hisobot ─────────────
    @app.get("/api/telemetry/l4/workloads/voip")
    def telemetry_workload_voip(
        delay_ms: float = 30.0,
        jitter_ms: float = 2.0,
        loss_pct: float = 0.0,
        codec: str = "G.711",
    ):
        from lab.telemetry import telemetry_manager
        return telemetry_manager.evaluate_voip_call(
            delay_ms=delay_ms, jitter_ms=jitter_ms, loss_pct=loss_pct, codec=codec
        )

    @app.get("/api/telemetry/l4/workloads/video")
    def telemetry_workload_video():
        from lab.telemetry import telemetry_manager
        return telemetry_manager.get_video_streaming_stats()

    @app.get("/api/telemetry/l4/sla")
    def telemetry_sla():
        from lab.telemetry import telemetry_manager
        return telemetry_manager.get_sla_report()

    @app.get("/api/telemetry/l4/report/latex")
    def telemetry_latex_report(title: str = "NetLab Research Evaluation Report"):
        from lab.telemetry import telemetry_manager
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
        from lab.telemetry import telemetry_manager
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
        from lab.telemetry import telemetry_manager
        return telemetry_manager.compare_queuing(
            qdisc_a=qdisc_a,
            qdisc_b=qdisc_b,
            link_bps=link_mbps * 1e6,
            load_pct=load_pct,
        )

    @app.post("/api/telemetry/l4/compare/streams")
    def telemetry_compare_streams(body: dict = Body(...)):
        from lab.telemetry import telemetry_manager
        stream_a = str(body.get("stream_a") or "")
        stream_b = str(body.get("stream_b") or "")
        label_a = str(body.get("label_a") or "Oqim A")
        label_b = str(body.get("label_b") or "Oqim B")
        return telemetry_manager.compare_streams(stream_a, stream_b, label_a=label_a, label_b=label_b)

    @app.post("/api/telemetry/simulate")
    def telemetry_simulate(body: dict):
        from lab.telemetry import telemetry_manager, TCPInfoCollector
        if not isinstance(body, dict):
            body = {}
        src_ip = str(body.get("src_ip") or "10.0.1.10")
        try:
            src_port = int(body.get("src_port") or 45678)
        except (ValueError, TypeError):
            src_port = 45678
        dst_ip = str(body.get("dst_ip") or "10.0.2.20")
        try:
            dst_port = int(body.get("dst_port") or 80)
        except (ValueError, TypeError):
            dst_port = 80
        try:
            steps = max(1, min(int(body.get("steps") or 10), 200))
        except (ValueError, TypeError):
            steps = 10
        has_loss = bool(body.get("has_loss", False))
        algo = str(body.get("algo") or "cubic")

        for step in range(steps):
            is_loss = has_loss and (step == steps // 2 or (steps > 7 and step == 7))
            sample = TCPInfoCollector.simulate_sample(
                src_ip, src_port, dst_ip, dst_port, step, has_loss=is_loss, algo=algo
            )
            telemetry_manager.ingest_tcp_sample(sample)
            if getattr(telemetry_manager, "queue_tracker", None):
                try:
                    telemetry_manager.queue_tracker.simulate_step(float(step))
                except Exception:
                    pass
        return {"ok": True, "stream_id": f"{src_ip}:{src_port}->{dst_ip}:{dst_port}", "steps": steps}

    @app.get("/api/telemetry/pcap/download")
    def telemetry_pcap_download(stream_id: Optional[str] = None, limit: int = 500):
        from lab.telemetry.pcap_exporter import export_packets_to_pcap
        from lab.telemetry import telemetry_manager

        packets = []
        if stream_id:
            detail = telemetry_manager.get_stream_detail(stream_id)
            if detail and "samples" in detail:
                for s in detail["samples"][-limit:]:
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
            with getattr(telemetry_manager, "_lock", None) or nullcontext():
                for sid, sh in getattr(telemetry_manager, "_streams", {}).items():
                    for s in list(getattr(sh, "samples", []))[-50:]:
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

        if not packets:
            packets = [
                {
                    "src_ip": "10.0.1.10",
                    "dst_ip": "10.0.2.20",
                    "sport": 54321,
                    "dport": 80,
                    "proto": "TCP",
                    "seq": 1000,
                    "ack": 2000,
                    "payload": b"GET / HTTP/1.1\r\nHost: netlab.local\r\n\r\n",
                }
            ]

        pcap_data = export_packets_to_pcap(packets)
        return Response(
            content=pcap_data,
            media_type="application/vnd.tcpdump.pcap",
            headers={"Content-Disposition": 'attachment; filename="netlab_capture.pcap"'},
        )

    @app.post("/api/telemetry/pcap/export")
    def telemetry_pcap_export(body: dict = Body(...)):
        from lab.telemetry.pcap_exporter import export_packets_to_pcap
        if not isinstance(body, dict):
            raise HTTPException(400, "JSON body required")
        packets = body.get("packets", [])
        if not packets and "packet" in body:
            packets = [body["packet"]]
        if not packets:
            packets = [body]
        pcap_data = export_packets_to_pcap(packets)
        filename = str(body.get("filename") or "netlab_export.pcap")
        if not filename.endswith(".pcap"):
            filename += ".pcap"
        return Response(
            content=pcap_data,
            media_type="application/vnd.tcpdump.pcap",
            headers={"Content-Disposition": f'attachment; filename="{filename}"'},
        )

    @app.get("/metrics")
    @app.get("/api/telemetry/metrics")
    def telemetry_prometheus_metrics():
        from lab.telemetry.prometheus_exporter import generate_metrics
        proj = driver.project if getattr(driver, "project", None) else {}
        metrics_text = generate_metrics(proj, driver=driver)
        return Response(content=metrics_text, media_type="text/plain; version=0.0.4; charset=utf-8")

    @app.get("/api/telemetry/pcap/link/{lid}")
    def telemetry_link_pcap_download(lid: str):
        from lab.pcap_exporter import export_link_pcap
        proj = driver.project if getattr(driver, "project", None) else {}
        pcap_data = export_link_pcap(proj, driver=driver, lid=lid)
        return Response(
            content=pcap_data,
            media_type="application/vnd.tcpdump.pcap",
            headers={"Content-Disposition": f'attachment; filename="link_{lid}.pcap"'},
        )

    @app.get("/api/automation/ansible")
    @app.get("/api/projects/{name}/export/ansible.zip")
    def export_project_ansible(name: Optional[str] = None):
        from lab.automation.ansible_exporter import generate_ansible_bundle
        if name:
            try:
                proj = get_project(name, example=False)
            except Exception:
                try:
                    proj = get_project(name, example=True)
                except Exception:
                    proj = empty_project(name)
        else:
            proj = getattr(driver, "project", None) or empty_project("untitled")
        bundle = generate_ansible_bundle(proj)
        pname = proj.get("name", name or "netlab")
        return Response(
            content=bundle,
            media_type="application/zip",
            headers={"Content-Disposition": f'attachment; filename="{pname}_ansible.zip"'},
        )

    @app.get("/api/automation/terraform")
    @app.get("/api/projects/{name}/export/terraform.tf")
    def export_project_terraform(name: Optional[str] = None):
        from lab.automation.terraform_exporter import generate_terraform_hcl
        if name:
            try:
                proj = get_project(name, example=False)
            except Exception:
                try:
                    proj = get_project(name, example=True)
                except Exception:
                    proj = empty_project(name)
        else:
            proj = getattr(driver, "project", None) or empty_project("untitled")
        hcl = generate_terraform_hcl(proj)
        pname = proj.get("name", name or "netlab")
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
        if mode == "system" and os.path.exists("/proc/net/nf_conntrack"):
            try:
                with open("/proc/net/nf_conntrack", "r") as f:
                    entries = conntrack_engine.parse_proc_conntrack(f.read())
                    return {
                        "connections": [e.to_dict() for e in entries[:limit]],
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

        connections = conntrack_engine.get_active_connections(filters)[:limit]
        return {
            "connections": connections,
            "summary": conntrack_engine.get_summary_stats(),
            "source": "engine",
        }

    @app.post("/api/security/attack/simulate")
    def security_attack_simulate(body: dict = Body(...)):
        from lab.security import attack_simulator
        if not isinstance(body, dict):
            raise HTTPException(400, "JSON tana kerak")
        attack_type = str(body.get("attack_type") or "").strip()
        if not attack_type:
            raise HTTPException(400, "'attack_type' ko'rsatilishi shart (syn_flood, udp_reflection, slowloris, arp_spoof)")
        try:
            result = attack_simulator.simulate(attack_type, body)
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

    @app.post("/api/security/firewall/rules")
    def security_firewall_rules(body: dict = Body(...)):
        from lab.security import conntrack_engine
        if not isinstance(body, dict):
            raise HTTPException(400, "JSON tana kerak")
        action = str(body.get("action", "evaluate")).lower()

        if action == "evaluate":
            packet = body.get("packet")
            if not packet or not isinstance(packet, dict):
                raise HTTPException(400, "'packet' obyekti berilishi shart")
            rules = body.get("rules") or []
            if not isinstance(rules, list):
                raise HTTPException(400, "'rules' massiv bo'lishi kerak")
            default_policy = str(body.get("default_policy", "drop"))
            eval_result = conntrack_engine.evaluate_stateful_firewall(
                packet, rules, default_policy=default_policy
            )
            return {"ok": True, "evaluation": eval_result}

        elif action in ("validate", "add"):
            rules = body.get("rules") or []
            if not isinstance(rules, list):
                raise HTTPException(400, "'rules' ro'yxat bo'lishi kerak")
            valid_rules = []
            errors = []
            for idx, r in enumerate(rules):
                if not isinstance(r, dict):
                    errors.append(f"Qoida #{idx+1} lug'at bo'lishi kerak")
                    continue
                valid_rules.append(r)
            return {"ok": len(errors) == 0, "rules_count": len(valid_rules), "errors": errors, "rules": valid_rules}

        elif action == "generate":
            from lab.security.firewall_generator import FirewallGenerator
            syntax = str(body.get("syntax", "both")).lower()
            generator = FirewallGenerator(
                default_input=body.get("default_input", "drop"),
                default_forward=body.get("default_forward", "drop"),
                default_output=body.get("default_output", "accept"),
            )
            for r in body.get("rules") or []:
                generator.add_rule(r)
            for pf in body.get("port_forwards") or []:
                generator.add_port_forward(**pf)
            for nr in body.get("nat_rules") or []:
                generator.add_nat(**nr)
            return {
                "ok": True,
                "iptables": generator.generate_iptables() if syntax in ("both", "iptables") else None,
                "nftables": generator.generate_nftables() if syntax in ("both", "nftables") else None,
            }

        else:
            raise HTTPException(400, f"Noma'lum amal '{action}'. Ruxsat etilgan: 'evaluate', 'validate', 'add', 'generate'")

    @app.post("/api/security/firewall/generate")
    def security_firewall_generate(body: dict = Body(...)):
        from lab.security.firewall_generator import FirewallGenerator
        if not isinstance(body, dict):
            raise HTTPException(400, "JSON tana kerak")
        dmz_preset = body.get("dmz_preset")
        if dmz_preset:
            lan = str(body.get("lan_subnet", "10.0.1.0/24"))
            dmz = str(body.get("dmz_subnet", "10.0.2.0/24"))
            wan_if = str(body.get("wan_if", "eth0"))
            wan_ip = body.get("wan_ip", "203.0.113.1")
            generator = FirewallGenerator.create_dmz_preset(
                lan_subnet=lan, dmz_subnet=dmz, wan_if=wan_if, wan_ip=wan_ip,
                published_services=body.get("published_services"),
            )
        else:
            generator = FirewallGenerator(
                default_input=body.get("default_input", "drop"),
                default_forward=body.get("default_forward", "drop"),
                default_output=body.get("default_output", "accept"),
            )
            for r in body.get("rules") or []:
                generator.add_rule(r)
            for pf in body.get("port_forwards") or []:
                generator.add_port_forward(**pf)
            for nr in body.get("nat_rules") or []:
                generator.add_nat(**nr)

        syntax = str(body.get("syntax", "both")).lower()
        return {
            "ok": True,
            "iptables": generator.generate_iptables() if syntax in ("both", "iptables") else None,
            "nftables": generator.generate_nftables() if syntax in ("both", "nftables") else None,
        }

    @app.get("/api/security/ids/rules")
    def security_ids_rules():
        from lab.security import ids_engine
        return {
            "ok": True,
            "rules": ids_engine.get_rules(),
            "count": len(ids_engine.rules),
        }

    @app.post("/api/security/ids/match")
    def security_ids_match(body: dict = Body(...)):
        from lab.security import ids_engine
        if not isinstance(body, dict):
            raise HTTPException(400, "JSON tana kerak")
        pkt = body.get("packet")
        if not pkt or not isinstance(pkt, dict):
            raise HTTPException(400, "'packet' lug'ati talab qilinadi")
        payload = body.get("payload")
        alerts = ids_engine.match_packet(pkt, payload=payload)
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
    def p4_int_simulate(body: dict = Body(...)):
        from lab.telemetry.int_collector import int_simulator
        if not isinstance(body, dict):
            raise HTTPException(400, "JSON tana kerak")
        path = body.get("path") or ["s1", "s2", "s3"]
        if not isinstance(path, list) or len(path) == 0:
            raise HTTPException(400, "'path' massiv bo'lishi va kamida 1 ta switchni o'z ichiga olishi shart")
        flow_id = str(body.get("flow_id", "flow-p4-tcp"))
        base_lat = float(body.get("base_hop_latency_us", 12.0))
        burst_sw = body.get("burst_switch")
        burst_pkts = int(body.get("burst_size_pkts", 0))
        load_pct = float(body.get("traffic_load_pct", 30.0))

        header, report = int_simulator.simulate_path(
            path=path,
            flow_id=flow_id,
            base_hop_latency_us=base_lat,
            burst_switch=burst_sw,
            burst_size_pkts=burst_pkts,
            traffic_load_pct=load_pct,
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
    def p4_int_decode(body: dict = Body(...)):
        from lab.telemetry.int_collector import INTHeader
        if not isinstance(body, dict):
            raise HTTPException(400, "JSON tana kerak")
        hex_data = body.get("hex")
        if not hex_data:
            raise HTTPException(400, "'hex' qatori berilishi kerak")
        try:
            raw = bytes.fromhex(hex_data.replace(" ", "").replace("0x", ""))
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
    def overlay_sdwan_steer(body: dict = Body(...)):
        from lab.overlay import TrafficClass, sdwan_router
        if not isinstance(body, dict):
            raise HTTPException(400, "JSON tana kerak")
        app_class_str = str(body.get("app_class", "voip")).lower()
        try:
            app_class = TrafficClass(app_class_str)
        except ValueError:
            raise HTTPException(400, f"Noto'g'ri app_class '{app_class_str}'. Ruxsat etilgan: {[c.value for c in TrafficClass]}")
        return sdwan_router.select_path(app_class)

    @app.post("/api/overlay/sdwan/impair")
    def overlay_sdwan_impair(body: dict = Body(...)):
        from lab.overlay import sdwan_router
        if not isinstance(body, dict):
            raise HTTPException(400, "JSON tana kerak")
        tunnel_id = body.get("tunnel_id")
        if not tunnel_id:
            raise HTTPException(400, "'tunnel_id' ko'rsatilishi shart")
        add_lat = float(body.get("add_latency_ms", 0.0))
        add_loss = float(body.get("add_loss_pct", 0.0))
        set_status = body.get("set_status")
        try:
            return sdwan_router.inject_tunnel_impairment(
                tunnel_id=tunnel_id,
                add_latency_ms=add_lat,
                add_loss_pct=add_loss,
                set_status=set_status,
            )
        except ValueError as e:
            raise HTTPException(404, str(e))

    @app.get("/api/overlay/vxlan/status")
    def overlay_vxlan_status():
        from lab.overlay import vxlan_engine
        return vxlan_engine.get_summary()

    @app.post("/api/overlay/vxlan/encap")
    def overlay_vxlan_encap(body: dict = Body(...)):
        from lab.overlay import vxlan_engine
        if not isinstance(body, dict):
            raise HTTPException(400, "JSON tana kerak")
        vni = int(body.get("vni", 10010))
        src_mac = str(body.get("src_mac", "00:aa:bb:11:22:33"))
        dst_mac = str(body.get("dst_mac", "00:aa:bb:44:55:66"))
        src_vtep = str(body.get("src_vtep_ip", "198.51.100.1"))
        return vxlan_engine.encapsulate_packet(
            vni=vni,
            src_mac=src_mac,
            dst_mac=dst_mac,
            src_vtep_ip=src_vtep,
            payload_bytes=b"VXLAN_INNER_PAYLOAD",
        )

    @app.get("/api/overlay/wireguard/status")
    def overlay_wireguard_status():
        from lab.overlay import wireguard_engine
        return wireguard_engine.get_status()

    @app.post("/api/overlay/wireguard/handshake")
    def overlay_wireguard_handshake(body: dict = Body(...)):
        from lab.overlay import wireguard_engine
        if not isinstance(body, dict):
            raise HTTPException(400, "JSON tana kerak")
        public_key = body.get("public_key")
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
    def overlay_vxlan_configure(body: dict = Body(...)):
        from lab.overlay import vxlan_engine, VXLAN_UDP_PORT
        if not isinstance(body, dict):
            raise HTTPException(400, "JSON tana kerak")
        vni = int(body.get("vni", 100))
        src_vtep = str(body.get("src_vtep", "10.0.0.1"))
        dst_vtep = str(body.get("dst_vtep", "10.0.0.2"))
        udp_port = int(body.get("udp_port", VXLAN_UDP_PORT))
        tunnel = vxlan_engine.configure_tunnel(
            vni=vni,
            src_vtep=src_vtep,
            dst_vtep=dst_vtep,
            udp_port=udp_port,
        )
        return {
            "ok": True,
            "message": f"VXLAN VNI {vni} tuneli muvaffaqiyatli sozlandi",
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
    def overlay_wireguard_add_peer(body: dict = Body(...)):
        from lab.overlay import wireguard_engine
        if not isinstance(body, dict):
            raise HTTPException(400, "JSON tana kerak")
        pubkey = body.get("public_key")
        if not pubkey:
            raise HTTPException(400, "'public_key' ko'rsatilishi shart")
        from lab.overlay.wireguard_vpn import Curve25519Key
        if not isinstance(pubkey, str) or not Curve25519Key.validate_key(pubkey):
            raise HTTPException(400, "'public_key' 32 baytli base64 Curve25519 kaliti bo'lishi kerak")
        endpoint = str(body.get("endpoint", "198.51.100.10:51820"))
        allowed_ips = body.get("allowed_ips", ["10.50.2.0/24"])
        if isinstance(allowed_ips, str):
            allowed_ips = [allowed_ips]
        keepalive = int(body.get("persistent_keepalive_s", body.get("persistent_keepalive", 25)))
        peer = wireguard_engine.add_peer(
            public_key=str(pubkey),
            endpoint=endpoint,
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
    def overlay_sdwan_evaluate(body: dict = Body(default={})):
        from lab.overlay import sdwan_manager
        body = body or {}
        if not isinstance(body, dict):
            raise HTTPException(400, "JSON tana kerak")
        impair = body.get("simulate_impairment")
        if isinstance(impair, dict):
            tid = impair.get("tunnel_id")
            if tid:
                sdwan_manager.inject_tunnel_impairment(
                    tunnel_id=tid,
                    add_latency_ms=float(impair.get("add_latency_ms", 0.0)),
                    add_loss_pct=float(impair.get("add_loss_pct", 0.0)),
                    set_status=impair.get("set_status"),
                )
        traffic_class = body.get("traffic_class")
        if traffic_class:
            decision = sdwan_manager.select_path(traffic_class)
            return {
                "ok": True,
                "traffic_class": traffic_class,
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
    def twin_what_if(body: dict = Body(...)):
        from lab.twin import WhatIfAnalyzer, what_if_analyzer
        if not isinstance(body, dict):
            raise HTTPException(400, "JSON tana kerak")
        topology_data = body.get("topology")
        if topology_data and isinstance(topology_data, dict):
            analyzer = WhatIfAnalyzer.from_project_dict(topology_data)
            report = analyzer.evaluate(body)
        else:
            report = what_if_analyzer.evaluate(body)
        return report.to_dict()

    @app.post("/api/twin/what-if/surge")
    def twin_what_if_surge(body: dict = Body(...)):
        from lab.twin import what_if_analyzer
        if not isinstance(body, dict):
            raise HTTPException(400, "JSON tana kerak")
        multiplier = float(body.get("multiplier", 2.0))
        return what_if_analyzer.simulate_traffic_multiplier(multiplier=multiplier)

    @app.post("/api/twin/what-if/link-down")
    def twin_what_if_link_down(body: dict = Body(...)):
        from lab.twin import what_if_analyzer
        if not isinstance(body, dict):
            raise HTTPException(400, "JSON tana kerak")
        link_id = body.get("link_id")
        if not link_id:
            raise HTTPException(400, "'link_id' ko'rsatilishi shart")
        try:
            return what_if_analyzer.simulate_link_failure(link_id=link_id)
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
    def education_grade(body: dict = Body(...)):
        from lab.education import auto_grader
        if not isinstance(body, dict):
            raise HTTPException(400, "JSON tana kerak")
        lab_id = body.get("lab_id")
        if not lab_id:
            raise HTTPException(400, "'lab_id' ko'rsatilishi shart")
        submission = body.get("submission") or body.get("topology")
        report = auto_grader.grade(lab_id=lab_id, topology=submission)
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
    def education_guided_check(body: dict = Body(...)):
        from lab.education.interactive_runner import check_lab_step
        if not isinstance(body, dict):
            raise HTTPException(400, "JSON tana kerak")
        lab_id = body.get("lab_id")
        step_id = body.get("step_id")
        if not lab_id or not step_id:
            raise HTTPException(400, "'lab_id' va 'step_id' ko'rsatilishi shart")

        submission = body.get("project") or body.get("submission") or body.get("topology")
        if not submission and hasattr(driver, "project") and isinstance(driver.project, dict):
            submission = driver.project

        result = check_lab_step(project=submission, driver=driver, lab_id=lab_id, step_id=step_id)
        return result

    @app.post("/api/education/guided/autofix")
    def education_guided_autofix(body: dict = Body(...)):
        from lab.education.interactive_runner import apply_step_autofix, check_lab_step
        if not isinstance(body, dict):
            raise HTTPException(400, "JSON tana kerak")
        lab_id = body.get("lab_id")
        step_id = body.get("step_id")
        if not lab_id or not step_id:
            raise HTTPException(400, "'lab_id' va 'step_id' ko'rsatilishi shart")

        submission = body.get("project") or body.get("submission") or body.get("topology")
        if submission is None and hasattr(driver, "project") and isinstance(driver.project, dict):
            submission = driver.project

        fix_res = apply_step_autofix(project=submission, lab_id=lab_id, step_id=step_id)

        # Re-check step after auto-fix
        step_res = check_lab_step(project=fix_res.get("project"), driver=driver, lab_id=lab_id, step_id=step_id)
        fix_res["step_result"] = step_res

        return fix_res

    @app.post("/api/education/guided/certificate")
    def education_guided_certificate(body: dict = Body(...)):
        from lab.education.interactive_runner import generate_certificate
        if not isinstance(body, dict):
            raise HTTPException(400, "JSON tana kerak")
        student_name = body.get("student_name", "Talaba")
        lab_id = body.get("lab_id")
        if not lab_id:
            raise HTTPException(400, "'lab_id' ko'rsatilishi shart")
        score = float(body.get("score", 100.0))
        max_score = float(body.get("max_score", 100.0))

        cert = generate_certificate(student_name=student_name, lab_id=lab_id, score=score, max_score=max_score)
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
    def start_chaos_preset(body: Dict[str, Any] = Body(...)):
        preset = body.get("preset") or body.get("scenario") or body.get("type")
        if not preset:
            raise HTTPException(400, "Xaos ssenariysi (preset) ko'rsatilmadi")
        params = body.get("params") or {}
        try:
            return chaos_manager.start_preset(preset, params)
        except ValueError as e:
            raise HTTPException(400, str(e))
        except Exception as e:
            raise HTTPException(500, f"Xaosni ishga tushirishda xatolik: {e}")

    @app.post("/api/chaos/stop")
    def stop_chaos(body: Optional[Dict[str, Any]] = Body(None)):
        body = body or {}
        job_id = body.get("job_id")
        if job_id and job_id != "all":
            return chaos_manager.stop_job(job_id)
        return chaos_manager.emergency_stop_all()

    @app.websocket("/ws/telemetry")
    async def ws_telemetry(ws: WebSocket):
        if not same_origin(ws.headers.get("origin"), ws.url):
            await ws.close(code=1008, reason="Origin denied")
            return
        if not _authorized(ws.cookies, ws.query_params):
            await ws.close(code=4401)
            return
        await ws.accept()
        from lab.telemetry import telemetry_manager
        try:
            telemetry_manager.bind_loop(asyncio.get_running_loop())
        except Exception:
            pass
        q = telemetry_manager.subscribe()
        await ws.send_json({"type": "init", "streams": telemetry_manager.get_active_streams()})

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
            telemetry_manager.unsubscribe(q)
            try:
                await ws.close()
            except Exception:
                pass

    # ───────────── WebSocket: hodisalar ─────────────
    @app.websocket("/ws/events")
    async def ws_events(ws: WebSocket):
        if not same_origin(ws.headers.get("origin"), ws.url):
            await ws.close(code=1008, reason="Origin denied")
            return
        if not _authorized(ws.cookies, ws.query_params):
            await ws.close(code=4401)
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
        if not same_origin(ws.headers.get("origin"), ws.url):
            await ws.close(code=1008, reason="Origin denied")
            return
        if not _authorized(ws.cookies, ws.query_params):
            await ws.close(code=4401)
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

    # ───────────── Segment Routing (SRv6/SR-MPLS) & BGP Looking Glass ─────────────
    from lab.routing.api import routing_router
    app.include_router(routing_router)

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
    def api_internet_dns_trace(request: Request, body: Optional[Dict[str, Any]] = Body(None)):
        body = body or {}
        domain = body.get("domain") or request.query_params.get("domain") or "uztelecom.uz"
        qtype = body.get("qtype") or request.query_params.get("qtype") or "A"
        return trace_dns(domain, qtype)

    @app.post("/api/internet/bgp-path")
    def api_internet_bgp_path(request: Request, body: Optional[Dict[str, Any]] = Body(None)):
        body = body or {}
        src = body.get("source_as") or request.query_params.get("source_as") or 2852
        dst = body.get("dest_as") or request.query_params.get("dest_as") or 15169
        prefix = body.get("prefix") or request.query_params.get("prefix")
        return calculate_bgp_path(int(src), int(dst), prefix)

    @app.post("/api/internet/subsea-calc")
    def api_internet_subsea_calc(request: Request, body: Optional[Dict[str, Any]] = Body(None)):
        body = body or {}
        city_a = body.get("city_a") or request.query_params.get("city_a") or "Tashkent"
        city_b = body.get("city_b") or request.query_params.get("city_b") or "Frankfurt"
        return calculate_subsea_latency(city_a, city_b)

    @app.post("/api/internet/packet-journey")
    def api_internet_packet_journey(request: Request, body: Optional[Dict[str, Any]] = Body(None)):
        body = body or {}
        url = body.get("url") or request.query_params.get("url") or "https://www.google.com"
        client_geo = body.get("client_geo") or request.query_params.get("client_geo") or "Tashkent"
        return trace_packet_journey(url, client_geo)

    @app.post("/api/internet/mini-internet")
    def api_internet_mini_internet(request: Request, body: Optional[Dict[str, Any]] = Body(None)):
        body = body or {}
        proj = generate_mini_internet_project()

        # Save to projects directory
        os.makedirs(PROJECTS_DIR, exist_ok=True)
        proj_path = os.path.join(PROJECTS_DIR, "mini_internet.json")
        try:
            with open(proj_path, "w", encoding="utf-8") as f:
                json.dump(proj, f, indent=2, ensure_ascii=False)
        except Exception:
            pass

        start = body.get("start", False)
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

    # ───────────── statik UI ─────────────
    if os.path.isdir(SHARED_CSS):
        app.mount("/shared", StaticFiles(directory=SHARED_CSS), name="shared")
    app.mount("/classic", StaticFiles(directory=WEB_DIR, html=True), name="classic")
    root_dir = WEB_REACT_DIR if os.path.exists(os.path.join(WEB_REACT_DIR, "index.html")) else WEB_DIR
    app.mount("/", StaticFiles(directory=root_dir, html=True), name="web")
    return app
