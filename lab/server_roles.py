"""NetLab Server Types / Roles and Multi-Service Engine.

Defines enterprise server roles, presets, and protocol simulators:
- web: HTTP / HTTPS Web Server (Port 80/443, files repository, access logs)
- dns: Domain Name System Server (Port 53, A/CNAME/PTR records, query logs)
- dhcp: Dynamic Host Configuration Protocol Server (Port 67, address pools, Option 6 DNS, lease tracking)
- syslog: Centralized Network Logging Server (Port 514 UDP, severity levels 0-7, facility logging)
- ntp: Network Time Protocol Server (Port 123, Stratum 1/2 clock simulator)
- tftp: TFTP / FTP Firmware & Config Server (Port 69, Cisco IOS images repository, transfer log)
- aaa: RADIUS / TACACS+ Authentication Server (Port 1812, shared secret, user privilege levels)
- mail: SMTP / POP3 Mail Server (Port 25/110, domain mailboxes)
- multi: Unified Multi-Service Server (all services active concurrently)
"""

from __future__ import annotations

import copy
import ipaddress
import time
from datetime import datetime, timezone
from typing import Any, Dict, List, Optional
from urllib.parse import urlparse

SERVER_ROLES = {
    "web": "HTTP / HTTPS Web Server",
    "dns": "Domain Name System Server",
    "dhcp": "Dynamic Host Configuration Protocol Server",
    "syslog": "Centralized Network Logging Server",
    "ntp": "Network Time Protocol Server",
    "tftp": "TFTP / FTP Firmware & Configuration Server",
    "aaa": "RADIUS / TACACS+ Authentication Server",
    "mail": "SMTP / POP3 Mail Server",
    "multi": "Generic Multi-Service Server",
}

DEFAULT_HTML = (
    "<html><body><h1>NetLab Web Server</h1><p>Welcome to enterprise network!</p></body></html>"
)
DEFAULT_CSS = (
    "body { font-family: -apple-system, BlinkMacSystemFont, 'Segoe UI', Roboto, sans-serif; "
    "background: #0f172a; color: #f8fafc; margin: 40px; }\n"
    "h1 { color: #38bdf8; }\n"
    "p { color: #94a3b8; }"
)

DEFAULT_PRESETS: Dict[str, Dict[str, Any]] = {
    "web": {
        "enabled": True,
        "port": 80,
        "https_port": 443,
        "files": {
            "/index.html": DEFAULT_HTML,
            "/": DEFAULT_HTML,
            "/style.css": DEFAULT_CSS,
            "/about.html": "<html><body><h1>About NetLab Server</h1><p>Emulated high-performance node.</p></body></html>",
        },
        "logs": [],
    },
    "dns": {
        "enabled": True,
        "port": 53,
        "records": [
            {"domain": "web.lab", "type": "A", "target": "10.0.1.10", "ttl": 3600},
            {"domain": "dns.lab", "type": "A", "target": "10.0.1.10", "ttl": 3600},
            {"domain": "router.lab", "type": "A", "target": "10.0.1.1", "ttl": 3600},
            {"domain": "server.lab", "type": "A", "target": "10.0.1.10", "ttl": 3600},
            {"domain": "gateway.lab", "type": "A", "target": "10.0.1.1", "ttl": 3600},
        ],
        "logs": [],
    },
    "dhcp": {
        "enabled": True,
        "port": 67,
        "pools": [
            {
                "iface": "srv1-eth1",
                "start": "10.0.1.100",
                "end": "10.0.1.200",
                "gateway": "10.0.1.1",
                "dns": "10.0.1.10",
                "lease": 86400,
            }
        ],
        "leases": [],
    },
    "syslog": {
        "enabled": True,
        "port": 514,
        "proto": "UDP",
        "buffer": [],
    },
    "ntp": {
        "enabled": True,
        "port": 123,
        "stratum": 1,
        "reference": "GPS",
        "precision": -20,
    },
    "tftp": {
        "enabled": True,
        "port": 69,
        "files": {
            "c2900-universalk9-mz.SPA.151-4.M4.bin": {
                "size": 33591452,
                "type": "ios_image",
                "content": "CISCO-IOS-C2900-IMAGE-DATA-v151-4.M4",
            },
            "c3750-ipservicesk9-mz.122-55.SE10.bin": {
                "size": 12845056,
                "type": "ios_image",
                "content": "CISCO-IOS-C3750-IMAGE-DATA-v122-55.SE10",
            },
            "router-running-config.cfg": {
                "size": 2048,
                "type": "config",
                "content": (
                    "hostname router\n!\n"
                    "interface GigabitEthernet0/0\n"
                    " ip address 10.0.1.1 255.255.255.0\n"
                    " no shutdown\n!\n"
                    "end\n"
                ),
            },
        },
        "transfers": [],
    },
    "aaa": {
        "enabled": True,
        "port": 1812,
        "secret": "cisco123",
        "users": [
            {"username": "admin", "password": "Cisco123!", "privilege": 15, "role": "admin"},
            {"username": "operator", "password": "Operator123!", "privilege": 1, "role": "operator"},
        ],
        "auth_logs": [],
    },
    "mail": {
        "enabled": True,
        "smtp_port": 25,
        "pop3_port": 110,
        "domain": "corp.lab",
        "mailboxes": {
            "admin@corp.lab": [
                {
                    "from": "netlab@corp.lab",
                    "subject": "Welcome to NetLab Mail",
                    "body": "Enterprise mail server operational.",
                    "date": "2026-11-13 00:00:00",
                }
            ],
            "operator@corp.lab": [],
        },
        "logs": [],
    },
}

