"""Demo driver — Mininet'siz, modelning o'zida soddalashtirilgan L2/L3 simulyatsiya.

Maqsad: UI'ni istalgan kompyuterda (Windows ham) ochib, topologiya qurish,
qurilmaga kirish, ping/traceroute bilan yo'lni ko'rish va paket animatsiyasini
sinash. Haqiqiy tarmoq emas — o'lchovlar uchun real driverdan foydalaning.

Soddalashtirishlar:
  * L2 domen: switch / P4 switch / SDN switch orqali BFS (802.1Q VLAN access/trunk; STP yo'q).
  * Host: ulangan subnet + default gateway (+ statik marshrutlar).
  * Router (FRR): ulangan + statik; dinamik daemon (ospfd/bgpd/ripd/isisd/...)
    yoqilgan routerlar bir-biridan barcha subnetlarni "o'rganadi" (hop soni).
  * SDN router: ulangan + statik marshrutlar.
"""

import copy
import ipaddress
import random
import re
import threading
import time
from collections import deque

from lab.model import (DEVICE_TYPES, device_mac, ifname, link_ports,
                       normalize_link_params, parse_ifname, switch_port_cfg, validate_project,
                       vlan_egress, vlan_ingress)
from lab.wifi import link_estimate as wifi_link_estimate
from .base import BaseDriver, DriverError, Terminal

DYNAMIC = {"ospfd": "OSPF", "bgpd": "BGP", "ripd": "RIP", "isisd": "IS-IS",
           "ospf6d": "OSPFv3", "eigrpd": "EIGRP"}


def _ms(v):
    m = re.match(r"([\d.]+)\s*(us|ms|s)?", str(v or "0"))
    if not m:
        return 0.0
    x = float(m.group(1))
    return {"us": x / 1000, "s": x * 1000}.get(m.group(2) or "ms", x)


def _rate_bps(v):
    """Tezlik satrini (masalan '5Mbps', '64kbps', '100K') bit/sekundga o'tkazadi."""
    if v is None:
        return 0.0
    if isinstance(v, (int, float)):
        return max(0.0, float(v))
    m = re.match(r"^\s*([\d.]+)\s*([a-zA-Z/]+)?\s*$", str(v))
    if not m:
        return 0.0
    val = float(m.group(1))
    unit = (m.group(2) or "bps").lower()
    mult = {
        "bps": 1.0, "b": 1.0,
        "k": 1e3, "kb": 1e3, "kbps": 1e3, "kbit": 1e3,
        "m": 1e6, "mb": 1e6, "mbps": 1e6, "mbit": 1e6,
        "g": 1e9, "gb": 1e9, "gbps": 1e9, "gbit": 1e9,
    }.get(unit, 1.0)
    return max(0.0, val * mult)


def _link_delay_ms(link):
    """Linkning bir tomonlama kechikishini (ms) qaytaradi; masofa berilgan bo'lsa
    tarqalish kechikishi (masofa / 200000 km/s) dan kam bo'lmasligini kafolatlaydi."""
    lp = (link or {}).get("params") or {}
    delay_str = lp.get("delay")
    configured = max(0.0, _ms(delay_str)) if delay_str is not None else 1.0
    dist_km = lp.get("distance_km")
    if dist_km is None:
        dist_km = lp.get("fiber_distance_km")
    if dist_km is None and isinstance(link, dict):
        dist_km = link.get("distance_km")
    if dist_km is not None:
        try:
            d_km = max(0.0, float(dist_km))
        except (TypeError, ValueError):
            d_km = 0.0
        if d_km > 0.0:
            medium = str(lp.get("medium") or "wire").lower().strip()
            speed_km_s = 299792.458 if medium in ("air", "wireless", "microwave", "freespace", "satellite") else 200000.0
            prop_ms = (d_km / speed_km_s) * 1000.0
            if delay_str is None:
                return prop_ms
            return max(configured, prop_ms)
    return configured


class Net:
    """Loyiha modelidan L3 forwarding hisoblovchi yordamchi."""

    def __init__(self, project, resolve=True, ip_version=None):
        if ip_version is not None:
            from lab.addressing import project_for_family
            project = project_for_family(project, ip_version)
        if resolve:
            from lab.services import has_dhcp_clients, resolve_dhcp
            if has_dhcp_clients(project):
                project = resolve_dhcp(project)[0]     # "dhcp" -> deterministik lizing manzillari
        self.p = project
        self.devs = project["devices"]
        self._if_cache = {}
        versions = {ipaddress.ip_interface(ic["ip"]).version
                    for d in self.devs.values()
                    for ic in ((d.get("config") or {}).get("interfaces") or {}).values()
                    if ic.get("ip") and ic["ip"] != "dhcp"}
        self.ip_version = ip_version if ip_version is not None else (6 if versions == {6} else 4)
        self._stp = None
        self._lag = None
        self.flow_key = None     # bond hash kaliti (analitik: (manba, manzil, ilova)); None — manba qurilma
        self.l2_why = None

    def lag_members(self):
        """{(switch, port): bond guruhi} (lab.lag)."""
        if self._lag is None:
            from lab.lag import member_ports
            self._lag = member_ports(self.p)
        return self._lag

    def stp(self):
        """Spanning tree holati (lab.stp.compute) — blocking portlar va storm domenlari.
        project["_stp_hold"] — konvergensiya davomida hali forwarding bo'lmagan portlar."""
        if self._stp is None:
            from lab.stp import compute
            self._stp = compute(self.p, self.p.get("_stp_hold") or ())
        return self._stp

    def ifaces(self, dev):
        """[(port, ifname, IPv4Interface | IPv6Interface | None)] — fizik port + uning VLAN
        subinterfeyslari (`<dev>-eth<port>.<vlan>`, config.interfaces'da IP bilan)."""
        if dev in self._if_cache:
            return self._if_cache[dev]
        cfg = self.devs[dev].get("config") or {}
        ics = cfg.get("interfaces") or {}
        out = []
        for port in sorted(self.ports_of(dev)):
            base = ifname(dev, port)
            names = [base] + sorted((k for k in ics if k.startswith(base + ".")),
                                    key=lambda k: parse_ifname(k)[2] or 0)
            for ifn in names:
                ip = (ics.get(ifn) or {}).get("ip")
                try:
                    out.append((port, ifn, ipaddress.ip_interface(ip) if ip and ip != "dhcp" else None))
                except ValueError:
                    out.append((port, ifn, None))
        if self.devs[dev].get("type") == "router" and cfg.get("vrrp"):
            from lab.vrrp import vip_ifaces        # VRRP master: VIP — shu interfeysning qo'shimcha manzili
            out += vip_ifaces(self.p, dev)
        self._if_cache[dev] = out
        return out

    def owner_of(self, ip):
        for name in self.devs:
            for port, ifn, ipi in self.ifaces(name):
                if ipi and ipi.ip == ip:
                    return name, port
        return None, None

    # ── keshlar: Net qisqa umrli (analitik har qadamda yangisini yaratadi); topologiya
    # (kabel uchlari) shu davrda o'zgarmaydi, kabel holati (up/Wi-Fi) esa keshlanmaydi ──
    def _topo(self):
        if getattr(self, "_topo_idx", None) is None:
            on, ports = {}, {}
            for lid, l in self.p["links"].items():
                a, b = l["a"], l["b"]
                on.setdefault((a["dev"], a["port"]), (lid, b["dev"], b["port"], "ab"))
                on.setdefault((b["dev"], b["port"]), (lid, a["dev"], a["port"], "ba"))
                ports.setdefault(a["dev"], {})[a["port"]] = (lid, b["dev"], b["port"])
                ports.setdefault(b["dev"], {})[b["port"]] = (lid, a["dev"], a["port"])
            self._topo_idx = (on, ports)
        return self._topo_idx

    def ports_of(self, dev):
        """link_ports(project, dev) bilan bir xil ({port: (lid, peer, peer_port)}), indekslangan."""
        return self._topo()[1].get(dev, {})

    def link_on(self, dev, port):
        return self._topo()[0].get((dev, port))

    def is_l2(self, dev):
        t = self.devs[dev]["type"]
        return t in ("switch", "p4switch", "wifiap")

    def link_ok(self, lid):
        """Kabel ishlaydimi: UP va (Wi-Fi bo'lsa) signal yetarli."""
        l = self.p["links"].get(lid)
        if not l or l.get("up") is False:
            return False
        if (l.get("params") or {}).get("medium") == "wifi":
            est = wifi_link_estimate(self.p, lid)
            return bool(est and est["ok"])
        return True

    def l2_reach(self, dev, port, tag=None):
        """Keshlangan (_l2_reach_raw). LAG bo'lsa natija oqim hash'iga (flow_key) bog'liq."""
        key = (dev, port, tag, self.flow_key if self.lag_members() else None)
        c = self.__dict__.setdefault("_l2_cache", {})
        if key not in c:
            before = self.l2_why
            self.l2_why = None
            out = self._l2_reach_raw(dev, port, tag)
            c[key] = (out, self.l2_why)
            if self.l2_why is None:
                self.l2_why = before
        out, why = c[key]
        if why is not None:
            self.l2_why = why
        return {k: list(v) for k, v in out.items()}

    def _l2_reach_raw(self, dev, port, tag=None):
        """dev:port'dan (802.1Q teg `tag`, None = tegsiz) chiqqan kadr L2 domenda yetadigan
        L3 so'nggi nuqtalar: {(dev, port, tag_kelganda): [(link_id, dir), ...]}.
        Switch portlari access/trunk qoidalari bo'yicha (model.vlan_ingress/egress)."""
        out = {}
        first = self.link_on(dev, port)
        if not first or not self.link_ok(first[0]):
            return out
        st = self.stp()
        lag = self.lag_members()
        q = deque([(first[1], first[2], tag, [(first[0], first[3])])])
        seen = set()
        while q:
            cur, inport, wtag, path = q.popleft()
            if not self.is_l2(cur):
                out.setdefault((cur, inport, wtag), path)
                continue
            if cur in st["storm"]:          # L2 halqa STP'siz — kadrlar cheksiz aylanadi
                self.l2_why = (f"{cur}: L2 halqa (STP o'chiq): broadcast storm "
                               f"[{', '.join(st['storm_cycle'].get(cur, []))}]")
                return {}
            if (cur, inport) in st["blocked"]:  # STP blocking port kadrni qabul qilmaydi
                continue
            cd = self.devs[cur]
            v = vlan_ingress(switch_port_cfg(cd, inport), wtag)
            if v is None or (cur, v) in seen:
                continue
            seen.add((cur, v))
            for p2 in sorted(self.ports_of(cur)):
                if p2 == inport:
                    continue
                ok, etag = vlan_egress(switch_port_cfg(cd, p2), v)
                if not ok or (cur, p2) in st["blocked"]:
                    continue
                g = lag.get((cur, p2))
                if g is not None:      # bond: oqim faqat hash tanlagan bitta a'zodan o'tadi
                    from lab.lag import choose, usable_members
                    pick = choose(g, usable_members(self.p, g, self.link_ok), dev, self.flow_key)
                    side = "a" if g["a"][0] == cur else "b"
                    if pick is None or g["ports_" + side][pick] != p2:
                        continue
                    if not self.link_ok(pick):
                        self.l2_why = f"{cur}: bond {g[side][1]} a'zosi {pick} uzildi (failover kutilmoqda)"
                        continue
                nxt = self.link_on(cur, p2)
                if nxt and self.link_ok(nxt[0]):
                    q.append((nxt[1], nxt[2], etag, path + [(nxt[0], nxt[3])]))
        return out

    def dyn_daemons(self, dev):
        d = self.devs[dev]
        if d["type"] != "router":
            return set()
        # bgpd — IGP emas: alohida path-vector modeli (lab/bgp.py), faqat sozlangan qo'shnilar bilan
        supported = {"ospf6d", "isisd"} if self.ip_version == 6 else set(DYNAMIC) - {"bgpd", "ospf6d"}
        return set((d.get("config") or {}).get("daemons", [])) & supported

    def adjacency(self, dev):
        """L3 qo'shnilar: [(port, ifname, my_ip, neighbor, neighbor_ip, link_path)]"""
        out = []
        for port, ifn, ipi in self.ifaces(dev):
            if not ipi:
                continue
            for (nd, np, tg), path in self.l2_reach(dev, port, parse_ifname(ifn)[2]).items():
                for pp, nifn, nip in self.ifaces(nd):
                    if pp == np and parse_ifname(nifn)[2] == tg and nip and nip.network == ipi.network:
                        out.append((port, ifn, ipi, nd, nip, path))
        return out

    def routes(self, dev):
        """[(network, via_ip|None, ifname, proto)] — kichik prefiksdan kattasiga emas, LPM bilan ishlatiladi.
        connected/static/IGP + BGP (AD bo'yicha birlashtiriladi). Net davomida keshlanadi."""
        c = self.__dict__.setdefault("_rt_cache", {})
        if dev not in c:
            c[dev] = self._routes_raw(dev)
        return list(c[dev])

    def _routes_raw(self, dev):
        base = self._base_routes(dev)
        b = self.bgp()[0].get(dev)
        if not b:
            return base
        from lab.bgp import merge_routes
        return merge_routes(base, b)

    def bgp(self):
        """(router -> BGP marshrutlari, router -> sessiyalar) — bir marta hisoblanadi (kesh)."""
        if self.ip_version == 6:
            return {}, {}
        if getattr(self, "_bgp_cache", None) is None:
            from lab.bgp import compute
            self._bgp_cache = compute(self)
        return self._bgp_cache

    def _base_routes(self, dev):
        d = self.devs[dev]
        cfg = d.get("config") or {}
        rt = []
        for port, ifn, ipi in self.ifaces(dev):
            if ipi:
                link = self.link_on(dev, port)
                if link and self.link_ok(link[0]):
                    rt.append((ipi.network, None, ifn, "connected"))
        for r in cfg.get("routes") or []:
            try:
                net = ipaddress.ip_network(r["prefix"], strict=False)
                via = ipaddress.ip_address(r["via"])
            except (ValueError, KeyError):
                continue
            ifn = next((x[2] for x in rt if x[1] is None and via in x[0]), None)
            if ifn:
                rt.append((net, via, ifn, "static"))
        if d["type"] in ("host", "server", "laptop", "workstation", "ipphone", "smartphone") and cfg.get("gateway"):
            try:
                gw = ipaddress.ip_address(cfg["gateway"])
                ifn = next((x[2] for x in rt if x[1] is None and gw in x[0]), None)
                if ifn:
                    rt.append((ipaddress.ip_network("::/0" if gw.version == 6 else "0.0.0.0/0"), gw, ifn, "static"))
            except ValueError:
                pass
        mine = self.dyn_daemons(dev)
        if "ospfd" in mine:
            from lab.ospf import routes as ospf_routes
            rt += ospf_routes(self, dev, {x[0] for x in rt})
            mine = mine - {"ospfd"}
        if mine == {"isisd"}:
            from lab.isis import routes as isis_routes
            return rt + isis_routes(self, dev, {x[0] for x in rt})
        if mine:
            known = {x[0] for x in rt}
            # BFS dinamik routerlar grafida (hop soni = metric)
            q = deque([(dev, None, None, 0)])
            seen = {dev}
            while q:
                cur, first_via, first_if, hops = q.popleft()
                if cur != dev:
                    for port, ifn, ipi in self.ifaces(cur):
                        lk = self.link_on(cur, port)
                        if not lk or not self.link_ok(lk[0]):
                            continue        # o'chgan interfeys tarmog'i e'lon qilinmaydi (OSPF/RIP kabi)
                        if ipi and ipi.network not in known:
                            known.add(ipi.network)
                            proto = DYNAMIC[sorted(mine)[0]]
                            rt.append((ipi.network, first_via, first_if, f"{proto} [{hops}]"))
                for port, ifn, myip, nd, nip, _path in self.adjacency(cur):
                    if nd in seen or not (self.dyn_daemons(nd) & mine) or self._other_as(cur, nd):
                        continue
                    seen.add(nd)
                    q.append((nd, first_via or nip.ip, first_if or ifn, hops + 1))
        return rt

    def _other_as(self, a, b):
        """IGP AS chegarasidan o'tmaydi (ikkalasida BGP asn bor va har xil)."""
        from lab.bgp import bgp_cfg
        x, y = bgp_cfg(self.devs[a]), bgp_cfg(self.devs[b])
        return bool(x and y and x["asn"] != y["asn"])

    def lookup(self, dev, dst):
        c = self.__dict__.setdefault("_lk_cache", {})
        k = (dev, dst)
        if k not in c:
            c[k] = self._lookup_raw(dev, dst)
        return c[k]

    def _lookup_raw(self, dev, dst):
        best = None
        for net, via, ifn, proto in self.routes(dev):
            if dst in net and (best is None or net.prefixlen > best[0].prefixlen):
                best = (net, via, ifn, proto)
        return best

    def forward(self, src_dev, dst, max_hops=64):
        """src_dev'dan dst IP'ga yo'l: (ok, sabab, hops[], link_path[], delay_ms).
        hops: [(device, ip)], link_path: [(link_id, dir)]. Net davomida keshlanadi
        (LAG bo'lsa oqim hash'i — flow_key — kalitga kiradi)."""
        c = self.__dict__.setdefault("_fw_cache", {})
        k = (src_dev, dst, max_hops, self.flow_key if self.lag_members() else None)
        if k not in c:
            c[k] = self._forward_raw(src_dev, dst, max_hops)
        ok, why, hops, links, delay = c[k]
        return ok, why, list(hops), list(links), delay

    def _forward_raw(self, src_dev, dst, max_hops=16):
        cur = src_dev
        hops, links, delay = [], [], 0.0
        for _ in range(max_hops):
            for port, ifn, ipi in self.ifaces(cur):
                if ipi and ipi.ip == dst:
                    return True, "ok", hops, links, delay
            if hops and self.devs[cur]["type"] in ("host", "server", "laptop", "workstation", "ipphone", "smartphone"):
                return False, f"{cur}: host paketni uzatmaydi", hops, links, delay
            r = self.lookup(cur, dst)
            if not r:
                return False, f"{cur}: marshrut yo'q (Destination Net Unreachable)", hops, links, delay
            net, via, ifn, proto = r
            nh = via or dst
            _d, port, vl = parse_ifname(ifn)
            reach = self.l2_reach(cur, port, vl)
            target = None
            for (nd, np, tg), path in reach.items():
                for pp, nifn, nip in self.ifaces(nd):
                    if pp == np and parse_ifname(nifn)[2] == tg and nip and nip.ip == nh:
                        target = (nd, path, nip.ip)
            if not target:
                neighbor = "NDP" if dst.version == 6 else "ARP"
                return False, self.l2_why or f"{cur}: {nh} {neighbor} javob bermadi (Destination Host Unreachable)", hops, links, delay
            nd, path, nip = target
            links += path
            for lid, _dir in path:
                delay += _link_delay_ms(self.p["links"][lid])
            hops.append((nd, str(nip)))
            cur = nd
        return False, "TTL tugadi (marshrut halqasi?)", hops, links, delay

    def nat_chain(self, src_dev, dst, hops):
        """Yo'ldagi NAT routerlar: [(router, outside_ip)] — paket ichki interfeysdan kirib
        outside interfeysdan chiqqan joylar (manba shu IP'ga almashtiriladi)."""
        chain = []
        if dst.version == 6:
            return chain
        for nd, ip_in in hops[:-1]:          # oxirgi hop — manzil qurilmaning o'zi
            out = ((self.devs[nd].get("config") or {}).get("nat") or {}).get("outside")
            if not out:
                continue
            r = self.lookup(nd, dst)
            ingress = next((ifn for _p, ifn, ipi in self.ifaces(nd) if ipi and str(ipi.ip) == ip_in), None)
            if r and r[2] == out and ingress != out:
                oip = next((ipi.ip for _p, ifn, ipi in self.ifaces(nd) if ifn == out and ipi), None)
                if oip:
                    chain.append((nd, oip))
        return chain

    def reply(self, src_dev, src_ip, dst_dev, dst, hops):
        """dst_dev'dan src'ga javob yo'li (NAT hisobga olingan): forward() bilan bir xil kortej.
        NAT bo'lsa javob avval oxirgi NAT routerning outside IP'siga boradi, u ichkariga uzatadi."""
        chain = self.nat_chain(src_dev, dst, hops)
        if not chain:
            return self.forward(dst_dev, src_ip)
        targets = [(r, ip) for r, ip in reversed(chain)]
        cur, all_h, all_l, tot = dst_dev, [], [], 0.0
        for i, (r, ip) in enumerate(targets + [(src_dev, src_ip)]):
            ok, why, h, l, dl = self.forward(cur, ip)
            all_h += h; all_l += l; tot += dl
            if not ok:
                return False, why, all_h, all_l, tot
            cur = r
        return True, "ok", all_h, all_l, tot

    def ip_of(self, dev):
        for _p, _i, ipi in self.ifaces(dev):
            if ipi:
                return ipi
        return None


