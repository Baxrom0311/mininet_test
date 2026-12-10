"""Multi-Device Cluster CLI va Broadcast Terminal Runner tizimi.

Ushbu modul barcha tarmoq qurilmalarida (routerlar, switchlar, hostlar, serverlar)
bir vaqtning o'zida parallel buyruqlarni (ThreadPoolExecutor orqali) bajarish,
natijalarni yig'ish va diagnostika aliaslarini (show ip route, show ip int brief,
ip a, ping, traceroute va h.k.) qo'llab-quvvatlash uchun xizmat qiladi.
"""

from __future__ import annotations

from concurrent.futures import ThreadPoolExecutor, as_completed
import shlex
import shutil
import subprocess
import time
from typing import Any, Dict, List, Optional, Tuple


DIAGNOSTIC_PRESETS = [
    {
        "id": "show_ip_route",
        "name": "Routing Table (show ip route)",
        "command": "show ip route",
        "target_group": "routers",
        "description": "Barcha routerlarda marshrutlash jadvalini (FIB/RIB) tekshirish",
    },
    {
        "id": "show_ip_int_brief",
        "name": "Interface Brief (show ip int brief)",
        "command": "show ip int brief",
        "target_group": "all",
        "description": "Barcha qurilmalarning IP va interfeys holatlari qisqacha",
    },
    {
        "id": "ip_addr",
        "name": "IP Address (ip a)",
        "command": "ip a",
        "target_group": "all",
        "description": "Barcha interfeyslar, MAC va IP manzillarini ko'rish",
    },
    {
        "id": "ip_route",
        "name": "Kernel Routes (ip r)",
        "command": "ip r",
        "target_group": "hosts",
        "description": "Host va serverlarning Linux yadrosi marshrutlari",
    },
    {
        "id": "ospf_neighbors",
        "name": "OSPF Qo'shnilari (show ip ospf neighbor)",
        "command": "show ip ospf neighbor",
        "target_group": "routers",
        "description": "OSPF routing qo'shnichilik holatini tekshirish",
    },
    {
        "id": "bgp_summary",
        "name": "BGP Sessiyalari (show bgp summary)",
        "command": "show bgp summary",
        "target_group": "routers",
        "description": "BGP seanslari va qabul qilingan prefikslar",
    },
    {
        "id": "flows",
        "name": "OpenFlow Oqimlari (flows)",
        "command": "flows",
        "target_group": "switches",
        "description": "Switchlardagi OpenFlow oqim qoidalarini (Flow-table) ko'rish",
    },
    {
        "id": "fdb",
        "name": "MAC Jadvali (fdb)",
        "command": "fdb",
        "target_group": "switches",
        "description": "Switch L2 o'rganilgan MAC manzillar jadvali",
    },
    {
        "id": "arp",
        "name": "ARP Jadvali (arp)",
        "command": "arp",
        "target_group": "all",
        "description": "IP va MAC moslik jadvali (ARP cache)",
    },
    {
        "id": "ping_mesh",
        "name": "Ping Testi (ping)",
        "command": "ping",
        "target_group": "hosts",
        "description": "Tugunlararo tarmoq ulanishini tekshirish",
    },
    {
        "id": "traceroute",
        "name": "Traceroute (traceroute)",
        "command": "traceroute",
        "target_group": "hosts",
        "description": "Paket yo'li va oraliq tugunlar (xoplar) tahlili",
    },
]


class _DummyShell:
    """DemoDriver shell_exec uchun engil adapter."""

    def __init__(self):
        self.output: List[str] = []
        self.busy = None

    def out(self, s: str):
        self.output.append(s)

    def finish(self):
        pass

    def on_exit(self):
        pass