SEVERITY_NAMES = {
    0: "EMERGENCY",
    1: "ALERT",
    2: "CRITICAL",
    3: "ERROR",
    4: "WARNING",
    5: "NOTICE",
    6: "INFORMATIONAL",
    7: "DEBUG",
}


def _adapt_dhcp_pool_iface(config: dict, pool: dict) -> dict:
    p = dict(pool)
    ifaces = config.get("interfaces") or {}
    if ifaces:
        # Match configured iface if existing pool iface is not present
        if p.get("iface") not in ifaces:
            first_if = next(iter(ifaces.keys()))
            p["iface"] = first_if
            raw_ip = (ifaces[first_if] or {}).get("ip")
            if raw_ip and raw_ip != "dhcp":
                try:
                    ipi = ipaddress.ip_interface(raw_ip)
                    net = ipi.network
                    hosts = list(net.hosts())
                    if len(hosts) > 10:
                        p["gateway"] = str(ipi.ip)
                        p["start"] = str(hosts[min(5, len(hosts) - 5)])
                        p["end"] = str(hosts[-2])
                except Exception:
                    pass
    return p


def apply_server_role(config: dict, role: str) -> dict:
    """Configures server role and service presets on the given device config dict."""
    role_key = role.lower().strip()
    if role_key not in SERVER_ROLES:
        raise ValueError(
            f"Noma'lum server roli: {role}. Ruxsat etilgan: {', '.join(sorted(SERVER_ROLES.keys()))}"
        )

    config["server_role"] = role_key
    services = config.setdefault("services", {})
    services["role"] = role_key

    if role_key == "multi":
        for svc, preset in DEFAULT_PRESETS.items():
            if svc not in services or not isinstance(services[svc], dict):
                services[svc] = copy.deepcopy(preset)
            services[svc]["enabled"] = True
            if svc == "dhcp" and services[svc].get("pools"):
                services[svc]["pools"] = [
                    _adapt_dhcp_pool_iface(config, p) for p in services[svc]["pools"]
                ]
    else:
        for svc, preset in DEFAULT_PRESETS.items():
            if svc not in services or not isinstance(services[svc], dict):
                services[svc] = copy.deepcopy(preset)
            if svc == role_key:
                services[svc]["enabled"] = True
                if svc == "dhcp" and services[svc].get("pools"):
                    services[svc]["pools"] = [
                        _adapt_dhcp_pool_iface(config, p) for p in services[svc]["pools"]
                    ]
            else:
                services[svc]["enabled"] = False

    # Sync dhcp_server if dhcp is active
    if services.get("dhcp", {}).get("enabled"):
        config["dhcp_server"] = {"pools": copy.deepcopy(services["dhcp"].get("pools", []))}

    return config