class FakeShell(Terminal):
    """Satr tahrirlovchi soxta terminal (demo)."""

    def __init__(self, driver, name, shell):
        super().__init__()
        self.drv = driver
        self.name = name
        self.shell = shell
        self.buf = ""
        self.esc = 0
        self.busy = None
        self.history = []

    @property
    def prompt(self):
        t = self.drv.project["devices"][self.name]["type"]
        if t == "router" and self.shell in ("default", "vtysh"):
            return f"{self.name}# "
        if t == "p4switch" and self.shell in ("default", "cli"):
            return "RuntimeCmd: "
        return f"\x1b[1;36m{self.name}\x1b[0m:~# "

    def out(self, s):
        self.on_output(s.replace("\n", "\r\n").encode())

    def start(self):
        t = self.drv.project["devices"][self.name]["type"]
        self.out(f"\x1b[2mNetLab demo terminali — {self.name} ({DEVICE_TYPES[t]['label']}). "
                 f"'help' — buyruqlar.\x1b[0m\n")
        self.out(self.prompt)

    def write(self, data):
        for ch in data.decode(errors="ignore"):
            if self.esc:
                self.esc = 0 if (ch.isalpha() or ch == "~") else self.esc
                continue
            if ch == "\x1b":
                self.esc = 1
                continue
            if ch == "\x03":
                if self.busy:
                    self.busy.set()
                self.buf = ""
                self.out("^C\n" + ("" if self.busy else self.prompt))
                continue
            if self.busy:
                continue
            if ch in ("\r", "\n"):
                line = self.buf.strip()
                self.buf = ""
                self.out("\n")
                if line:
                    self.history.append(line)
                    self.run(line)
                else:
                    self.out(self.prompt)
            elif ch in ("\x7f", "\b"):
                if self.buf:
                    self.buf = self.buf[:-1]
                    self.out("\b \b")
            elif ch == "\x0c":
                self.out("\x1b[2J\x1b[H" + self.prompt + self.buf)
            elif ch >= " ":
                self.buf += ch
                self.out(ch)

    def run(self, line):
        try:
            res = self.drv.shell_exec(self, self.name, self.shell, line)
        except Exception as e:  # noqa: BLE001
            res = f"xato: {e}\n"
        if res is None:      # asinxron buyruq (ping) — o'zi prompt chiqaradi
            return
        self.out(res + self.prompt)

    def finish(self):
        self.busy = None
        self.out(self.prompt)