def get_device_groups(driver_or_project: Any) -> Dict[str, List[str]]:
    """Loyiha qurilmalarini turlari bo'yicha guruhlaydi.

    Qaytaradi:
        {
            "all": [...],
            "routers": [...],
            "switches": [...],
            "hosts": [...],
            "l3": [...],
            "l2": [...],
        }
    """
    if driver_or_project is None:
        return {"all": [], "routers": [], "switches": [], "hosts": [], "l3": [], "l2": []}

    project = getattr(driver_or_project, "project", None) or driver_or_project
    if not isinstance(project, dict):
        return {"all": [], "routers": [], "switches": [], "hosts": [], "l3": [], "l2": []}

    devices = project.get("devices") or {}
    all_devs = list(devices.keys())
    routers = [d for d, info in devices.items() if info.get("type") in ("router", "sdnrouter")]
    switches = [d for d, info in devices.items() if info.get("type") in ("switch", "p4switch", "wifiap")]
    hosts = [d for d, info in devices.items() if info.get("type") in ("host", "server")]
    l3 = [d for d, info in devices.items() if info.get("type") in ("router", "sdnrouter", "host", "server")]
    l2 = [d for d, info in devices.items() if info.get("type") in ("switch", "p4switch", "wifiap")]

    return {
        "all": all_devs,
        "routers": routers,
        "switches": switches,
        "hosts": hosts,
        "l3": l3,
        "l2": l2,
    }


def _resolve_target_device_and_ip(project: dict, target: str) -> Tuple[Optional[str], Optional[str]]:
    """Berilgan target (nomi yoki IP) bo'yicha qurilma nomi va uning IP manzilini topadi."""
    devices = project.get("devices") or {}

    # 1. Target to'g'ridan-to'g'ri qurilma nomi bo'lsa
    if target in devices:
        dev_info = devices[target]
        cfg_ifs = (dev_info.get("config") or {}).get("interfaces") or {}
        for if_data in cfg_ifs.values():
            raw_ip = (if_data or {}).get("ip")
            if raw_ip and raw_ip != "dhcp":
                ip_str = raw_ip.split("/")[0]
                return target, ip_str
        return target, None

    # 2. Target IP manzil bo'lsa, qaysi qurilmaga tegishli ekanini qidiramiz
    for dev_name, dev_info in devices.items():
        cfg_ifs = (dev_info.get("config") or {}).get("interfaces") or {}
        for if_data in cfg_ifs.values():
            raw_ip = (if_data or {}).get("ip")
            if raw_ip and raw_ip != "dhcp":
                ip_str = raw_ip.split("/")[0]
                if ip_str == target:
                    return dev_name, ip_str

    # 3. Qurilma topilmadi, lekin target o'zi to'g'ri IP bo'lishi mumkin
    return None, target


def _parse_ping_args(command: str) -> Tuple[Optional[str], int, float]:
    """ping buyrug'idan maqsad, count va timeout qiymatlarini ajratadi."""
    tokens = command.strip().split()
    count = 3
    timeout = 2.0
    target = None

    i = 1
    while i < len(tokens):
        t = tokens[i]
        if t in ("-c", "-count") and i + 1 < len(tokens):
            try:
                count = max(1, min(int(tokens[i + 1]), 50))
            except ValueError:
                pass
            i += 2
        elif t in ("-W", "-w", "-timeout") and i + 1 < len(tokens):
            try:
                timeout = max(0.2, min(float(tokens[i + 1]), 30.0))
            except ValueError:
                pass
            i += 2
        elif not t.startswith("-") and target is None:
            target = t
            i += 1
        else:
            i += 1

    return target, count, timeout


def _parse_trace_args(command: str) -> Tuple[Optional[str], float]:
    """traceroute buyrug'idan maqsad va timeout qiymatlarini ajratadi."""
    tokens = command.strip().split()
    target = None
    timeout = 5.0

    i = 1
    while i < len(tokens):
        t = tokens[i]
        if t in ("-w", "-W", "-timeout") and i + 1 < len(tokens):
            try:
                timeout = max(0.5, min(float(tokens[i + 1]), 30.0))
            except ValueError:
                pass
            i += 2
        elif not t.startswith("-") and target is None:
            target = t
            i += 1
        else:
            i += 1

    return target, timeout


def _find_default_peer(project: dict, dev_name: str) -> Optional[str]:
    """Dev uchun boshqa mos keluvchi sherik qurilmani topadi."""
    devices = project.get("devices") or {}
    for other in devices:
        if other != dev_name and devices[other].get("type") in ("host", "server", "router"):
            return other
    return None