def get_server_services(config: dict) -> dict:
    """Returns active services, open ports, and configuration status for the device."""
    services = config.get("services") or {}
    role = config.get("server_role") or services.get("role") or "custom"

    active_services = []
    open_ports = []

    port_map = {
        "web": [80, 443],
        "dns": [53],
        "dhcp": [67],
        "syslog": [514],
        "ntp": [123],
        "tftp": [69],
        "aaa": [1812],
        "mail": [25, 110],
    }

    for svc, ports in port_map.items():
        svc_cfg = services.get(svc)
        is_active = False
        if isinstance(svc_cfg, dict):
            is_active = svc_cfg.get("enabled", True)
        elif svc == "dhcp" and config.get("dhcp_server"):
            is_active = True

        if is_active:
            active_services.append(svc)
            open_ports.extend(ports)

    return {
        "role": role,
        "role_label": SERVER_ROLES.get(role, "Server"),
        "active_services": active_services,
        "services": active_services,
        "open_ports": sorted(list(set(open_ports))),
        "config": services,
    }


def _extract_svc_cfg(server_config: dict, service_name: str) -> dict:
    if "services" in server_config and isinstance(server_config["services"], dict):
        return server_config["services"].setdefault(
            service_name, copy.deepcopy(DEFAULT_PRESETS.get(service_name, {}))
        )
    if service_name in server_config and isinstance(server_config[service_name], dict):
        return server_config[service_name]
    return server_config


def process_http_request(
    server_config: dict,
    url: str,
    method: str = "GET",
    body: Optional[Any] = None,
    headers: Optional[dict] = None,
    client_ip: str = "127.0.0.1",
) -> dict:
    """Executes an HTTP/HTTPS request, returns {status, headers, body}, and records in access log."""
    web_cfg = _extract_svc_cfg(server_config, "web")
    files = web_cfg.setdefault("files", copy.deepcopy(DEFAULT_PRESETS["web"]["files"]))
    method_upper = method.upper()

    parsed = urlparse(url)
    path = parsed.path or "/"
    if path == "":
        path = "/"

    # Normalize lookup
    content = None
    if path in files:
        content = files[path]
    elif path == "/" and "/index.html" in files:
        content = files["/index.html"]
    elif not path.startswith("/") and f"/{path}" in files:
        content = files[f"/{path}"]
    elif path.startswith("/") and path.lstrip("/") in files:
        content = files[path.lstrip("/")]

    if content is not None:
        status = 200
        content_type = (
            "text/html; charset=utf-8"
            if path.endswith((".html", ".htm")) or path == "/"
            else ("text/css; charset=utf-8" if path.endswith(".css") else "text/plain; charset=utf-8")
        )
        resp_headers = {
            "Content-Type": content_type,
            "Content-Length": str(len(content.encode("utf-8"))),
            "Server": "NetLab-HTTP/2.4 (Enterprise)",
        }
        resp_body = "" if method_upper == "HEAD" else content
    else:
        status = 404
        resp_body = (
            f"<html><body><h1>404 Not Found</h1>"
            f"<p>The requested file '{path}' was not found on this NetLab Web Server.</p></body></html>"
        )
        resp_headers = {
            "Content-Type": "text/html; charset=utf-8",
            "Content-Length": str(len(resp_body.encode("utf-8"))),
            "Server": "NetLab-HTTP/2.4 (Enterprise)",
        }

    log_entry = {
        "timestamp": datetime.now(timezone.utc).strftime("%Y-%m-%d %H:%M:%S"),
        "client_ip": client_ip,
        "method": method_upper,
        "url": url,
        "path": path,
        "status": status,
        "bytes": len(resp_body.encode("utf-8")),
    }
    logs = web_cfg.setdefault("logs", [])
    logs.append(log_entry)
    if len(logs) > 500:
        web_cfg["logs"] = logs[-500:]

    return {"status": status, "headers": resp_headers, "body": resp_body}