class DemoDriver(BaseDriver):
    name = "demo"

    def __init__(self, bus, seed=None):
        super().__init__(bus)
        self._seed = seed
        self._rng = random.Random(seed) if seed is not None else None
        self._stop = threading.Event()
        self._stats_lock = threading.Lock()
        self._traffic = {}       # link_id -> [ab_bytes, ba_bytes] oxirgi sekundda
        self._traffic_pkts = {}  # link_id -> [ab_pkts, ba_pkts] oxirgi sekundda
        self._link_drops = {}    # link_id -> drops oxirgi sekundda
        self._arp = {}           # dev -> {ip: (mac, ifname)}
        self._fdb = {}           # switch -> {mac: port}
        self._port_counters = {}  # (dev, port) -> {"tx_pkts": int, "rx_pkts": int, "tx_bytes": int, "rx_bytes": int, "drops": int}

    def _rand(self):
        return self._rng if self._rng is not None else random

    def capabilities(self):
        return {"root": False, "mininet": False, "ovs": False, "frr": False, "p4": False,
                "p4c": False, "sdn": False, "tcpdump": False, "demo": True}

    # ---- start/stop ----
    def start(self, project):
        with self.lock:
            if self.running:
                raise DriverError("Tarmoq allaqachon ishlayapti")
            errors = validate_project(project)
            if errors:
                raise DriverError("; ".join(errors[:5]))
            self._set_project(project)
            eff_seed = self._seed if self._seed is not None else project.get("seed")
            self._rng = random.Random(eff_seed) if eff_seed is not None else None
            self.started_at = time.time()
            self._arp, self._fdb, self._traffic = {}, {}, {}
            self._traffic_pkts = {}
            self._link_drops = {}
            self._port_counters = {}
            self._stop.clear()
            threading.Thread(target=self._bg_loop, daemon=True).start()
        self.bus.log("ok", f"[demo] Tarmoq ishga tushdi: {len(project['devices'])} qurilma, "
                           f"{len(project['links'])} kabel")
        self._publish_state()
        return self.status()

    def stop(self):
        with self.lock:
            self._stop.set()
            self.project = None
            self.started_at = None
        self.bus.log("info", "[demo] Tarmoq to'xtatildi")
        self._publish_state()
        return self.status()

    # ---- jonli o'zgarishlar ----
    def _sync(self, project, *, collection=None, key=None, device_type=None):
        with self.lock:
            self._require_running()
            self._set_project(project, collection=collection, key=key, device_type=device_type)
            return {"ok": True}

    def add_device(self, project, name):
        r = self._sync(project, collection="devices", key=name)
        self.bus.log("ok", f"{name} qo'shildi", name)
        return r

    def remove_device(self, name):
        with self.lock:
            self._require_running()
            for port, (lid, _p, _pp) in list(link_ports(self.project, name).items()):
                self.project["links"].pop(lid, None)
                self._traffic.pop(lid, None)
                self._traffic_pkts.pop(lid, None)
                self._link_drops.pop(lid, None)
            self.project["devices"].pop(name, None)
            self._arp.pop(name, None)
            self._fdb.pop(name, None)
        return {"ok": True}

    def add_link(self, project, link_id):
        return self._sync(project, collection="links", key=link_id)

    def remove_link(self, link_id):
        with self.lock:
            self._require_running()
            self.project["links"].pop(link_id, None)
            self._traffic.pop(link_id, None)
            self._traffic_pkts.pop(link_id, None)
            self._link_drops.pop(link_id, None)
        return {"ok": True}

    def update_link(self, link_id, params=None, up=None):
        with self.lock:
            self._require_running()
            l = self.project["links"].get(link_id)
            if not l:
                raise DriverError(f"kabel {link_id} topilmadi")
            if up is not None and type(up) is not bool:
                raise DriverError("up: boolean required")
            normalized = normalize_link_params(params) if params is not None else None
            if params is not None:
                l["params"] = normalized
            if up is not None:
                l["up"] = up
        self.bus.publish({"type": "link", "link": link_id, "up": l.get("up", True), "params": l.get("params")})
        return {"ok": True, "link": l}

    def apply_device_config(self, project, name):
        r = self._sync(project, collection="devices", key=name)
        self.bus.log("ok", f"{name}: sozlama qo'llandi", name)
        return r

    # ---- inspect ----
    def inspect(self, name):
        with self.lock:
            self._require_running()
            d = self.project["devices"].get(name)
            if not d:
                raise DriverError(f"{name} yo'q")
            n = Net(self.project)
            t = d["type"]
            secs = []
            ports = link_ports(self.project, name)
            if DEVICE_TYPES[t]["l3"]:
                rows = []
                for port, ifn, ipi in n.ifaces(name):
                    lid = ports[port][0]
                    up = self.project["links"][lid].get("up") is not False
                    c = self._port_counters.get((name, port), {"tx_pkts": 0, "rx_pkts": 0, "drops": 0})
                    rows.append([ifn, "UP" if up else "DOWN", device_mac(d["id"], port),
                                 str(ipi) if ipi else "—", 1500, c["rx_pkts"], c["tx_pkts"], c["drops"]])
                secs.append({"title": "Interfeyslar", "kind": "table",
                             "columns": ["Interfeys", "Holat", "MAC", "IPv4", "MTU", "RX pkt", "TX pkt", "Drop"],
                             "rows": rows})
                cfg = d.get("config") or {}
                if "isisd" in (cfg.get("daemons") or []):
                    from lab.isis import neighbors
                    secs.append({"title": "IS-IS neighbors (model)", "kind": "table",
                                 "columns": ["Neighbor", "Interface", "State", "Level"],
                                 "rows": [[r[k] for k in ("neighbor", "interface", "state", "level")]
                                          for r in neighbors(n, name)]})
                if cfg.get("dhcp_server"):
                    from lab.services import resolve_dhcp
                    rows = [[x["mac"], x["ip"], x["client"], x["server_iface"]]
                            for x in resolve_dhcp(self.project)[1] if x["server"] == name]
                    secs.append({"title": "DHCP lizinglari", "kind": "table",
                                 "columns": ["MAC", "IP", "Mijoz", "Interfeys"], "rows": rows})
                if cfg.get("nat"):
                    secs.append({"title": "NAT", "kind": "text",
                                 "text": f"MASQUERADE: ichki interfeyslar -> {cfg['nat'].get('outside')} "
                                         f"({next((str(i.ip) for _p, f, i in n.ifaces(name) if f == cfg['nat'].get('outside') and i), '?')})"})
                if "pimd" in (cfg.get("daemons") or []):
                    from lab.mcast import demo_section
                    secs.append(demo_section(n, name))
                if cfg.get("firewall"):
                    from lab.firewall import chain_policy
                    fw = cfg["firewall"]
                    rows = [[i + 1, r.get("chain", "forward"), r.get("action"), r.get("proto") or "any",
                             r.get("src") or "*", r.get("dst") or "*", r.get("dport") or "", r.get("in") or "*",
                             r.get("out") or "*", r.get("state") or ""] for i, r in enumerate(fw.get("rules") or [])]
                    rows += [["siyosat", ch, chain_policy(d, ch), "", "", "", "", "", "", ""]
                             for ch in ("input", "forward", "output")]
                    secs.append({"title": "Firewall (ACL)", "kind": "table",
                                 "columns": ["#", "Zanjir", "Amal", "Proto", "Manba", "Manzil", "dport", "in", "out",
                                             "Holat"], "rows": rows})
                rt = n.routes(name)
                secs.append({"title": "Routing jadvali", "kind": "table",
                             "columns": ["Manzil", "Gateway", "Interfeys", "Protokol", "Metric"],
                             "rows": [[str(a), str(b) if b else "—", c, p, ""] for a, b, c, p in rt]})
                arp = self._arp.get(name, {})
                secs.append({"title": "ARP jadvali", "kind": "table",
                             "columns": ["IP", "MAC", "Interfeys", "Holat"],
                             "rows": [[ip, m, i, "REACHABLE"] for ip, (m, i) in arp.items()]})
                if t == "router":
                    secs.append({"title": "FRR: show ip route", "kind": "text", "text": self._show_ip_route(n, name)})
                    if "ospfd" in (cfg.get("daemons") or []):
                        ospf_rows = []
                        for port, ifn, myip, nd, nip, _path in n.adjacency(name):
                            if "ospfd" in n.dyn_daemons(nd):
                                rid = (n.devs[nd].get("config") or {}).get("ospf", {}).get("router_id") or f"1.1.0.{n.devs[nd]['id']}"
                                ospf_rows.append([rid, "Full", str(nip.ip), ifn])
                        if ospf_rows:
                            secs.append({"title": "OSPF neighbors (model)", "kind": "table",
                                         "columns": ["Neighbor ID", "State", "Address", "Interface"],
                                         "rows": ospf_rows})
                    if (d.get("config") or {}).get("vrrp"):
                        from lab.vrrp import model_rows
                        secs.append({"title": "VRRP (show vrrp)", "kind": "table",
                                     "columns": ["VRID", "Interfeys", "VIP", "Prioritet", "Holat", "Master"],
                                     "rows": model_rows(n.p, name)})
                    rows_b, sess = n.bgp()
                    if name in sess:
                        secs.append({"title": "FRR: show bgp summary", "kind": "table",
                                     "columns": ["Qo'shni", "AS", "Tur", "Holat", "PfxRcd"],
                                     "rows": [[x["neighbor"], x["remote_as"], x["type"], x["state"],
                                               x.get("prefixes", 0) if x["state"] == "Established" else "—"]
                                              for x in sess[name]]})
                        secs.append({"title": "FRR: show ip bgp", "kind": "table",
                                     "columns": ["Prefiks", "Next hop", "Interfeys", "AS_PATH / tur"],
                                     "rows": [[str(r[0]), str(r[1]), r[2], r[3]] for r in rows_b.get(name, [])]})
            if t == "server" or (d.get("config") or {}).get("services") or (d.get("config") or {}).get("server_role"):
                from lab.server_roles import server_inspect_sections
                secs.extend(server_inspect_sections(self.project, name, d, n))
            if t == "wifiap":
                rows = []
                for p_, (lid_, peer_, _pp) in sorted(ports.items()):
                    e_ = wifi_link_estimate(self.project, lid_)
                    if e_:
                        rows.append([lid_, peer_, e_["distance_m"], e_["rssi_dbm"], e_["snr_db"],
                                     e_["mcs"] if e_["ok"] else "—", e_["thr_mbps"]])
                secs.append({"title": "Radio (model): stansiyalar", "kind": "table",
                             "columns": ["Kabel", "Stansiya", "Masofa m", "RSSI dBm", "SNR dB", "MCS", "Taxminiy Mbit/s"],
                             "rows": rows})
            if t in ("switch", "p4switch", "sdnrouter", "wifiap"):
                rows = []
                for p, (lid, peer, pp) in sorted(ports.items()):
                    c = self._port_counters.get((name, p), {"tx_pkts": 0, "rx_pkts": 0, "tx_bytes": 0, "rx_bytes": 0, "drops": 0})
                    rows.append([p, ifname(name, p), f"{peer}:{pp}", c.get("rx_pkts", 0), c.get("tx_pkts", 0),
                                 c.get("rx_bytes", 0), c.get("tx_bytes", 0), c.get("drops", 0)])
                secs.append({"title": "Portlar", "kind": "table",
                             "columns": ["Port", "Interfeys", "Ulangan", "RX pkt", "TX pkt", "RX bayt", "TX bayt", "Drop"],
                             "rows": rows})
            if t == "switch":
                fdb = self._fdb.get(name, {})
                secs.append({"title": "MAC jadvali (FDB)", "kind": "table",
                             "columns": ["Port", "VLAN", "MAC", "Yosh (s)"],
                             "rows": [[p, 0, m, int(time.time() - ts)] for m, (p, ts) in fdb.items()]})
                secs.append({"title": "OpenFlow jadvallari", "kind": "text",
                             "text": " cookie=0x0, table=0, priority=0 actions=NORMAL\n(demo rejimi)"})
                from lab.stp import inspect_section
                sec = inspect_section(self.project, name)
                if sec:
                    secs.append(sec)
                from lab.lag import inspect_section as lag_section
                sec = lag_section(self.project, name, n.link_ok)
                if sec:
                    secs.append(sec)
            if t == "p4switch":
                prog = (d.get("config") or {}).get("program")
                src = (self.project.get("p4_programs") or {}).get(prog, "")
                secs.insert(0, {"title": "P4 pipeline (manbadan, demo)", "kind": "pipeline",
                                "data": parse_p4_outline(src)})
            if t == "sdnrouter":
                secs.append({"title": "Kontroller", "kind": "text",
                             "text": f"kontroller: {(d.get('config') or {}).get('controller')}\n(demo rejimida kontroller kodi ishlamaydi — routing ulangan+statik marshrutlar bo'yicha simulyatsiya qilinadi)"})
            secs.extend(self._hardware_sections(name, ports, d, n))
            return {"device": name, "type": t, "sections": secs, "demo": True}

    def _show_ip_route(self, n, name):
        lines = ["Codes: K - kernel, C - connected, S - static, O - OSPF, B - BGP, R - RIP, I - IS-IS", ""]
        code = {"connected": "C>*", "static": "S>*"}
        for net, via, ifn, proto in n.routes(name):
            c = code.get(proto, proto[0] + ">*")
            if via:
                lines.append(f"{c} {net} via {via}, {ifn}")
            else:
                lines.append(f"{c} {net} is directly connected, {ifn}")
        return "\n".join(lines)

    def _hardware_sections(self, name, ports=None, d=None, n=None):
        return self._inspect_hardware(name, ports, d, n)

    def _inspect_hardware(self, name, ports=None, d=None, n=None):
        if d is None:
            d = self.project["devices"][name]
        if ports is None:
            ports = link_ports(self.project, name)
        if n is None:
            n = self._engine
        hw_dict = (d.get("config") or {}).get("hardware") or {}

        ip_map = {}
        if hasattr(n, "ifaces"):
            for port, _ifn, ipi in n.ifaces(name):
                if ipi:
                    ip_map[port] = str(ipi.ip)
        cfg_ifs = (d.get("config") or {}).get("interfaces") or {}
        for ifn, if_data in cfg_ifs.items():
            raw_ip = (if_data or {}).get("ip")
            if raw_ip and raw_ip != "dhcp":
                try:
                    p_idx = int(ifn.replace("eth", "")) if "eth" in ifn else None
                    if p_idx is not None and p_idx not in ip_map:
                        ip_map[p_idx] = str(ipaddress.ip_interface(raw_ip).ip)
                except Exception:
                    pass

        port_rows = []
        tc_lines = []
        tdr_rows = []

        for port, (lid, peer, pport) in sorted(ports.items()):
            ifn = f"eth{port}"
            hw_cfg = hw_dict.get(str(port)) or hw_dict.get(port) or {}
            l = self.project["links"].get(lid, {})
            lp = l.get("params") or {}
            bw_raw = lp.get("bw", 50)
            try:
                bw = int(bw_raw) if float(bw_raw).is_integer() else float(bw_raw)
            except Exception:
                bw = bw_raw
            delay_ms = _link_delay_ms(l)
            jitter_str = lp.get("jitter", "0ms")
            jitter_ms = max(0.0, _ms(jitter_str))
            loss_raw = lp.get("loss", 0)
            try:
                loss_f = max(0.0, min(100.0, float(loss_raw)))
                loss = int(loss_f) if loss_f.is_integer() else loss_f
            except Exception:
                loss = loss_raw
            try:
                queue = max(1, int(lp.get("queue", 1000) or 1000))
            except (TypeError, ValueError):
                queue = 1000
            medium = lp.get("medium", "wire")
            up = l.get("up") is not False

            c = self._port_counters.get((name, port), {"tx_pkts": 0, "rx_pkts": 0, "drops": 0})
            tx_pkt = c.get("tx_pkts", 0)
            rx_pkt = c.get("rx_pkts", 0)
            drop = c.get("drops", 0)

            # Hardware configuration overrides
            mac = hw_cfg.get("mac") or device_mac(d["id"], port)
            ip_val = ip_map.get(port, "—")
            conn_str = f"{peer}:eth{pport}"

            cable_fault = hw_cfg.get("cable_fault", "none")
            power_mode = hw_cfg.get("power", "normal")
            if not up or cable_fault in ("open_pair_1_2", "short_pair_3_6"):
                operstate = "DOWN"
            elif power_mode == "standby":
                operstate = "STANDBY"
            elif power_mode == "low_power":
                operstate = "LOW POWER"
            else:
                operstate = "UP"

            transceiver = hw_cfg.get("transceiver") or ("1000BASE-T RJ45" if medium == "wire" else "802.11ac Wi-Fi")
            if hw_cfg.get("speed") is not None:
                s_val = hw_cfg["speed"]
                speed_str = str(s_val) if ("bps" in str(s_val).lower() or "b/s" in str(s_val).lower()) else f"{s_val} Mbps"
            else:
                speed_str = f"{bw} Mbps"
            delay_display = f"{delay_ms:.1f} ms"
            mtu = int(hw_cfg.get("mtu", 1500))
            duplex = hw_cfg.get("duplex") or "Full"

            port_rows.append([
                port, ifn, conn_str, operstate, mac, ip_val,
                transceiver, speed_str, delay_display, mtu, duplex,
                tx_pkt, rx_pkt, drop
            ])

            tc_lines.append(
                f"qdisc netem 1: dev {ifn} root refcnt 2 limit {queue} delay {delay_ms:.1f}ms rate {bw}Mbit backlog 0b 0p requeues 0 drops {drop}\n"
                f"  token bucket rate: {float(bw):.1f}Mbit burst 31Kb cburst 31Kb\n"
                f"  netem: latency {delay_ms:.1f}ms loss {loss}% jitter {jitter_ms:.1f}ms"
            )

            cable_type = hw_cfg.get("cable_type") or ("Cat6 UTP" if medium == "wire" else "802.11ac Wi-Fi")
            cable_len = float(hw_cfg.get("cable_length_m", 2.0))
            if cable_fault == "open_pair_1_2":
                cable_status = f"FAULT / OPEN: Break on Pairs 1-2 at ~{cable_len:.1f}m (Link DOWN)"
                loss_str = "100%"
            elif cable_fault == "short_pair_3_6":
                cable_status = f"FAULT / SHORT: Short circuit on Pairs 3-6 at ~{cable_len:.1f}m (Link DOWN)"
                loss_str = "100%"
            elif cable_fault == "cross_talk":
                cable_status = f"FAULT / CROSSTALK: High NEXT noise at ~{cable_len:.1f}m"
                loss_str = f"{loss}%"
            elif cable_fault == "attenuation":
                cable_status = f"FAULT / ATTENUATION: Signal loss exceeds limit at ~{cable_len:.1f}m"
                loss_str = f"{loss}%"
            elif not up:
                cable_status = "FAULT / LINK DOWN (Disconnected)"
                loss_str = f"{loss}%"
            else:
                cable_status = f"NORMAL (Pins 1-8 OK) (~{cable_len:.1f}m)"
                loss_str = f"{loss}%"

            tdr_rows.append([lid, conn_str, cable_type, delay_display, speed_str, loss_str, cable_status])

        is_any_up = any(self.project["links"].get(lid, {}).get("up") is not False for lid, _, _ in ports.values()) if ports else False

        # Aggregate PHY telemetry from hardware configs
        active_loopback = None
        mdix_setting = None
        ber_setting = None
        eee_setting = None
        phy_tdr_len = 2.0
        phy_tdr_fault = "none"

        for p in sorted(ports.keys()):
            p_cfg = hw_dict.get(str(p)) or hw_dict.get(p) or {}
            if p_cfg.get("loopback") and p_cfg["loopback"] != "none":
                active_loopback = p_cfg["loopback"]
            if p_cfg.get("mdix"):
                mdix_setting = p_cfg["mdix"]
            if p_cfg.get("ber"):
                ber_setting = p_cfg["ber"]
            if "eee" in p_cfg:
                eee_setting = bool(p_cfg["eee"])
            if "cable_length_m" in p_cfg:
                phy_tdr_len = float(p_cfg["cable_length_m"])
            if p_cfg.get("cable_fault") and p_cfg["cable_fault"] != "none":
                phy_tdr_fault = p_cfg["cable_fault"]

        if active_loopback == "internal":
            bmsr_str = "0x796d (Internal Loopback Active, BMCR.14=1)"
        elif active_loopback == "remote":
            bmsr_str = "0x796d (Remote Loopback Active, BMCR.14=1)"
        elif is_any_up:
            bmsr_str = "0x796d (Link UP, Auto-Neg Complete)"
        else:
            bmsr_str = "0x7949 (Link DOWN)"

        if mdix_setting == "mdi":
            mdix_str = "MDI (To'g'ri kabel / Straight-Through)"
        elif mdix_setting == "mdix":
            mdix_str = "MDI-X (Krossover kabel / Crossover)"
        else:
            mdix_str = "Auto-MDIX (To'g'ri kabel aniqlangan)"

        if ber_setting == "1.0e-5":
            ber_str = "1.0e-5 (Kritik xatolik darajasi / High BER)"
        elif ber_setting == "1.0e-9":
            ber_str = "1.0e-9 (Degradatsiyalangan, xatoliklar mavjud)"
        elif ber_setting and "< 1.0e-12" in ber_setting:
            ber_str = "< 1.0e-12 (Xatoliksiz)"
        elif ber_setting:
            ber_str = f"{ber_setting}"
        else:
            ber_str = "< 1.0e-12 (Xatoliksiz)"

        if eee_setting is False:
            eee_str = "O'chirilgan (Disabled / IEEE 802.3az Off)"
        else:
            eee_str = "Faol (IEEE 802.3az Low Power Idle)"

        if phy_tdr_fault == "open_pair_1_2":
            tdr_str = f"Pairs 1-2: OPEN (~{phy_tdr_len:.1f}m), Pairs 3-8: OK"
        elif phy_tdr_fault == "short_pair_3_6":
            tdr_str = f"Pairs 3-6: SHORT (~{phy_tdr_len:.1f}m), Pairs 1-2, 7-8: OK"
        elif phy_tdr_fault == "cross_talk":
            tdr_str = f"Pairs 1-8: CROSSTALK (~{phy_tdr_len:.1f}m)"
        elif phy_tdr_fault == "attenuation":
            tdr_str = f"Pairs 1-8: ATTENUATION (~{phy_tdr_len:.1f}m)"
        else:
            tdr_str = f"Pairs 1-8: NORMAL (~{phy_tdr_len:.1f}m)"

        phy_rows = [
            ["PHY Chip ID", "0x001374 (Broadcom BCM54616S)", "Gigabit Ethernet PHY transceiver"],
            ["Link Status Register (BMSR)", bmsr_str, "MII Basic Mode Status Register"],
            ["Auto-Negotiation Advertisement (ANAR)", "0x01e1 (1000BASE-T Full/Half, 100BASE-TX)", "IEEE 802.3 Clause 28 e'lon registri"],
            ["Link Partner Ability (LPA)", "0x41e1 (1000BASE-T Full, Pause cap)", "Qarama-qarshi tomon PHY imkoniyatlari"],
            ["1000BASE-T Control (MSRC)", "0x0e00 (Master mode, 1000BASE-T preferred)", "Gigabit PHY boshqaruv registri"],
            ["MDI/MDI-X Holati", mdix_str, "Fizik qatlam pin konfiguratsiyasi"],
            ["Kabel Diagnostikasi (TDR)", tdr_str, "Time-Domain Reflectometry (kabel test)"],
            ["Signal-shovqin nisbati (SNR)", "34.5 dB (Margin +12.5 dB)", "Kabel signali sifati ko'rsatkichi"],
            ["Bit Error Rate (BER)", ber_str, "Fizik sath bit xatolik ko'rsatkichi"],
            ["PHY Harorati", "37.8 °C", "Ichki chip termal datchigi"],
            ["Energy Efficient Ethernet (EEE)", eee_str, "Kam quvvatli tejamkor rejim"]
        ]

        return [
            {"title": "Hardware: Old panel va portlar (NIC / PHY)", "kind": "table",
             "columns": ["Port", "Interfeys", "Ulanish", "Holat", "MAC", "IP", "Transceiver", "Tezlik", "Kechikish", "MTU", "Duplex", "TX pkt", "RX pkt", "Drop"],
             "rows": port_rows},
            {"title": "Hardware: Trafik shakllantirish va navbatlar (tc netem / qdisc)", "kind": "text",
             "text": "\n\n".join(tc_lines) if tc_lines else "tc qdisc aktiv interfeyslar topilmadi"},
            {"title": "Hardware: Link parametrlar va kabel diagnostikasi (TDR)", "kind": "table",
             "columns": ["Link ID", "Bog'langan", "Kabel turi", "Kechikish", "O'tkazish qobiliyati", "Loss", "Kabel holati"],
             "rows": tdr_rows},
            {"title": "Hardware: PHY hisoblagichlari va telemetriya", "kind": "table",
             "columns": ["Hisoblagich / Register", "Qiymat", "Tavsif"],
             "rows": phy_rows}
        ]

    def port_toggle(self, name: str, port: int | str, up: bool | None = None) -> dict:
        with self.lock:
            self._require_running()
            p_num = int(str(port).lower().replace("eth", ""))
            ports = link_ports(self.project, name)
            if p_num not in ports:
                raise DriverError(f"Port {port} {name} qurilmasida ulanmagan")
            lid, peer, pp = ports[p_num]
            l = self.project["links"].get(lid)
            if not l:
                raise DriverError(f"Kabel {lid} topilmadi")
            current_up = l.get("up") is not False
            new_up = up if up is not None else not current_up
            self.update_link(lid, up=new_up)
            return {
                "ok": True,
                "device": name,
                "port": p_num,
                "link_id": lid,
                "up": new_up,
                "peer": peer,
                "peer_port": pp
            }

    def port_ping_test(self, name: str, port: int | str) -> dict:
        with self.lock:
            self._require_running()
            p_num = int(str(port).lower().replace("eth", ""))
            ports = link_ports(self.project, name)
            if p_num not in ports:
                raise DriverError(f"Port {port} {name} qurilmasida ulanmagan")
            lid, peer, pp = ports[p_num]
            l = self.project["links"].get(lid)
            if not l:
                raise DriverError(f"Kabel {lid} topilmadi")
            is_up = l.get("up") is not False
            lp = l.get("params") or {}
            base_delay_ms = _link_delay_ms(l)
            link_loss = max(0.0, min(100.0, float(lp.get("loss", 0) or 0)))
            tx_pkts = 4

            if not is_up or link_loss >= 100.0:
                with self._stats_lock:
                    c = self._port_counters.setdefault((name, p_num), {"tx_pkts": 0, "rx_pkts": 0, "tx_bytes": 0, "rx_bytes": 0, "drops": 0})
                    c["tx_pkts"] += tx_pkts
                    c["tx_bytes"] += tx_pkts * 84
                    c["drops"] += tx_pkts
                reason = "link DOWN" if not is_up else "100% link loss"
                return {
                    "ok": False,
                    "rtt_ms": None,
                    "loss": 100,
                    "tx_pkts": tx_pkts,
                    "rx_pkts": 0,
                    "peer": peer,
                    "peer_port": pp,
                    "link_id": lid,
                    "output": f"PING across {ifname(name, p_num)} -> {peer} ({reason})\n{tx_pkts} packets transmitted, 0 received, 100% packet loss\n"
                }

            dropped_pkts = int(round(tx_pkts * link_loss / 100.0))
            rx_pkts = max(0, tx_pkts - dropped_pkts)
            loss = int(round(100.0 * dropped_pkts / tx_pkts))

            if rx_pkts == 0:
                with self._stats_lock:
                    c = self._port_counters.setdefault((name, p_num), {"tx_pkts": 0, "rx_pkts": 0, "tx_bytes": 0, "rx_bytes": 0, "drops": 0})
                    c["tx_pkts"] += tx_pkts
                    c["tx_bytes"] += tx_pkts * 84
                    c["drops"] += tx_pkts
                return {
                    "ok": False,
                    "rtt_ms": None,
                    "loss": 100,
                    "tx_pkts": tx_pkts,
                    "rx_pkts": 0,
                    "peer": peer,
                    "peer_port": pp,
                    "link_id": lid,
                    "output": f"PING across {ifname(name, p_num)} -> {peer} (packet loss)\n{tx_pkts} packets transmitted, 0 received, 100% packet loss\n"
                }

            # Round-trip time must be >= 2 * one-way propagation delay
            min_prop_rtt = 2.0 * base_delay_ms
            rtt_ms = round(min_prop_rtt + 0.05, 2)

            # Update packet counters monotonically
            with self._stats_lock:
                c1 = self._port_counters.setdefault((name, p_num), {"tx_pkts": 0, "rx_pkts": 0, "tx_bytes": 0, "rx_bytes": 0, "drops": 0})
                c1["tx_pkts"] += tx_pkts
                c1["rx_pkts"] += rx_pkts
                c1["tx_bytes"] += tx_pkts * 84
                c1["rx_bytes"] += rx_pkts * 84
                c1["drops"] += dropped_pkts

                c2 = self._port_counters.setdefault((peer, pp), {"tx_pkts": 0, "rx_pkts": 0, "tx_bytes": 0, "rx_bytes": 0, "drops": 0})
                c2["tx_pkts"] += rx_pkts
                c2["rx_pkts"] += rx_pkts
                c2["tx_bytes"] += rx_pkts * 84
                c2["rx_bytes"] += rx_pkts * 84

            # Emit packet animations
            dir_fwd = "ab" if l["a"]["dev"] == name else "ba"
            dir_rev = "ba" if dir_fwd == "ab" else "ab"
            self.bus.publish({"type": "packet", "link": lid, "dir": dir_fwd, "proto": "ICMP", "summary": f"Ping impulse {name} -> {peer}"})
            self.bus.publish({"type": "packet", "link": lid, "dir": dir_rev, "proto": "ICMP", "summary": f"Ping reply {peer} -> {name}"})

            rtt_1 = rtt_ms
            rtt_2 = round(rtt_ms + 0.02, 2)
            rtt_3 = round(max(min_prop_rtt, rtt_ms - 0.01), 2)
            rtt_4 = round(rtt_ms + 0.01, 2)
            seq_rtts = [rtt_1, rtt_2, rtt_3, rtt_4][:rx_pkts]
            rtt_min_s = min(seq_rtts)
            rtt_max_s = max(seq_rtts)
            rtt_avg_s = sum(seq_rtts) / len(seq_rtts)
            seq_lines = "".join(f"64 bytes from {peer}: icmp_seq={i} ttl=64 time={t:.2f} ms\n" for i, t in enumerate(seq_rtts, 1))

            output = (
                f"PING {peer} ({ifname(peer, pp)}) from {ifname(name, p_num)}: 56 data bytes\n"
                f"{seq_lines}\n"
                f"--- {peer} ping statistics ---\n"
                f"{tx_pkts} packets transmitted, {rx_pkts} received, {loss}% packet loss, time 3004ms\n"
                f"rtt min/avg/max/mdev = {rtt_min_s:.3f}/{rtt_avg_s:.3f}/{rtt_max_s:.3f}/0.015 ms\n"
            )

            return {
                "ok": True,
                "rtt_ms": round(rtt_avg_s, 2),
                "loss": loss,
                "tx_pkts": tx_pkts,
                "rx_pkts": rx_pkts,
                "peer": peer,
                "peer_port": pp,
                "link_id": lid,
                "output": output
            }

    def port_config(self, name: str, port: int | str, body: dict) -> dict:
        with self.lock:
            self._require_running()
            p_num = int(str(port).lower().replace("eth", ""))
            ports = link_ports(self.project, name)
            if p_num not in ports:
                raise DriverError(f"Port {port} {name} qurilmasida ulanmagan")
            lid, peer, pp = ports[p_num]
            l = self.project["links"].get(lid)
            if not l:
                raise DriverError(f"Kabel {lid} topilmadi")
            current = dict(l.get("params") or {})
            for k in ("bw", "delay", "loss", "jitter", "queue", "medium", "qdisc"):
                if k in body:
                    current[k] = body[k]
            self.update_link(lid, params=current)
            return {
                "ok": True,
                "device": name,
                "port": p_num,
                "link_id": lid,
                "params": self.project["links"][lid]["params"],
                "peer": peer,
                "peer_port": pp
            }

    def port_hardware_config(self, name: str, port: int | str, config: dict) -> dict:
        with self.lock:
            self._require_running()
            if name not in self.project["devices"]:
                raise DriverError(f"{name} yo'q")
            p_num = int(str(port).lower().replace("eth", ""))
            ports = link_ports(self.project, name)
            if p_num not in ports:
                raise DriverError(f"Port {port} {name} qurilmasida ulanmagan")
            lid, peer, pp = ports[p_num]
            dev = self.project["devices"][name]
            hw_store = dev.setdefault("config", {}).setdefault("hardware", {}).setdefault(str(p_num), {})
            hw_store.update(config)

            # Cable fault simulation
            if "cable_fault" in config:
                fault = config["cable_fault"]
                if fault in ("open_pair_1_2", "short_pair_3_6"):
                    self.update_link(lid, up=False)
                elif fault in ("cross_talk", "attenuation"):
                    loss_val = 50 if fault == "cross_talk" else 25
                    l = self.project["links"].get(lid)
                    if l:
                        cur_params = dict(l.get("params") or {})
                        cur_params["loss"] = loss_val
                        self.update_link(lid, params=cur_params)
                elif fault == "none":
                    l = self.project["links"].get(lid)
                    if l and l.get("up") is False:
                        self.update_link(lid, up=True)

            return {
                "ok": True,
                "device": name,
                "port": p_num,
                "link_id": lid,
                "hardware": dev["config"]["hardware"][str(p_num)],
                "peer": peer,
                "peer_port": pp
            }

    def get_port_hardware(self, name: str, port: int | str) -> dict:
        with self.lock:
            self._require_running()
            if name not in self.project["devices"]:
                raise DriverError(f"{name} yo'q")
            p_num = int(str(port).lower().replace("eth", ""))
            ports = link_ports(self.project, name)
            if p_num not in ports:
                raise DriverError(f"Port {port} {name} qurilmasida ulanmagan")
            lid, peer, pp = ports[p_num]
            dev = self.project["devices"][name]
            hw = (dev.get("config") or {}).get("hardware", {}).get(str(p_num), {})
            return {
                "ok": True,
                "device": name,
                "port": p_num,
                "link_id": lid,
                "hardware": hw,
                "peer": peer,
                "peer_port": pp
            }

    # ---- terminal ----
    def open_terminal(self, name, shell="default"):
        with self.lock:
            self._require_running()
            if name not in self.project["devices"]:
                raise DriverError(f"{name} yo'q")
        return FakeShell(self, name, shell)

    def shell_exec(self, sh, name, shell, line):
        with self.lock:
            if not self.project or name not in self.project["devices"]:
                return "qurilma o'chirilgan\n"
            family = 6 if any(x in ("-6", "ipv6", "ping6") or ":" in x for x in line.split()) else 4
            n = Net(copy.deepcopy(self.project), ip_version=family)
        line = line.replace("ip -6 ", "ip ").replace("show ipv6 route", "show ip route")
        if line.startswith("ping6 "):
            line = "ping " + line[6:]
        d = n.devs[name]
        t = d["type"]
        argv = line.split()
        cmd = argv[0]
        if cmd in ("help", "?"):
            return ("Buyruqlar (demo): ip a | ip r | arp | ping <ip> [-c N] | traceroute <ip> | "
                    "show ip route | show interface brief | flows | fdb | clear | exit\n"
                    "Haqiqiy CLI (bash/vtysh/simple_switch_CLI) real driverda ishlaydi.\n")
        if cmd == "clear":
            return "\x1b[2J\x1b[H"
        if cmd == "exit":
            sh.on_exit()
            return ""
        if line in ("ip a", "ip addr", "ifconfig", "show interface brief", "show int brief",
                    "show ip interface brief", "show ip int brief"):
            rows = []
            for port, ifn, ipi in n.ifaces(name):
                rows.append(f"{ifn:<14} {str(ipi) if ipi else 'unassigned':<20} {device_mac(d['id'], port)}")
            return ("\n".join(rows) or "(interfeys yo'q — kabel ulang)") + "\n"
        if line in ("ip r", "ip route", "route -n", "show route", "show ip routes"):
            out = []
            for net, via, ifn, proto in n.routes(name):
                out.append(f"{net}{' via ' + str(via) if via else ''} dev {ifn} proto {proto}")
            return ("\n".join(out) or "(bo'sh)") + "\n"
        if line.startswith("show isis neighbor"):
            from lab.isis import neighbors
            return "Neighbor  Interface  State  Level (model)\n" + "\n".join(
                "  ".join(r[k] for k in ("neighbor", "interface", "state", "level")) for r in neighbors(n, name)) + "\n"
        if line.startswith(("show ip ospf neighbor", "show ospf neighbor")):
            if "ospfd" not in (d.get("config") or {}).get("daemons", []):
                return "% OSPF sozlanmagan\n"
            rows = []
            for port, ifn, myip, nd, nip, _path in n.adjacency(name):
                if "ospfd" in n.dyn_daemons(nd):
                    rid = (n.devs[nd].get("config") or {}).get("ospf", {}).get("router_id") or f"1.1.0.{n.devs[nd]['id']}"
                    rows.append(f"{rid:<15} 1   Full/DR         00:00:39 {str(nip.ip):<15} {ifn}:{str(myip.ip)}")
            if not rows:
                return "Neighbor ID     Pri State           Dead Time Address         Interface\n(qo'shni yo'q)\n"
            return "Neighbor ID     Pri State           Dead Time Address         Interface\n" + "\n".join(rows) + "\n"
        if line.startswith("show ip route"):
            return self._show_ip_route(n, name) + "\n"
        if line.startswith("show vrrp"):
            from lab.vrrp import model_rows
            rows = model_rows(n.p, name)
            if not rows:
                return "% VRRP sozlanmagan\n"
            return " VRID  Interface      VIP                Priority  State       Master\n" + "".join(
                f" {r[0]:<5} {r[1]:<14} {r[2]:<18} {r[3]:<9} {r[4]:<11} {r[5]}\n" for r in rows)
        if line.startswith(("show bgp summary", "show ip bgp summary", "show ip bgp", "show bgp")):
            rows_b, sess = n.bgp()
            if name not in sess:
                return "% BGP sozlanmagan\n"
            if "summary" in line:
                return "Neighbor        V   AS   State/PfxRcd\n" + "".join(
                    f"{x['neighbor']:<15} 4 {x['remote_as']:>6}   "
                    f"{x.get('prefixes', 0) if x['state'] == 'Established' else x['state']}\n" for x in sess[name])
            return "   Network          Next Hop         Path\n" + "".join(
                f"*> {str(r[0]):<16} {str(r[1]):<16} {r[3]}\n" for r in rows_b.get(name, []))
        if cmd in ("arp", "ip n", "ip neigh") or line in ("ip n", "ip neigh"):
            arp = self._arp.get(name, {})
            return ("\n".join(f"{ip:<16} {m}  {i}" for ip, (m, i) in arp.items()) or "(bo'sh)") + "\n"
        if cmd == "fdb" and t == "switch":
            fdb = self._fdb.get(name, {})
            return " port  MAC\n" + "\n".join(f" {p:<5} {m}" for m, (p, _ts) in fdb.items()) + "\n"
        if cmd == "flows":
            return " priority=0 actions=NORMAL (demo)\n"
        if line.startswith(("configure", "conf t", "router ", "interface ")):
            return "% demo rejimida konfiguratsiya UI'dagi 'Sozlama' bo'limi orqali qilinadi\n"
        if cmd in ("ping", "traceroute", "tracert"):
            if not DEVICE_TYPES[t]["l3"]:
                return f"{name}: L2 qurilmada IP yo'q\n"
            target = next((a for a in argv[1:] if not a.startswith("-") and not a.isdigit()), None)
            count = 4
            if "-c" in argv:
                try:
                    count = max(1, min(int(argv[argv.index("-c") + 1]), 50))
                except (ValueError, IndexError):
                    pass
            try:
                dst = ipaddress.ip_address(target)
            except (TypeError, ValueError):
                # nom bo'yicha (masalan 'ping pc2')
                if target in n.devs and n.ip_of(target):
                    dst = n.ip_of(target).ip
                else:
                    return f"{cmd}: '{target}' noto'g'ri manzil\n"
            stop = threading.Event()
            sh.busy = stop
            fn = self._ping_job if cmd == "ping" else self._trace_job
            threading.Thread(target=fn, args=(sh, name, dst, count, stop), daemon=True).start()
            return None
        return f"{cmd}: buyruq topilmadi (demo). 'help' ni yozing\n"

    def _learn(self, n, src_dev, links):
        """ARP/FDB jadvallarini yo'l bo'yicha to'ldirish (inspect uchun)."""
        now = time.time()
        for lid, direction in links:
            l = n.p["links"].get(lid)
            if not l:
                continue
            a, b = (l["a"], l["b"]) if direction == "ab" else (l["b"], l["a"])
            if n.devs.get(b["dev"], {}).get("type") == "switch":
                mac = device_mac(n.devs[src_dev]["id"], 1)
                self._fdb.setdefault(b["dev"], {})[mac] = (b["port"], now)

    def _emit_path(self, links, proto, summary, start_delay=0.0, size=98, bytes_count=None, **kwargs):
        """Paket hodisalarini yo'l bo'yicha ketma-ket yuborish (animatsiya)."""
        t = start_delay
        with self.lock:
            proj = self.project
        if not proj:
            return
        for lid, direction in links:
            l = proj["links"].get(lid)
            if not l or l.get("up") is False:
                continue
            dl = max(_link_delay_ms(l), 1.0)
            threading.Timer(t, self._pkt, args=(lid, direction, proto, summary, size, bytes_count), kwargs=kwargs).start()
            t += 0.18 + dl / 1000.0
        return t

    def _pkt(self, lid, direction, proto, summary, size=98, bytes_count=None, **kwargs):
        proj = self.project
        if not proj:
            return
        l = (proj.get("links") or {}).get(lid)
        if not l:
            return
        if "dropped" in kwargs:
            is_dropped = bool(kwargs.get("dropped")) or (l.get("up") is False)
        else:
            lp_loss = max(0.0, min(100.0, float(((l.get("params") or {}).get("loss", 0) or 0))))
            is_dropped = (l.get("up") is False) or (lp_loss >= 100.0) or (
                lp_loss > 0.0 and self._rand().random() * 100.0 < lp_loss
            )
        if self.capture_on:
            pkt_ev = {
                "type": "packet",
                "link": lid,
                "dir": direction,
                "proto": proto,
                "summary": summary,
                "size": size,
            }
            pkt_ev.update(kwargs)
            if is_dropped:
                pkt_ev["dropped"] = True
            self.bus.publish(pkt_ev)
        raw_inc = bytes_count if bytes_count is not None else size
        try:
            inc = max(0, int(raw_inc))
        except (TypeError, ValueError):
            inc = 0
        dev_tx = l["a"]["dev"] if direction == "ab" else l["b"]["dev"]
        port_tx = l["a"]["port"] if direction == "ab" else l["b"]["port"]
        dev_rx = l["b"]["dev"] if direction == "ab" else l["a"]["dev"]
        port_rx = l["b"]["port"] if direction == "ab" else l["a"]["port"]
        with self._stats_lock:
            c_tx = self._port_counters.setdefault((dev_tx, port_tx), {"tx_pkts": 0, "rx_pkts": 0, "tx_bytes": 0, "rx_bytes": 0, "drops": 0})
            c_tx["tx_pkts"] += 1
            c_tx["tx_bytes"] += inc
            c_rx = self._port_counters.setdefault((dev_rx, port_rx), {"tx_pkts": 0, "rx_pkts": 0, "tx_bytes": 0, "rx_bytes": 0, "drops": 0})
            if is_dropped:
                c_tx["drops"] += 1
                self._link_drops[lid] = self._link_drops.get(lid, 0) + 1
            else:
                tr = self._traffic.setdefault(lid, [0, 0])
                tr[0 if direction == "ab" else 1] += inc
                tp = self._traffic_pkts.setdefault(lid, [0, 0])
                tp[0 if direction == "ab" else 1] += 1
                c_rx["rx_pkts"] += 1
                c_rx["rx_bytes"] += inc

    def _ping_job(self, sh, name, dst, count, stop):
        sent = recv = 0
        rtts = []
        sh.out(f"PING {dst} 56(84) bytes of data.\n")
        for seq in range(1, count + 1):
            if stop.is_set() or not self.project:
                break
            with self.lock:
                if not self.project:
                    break
                n = Net(copy.deepcopy(self.project), ip_version=dst.version)
            sent += 1
            r_lk = n.lookup(name, dst)
            src_ip = next((ipi for _p, ifn, ipi in n.ifaces(name) if r_lk and ifn == r_lk[2] and ipi), None) if r_lk else None
            if not src_ip:
                src_ip = n.ip_of(name)
            ok, why, hops, links, d1 = n.forward(name, dst)
            if ok and src_ip:
                from lab.firewall import check_roundtrip
                dst_dev, _ = n.owner_of(dst)
                okf, whyf, verdict = check_roundtrip(n, name, src_ip.ip, dst_dev, dst, hops,
                                                     {"proto": "icmp", "src": str(src_ip.ip), "dst": str(dst)})
                if not okf:
                    self._emit_path(links, "ICMP", f"IP {src_ip.ip} > {dst}: ICMP echo request, seq {seq}")
                    time.sleep(1.0)
                    if verdict == "reject":
                        sh.out(f"From {whyf.split(':')[0]} icmp_seq={seq} Destination Host Prohibited ({whyf})\n")
                    else:
                        sh.out(f"Request timeout for icmp_seq {seq} ({whyf})\n")
                    if seq < count:
                        stop.wait(0.4)
                    continue
            if ok:
                dst_dev, _ = n.owner_of(dst)
                ok2, why2, hops2, back, d2 = n.reply(name, src_ip.ip if src_ip else dst, dst_dev, dst, hops)
                t = self._emit_path(links, "ICMP", f"IP {src_ip.ip if src_ip else '?'} > {dst}: ICMP echo request, seq {seq}")
                if ok2:
                    self._emit_path(back, "ICMP", f"IP {dst} > {src_ip.ip}: ICMP echo reply, seq {seq}", t or 0)
                    rtt = d1 + d2 + self._rand().uniform(0.05, 0.4) * (len(links) + len(back))
                    rtts.append(rtt)
                    recv += 1
                    self._learn(n, name, links)
                    self._arp.setdefault(name, {})
                    if hops:
                        nh_dev, nh_ip = hops[0]
                        self._arp[name][nh_ip] = (device_mac(n.devs[nh_dev]["id"], 1), "")
                    time.sleep(min((t or 0.3) + 0.2, 1.5))
                    sh.out(f"64 bytes from {dst}: icmp_seq={seq} ttl={64 - max(len(hops) - 1, 0)} time={rtt:.2f} ms\n")
                else:
                    time.sleep(1.0)
                    sh.out(f"Request timeout for icmp_seq {seq} (qaytish yo'li: {why2})\n")
            else:
                self._emit_path(links, "ICMP", f"IP > {dst}: ICMP echo request, seq {seq}")
                time.sleep(1.0)
                sh.out(f"From {src_ip.ip if src_ip else name} icmp_seq={seq} {why}\n")
            if seq < count:
                stop.wait(0.4)
        loss = 100 * (sent - recv) / sent if sent else 0
        sh.out(f"\n--- {dst} ping statistics ---\n{sent} packets transmitted, {recv} received, {loss:.0f}% packet loss\n")
        if rtts:
            avg = sum(rtts) / len(rtts)
            sh.out(f"rtt min/avg/max = {min(rtts):.2f}/{avg:.2f}/{max(rtts):.2f} ms\n")
        sh.finish()

    def _hop_one_way_delays(self, n, hops, links, total_delay):
        """Har bir L3 hop uchun jamlangan bir tomonlama tarqalish kechikishini (ms) hisoblaydi."""
        if not hops:
            return []
        cum = 0.0
        by_dev = {}
        for lid, direction in links:
            l = (n.p.get("links") or {}).get(lid)
            if not l:
                continue
            cum += _link_delay_ms(l)
            rx_dev = l["b"]["dev"] if direction == "ab" else l["a"]["dev"]
            by_dev[rx_dev] = cum
        out = []
        prev = 0.0
        for idx, (h_dev, _ip) in enumerate(hops, 1):
            d = by_dev.get(h_dev)
            if d is None or d < prev:
                d = max(prev, total_delay * idx / len(hops))
            out.append(d)
            prev = d
        return out

    def _trace_job(self, sh, name, dst, _count, stop):
        with self.lock:
            n = Net(copy.deepcopy(self.project), ip_version=dst.version)
        ok, why, hops, links, delay = n.forward(name, dst)
        sh.out(f"traceroute to {dst}, 16 hops max\n")
        self._emit_path(links, "UDP", f"UDP traceroute -> {dst}")
        hop_delays = self._hop_one_way_delays(n, hops, links, delay)
        prev_rtt = 0.0
        for i, ((dev, ip), one_way) in enumerate(zip(hops, hop_delays), 1):
            if stop.is_set():
                break
            rtt = max(prev_rtt + 0.1, 2.0 * one_way + self._rand().uniform(0.3, 1.2))
            prev_rtt = rtt
            time.sleep(0.35)
            sh.out(f" {i:>2}  {ip} ({dev})  {rtt:.2f} ms\n")
        if not ok:
            sh.out(f" *  {why}\n")
        sh.finish()

    # ---- fon: routing protokol hello'lari va statistika ----
    def _simulate_background_traffic(self, proj, n, tick):
        """Simulate recurring realistic background traffic (HTTP, DNS, VoIP UDP, ICMP, TCP, ARP, Drops) across topology links."""
        if not self.running or not self.project:
            return

        if not proj.get("links") or len(n.devs) < 2:
            return

        scenarios = proj.get("scenarios") or {}

        devs = n.devs

        def _dev_ip(dev_name):
            ipi = n.ip_of(dev_name)
            if ipi:
                return ipi.ip
            cfg = (devs.get(dev_name, {}).get("config") or {}).get("interfaces") or {}
            for if_data in cfg.values():
                raw = (if_data or {}).get("ip")
                if raw and raw != "dhcp":
                    try:
                        return ipaddress.ip_interface(raw).ip
                    except ValueError:
                        pass
            return None

        def _resolve_ip(target):
            if isinstance(target, (ipaddress.IPv4Address, ipaddress.IPv6Address)):
                return target
            try:
                return ipaddress.ip_address(str(target))
            except ValueError:
                return _dev_ip(str(target))

        def _send_flow(src_dev, dst_target, proto, fwd_summary, rev_summary,
                       fwd_size=98, rev_size=98, sport=None, dport=None,
                       flow_bytes=15000, start_delay=0.0, delay_between=0.06):
            dst_ip = _resolve_ip(dst_target)
            if not dst_ip:
                return
            src_ip = _dev_ip(src_dev)
            if not src_ip:
                return

            dst_dev, _ = n.owner_of(dst_ip)
            if not dst_dev and isinstance(dst_target, str) and dst_target in devs:
                dst_dev = dst_target

            ok, why, hops, links, delay = n.forward(src_dev, dst_ip)
            back_links = []
            if ok:
                if dst_dev:
                    ok2, why2, hops2, back_links, delay2 = n.reply(src_dev, src_ip, dst_dev, dst_ip, hops)
                if not back_links and links:
                    back_links = [(lid, "ba" if d == "ab" else "ab") for lid, d in reversed(links)]

            kw_fwd = {
                "size": fwd_size,
                "bytes_count": flow_bytes,
                "src_ip": str(src_ip),
                "dst_ip": str(dst_ip),
            }
            if sport: kw_fwd["src_port"] = sport
            if dport: kw_fwd["dst_port"] = dport

            kw_rev = {
                "size": rev_size,
                "bytes_count": flow_bytes,
                "src_ip": str(dst_ip),
                "dst_ip": str(src_ip),
            }
            if dport: kw_rev["src_port"] = dport
            if sport: kw_rev["dst_port"] = sport

            if links:
                t_fwd = self._emit_path(links, proto, fwd_summary, start_delay=start_delay, **kw_fwd)
                if back_links and rev_summary:
                    self._emit_path(back_links, proto, rev_summary,
                                    start_delay=(t_fwd or (start_delay + 0.08)) + delay_between, **kw_rev)
            else:
                p_links = list(link_ports(proj, src_dev).values())
                if p_links:
                    lid = p_links[0][0]
                    l = proj["links"].get(lid)
                    if l and l.get("up") is not False:
                        dir_ab = "ab" if l["a"]["dev"] == src_dev else "ba"
                        self._pkt(lid, dir_ab, proto, fwd_summary, **kw_fwd)
                        if rev_summary:
                            self._pkt(lid, "ba" if dir_ab == "ab" else "ab", proto, rev_summary, **kw_rev)

        clients = [nm for nm, d in devs.items() if d.get("type") in ("host", "laptop", "workstation", "ipphone", "smartphone")]
        servers = [nm for nm, d in devs.items() if d.get("type") == "server"]
        routers = [nm for nm, d in devs.items() if d.get("type") in ("router", "sdnrouter")]
        phones = [nm for nm, d in devs.items() if d.get("type") == "ipphone" or "phone" in nm.lower()]

        if not clients:
            clients = [nm for nm, d in devs.items() if d.get("type") not in ("switch", "p4switch")]
        if not servers and len(clients) >= 2:
            servers = [clients[-1]]
            clients = clients[:-1]
        elif not servers:
            servers = clients

        http_servers = [
            s for s in servers
            if ((devs[s].get("config") or {}).get("services") or {}).get("web", {}).get("enabled")
            or (devs[s].get("config") or {}).get("role") in ("web", "http")
            or "srv1" in s or "web" in s or "http" in s
        ] or servers or [nm for nm in devs if nm.startswith("srv")]

        dns_servers = [
            s for s in servers
            if ((devs[s].get("config") or {}).get("services") or {}).get("dns", {}).get("enabled")
            or (devs[s].get("config") or {}).get("role") == "dns"
            or "srv2" in s or "dns" in s
        ] or servers or [nm for nm in devs if nm.startswith("srv")]

        # Collect any defined apps from scenarios (e.g. enterprise_live)
        scenario_apps = []
        if isinstance(scenarios, dict):
            if "enterprise_live" in scenarios and isinstance(scenarios["enterprise_live"], dict):
                scenario_apps = scenarios["enterprise_live"].get("apps") or []
            if not scenario_apps:
                for sc in scenarios.values():
                    if isinstance(sc, dict) and sc.get("apps"):
                        scenario_apps.extend(sc.get("apps") or [])

        # Categorize apps if present
        http_apps = [a for a in scenario_apps if a.get("dport") == 80 or "http" in a.get("id", "") or a.get("type") == "http"]
        dns_apps = [a for a in scenario_apps if a.get("dport") == 53 or "dns" in a.get("id", "") or a.get("type") == "dns"]
        voip_apps = [a for a in scenario_apps if a.get("dport") == 5060 or "voip" in a.get("id", "") or a.get("type") == "voip"]
        ping_apps = [a for a in scenario_apps if a.get("type") in ("ping", "icmp") or "ping" in a.get("id", "")]

        # 1. HTTP web traffic (GET/200 OK)
        if http_apps:
            h_app = http_apps[tick % len(http_apps)]
            src, dst = h_app["src"], h_app["dst"]
        else:
            src = clients[tick % len(clients)] if clients else (next(iter(devs)) if devs else None)
            dst = http_servers[tick % len(http_servers)] if http_servers else (servers[0] if servers else None)

        if src and dst and src != dst:
            s_ip = _dev_ip(src)
            d_ip = _resolve_ip(dst)
            if s_ip and d_ip:
                sport = 49152 + (tick * 17) % 15000
                urls = ["/index.html", "/portal/dashboard", "/api/v1/metrics", "/styles.css", "/assets/logo.png"]
                url = urls[(tick // 2) % len(urls)]
                fwd_sum = f"IP {s_ip}.{sport} > {d_ip}.80: HTTP GET {url} HTTP/1.1"
                rev_sum = f"IP {d_ip}.80 > {s_ip}.{sport}: HTTP/1.1 200 OK (Content-Type: text/html; length=1024)"
                _send_flow(src, dst, "HTTP", fwd_sum, rev_sum,
                           fwd_size=self._rand().randint(180, 260), rev_size=self._rand().randint(650, 1400),
                           sport=sport, dport=80, flow_bytes=140000, start_delay=0.0)

        # 2. DNS query/response packets
        if dns_apps:
            d_app = dns_apps[(tick + 1) % len(dns_apps)]
            src, dst = d_app["src"], d_app["dst"]
        else:
            src = clients[(tick + 1) % len(clients)] if clients else (next(iter(devs)) if devs else None)
            dst = dns_servers[(tick + 1) % len(dns_servers)] if dns_servers else (servers[0] if servers else None)

        if src and dst and src != dst:
            s_ip = _dev_ip(src)
            d_ip = _resolve_ip(dst)
            if s_ip and d_ip:
                sport = 51000 + (tick * 23) % 14000
                tx_id = (tick * 101) % 65535 + 1
                domains = ["srv1.enterprise.net", "web.lab", "portal.corp.lan", "dns.enterprise.net", "datacenter.lan"]
                dom = domains[tick % len(domains)]
                res_ip = str(_dev_ip(dst)) if _dev_ip(dst) else "10.10.1.10"
                fwd_sum = f"IP {s_ip}.{sport} > {d_ip}.53: DNS Standard query 0x{tx_id:04x} A {dom}"
                rev_sum = f"IP {d_ip}.53 > {s_ip}.{sport}: DNS Standard query response 0x{tx_id:04x} A {dom} -> {res_ip}"
                _send_flow(src, dst, "DNS", fwd_sum, rev_sum,
                           fwd_size=74, rev_size=118, sport=sport, dport=53, flow_bytes=16000, start_delay=0.10)

        # 3. VoIP UDP packet streams
        if voip_apps:
            v_app = voip_apps[tick % len(voip_apps)]
            src, dst = v_app["src"], v_app["dst"]
            dport = v_app.get("dport", 5060)
        else:
            src = phones[0] if phones else (clients[(tick + 2) % len(clients)] if clients else None)
            dst = http_servers[0] if http_servers else (servers[0] if servers else (routers[0] if routers else None))
            dport = 5060

        if src and dst and src != dst:
            s_ip = _dev_ip(src)
            d_ip = _resolve_ip(dst)
            if s_ip and d_ip:
                sport = 5060
                voip_seq = (tick * 20) % 65535
                fwd_sum = f"IP {s_ip}.{sport} > {d_ip}.{dport}: VoIP RTP/UDP stream [seq={voip_seq}, codec=G.711u, pt=0]"
                rev_sum = f"IP {d_ip}.{dport} > {s_ip}.{sport}: VoIP RTP/UDP stream [seq={voip_seq+1}, codec=G.711u, pt=0]"
                _send_flow(src, dst, "UDP", fwd_sum, rev_sum,
                           fwd_size=218, rev_size=218, sport=sport, dport=dport, flow_bytes=32000, start_delay=0.22)

        # 4. ICMP health-check pings
        if ping_apps:
            p_app = ping_apps[tick % len(ping_apps)]
            src, dst = p_app["src"], p_app["dst"]
        else:
            src = clients[(tick + 3) % len(clients)] if clients else (next(iter(devs)) if devs else None)
            dst = routers[tick % len(routers)] if routers else (servers[0] if servers else None)

        if src and dst and src != dst:
            s_ip = _dev_ip(src)
            d_ip = _resolve_ip(dst)
            if s_ip and d_ip:
                icmp_seq = (tick % 500) + 1
                fwd_sum = f"IP {s_ip} > {d_ip}: ICMP echo request, seq {icmp_seq}"
                rev_sum = f"IP {d_ip} > {s_ip}: ICMP echo reply, seq {icmp_seq}"
                _send_flow(src, dst, "ICMP", fwd_sum, rev_sum,
                           fwd_size=98, rev_size=98, flow_bytes=8000, start_delay=0.35)

        # 5. TCP 3-Way Handshake & Streams (SYN, SYN-ACK, ACK, Data)
        tcp_apps = [a for a in scenario_apps if a.get("type") == "tcp" and a.get("dport") != 80]
        if tcp_apps:
            t_app = tcp_apps[tick % len(tcp_apps)]
            t_src, t_dst = t_app["src"], t_app["dst"]
            t_dport = t_app.get("dport", 443)
        else:
            t_src = clients[(tick * 2) % len(clients)] if clients else None
            t_dst = servers[tick % len(servers)] if servers else (routers[0] if routers else None)
            t_dport = [443, 22, 3306, 8080][tick % 4]

        if t_src and t_dst and t_src != t_dst:
            ts_ip = _dev_ip(t_src)
            td_ip = _resolve_ip(t_dst)
            if ts_ip and td_ip:
                t_sport = 49152 + (tick * 43) % 15000
                t_seq = (tick * 34567) % 2147483647 + 1000
                t_ack = (tick * 76543) % 2147483647 + 5000
                td_dev, _ = n.owner_of(td_ip)
                if not td_dev and isinstance(t_dst, str) and t_dst in devs:
                    td_dev = t_dst
                t_ok, _twhy, t_hops, t_links, _tdelay = n.forward(t_src, td_ip)
                t_back_links = []
                if t_ok:
                    if td_dev:
                        _ok2, _why2, _hops2, t_back_links, _d2 = n.reply(t_src, ts_ip, td_dev, td_ip, t_hops)
                    if not t_back_links and t_links:
                        t_back_links = [(lid, "ba" if d == "ab" else "ab") for lid, d in reversed(t_links)]

                if t_links:
                    syn_sum = f"IP {ts_ip}.{t_sport} > {td_ip}.{t_dport}: Flags [S], seq {t_seq}, win 65535, length 0"
                    t_syn = self._emit_path(t_links, "TCP", syn_sum, start_delay=0.04, size=74,
                                            sport=t_sport, dport=t_dport, src_ip=str(ts_ip), dst_ip=str(td_ip))
                    if t_back_links:
                        synack_sum = f"IP {td_ip}.{t_dport} > {ts_ip}.{t_sport}: Flags [S.], seq {t_ack}, ack {t_seq + 1}, win 65535, length 0"
                        t_sa = self._emit_path(t_back_links, "TCP", synack_sum, start_delay=(t_syn or 0.1) + 0.05, size=74,
                                               sport=t_dport, dport=t_sport, src_ip=str(td_ip), dst_ip=str(ts_ip))
                        ack_sum = f"IP {ts_ip}.{t_sport} > {td_ip}.{t_dport}: Flags [.], ack {t_ack + 1}, win 65535, length 0"
                        self._emit_path(t_links, "TCP", ack_sum, start_delay=(t_sa or 0.2) + 0.05, size=66,
                                        sport=t_sport, dport=t_dport, src_ip=str(ts_ip), dst_ip=str(td_ip))
                        if tick % 2 == 0:
                            dlen = self._rand().randint(250, 950)
                            data_sum = f"IP {ts_ip}.{t_sport} > {td_ip}.{t_dport}: Flags [P.], seq {t_seq + 1}:{t_seq + 1 + dlen}, ack {t_ack + 1}, length {dlen}"
                            self._emit_path(t_links, "TCP", data_sum, start_delay=(t_sa or 0.2) + 0.12, size=dlen + 66,
                                            sport=t_sport, dport=t_dport, src_ip=str(ts_ip), dst_ip=str(td_ip), bytes_count=dlen * 10)

        # 6. ARP Request & Reply (Address Resolution Protocol)
        arp_client = clients[(tick * 3) % len(clients)] if clients else None
        if arp_client:
            c_ip = _dev_ip(arp_client)
            if c_ip:
                c_links = list(link_ports(proj, arp_client).values())
                if c_links:
                    c_lid = c_links[0][0]
                    c_link_obj = proj["links"].get(c_lid)
                    if c_link_obj and c_link_obj.get("up") is not False:
                        gw_ip = None
                        gw_mac = None
                        for r in routers:
                            for _p, _ifn, ipi in n.ifaces(r):
                                if ipi and ipi.network == ipaddress.ip_interface(f"{c_ip}/24").network:
                                    gw_ip = ipi.ip
                                    gw_mac = device_mac(devs[r].get("id", 1), _p)
                                    break
                            if gw_ip:
                                break
                        if not gw_ip:
                            gw_ip = ipaddress.ip_address(int(c_ip) & ~255 | 1)
                            gw_mac = "00:00:00:00:01:01"

                        dir_fwd = "ab" if c_link_obj["a"]["dev"] == arp_client else "ba"
                        dir_rev = "ba" if dir_fwd == "ab" else "ab"
                        arp_req = f"ARP, Request who-has {gw_ip} tell {c_ip}, length 46"
                        arp_rep = f"ARP, Reply {gw_ip} is-at {gw_mac}, length 46"

                        self._pkt(c_lid, dir_fwd, "ARP", arp_req, size=46, src_ip=str(c_ip), dst_ip=str(gw_ip), bytes_count=46)
                        threading.Timer(0.12, self._pkt, args=(c_lid, dir_rev, "ARP", arp_rep, 46, 46),
                                        kwargs={"src_ip": str(gw_ip), "dst_ip": str(c_ip)}).start()

        # 7. Dropped Packets (Firewall ACL Deny, Host Unreachable, Queue Drops)
        candidate_links = [lid for lid, l in proj["links"].items() if l.get("up") is not False]
        border_routers = [r for r in routers if any(k in r.lower() for k in ("inet", "gw", "border"))] or routers
        border_r = border_routers[0] if border_routers else (routers[0] if routers else None)
        b_links = [l_info[0] for l_info in link_ports(proj, border_r).values()] if border_r else candidate_links
        drop_link = b_links[tick % len(b_links)] if b_links else (candidate_links[0] if candidate_links else None)

        if drop_link:
            drop_mode = tick % 3
            d_dir = "ab"
            if drop_mode == 0:
                atk_ips = ["198.51.100.23", "203.0.113.88", "192.0.2.14", "45.33.32.156"]
                atk_ip = atk_ips[tick % len(atk_ips)]
                target_ip = str(_dev_ip(servers[0])) if servers and _dev_ip(servers[0]) else "10.10.1.10"
                blocked_port = [22, 3389, 445, 23][(tick // 3) % 4]
                atk_sport = 49152 + (tick * 67) % 15000
                drop_sum = f"IP {atk_ip}.{atk_sport} > {target_ip}.{blocked_port}: Flags [S], drop (ACL border_in deny rule 10)"
                self._pkt(drop_link, d_dir, "TCP", drop_sum, size=74, dropped=True,
                          src_ip=atk_ip, dst_ip=target_ip, src_port=atk_sport, dst_port=blocked_port)
            elif drop_mode == 1:
                c_dev = clients[tick % len(clients)] if clients else "pc1"
                s_ip = str(_dev_ip(c_dev)) if _dev_ip(c_dev) else "10.10.20.11"
                dead_ip = f"192.168.99.{(tick * 17) % 250 + 1}"
                drop_sum = f"IP {s_ip} > {dead_ip}: ICMP destination host unreachable (drop)"
                self._pkt(drop_link, d_dir, "ICMP", drop_sum, size=98, dropped=True,
                          src_ip=s_ip, dst_ip=dead_ip)
            else:
                c_dev = phones[0] if phones else (clients[0] if clients else "phone1")
                s_ip = str(_dev_ip(c_dev)) if _dev_ip(c_dev) else "10.10.30.11"
                target_ip = str(_dev_ip(servers[0])) if servers and _dev_ip(servers[0]) else "10.10.1.10"
                drop_sum = f"IP {s_ip}.5060 > {target_ip}.5060: VoIP RTP drop (RED queue congestion tail-drop)"
                self._pkt(drop_link, d_dir, "UDP", drop_sum, size=218, dropped=True,
                          src_ip=s_ip, dst_ip=target_ip, src_port=5060, dst_port=5060)

        if scenario_apps:
            self.simulate_scenario_flows(proj=proj, n=n, apps=scenario_apps)

    def simulate_scenario_flows(self, proj=None, n=None, apps=None):
        """Ssenariy oqimlari (TCP/UDP) uchun real o'lchovlarga kalibrlangan
        1 soniyalik o'tkazish qobiliyati va yo'qotish hisobini yuritadi.
        TCP real goodput ~90% bottleneck (real_scale: 85.5-90.9%); UDP rate bo'yicha."""
        if proj is None:
            proj = self.project
        if not proj:
            return {}
        if n is None:
            n = Net(copy.deepcopy(proj))
        if apps is None:
            apps = []
            for sc in (proj.get("scenarios") or {}).values():
                if isinstance(sc, dict) and sc.get("apps"):
                    apps.extend(sc.get("apps") or [])
        if not apps:
            return {}

        devs = n.devs
        resolved = []
        tcp_link_shares = {}
        for app in apps:
            src = app.get("src")
            dst = app.get("dst")
            if not src or not dst or src not in devs:
                continue
            dst_ip = None
            try:
                dst_ip = ipaddress.ip_address(str(dst))
            except ValueError:
                ipi = n.ip_of(dst)
                if ipi:
                    dst_ip = ipi.ip
            if not dst_ip:
                continue
            ok, _why, _hops, links, _delay = n.forward(src, dst_ip)
            if not ok or not links:
                continue
            bw_list = []
            surv = 1.0
            for lid, _d in links:
                l = (proj.get("links") or {}).get(lid) or {}
                if l.get("up") is False:
                    bw_list.append(0.0)
                    continue
                lp = l.get("params") or {}
                bw_m = float(lp.get("bw", 100) or 0)
                if lp.get("medium") == "wifi":
                    est = wifi_link_estimate(proj, lid)
                    bw_m = min(bw_m, float(est["thr_mbps"])) if (est and est.get("ok")) else 0.0
                bw_list.append(max(0.0, bw_m * 1e6))
                l_pct = max(0.0, min(100.0, float(lp.get("loss", 0) or 0)))
                surv *= (1.0 - l_pct / 100.0)
            bn_bps = min(bw_list) if bw_list else 0.0
            if bn_bps <= 0.0:
                continue
            atype = str(app.get("type") or "tcp").lower()
            req_bps = _rate_bps(app.get("rate"))
            is_unbounded_tcp = (atype != "udp") and req_bps <= 0.0
            if is_unbounded_tcp:
                for lid, _d in links:
                    tcp_link_shares[lid] = tcp_link_shares.get(lid, 0) + 1
            resolved.append((app, atype, req_bps, is_unbounded_tcp, links, bn_bps, surv))

        flow_results = {}
        for app, atype, req_bps, is_unbounded_tcp, links, bn_bps, surv in resolved:
            if atype == "udp":
                eff_req = req_bps if req_bps > 0.0 else min(5_000_000.0, bn_bps)
                delivered_bps = min(eff_req, bn_bps) * surv
                dropped_bps = max(0.0, eff_req - delivered_bps)
            else:
                shares = max((tcp_link_shares.get(lid, 1) for lid, _d in links), default=1)
                tcp_goodput = (0.90 * bn_bps / shares)
                if req_bps > 0.0:
                    tcp_goodput = min(req_bps, tcp_goodput)
                delivered_bps = tcp_goodput * surv
                dropped_bps = max(0.0, tcp_goodput - delivered_bps)

            pkt_size = int(app.get("size") or (1000 if atype == "udp" else 1460))
            pkt_size = max(64, pkt_size)
            deliv_bytes = int(delivered_bps / 8.0)
            deliv_pkts = max(1, deliv_bytes // pkt_size) if deliv_bytes > 0 else 0
            drop_pkts = int((dropped_bps / 8.0) // pkt_size) if dropped_bps > 0 else 0

            for lid, direction in links:
                l = (proj.get("links") or {}).get(lid)
                if not l:
                    continue
                dev_tx = l["a"]["dev"] if direction == "ab" else l["b"]["dev"]
                port_tx = l["a"]["port"] if direction == "ab" else l["b"]["port"]
                dev_rx = l["b"]["dev"] if direction == "ab" else l["a"]["dev"]
                port_rx = l["b"]["port"] if direction == "ab" else l["a"]["port"]
                with self._stats_lock:
                    c_tx = self._port_counters.setdefault((dev_tx, port_tx), {"tx_pkts": 0, "rx_pkts": 0, "tx_bytes": 0, "rx_bytes": 0, "drops": 0})
                    c_rx = self._port_counters.setdefault((dev_rx, port_rx), {"tx_pkts": 0, "rx_pkts": 0, "tx_bytes": 0, "rx_bytes": 0, "drops": 0})
                    c_tx["tx_pkts"] += deliv_pkts + drop_pkts
                    c_tx["tx_bytes"] += deliv_bytes + drop_pkts * pkt_size
                    if drop_pkts:
                        c_tx["drops"] += drop_pkts
                        self._link_drops[lid] = self._link_drops.get(lid, 0) + drop_pkts
                    if deliv_bytes > 0:
                        tr = self._traffic.setdefault(lid, [0, 0])
                        tr[0 if direction == "ab" else 1] += deliv_bytes
                        tp = self._traffic_pkts.setdefault(lid, [0, 0])
                        tp[0 if direction == "ab" else 1] += deliv_pkts
                        c_rx["rx_pkts"] += deliv_pkts
                        c_rx["rx_bytes"] += deliv_bytes

            fid = app.get("id") or f"{app.get('src')}->{app.get('dst')}"
            flow_results[fid] = {
                "type": atype,
                "throughput_bps": round(delivered_bps, 2),
                "loss_pct": round((1.0 - surv) * 100.0, 2),
            }
        return flow_results

    def _bg_loop(self):
        tick = 0
        while not self._stop.wait(1.0):
            tick += 1
            with self.lock:
                if not self.project:
                    continue
                proj = self.project
                n = Net(copy.deepcopy(proj))
            if tick == 1 or tick % 3 == 0:
                for name in n.devs:
                    mine = n.dyn_daemons(name)
                    if not mine:
                        continue
                    proto = DYNAMIC[sorted(mine)[0]]
                    for port, ifn, ipi, nd, nip, path in n.adjacency(name):
                        if n.dyn_daemons(nd) & mine:
                            self._emit_path(path, proto.split("v")[0] if proto.startswith("OSPF") else proto,
                                            f"IP {ipi.ip} > 224.0.0.5: {proto} Hello")
            stp = [nm for nm, d in n.devs.items() if d["type"] == "switch" and (d.get("config") or {}).get("stp")]
            if tick == 1 or tick % 2 == 0:
                for nm in stp:
                    for p, (lid, peer, pp) in link_ports(proj, nm).items():
                        l = proj["links"].get(lid)
                        if l and l.get("up") is not False:
                            self._pkt(lid, "ab" if l["a"]["dev"] == nm else "ba", "STP", "STP 802.1d, Config BPDU", 64)
            try:
                self._simulate_background_traffic(proj, n, tick)
            except Exception:
                pass
            out = self._compute_link_stats(proj)
            self.bus.publish({"type": "stats", "links": out})

    def _compute_link_stats(self, proj):
        """Oxirgi sekunddagi link trafigini hisoblaydi; tezlikni link sig'imi (bw) bilan cheklaydi."""
        with self._stats_lock:
            traffic = self._traffic
            traffic_pkts = self._traffic_pkts
            link_drops = self._link_drops
            self._traffic = {}
            self._traffic_pkts = {}
            self._link_drops = {}
        out = {}
        for lid, l in proj["links"].items():
            ab, ba = traffic.get(lid, [0, 0])
            ab_p, ba_p = traffic_pkts.get(lid, [0, 0])
            lp = l.get("params") or {}
            bw_mbps = float(lp.get("bw", 100) or 0)
            link_down = l.get("up") is False or bw_mbps <= 0
            if not link_down and lp.get("medium") == "wifi":
                est = wifi_link_estimate(proj, lid)
                if not est or not est.get("ok"):
                    link_down = True
                else:
                    bw_mbps = min(bw_mbps, float(est.get("thr_mbps") or 0.0))
                    if bw_mbps <= 0:
                        link_down = True
            bw_bps = max(1.0, bw_mbps * 1e6)
            drops_count = link_drops.get(lid, 0)
            if link_down:
                ab = ba = ab_p = ba_p = 0
            else:
                max_bytes = bw_bps / 8.0
                if ab > max_bytes:
                    kept_p = int(ab_p * (max_bytes / ab)) if ab_p else 0
                    drops_count += max(1, ab_p - kept_p) if ab_p else 1
                    ab_p = kept_p
                    ab = max_bytes
                if ba > max_bytes:
                    kept_p = int(ba_p * (max_bytes / ba)) if ba_p else 0
                    drops_count += max(1, ba_p - kept_p) if ba_p else 1
                    ba_p = kept_p
                    ba = max_bytes
            ab_bps = round(ab * 8.0, 2)
            ba_bps = round(ba * 8.0, 2)
            out[lid] = {
                "ab_bps": ab_bps,
                "ba_bps": ba_bps,
                "ab_pps": round(ab_p if ab_p else (ab / 98.0 if ab > 0 else 0.0), 1),
                "ba_pps": round(ba_p if ba_p else (ba / 98.0 if ba > 0 else 0.0), 1),
                "util": round(min(max(ab_bps, ba_bps) / bw_bps, 1.0), 5),
                "drops": drops_count,
            }
        return out

    # ---- P4 / SDN / FRR (demo) ----
    def p4_load(self, project, name):
        self._sync(project, collection="devices", key=name, device_type="p4switch")
        d = self.project["devices"][name]
        prog = (d.get("config") or {}).get("program")
        src = (self.project.get("p4_programs") or {}).get(prog, "")
        outline = parse_p4_outline(src)
        n_tables = sum(len(p["tables"]) for p in outline["pipelines"])
        return {"ok": True, "log": f"[demo] p4c mavjud emas — manba tahlil qilindi: "
                                   f"{len(outline['parsers'][0]['states']) if outline['parsers'] else 0} parser holati, "
                                   f"{n_tables} jadval. Haqiqiy kompilyatsiya real driverda.",
                "pipeline": outline}

    def p4_runtime(self, name, commands):
        with self.lock:
            self._require_running()
            d = (self.project.get("devices") or {}).get(name)
            if not d or d.get("type") != "p4switch":
                raise DriverError(f"{name} P4 switch emas")
        lines = [l for l in commands.splitlines() if l.strip()]
        return {"ok": True, "output": "\n".join(f"RuntimeCmd: {l}\n[demo] qabul qilindi" for l in lines)}

    def controller_restart(self, project, cname):
        self._sync(project, collection="controllers", key=cname)
        return {"ok": True, "log": f"[demo] '{cname}' kontroller kodi saqlandi. Haqiqiy os-ken real driverda ishlaydi."}

    def controller_log(self, cname):
        return "[demo] kontroller logi faqat real driverda"

    def frr_running_config(self, name):
        with self.lock:
            self._require_running()
            d = (self.project.get("devices") or {}).get(name)
            if not d or d.get("type") != "router":
                raise DriverError(f"{name} FRR router emas")
            n = Net(self.project)
            cfg = d.get("config") or {}
            lines = [f"hostname {name}", "!"]
            for _p, ifn, ipi in n.ifaces(name):
                lines += [f"interface {ifn}"] + ([f" ip address {ipi}"] if ipi else []) + ["!"]
            for r in cfg.get("routes") or []:
                lines.append(f"ip route {r['prefix']} {r['via']}")
            if "ospfd" in cfg.get("daemons", []):
                lines += ["router ospf"] + [f" network {ipi.network} area 0" for _p, _i, ipi in n.ifaces(name) if ipi] + ["!"]
            return (cfg.get("startup") or "\n".join(lines)).strip()

    def ping(self, src: str, dst: str, count: int = 3, timeout: float = 2.0, seed: int | None = None) -> dict:
        """Qurilmalararo tezkor ICMP ping sinovi (Demo driver)."""
        with self.lock:
            self._require_running()
            rng = random.Random(seed) if seed is not None else self._rand()
            count = max(1, int(count))
            devs = self.project.get("devices") or {}
            if src not in devs:
                raise DriverError(f"Qurilma topilmadi: {src}")

            dst_ip_obj = None
            dst_ip_str = None
            try:
                dst_ip_obj = ipaddress.ip_address(dst)
                dst_ip_str = str(dst_ip_obj)
            except ValueError:
                pass

            n = Net(self.project)
            if dst in devs:
                for _port, _ifn, ipi in n.ifaces(dst):
                    if ipi:
                        dst_ip_obj = ipi.ip
                        dst_ip_str = str(ipi.ip)
                        break
                if not dst_ip_obj:
                    cfg_ifs = (devs[dst].get("config") or {}).get("interfaces") or {}
                    for if_data in cfg_ifs.values():
                        raw_ip = (if_data or {}).get("ip")
                        if raw_ip and raw_ip != "dhcp":
                            try:
                                dst_ip_obj = ipaddress.ip_interface(raw_ip).ip
                                dst_ip_str = str(dst_ip_obj)
                                break
                            except ValueError:
                                pass
            elif not dst_ip_obj:
                raise DriverError(f"Qurilma topilmadi: {dst}")
            if not dst_ip_obj:
                raise DriverError(f"{dst} qurilmasida sozlangan IP manzil topilmadi")

            r_lk = n.lookup(src, dst_ip_obj)
            src_ip_obj = next((ipi for _p, ifn, ipi in n.ifaces(src) if r_lk and ifn == r_lk[2] and ipi), None) if r_lk else None
            if not src_ip_obj:
                src_ip_obj = n.ip_of(src)
            ok, why, hops, links, delay = n.forward(src, dst_ip_obj)
            if ok:
                dst_dev, _ = n.owner_of(dst_ip_obj)
                back_links = []
                d2 = delay
                if dst_dev and src_ip_obj:
                    ok2, why2, _hops2, back_links, d2 = n.reply(src, src_ip_obj.ip, dst_dev, dst_ip_obj, hops)
                    if not ok2:
                        if links:
                            self._emit_path(links, "ICMP", f"IP {src} > {dst}: ICMP Drop")
                        return {
                            "ok": False,
                            "src": src,
                            "dst": dst,
                            "dst_ip": dst_ip_str,
                            "transmitted": count,
                            "received": 0,
                            "loss_pct": 100.0,
                            "rtt_min_ms": None,
                            "rtt_avg_ms": None,
                            "rtt_max_ms": None,
                            "hops": [h[0] for h in hops],
                            "error": f"qaytish yo'li: {why2}",
                            "summary": f"{count} packets transmitted, 0 received, 100% packet loss ({why2})"
                        }
                if not back_links and links:
                    back_links = [(lid, "ba" if d == "ab" else "ab") for lid, d in reversed(links)]

                surv = 1.0
                for lid, _dir in links + back_links:
                    lp = (self.project.get("links", {}).get(lid, {}).get("params") or {})
                    l_pct = max(0.0, min(100.0, float(lp.get("loss", 0) or 0)))
                    surv *= (1.0 - l_pct / 100.0)
                path_loss_pct = max(0.0, min(100.0, (1.0 - surv) * 100.0))
                if path_loss_pct >= 100.0:
                    received = 0
                elif path_loss_pct == 0.0:
                    received = count
                else:
                    received = sum(1 for _ in range(count) if rng.random() * 100.0 >= path_loss_pct)
                actual_loss_pct = round(100.0 * (count - received) / count, 2) if count else 0.0

                self._emit_path(links, "ICMP", f"IP {src} > {dst}: ICMP Echo Request")
                if received == 0:
                    return {
                        "ok": False,
                        "src": src,
                        "dst": dst,
                        "dst_ip": dst_ip_str,
                        "transmitted": count,
                        "received": 0,
                        "loss_pct": 100.0,
                        "rtt_min_ms": None,
                        "rtt_avg_ms": None,
                        "rtt_max_ms": None,
                        "hops": [h[0] for h in hops],
                        "error": "100% packet loss",
                        "summary": f"{count} packets transmitted, 0 received, 100% packet loss"
                    }

                prop_rtt = delay + d2
                path_jitter = sum(
                    max(0.0, _ms((self.project.get("links", {}).get(lid, {}).get("params") or {}).get("jitter", "0ms")))
                    for lid, _dir in links + back_links
                )
                proc_overhead = min(0.10, 0.02 * prop_rtt) + 0.02
                samples = [
                    max(
                        prop_rtt,
                        prop_rtt + proc_overhead + (rng.uniform(-0.5 * path_jitter, 0.5 * path_jitter) if path_jitter > 0 else rng.uniform(0.0, min(0.06, 0.02 * prop_rtt + 0.02))),
                    )
                    for _ in range(received)
                ]
                rtt_min = max(prop_rtt, round(min(samples), 2))
                rtt_avg = max(rtt_min, round(sum(samples) / len(samples), 2))
                rtt_max = max(rtt_avg, round(max(samples), 2))
                self._emit_path(back_links, "ICMP", f"IP {dst} > {src}: ICMP Echo Reply", start_delay=0.15)
                return {
                    "ok": True,
                    "src": src,
                    "dst": dst,
                    "dst_ip": dst_ip_str,
                    "transmitted": count,
                    "received": received,
                    "loss_pct": actual_loss_pct,
                    "rtt_min_ms": rtt_min,
                    "rtt_avg_ms": rtt_avg,
                    "rtt_max_ms": rtt_max,
                    "hops": [h[0] for h in hops],
                    "summary": f"{count} packets transmitted, {received} received, {actual_loss_pct:g}% packet loss, rtt avg {rtt_avg} ms"
                }
            else:
                if links:
                    self._emit_path(links, "ICMP", f"IP {src} > {dst}: ICMP Drop")
                return {
                    "ok": False,
                    "src": src,
                    "dst": dst,
                    "dst_ip": dst_ip_str,
                    "transmitted": count,
                    "received": 0,
                    "loss_pct": 100.0,
                    "rtt_min_ms": None,
                    "rtt_avg_ms": None,
                    "rtt_max_ms": None,
                    "hops": [h[0] for h in hops],
                    "error": why,
                    "summary": f"{count} packets transmitted, 0 received, 100% packet loss ({why})"
                }

    def traceroute(self, src: str, dst: str) -> dict:
        """Qurilmalararo tezkor traceroute marshrut tahlili (Demo driver)."""
        with self.lock:
            self._require_running()
            devs = self.project.get("devices") or {}
            if src not in devs:
                raise DriverError(f"Qurilma topilmadi: {src}")

            dst_ip_obj = None
            dst_ip_str = None
            try:
                dst_ip_obj = ipaddress.ip_address(dst)
                dst_ip_str = str(dst_ip_obj)
            except ValueError:
                pass

            n = Net(self.project)
            if dst in devs:
                for _port, _ifn, ipi in n.ifaces(dst):
                    if ipi:
                        dst_ip_obj = ipi.ip
                        dst_ip_str = str(ipi.ip)
                        break
                if not dst_ip_obj:
                    cfg_ifs = (devs[dst].get("config") or {}).get("interfaces") or {}
                    for if_data in cfg_ifs.values():
                        raw_ip = (if_data or {}).get("ip")
                        if raw_ip and raw_ip != "dhcp":
                            try:
                                dst_ip_obj = ipaddress.ip_interface(raw_ip).ip
                                dst_ip_str = str(dst_ip_obj)
                                break
                            except ValueError:
                                pass
            elif not dst_ip_obj:
                raise DriverError(f"Qurilma topilmadi: {dst}")
            if not dst_ip_obj:
                raise DriverError(f"{dst} qurilmasida sozlangan IP manzil topilmadi")

            ok, why, hops, links, delay = n.forward(src, dst_ip_obj)
            hop_results = []
            hop_delays = self._hop_one_way_delays(n, hops, links, delay)
            prev_rtt = 0.0
            for idx, ((h_dev, h_ip), one_way) in enumerate(zip(hops, hop_delays), 1):
                hop_overhead = min(0.15, 0.02 * (2.0 * one_way)) + 0.02
                rtt_ms = round(max(prev_rtt + 0.02, 2.0 * one_way + hop_overhead), 2)
                prev_rtt = rtt_ms
                hop_results.append({
                    "hop": idx,
                    "device": h_dev,
                    "ip": h_ip,
                    "rtt_ms": rtt_ms
                })
            cur_delay = prev_rtt

            if ok and links:
                self._emit_path(links, "UDP", f"UDP traceroute: {src} -> {dst}")

            return {
                "ok": ok,
                "src": src,
                "dst": dst,
                "dst_ip": dst_ip_str,
                "hops": hop_results,
                "total_hops": len(hop_results),
                "total_delay_ms": round(cur_delay, 2),
                "error": None if ok else why
            }


def parse_p4_outline(src):
    """P4_16 manbadan taxminiy pipeline tuzilmasi (kompilyatorsiz, demo uchun)."""
    out = {"parsers": [], "pipelines": [], "deparsers": [], "headers": [], "counters": [], "registers": []}
    if not src:
        return out
    clean = re.sub(r"//[^\n]*|/\*.*?\*/", "", src, flags=re.S)
    out["headers"] = re.findall(r"\bheader\s+(\w+)", clean)
    states = []
    for m in re.finditer(r"\bstate\s+(\w+)\s*\{(.*?)\n\s*\}", clean, re.S):
        body = m.group(2)
        ext = re.findall(r"extract\s*\(\s*([\w.]+)", body)
        nxt = re.findall(r"(?:transition\s+|:\s*)(\w+)\s*;", body)
        states.append({"name": m.group(1), "extracts": ext, "next": sorted(set(nxt)) or ["accept"]})
    if states:
        out["parsers"].append({"name": "parser", "states": states})
    for cm in re.finditer(r"\bcontrol\s+(\w+)\s*\(", clean):
        start = cm.end()
        nxt = re.search(r"\bcontrol\s+\w+\s*\(|\bV1Switch\b", clean[start:])
        body = clean[start: start + (nxt.start() if nxt else len(clean))]
        tables = []
        for tm in re.finditer(r"\btable\s+(\w+)\s*\{(.*?)\n\s*\}", body, re.S):
            tb = tm.group(2)
            keys = re.search(r"key\s*=\s*\{(.*?)\}", tb, re.S)
            acts = re.search(r"actions\s*=\s*\{(.*?)\}", tb, re.S)
            size = re.search(r"size\s*=\s*(\d+)", tb)
            tables.append({
                "name": tm.group(1),
                "match": [{"field": f, "type": t} for f, t in
                          re.findall(r"([\w.\[\]]+)\s*:\s*(\w+)\s*;", keys.group(1) if keys else "")],
                "actions": [a.strip().rstrip(";").split("(")[0] for a in (acts.group(1) if acts else "").split(";") if a.strip()],
                "size": int(size.group(1)) if size else None,
            })
        if tables:
            out["pipelines"].append({"name": cm.group(1), "tables": tables})
        if "emit" in body:
            out["deparsers"].append({"name": cm.group(1), "order": re.findall(r"emit\s*\(\s*([\w.]+)", body)})
        out["counters"] += re.findall(r"\bcounter\s*\([^)]*\)\s*(\w+)", body)
        out["registers"] += [{"name": r, "size": None, "bitwidth": None}
                             for r in re.findall(r"\bregister\s*<[^;(]*>\s*\([^)]*\)\s*(\w+)", body)]
    return out