def exec_single_device(driver: Any, dev_name: str, command: str, timeout: float = 5.0) -> Dict[str, Any]:
    """Bitta qurilmada diagnostika aliaslari yoki bash/CLI buyrug'ini bajaradi."""
    start_t = time.perf_counter()

    if not driver or not getattr(driver, "running", False):
        elapsed = round((time.perf_counter() - start_t) * 1000.0, 2)
        return {
            "output": "",
            "error": "Tarmoq ishga tushirilmagan",
            "returncode": 1,
            "elapsed_ms": elapsed,
            "ok": False,
        }

    project = getattr(driver, "project", {}) or {}
    devices = project.get("devices") or {}

    if dev_name not in devices and not (hasattr(driver, "net") and dev_name in driver.net):
        elapsed = round((time.perf_counter() - start_t) * 1000.0, 2)
        return {
            "output": "",
            "error": f"Qurilma topilmadi: {dev_name}",
            "returncode": 1,
            "elapsed_ms": elapsed,
            "ok": False,
        }

    dev_info = devices.get(dev_name, {})
    dev_type = dev_info.get("type", "host")

    line = command.strip()
    if not line:
        elapsed = round((time.perf_counter() - start_t) * 1000.0, 2)
        return {
            "output": "",
            "error": "Bo'sh buyruq",
            "returncode": 1,
            "elapsed_ms": elapsed,
            "ok": False,
        }

    # ────────────────────────── ALIAS VA BUYRUQ QAYTA ISHLASH ──────────────────────────
    is_real = getattr(driver, "name", "") == "real" or hasattr(driver, "net")

    # 1. PING buyrug'i
    if line.startswith("ping"):
        target, count, ping_timeout = _parse_ping_args(line)
        if not target:
            target = _find_default_peer(project, dev_name)
            if not target:
                elapsed = round((time.perf_counter() - start_t) * 1000.0, 2)
                return {
                    "output": "",
                    "error": "ping: manzil yoki qurilma ko'rsatilmagan (Masalan: ping h2)",
                    "returncode": 1,
                    "elapsed_ms": elapsed,
                    "ok": False,
                }

        target_dev, target_ip = _resolve_target_device_and_ip(project, target)
        dst_name = target_dev or target

        # Real Mininet
        if is_real and hasattr(driver, "ping"):
            try:
                # driver.ping qurilmalar orasidagi pingni hisoblaydi
                res = driver.ping(dev_name, dst_name, count=count, timeout=ping_timeout)
                elapsed = round((time.perf_counter() - start_t) * 1000.0, 2)
                out_lines = [
                    f"PING {target} ({res.get('dst_ip', target_ip or target)}) 56(84) bytes of data.",
                    res.get("summary", ""),
                ]
                if res.get("raw"):
                    out_lines = [res["raw"]]
                return {
                    "output": "\n".join(out_lines) + "\n",
                    "error": res.get("error", "") if not res.get("ok") else "",
                    "returncode": 0 if res.get("ok") else 1,
                    "elapsed_ms": elapsed,
                    "ok": bool(res.get("ok")),
                }
            except Exception as e:
                elapsed = round((time.perf_counter() - start_t) * 1000.0, 2)
                return {
                    "output": "",
                    "error": str(e),
                    "returncode": 1,
                    "elapsed_ms": elapsed,
                    "ok": False,
                }

        # Demo Driver
        if hasattr(driver, "ping"):
            try:
                res = driver.ping(dev_name, dst_name, count=count, timeout=ping_timeout)
                elapsed = round((time.perf_counter() - start_t) * 1000.0, 2)
                dst_display = res.get("dst_ip") or target_ip or target
                lines_out = [
                    f"PING {target} ({dst_display}) 56(84) bytes of data.",
                ]
                if res.get("ok"):
                    for i in range(1, res.get("transmitted", count) + 1):
                        lines_out.append(f"64 bytes from {dst_display}: icmp_seq={i} ttl=64 time={res.get('rtt_avg_ms', 1.0)} ms")
                    lines_out.append(f"\n--- {target} ping statistics ---")
                    lines_out.append(res.get("summary", f"{count} packets transmitted, {count} received, 0% packet loss"))
                    return {
                        "output": "\n".join(lines_out) + "\n",
                        "error": "",
                        "returncode": 0,
                        "elapsed_ms": elapsed,
                        "ok": True,
                    }
                else:
                    lines_out.append(f"\n--- {target} ping statistics ---")
                    lines_out.append(res.get("summary", f"{count} packets transmitted, 0 received, 100% packet loss"))
                    return {
                        "output": "\n".join(lines_out) + "\n",
                        "error": res.get("error", "Packet loss 100%"),
                        "returncode": 1,
                        "elapsed_ms": elapsed,
                        "ok": False,
                    }
            except Exception as e:
                elapsed = round((time.perf_counter() - start_t) * 1000.0, 2)
                return {
                    "output": "",
                    "error": str(e),
                    "returncode": 1,
                    "elapsed_ms": elapsed,
                    "ok": False,
                }

    # 2. TRACEROUTE buyrug'i
    if line.startswith(("traceroute", "tracert")):
        target, trace_timeout = _parse_trace_args(line)
        if not target:
            target = _find_default_peer(project, dev_name)
            if not target:
                elapsed = round((time.perf_counter() - start_t) * 1000.0, 2)
                return {
                    "output": "",
                    "error": "traceroute: manzil ko'rsatilmagan (Masalan: traceroute pc2)",
                    "returncode": 1,
                    "elapsed_ms": elapsed,
                    "ok": False,
                }

        target_dev, target_ip = _resolve_target_device_and_ip(project, target)
        dst_name = target_dev or target

        if hasattr(driver, "traceroute"):
            try:
                res = driver.traceroute(dev_name, dst_name)
                elapsed = round((time.perf_counter() - start_t) * 1000.0, 2)
                dst_display = res.get("dst_ip") or target_ip or target
                lines_out = [
                    f"traceroute to {target} ({dst_display}), 30 hops max, 60 byte packets",
                ]
                for h in res.get("hops", []):
                    hop_num = h.get("hop", 1)
                    hop_dev = h.get("device", "")
                    hop_ip = h.get("ip", "")
                    hop_rtt = h.get("rtt_ms", 1.0)
                    lines_out.append(f" {hop_num}  {hop_dev} ({hop_ip})  {hop_rtt} ms")

                if not res.get("hops"):
                    lines_out.append(f" 1  * * * Request timed out.")

                return {
                    "output": "\n".join(lines_out) + "\n",
                    "error": res.get("error", "") if not res.get("ok") else "",
                    "returncode": 0 if res.get("ok") else 1,
                    "elapsed_ms": elapsed,
                    "ok": bool(res.get("ok")),
                }
            except Exception as e:
                elapsed = round((time.perf_counter() - start_t) * 1000.0, 2)
                return {
                    "output": "",
                    "error": str(e),
                    "returncode": 1,
                    "elapsed_ms": elapsed,
                    "ok": False,
                }

    # 3. L2 Switch uchun IP buyruqlari filtri
    if dev_type in ("switch", "wifiap") and line in ("show ip route", "show ip routes", "ip r", "ip route"):
        elapsed = round((time.perf_counter() - start_t) * 1000.0, 2)
        return {
            "output": f"{dev_name} (L2 Switch): IP routing jadvali mavjud emas. 'flows' yoki 'fdb' buyrug'ini ishlating.\n",
            "error": "",
            "returncode": 0,
            "elapsed_ms": elapsed,
            "ok": True,
        }

    # 4. Standart foydali Linux diagnostika buyruqlari (hostname, uname, uptime)
    if not is_real:
        if line == "hostname":
            elapsed = round((time.perf_counter() - start_t) * 1000.0, 2)
            return {"output": f"{dev_name}\n", "error": "", "returncode": 0, "elapsed_ms": elapsed, "ok": True}
        if line.startswith("uname"):
            elapsed = round((time.perf_counter() - start_t) * 1000.0, 2)
            return {"output": f"Linux {dev_name} 6.8.0-netlab x86_64 GNU/Linux\n", "error": "", "returncode": 0, "elapsed_ms": elapsed, "ok": True}
        if line == "uptime":
            elapsed = round((time.perf_counter() - start_t) * 1000.0, 2)
            return {"output": f" 12:00:00 up 1 day, 2 users, load average: 0.05, 0.02, 0.01 ({dev_name})\n", "error": "", "returncode": 0, "elapsed_ms": elapsed, "ok": True}
        if line.startswith("echo "):
            elapsed = round((time.perf_counter() - start_t) * 1000.0, 2)
            return {"output": line[5:] + "\n", "error": "", "returncode": 0, "elapsed_ms": elapsed, "ok": True}

    # 5. Real Mininet execution (mnexec yoki node.cmd)
    if is_real and hasattr(driver, "net"):
        node = driver.net.get(dev_name)
        if node:
            # Mininet routerda vtysh / boshqa qurilmalar uchun argv ro'yxati (shell=False, bash -c yo'q)
            fallback_argv = None
            if dev_type == "router" and line.startswith(("show ", "vtysh")):
                cmd_argv = ["vtysh", "-N", dev_name, "-c", line]
            elif dev_type in ("host", "server") and line in ("show ip route", "show ip routes"):
                cmd_argv = ["ip", "route", "show"]
            elif dev_type in ("host", "server") and line in ("show ip int brief", "show int brief"):
                cmd_argv = ["ip", "-br", "addr", "show"]
                fallback_argv = ["ip", "addr", "show"]
            elif dev_type in ("switch", "wifiap") and line == "flows":
                cmd_argv = ["ovs-ofctl", "-O", "OpenFlow13", "dump-flows", dev_name]
            elif dev_type in ("switch", "wifiap") and line == "fdb":
                cmd_argv = ["ovs-appctl", "fdb/show", dev_name]
            else:
                try:
                    cmd_argv = shlex.split(line)
                except ValueError as e:
                    elapsed = round((time.perf_counter() - start_t) * 1000.0, 2)
                    return {
                        "output": "",
                        "error": f"Buyruq sintaksisi noto'g'ri: {e}",
                        "returncode": 1,
                        "elapsed_ms": elapsed,
                        "ok": False,
                    }
                if not cmd_argv:
                    elapsed = round((time.perf_counter() - start_t) * 1000.0, 2)
                    return {
                        "output": "",
                        "error": "Bo'sh buyruq",
                        "returncode": 1,
                        "elapsed_ms": elapsed,
                        "ok": False,
                    }

            # mnexec orqali bevosita argv bilan bajarish (bash -c siz, xavfsiz)
            mnexec_path = shutil.which("mnexec")
            pid = getattr(node, "pid", None)
            if mnexec_path and pid:
                try:
                    proc = subprocess.run(
                        [mnexec_path, "-a", str(pid), *cmd_argv],
                        capture_output=True,
                        text=True,
                        timeout=timeout,
                    )
                    if proc.returncode != 0 and fallback_argv is not None:
                        proc = subprocess.run(
                            [mnexec_path, "-a", str(pid), *fallback_argv],
                            capture_output=True,
                            text=True,
                            timeout=timeout,
                        )
                    elapsed = round((time.perf_counter() - start_t) * 1000.0, 2)
                    return {
                        "output": proc.stdout,
                        "error": proc.stderr,
                        "returncode": proc.returncode,
                        "elapsed_ms": elapsed,
                        "ok": proc.returncode == 0,
                    }
                except subprocess.TimeoutExpired:
                    elapsed = round((time.perf_counter() - start_t) * 1000.0, 2)
                    return {
                        "output": "",
                        "error": f"Buyruq vaqti tugadi ({timeout}s)",
                        "returncode": 124,
                        "elapsed_ms": elapsed,
                        "ok": False,
                    }
                except Exception:
                    # Fallback to node.cmd
                    pass

            if hasattr(node, "cmd"):
                try:
                    out = node.cmd(shlex.join(cmd_argv))
                    elapsed = round((time.perf_counter() - start_t) * 1000.0, 2)
                    return {
                        "output": out or "",
                        "error": "",
                        "returncode": 0,
                        "elapsed_ms": elapsed,
                        "ok": True,
                    }
                except Exception as e:
                    elapsed = round((time.perf_counter() - start_t) * 1000.0, 2)
                    return {
                        "output": "",
                        "error": str(e),
                        "returncode": 1,
                        "elapsed_ms": elapsed,
                        "ok": False,
                    }

    # 6. DemoDriver shell_exec
    if hasattr(driver, "shell_exec"):
        sh = _DummyShell()
        try:
            res = driver.shell_exec(sh, dev_name, "default", line)
            elapsed = round((time.perf_counter() - start_t) * 1000.0, 2)
            out = res or ""
            if sh.output:
                out = "\n".join(sh.output) + ("\n" + out if out else "")
            ok = not out.startswith("xato:") and "topilmadi" not in out
            return {
                "output": out,
                "error": out if not ok else "",
                "returncode": 0 if ok else 1,
                "elapsed_ms": elapsed,
                "ok": ok,
            }
        except Exception as e:
            elapsed = round((time.perf_counter() - start_t) * 1000.0, 2)
            return {
                "output": "",
                "error": str(e),
                "returncode": 1,
                "elapsed_ms": elapsed,
                "ok": False,
            }

    # 7. Oddiy fallback
    elapsed = round((time.perf_counter() - start_t) * 1000.0, 2)
    return {
        "output": f"[{dev_name}]: {line}\n",
        "error": "",
        "returncode": 0,
        "elapsed_ms": elapsed,
        "ok": True,
    }