def process_dns_query(
    server_config: dict,
    domain: str,
    qtype: str = "A",
    client_ip: str = "127.0.0.1",
) -> dict:
    """Executes a DNS lookup against configured records (A, CNAME, PTR, ANY) and records in DNS query log."""
    dns_cfg = _extract_svc_cfg(server_config, "dns")
    records = dns_cfg.setdefault("records", copy.deepcopy(DEFAULT_PRESETS["dns"]["records"]))

    dom_clean = domain.strip().rstrip(".").lower()
    qtype_upper = qtype.upper()

    answers = []
    # 1. Direct record match
    for r in records:
        r_dom = r.get("domain", "").strip().rstrip(".").lower()
        r_type = r.get("type", "A").upper()
        target = r.get("target") or r.get("ip") or ""
        ttl = int(r.get("ttl", 3600))
        if (r_dom == dom_clean or r_dom == "*") and (r_type == qtype_upper or qtype_upper == "ANY"):
            answers.append({
                "domain": domain,
                "type": r_type,
                "target": target,
                "ttl": ttl,
            })

    # 2. CNAME alias resolution if querying for A record and no direct answer
    if not answers and qtype_upper in ("A", "ANY"):
        for r in records:
            r_dom = r.get("domain", "").strip().rstrip(".").lower()
            if (r_dom == dom_clean or r_dom == "*") and r.get("type", "").upper() == "CNAME":
                cname_target = (r.get("target") or r.get("ip") or "").strip().rstrip(".").lower()
                answers.append({
                    "domain": domain,
                    "type": "CNAME",
                    "target": cname_target,
                    "ttl": int(r.get("ttl", 3600)),
                })
                # Chained resolution for target A record
                for tr in records:
                    tr_dom = tr.get("domain", "").strip().rstrip(".").lower()
                    if tr_dom == cname_target and tr.get("type", "A").upper() == "A":
                        answers.append({
                            "domain": cname_target,
                            "type": "A",
                            "target": tr.get("target") or tr.get("ip") or "",
                            "ttl": int(tr.get("ttl", 3600)),
                        })
                break

    # 3. Reverse DNS lookup (PTR)
    if not answers and qtype_upper == "PTR":
        # Check if querying IP directly or reverse arpa domain
        query_ip = dom_clean.replace(".in-addr.arpa", "")
        if "." in query_ip:
            # If in-addr.arpa format (e.g. 10.1.0.10.in-addr.arpa -> 10.0.1.10)
            parts = query_ip.split(".")
            if len(parts) == 4 and all(p.isdigit() for p in parts):
                rev_ip = ".".join(reversed(parts))
            else:
                rev_ip = query_ip
        else:
            rev_ip = query_ip

        for r in records:
            r_ip = (r.get("target") or r.get("ip") or "").strip()
            r_dom = r.get("domain", "").strip()
            if r.get("type", "A").upper() == "PTR" and (r_dom == dom_clean or r_dom == query_ip):
                answers.append({
                    "domain": domain,
                    "type": "PTR",
                    "target": r.get("target") or r.get("ip") or "",
                    "ttl": int(r.get("ttl", 3600)),
                })
            elif r.get("type", "A").upper() == "A" and r_ip in (dom_clean, rev_ip):
                answers.append({
                    "domain": domain,
                    "type": "PTR",
                    "target": r_dom,
                    "ttl": int(r.get("ttl", 3600)),
                })

    status = "NOERROR" if answers else "NXDOMAIN"
    log_entry = {
        "timestamp": datetime.now(timezone.utc).strftime("%Y-%m-%d %H:%M:%S"),
        "client_ip": client_ip,
        "domain": domain,
        "qtype": qtype_upper,
        "status": status,
        "answers": answers,
    }
    logs = dns_cfg.setdefault("logs", [])
    logs.append(log_entry)
    if len(logs) > 500:
        dns_cfg["logs"] = logs[-500:]

    return {"answers": answers, "status": status}


def get_syslog_logs(
    server_config: dict,
    min_severity: Optional[int] = None,
    facility: Optional[str] = None,
    source: Optional[str] = None,
) -> List[dict]:
    """Retrieves and optionally filters buffered syslog records."""
    syslog_cfg = _extract_svc_cfg(server_config, "syslog")
    logs = syslog_cfg.get("buffer") or []
    filtered = []
    for entry in logs:
        if min_severity is not None and entry.get("severity", 7) > int(min_severity):
            continue
        if facility and entry.get("facility", "").upper() != str(facility).upper():
            continue
        if source and entry.get("source", "").lower() != str(source).lower():
            continue
        filtered.append(entry)
    return filtered



def log_syslog_message(
    server_config: dict,
    source: str,
    severity: int = 6,
    facility: str = "SYS",
    message: str = "",
) -> dict:
    """Logs an incoming syslog event (severity 0-7, facility, timestamp, source device, message text)."""
    syslog_cfg = _extract_svc_cfg(server_config, "syslog")
    buffer = syslog_cfg.setdefault("buffer", [])

    sev_int = int(severity) if 0 <= int(severity) <= 7 else 6
    entry = {
        "timestamp": datetime.now(timezone.utc).strftime("%Y-%m-%d %H:%M:%S"),
        "source": str(source),
        "severity": sev_int,
        "severity_name": SEVERITY_NAMES.get(sev_int, "INFO"),
        "facility": str(facility).upper(),
        "message": str(message),
    }
    buffer.append(entry)
    if len(buffer) > 1000:
        syslog_cfg["buffer"] = buffer[-1000:]
    return entry


def process_tftp_transfer(
    server_config: dict,
    action: str,
    filename: str,
    data: Optional[Any] = None,
    client_ip: str = "127.0.0.1",
) -> dict:
    """Executes a TFTP file transfer (GET / PUT), logging the operation."""
    tftp_cfg = _extract_svc_cfg(server_config, "tftp")
    files = tftp_cfg.setdefault("files", copy.deepcopy(DEFAULT_PRESETS["tftp"]["files"]))
    transfers = tftp_cfg.setdefault("transfers", [])

    act = action.upper().strip()
    clean_name = filename.strip().lstrip("/")

    if act in ("GET", "READ", "DOWNLOAD"):
        if clean_name in files:
            f_val = files[clean_name]
            content = f_val["content"] if isinstance(f_val, dict) else str(f_val)
            size = f_val.get("size", len(content)) if isinstance(f_val, dict) else len(content)
            log_entry = {
                "timestamp": datetime.now(timezone.utc).strftime("%Y-%m-%d %H:%M:%S"),
                "client_ip": client_ip,
                "action": "GET",
                "filename": clean_name,
                "status": "OK",
                "bytes": size,
            }
            transfers.append(log_entry)
            return {"ok": True, "status": "OK", "filename": clean_name, "data": content, "size": size}
        else:
            log_entry = {
                "timestamp": datetime.now(timezone.utc).strftime("%Y-%m-%d %H:%M:%S"),
                "client_ip": client_ip,
                "action": "GET",
                "filename": clean_name,
                "status": "ERROR",
                "error": f"File '{clean_name}' not found",
            }
            transfers.append(log_entry)
            return {"ok": False, "status": "ERROR", "error": f"File '{clean_name}' not found"}

    elif act in ("PUT", "WRITE", "UPLOAD"):
        data_str = data if isinstance(data, str) else (data.decode("utf-8", errors="replace") if isinstance(data, bytes) else "")
        files[clean_name] = {
            "size": len(data_str),
            "type": "uploaded",
            "content": data_str,
        }
        log_entry = {
            "timestamp": datetime.now(timezone.utc).strftime("%Y-%m-%d %H:%M:%S"),
            "client_ip": client_ip,
            "action": "PUT",
            "filename": clean_name,
            "status": "OK",
            "bytes": len(data_str),
        }
        transfers.append(log_entry)
        return {"ok": True, "status": "OK", "filename": clean_name, "size": len(data_str)}

    raise ValueError(f"Noma'lum TFTP harakati: {action}. Ruxsat etilgan: GET, PUT")