def exec_cluster_command(
    driver: Any,
    devices: Optional[List[str]] = None,
    command: str = "",
    timeout: float = 5.0,
) -> Dict[str, Dict[str, Any]]:
    """Barcha ko'rsatilgan qurilmalarda bir vaqtning o'zida buyruqlarni parallel bajaradi.

    Args:
        driver: NetLab Driver obyekti (DemoDriver yoki MininetDriver).
        devices: Maqsadli qurilmalar ro'yxati (None yoki 'all' bo'lsa barchasi).
        command: Bajariladigan diagnostika yoki terminal buyrug'i.
        timeout: Har bir qurilma uchun maksimal kutish vaqti (soniya).

    Returns:
        dict[str, dict]: Har bir qurilma nomi bo'yicha natija:
            {
                "r1": {"output": "...", "error": "...", "returncode": 0, "elapsed_ms": 1.2, "ok": True},
                "pc1": {"output": "...", "error": "...", "returncode": 0, "elapsed_ms": 0.8, "ok": True},
                ...
            }
    """
    if not driver or not getattr(driver, "running", False):
        target_list: List[str] = []
        if isinstance(devices, list):
            target_list = devices
        elif driver and getattr(driver, "project", None):
            target_list = list(driver.project.get("devices", {}).keys())

        return {
            dev: {
                "output": "",
                "error": "Tarmoq ishga tushirilmagan",
                "returncode": 1,
                "elapsed_ms": 0.0,
                "ok": False,
            }
            for dev in target_list
        }

    project = getattr(driver, "project", {}) or {}
    all_known_devices = list(project.get("devices", {}).keys())

    # Maqsadli qurilmalarni aniqlash
    target_devs: List[str] = []
    if devices is None or devices == "all" or devices == ["*"] or devices == "*":
        target_devs = all_known_devices
    elif isinstance(devices, str):
        target_devs = [d.strip() for d in devices.split(",") if d.strip()]
    elif isinstance(devices, (list, tuple, set)):
        target_devs = list(devices)
    else:
        target_devs = all_known_devices

    if not target_devs:
        return {}

    results: Dict[str, Dict[str, Any]] = {}
    max_workers = min(32, max(len(target_devs), 1))

    with ThreadPoolExecutor(max_workers=max_workers) as executor:
        future_to_dev = {
            executor.submit(exec_single_device, driver, dev, command, timeout): dev
            for dev in target_devs
        }
        for future in as_completed(future_to_dev):
            dev = future_to_dev[future]
            try:
                res = future.result()
                results[dev] = res
            except Exception as exc:
                results[dev] = {
                    "output": "",
                    "error": f"Klaster ijro xatosi: {exc}",
                    "returncode": 1,
                    "elapsed_ms": 0.0,
                    "ok": False,
                }

    # Boshlang'ich tartibni saqlab qaytaramiz
    return {dev: results.get(dev, {}) for dev in target_devs}