def process_aaa_auth(
    server_config: dict,
    username: str,
    password: str,
    client_ip: str = "127.0.0.1",
    secret: Optional[str] = None,
) -> dict:
    """Authenticates a user via RADIUS/TACACS+ credentials against the AAA database."""
    aaa_cfg = _extract_svc_cfg(server_config, "aaa")
    users = aaa_cfg.setdefault("users", copy.deepcopy(DEFAULT_PRESETS["aaa"]["users"]))
    auth_logs = aaa_cfg.setdefault("auth_logs", [])
    expected_secret = aaa_cfg.get("secret", "cisco123")

    if secret is not None and expected_secret and secret != expected_secret:
        entry = {
            "timestamp": datetime.now(timezone.utc).strftime("%Y-%m-%d %H:%M:%S"),
            "client_ip": client_ip,
            "username": username,
            "status": "FAILURE",
            "reason": "Invalid RADIUS shared secret",
        }
        auth_logs.append(entry)
        return {
            "authenticated": False,
            "username": username,
            "reason": "Invalid RADIUS shared secret",
            "privilege": 0,
        }

    matched = None
    for u in users:
        if u.get("username") == username:
            matched = u
            break

    if matched and matched.get("password") == password:
        entry = {
            "timestamp": datetime.now(timezone.utc).strftime("%Y-%m-%d %H:%M:%S"),
            "client_ip": client_ip,
            "username": username,
            "status": "SUCCESS",
            "privilege": matched.get("privilege", 1),
        }
        auth_logs.append(entry)
        return {
            "authenticated": True,
            "username": username,
            "privilege": matched.get("privilege", 1),
            "role": matched.get("role", "user"),
        }
    else:
        entry = {
            "timestamp": datetime.now(timezone.utc).strftime("%Y-%m-%d %H:%M:%S"),
            "client_ip": client_ip,
            "username": username,
            "status": "FAILURE",
            "reason": "Invalid username or password",
        }
        auth_logs.append(entry)
        return {
            "authenticated": False,
            "username": username,
            "reason": "Invalid username or password",
            "privilege": 0,
        }


def process_ntp_query(server_config: dict, client_ip: str = "127.0.0.1") -> dict:
    """Simulates NTP query response from Stratum 1/2 clock simulator."""
    ntp_cfg = _extract_svc_cfg(server_config, "ntp")
    stratum = ntp_cfg.get("stratum", 1)
    reference = ntp_cfg.get("reference", "GPS")
    precision = ntp_cfg.get("precision", -20)
    now_ts = time.time()
    return {
        "ok": True,
        "stratum": stratum,
        "reference": reference,
        "precision": precision,
        "timestamp": now_ts,
        "offset_ms": 0.08,
        "delay_ms": 0.45,
        "jitter_ms": 0.02,
        "client_ip": client_ip,
    }


def process_mail_send(
    server_config: dict,
    sender: str,
    recipient: str,
    subject: str,
    body: str,
    client_ip: str = "127.0.0.1",
) -> dict:
    """Processes an outgoing or incoming email message over SMTP."""
    mail_cfg = _extract_svc_cfg(server_config, "mail")
    boxes = mail_cfg.setdefault("mailboxes", {})
    entry = {
        "from": sender,
        "subject": subject,
        "body": body,
        "date": datetime.now(timezone.utc).strftime("%Y-%m-%d %H:%M:%S"),
        "client_ip": client_ip,
    }
    boxes.setdefault(recipient, []).append(entry)
    log_entry = {
        "timestamp": entry["date"],
        "client_ip": client_ip,
        "sender": sender,
        "recipient": recipient,
        "subject": subject,
        "status": "250 Message accepted for delivery",
    }
    mail_cfg.setdefault("logs", []).append(log_entry)
    return {"ok": True, "status": "250 OK", "recipient": recipient}


def process_mail_list(server_config: dict, recipient: str) -> List[dict]:
    """Retrieves messages from recipient mailbox over POP3."""
    mail_cfg = _extract_svc_cfg(server_config, "mail")
    boxes = mail_cfg.get("mailboxes", {})
    return boxes.get(recipient, [])


def server_inspect_sections(project: dict, name: str, device: dict, net: Any = None) -> List[dict]:
    """Builds comprehensive server inspect sections for UI inspect view:
    1. 'Xizmatlar: Faol server profili va holati'
    2. 'Web: HTTP so\'rovlar jurnali (Access Log)'
    3. 'DNS: Domen yozuvlari va so\'rovlar'
    4. 'DHCP: Faol lizinglar va manzillar hovuzi'
    5. 'Syslog: Qabul qilingan tizim jurnallari (UDP 514)'
    6. 'TFTP: Fayllar va IOS obrazlar ombori'
    7. 'AAA: Foydalanuvchilar va autentifikatsiya'
    """
    cfg = device.setdefault("config", {})
    services = cfg.setdefault("services", {})
    role = cfg.get("server_role") or services.get("role")

    if not role:
        role = "multi" if device.get("type") == "server" else "custom"
        if device.get("type") == "server":
            apply_server_role(cfg, role)

    web_cfg = services.get("web") or DEFAULT_PRESETS["web"]
    dns_cfg = services.get("dns") or DEFAULT_PRESETS["dns"]
    dhcp_cfg = services.get("dhcp") or DEFAULT_PRESETS["dhcp"]
    syslog_cfg = services.get("syslog") or DEFAULT_PRESETS["syslog"]
    ntp_cfg = services.get("ntp") or DEFAULT_PRESETS["ntp"]
    tftp_cfg = services.get("tftp") or DEFAULT_PRESETS["tftp"]
    aaa_cfg = services.get("aaa") or DEFAULT_PRESETS["aaa"]
    mail_cfg = services.get("mail") or DEFAULT_PRESETS["mail"]

    sections: List[dict] = []

    # 1. Profile & Status
    profile_rows = [
        ["Server profili (Role)", role.upper(), "—", SERVER_ROLES.get(role, "Maxsus profil")],
        [
            "Web Server (HTTP/HTTPS)",
            "FAOL" if web_cfg.get("enabled", True) else "O'chirilgan",
            "80, 443 TCP",
            f"{len(web_cfg.get('files', {}))} ta veb-fayl",
        ],
        [
            "DNS Server",
            "FAOL" if dns_cfg.get("enabled", True) else "O'chirilgan",
            "53 UDP/TCP",
            f"{len(dns_cfg.get('records', []))} ta domen yozuvi",
        ],
        [
            "DHCP Server",
            "FAOL" if dhcp_cfg.get("enabled", True) or cfg.get("dhcp_server") else "O'chirilgan",
            "67 UDP",
            f"{len(dhcp_cfg.get('pools', []))} ta manzil hovuzi",
        ],
        [
            "Syslog Server",
            "FAOL" if syslog_cfg.get("enabled", True) else "O'chirilgan",
            "514 UDP",
            f"{len(syslog_cfg.get('buffer', []))} ta jurnal qaydi",
        ],
        [
            "NTP Server",
            "FAOL" if ntp_cfg.get("enabled", True) else "O'chirilgan",
            "123 UDP",
            f"Stratum {ntp_cfg.get('stratum', 1)} ({ntp_cfg.get('reference', 'GPS')})",
        ],
        [
            "TFTP Firmware Server",
            "FAOL" if tftp_cfg.get("enabled", True) else "O'chirilgan",
            "69 UDP",
            f"{len(tftp_cfg.get('files', {}))} ta IOS/config fayli",
        ],
        [
            "AAA (RADIUS) Server",
            "FAOL" if aaa_cfg.get("enabled", True) else "O'chirilgan",
            "1812 UDP",
            f"{len(aaa_cfg.get('users', []))} ta foydalanuvchi hisobi",
        ],
        [
            "Mail Server (SMTP/POP3)",
            "FAOL" if mail_cfg.get("enabled", True) else "O'chirilgan",
            "25, 110 TCP",
            f"Domen: {mail_cfg.get('domain', 'corp.lab')}",
        ],
    ]
    sections.append({
        "title": "Xizmatlar: Faol server profili va holati",
        "kind": "table",
        "columns": ["Xizmat (Service)", "Holat (Status)", "Port(lar)", "Tavsif / Qo'shimcha"],
        "rows": profile_rows,
    })

    # 2. Web Access Log
    web_logs = web_cfg.get("logs") or []
    if web_logs:
        web_rows = [
            [
                lg.get("timestamp", "—"),
                lg.get("client_ip", "—"),
                lg.get("method", "GET"),
                lg.get("path") or lg.get("url", "/"),
                lg.get("status", 200),
                f"{lg.get('bytes', 0)} B",
            ]
            for lg in web_logs
        ]
    else:
        web_rows = [["—", "—", "—", "Hozircha so'rovlar yo'q (Access log bo'sh)", "—", "—"]]

    sections.append({
        "title": "Web: HTTP so'rovlar jurnali (Access Log)",
        "kind": "table",
        "columns": ["Vaqt", "Mijoz IP", "Metod", "Path / URL", "Status", "Hajm"],
        "rows": web_rows,
    })

    # 3. DNS Records & Queries
    dns_records = dns_cfg.get("records") or []
    if dns_records:
        dns_rows = [
            [
                r.get("domain", "—"),
                r.get("type", "A"),
                r.get("target") or r.get("ip", "—"),
                f"{r.get('ttl', 3600)}s",
            ]
            for r in dns_records
        ]
    else:
        dns_rows = [["—", "—", "Domen yozuvlari mavjud emas", "—"]]

    sections.append({
        "title": "DNS: Domen yozuvlari va so'rovlar",
        "kind": "table",
        "columns": ["Domen", "Tur", "Manzil / Maqsad", "TTL"],
        "rows": dns_rows,
    })

    # 4. DHCP Pools & Leases
    from lab.services import resolve_dhcp

    try:
        _proj_res, all_leases = resolve_dhcp(project)
        my_leases = [l for l in all_leases if l.get("server") == name]
    except Exception:
        my_leases = []

    pools = dhcp_cfg.get("pools") or (cfg.get("dhcp_server") or {}).get("pools") or []
    if pools:
        dhcp_rows = []
        for p in pools:
            iface = p.get("iface", "—")
            rng = f"{p.get('start', '—')} - {p.get('end', '—')}"
            gw = p.get("gateway", "—")
            dns_opt = p.get("dns") or p.get("dns_server") or "—"
            lease_dur = f"{p.get('lease', 3600)}s"
            matched_leases = [l for l in my_leases if l.get("server_iface") == iface]
            active_info = f"{len(matched_leases)} ta faol"
            if matched_leases:
                active_info += f" ({', '.join(l['client'] + ':' + l['ip'] for l in matched_leases[:2])})"
            dhcp_rows.append([iface, rng, gw, dns_opt, lease_dur, active_info])
    else:
        dhcp_rows = [["—", "—", "—", "—", "—", "DHCP manzillar hovuzi sozlanmagan"]]

    sections.append({
        "title": "DHCP: Faol lizinglar va manzillar hovuzi",
        "kind": "table",
        "columns": ["Hovuz / Interfeys", "Start - End", "Gateway", "Option 6 DNS", "Lizing muddati", "Faol lizinglar"],
        "rows": dhcp_rows,
    })

    # 5. Syslog Buffer (UDP 514)
    syslog_buf = syslog_cfg.get("buffer") or []
    if syslog_buf:
        syslog_rows = [
            [
                b.get("timestamp", "—"),
                b.get("source", "—"),
                b.get("facility", "SYS"),
                f"{b.get('severity', 6)} ({b.get('severity_name', 'INFO')})",
                b.get("message", "—"),
            ]
            for b in syslog_buf
        ]
    else:
        syslog_rows = [["—", "—", "—", "—", "Qabul qilingan tizim jurnallari mavjud emas (Buffer bo'sh)"]]

    sections.append({
        "title": "Syslog: Qabul qilingan tizim jurnallari (UDP 514)",
        "kind": "table",
        "columns": ["Vaqt", "Manba", "Facility", "Severity", "Xabar"],
        "rows": syslog_rows,
    })

    # 6. TFTP Firmware & Images Repository
    tftp_files = tftp_cfg.get("files") or {}
    if tftp_files:
        tftp_rows = []
        for fname, fval in tftp_files.items():
            sz = fval.get("size", len(fval.get("content", ""))) if isinstance(fval, dict) else len(str(fval))
            ftype = fval.get("type", "file") if isinstance(fval, dict) else "text"
            tftp_rows.append([fname, f"{sz:,} B", ftype.upper(), "TAYYOR (Ready)"])
    else:
        tftp_rows = [["—", "—", "—", "Fayllar ombori bo'sh"]]

    sections.append({
        "title": "TFTP: Fayllar va IOS obrazlar ombori",
        "kind": "table",
        "columns": ["Fayl nomi", "Hajmi (bayt)", "Turi", "Holat"],
        "rows": tftp_rows,
    })

    # 7. AAA Users & Authentication
    aaa_users = aaa_cfg.get("users") or []
    if aaa_users:
        aaa_rows = [
            [
                u.get("username", "—"),
                "••••••••",
                f"Privilege {u.get('privilege', 1)}",
                u.get("role", "user").upper(),
            ]
            for u in aaa_users
        ]
    else:
        aaa_rows = [["—", "—", "—", "Foydalanuvchilar mavjud emas"]]

    sections.append({
        "title": "AAA: Foydalanuvchilar va autentifikatsiya",
        "kind": "table",
        "columns": ["Foydalanuvchi", "Parol", "Huquq darajasi (Privilege)", "Rol"],
        "rows": aaa_rows,
    })

    return sections
