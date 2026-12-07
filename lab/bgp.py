"""BGP modeli (demo / analitik / ns-3 uchun) — path-vector, FRR xatti-harakatiga yaqin.

Router `config.bgp`:
    {"asn": 65001, "router_id": "1.1.1.1",
     "neighbors": [{"ip": "203.0.113.2", "remote_as": 65002, "next_hop_self": false}],
     "networks": ["10.1.0.0/24"], "redistribute": ["connected", "ospf", "rip", "static"]}
`daemons` ichida "bgpd" bo'lishi kerak.

Qoidalar:
  * sessiya UP: ikkala tomon bir-birini (IP + remote_as) ko'rsatgan; eBGP — qo'shni IP
    to'g'ridan-to'g'ri ulangan subnetda (L2 orqali yetadi); iBGP — IGP/statik marshrut bilan yetadi.
  * e'lon: `networks` (FRR import-check: prefiks RIB'da bo'lsa) + redistribute.
  * eBGP: AS_PATH oldiga o'z AS'i, next-hop = o'zi; qabul qiluvchi AS_PATH'da o'z AS'ini ko'rsa rad etadi.
  * iBGP: faqat lokal/eBGP'dan o'rganilganlar uzatiladi (route reflector yo'q), next-hop
    o'zgarmaydi (`next_hop_self` bo'lmasa) — qabul qiluvchi uni IGP orqali rekursiv hal qiladi.
  * tanlash: lokal > qisqa AS_PATH > eBGP > iBGP > kichik qo'shni IP.
  * AD: eBGP 20, iBGP 200 (connected 0, static 1, OSPF 110, RIP 120).
"""

import ipaddress

AD = {"connected": 0, "static": 1, "ebgp": 20, "ospf": 110, "is-is": 115, "rip": 120, "ibgp": 200}


def bgp_cfg(dev):
    d = dev or {}
    cfg = d.get("config") or {}
    if d.get("type") != "router" or "bgpd" not in (cfg.get("daemons") or []):
        return None
    b = cfg.get("bgp") or {}
    try:
        return {**b, "asn": int(b["asn"])} if b.get("asn") else None
    except (TypeError, ValueError):
        return None


def validate_bgp(project):
    errors = []
    for name, d in (project.get("devices") or {}).items():
        b = (d.get("config") or {}).get("bgp")
        if not b:
            continue
        if d.get("type") != "router":
            errors.append(f"{name}: BGP faqat router'da")
            continue
        try:
            if not 1 <= int(b.get("asn")) <= 4294967295:
                raise ValueError
        except (TypeError, ValueError):
            errors.append(f"{name}: BGP asn 1..4294967295")
        if b.get("router_id"):
            try:
                ipaddress.IPv4Address(b["router_id"])
            except ValueError:
                errors.append(f"{name}: BGP router_id IPv4 ko'rinishida (masalan 1.1.1.1)")
        for nb in b.get("neighbors") or []:
            try:
                ipaddress.IPv4Address(nb.get("ip"))
                if not 1 <= int(nb.get("remote_as")) <= 4294967295:
                    raise ValueError
            except (TypeError, ValueError, ipaddress.AddressValueError):
                errors.append(f"{name}: BGP qo'shni {nb} noto'g'ri (ip, remote_as)")
        for n in b.get("networks") or []:
            try:
                ipaddress.ip_network(n, strict=False)
            except ValueError:
                errors.append(f"{name}: BGP network '{n}' noto'g'ri")
        for r in b.get("redistribute") or []:
            if r not in ("connected", "ospf", "rip", "static", "isis"):
                errors.append(f"{name}: BGP redistribute '{r}' (connected|ospf|rip|static|isis)")
        if "bgpd" not in ((d.get("config") or {}).get("daemons") or []):
            errors.append(f"{name}: BGP sozlangan, lekin daemons ichida 'bgpd' yo'q")
        from lab.opnet.bgp_mpls_mcast.bgp_policy import validate as _ext_validate
        errors += [f"{name}: {e}" for e in _ext_validate(b)]
    return errors


def _base_lookup(base, ip):
    best = None
    for r in base:
        if ip in r[0] and (best is None or r[0].prefixlen > best[0].prefixlen):
            best = r
    return best


def compute(net):
    """-> ({router: [(network, via, ifname, proto)]}, {router: [session dict]})."""
    devs = net.devs
    spk = {n: bgp_cfg(d) for n, d in devs.items()}
    spk = {n: b for n, b in spk.items() if b}
    if not spk:
        return {}, {}
    base = {n: net._base_routes(n) for n in spk}
    my_ips = {n: {str(ipi.ip): ifn for _p, ifn, ipi in net.ifaces(n) if ipi} for n in spk}
    adj = {n: {str(nip.ip): (nd, ifn) for _p, ifn, _m, nd, nip, _path in net.adjacency(n)} for n in spk}

    sessions = {n: [] for n in spk}
    for a, b in spk.items():
        for nb in b.get("neighbors") or []:
            ip = str(nb.get("ip"))
            owner, _port = net.owner_of(ipaddress.ip_address(ip))
            st = {"neighbor": ip, "remote_as": int(nb.get("remote_as", 0)), "peer": owner, "state": "Active",
                  "type": "ebgp" if int(nb.get("remote_as", 0)) != b["asn"] else "ibgp",
                  "next_hop_self": bool(nb.get("next_hop_self")), "local_ip": None}
            pb = spk.get(owner)
            if pb and pb["asn"] == st["remote_as"]:
                back = [x for x in pb.get("neighbors") or [] if str(x.get("ip")) in my_ips[a]
                        and int(x.get("remote_as", 0)) == b["asn"]]
                if back:
                    st["local_ip"] = str(back[0]["ip"])
                    if st["type"] == "ebgp":
                        ok = ip in adj[a]
                    else:
                        ok = ip in adj[a] or _base_lookup(base[a], ipaddress.ip_address(ip)) is not None
                    if ok:
                        st["state"] = "Established"
            sessions[a].append(st)

    # lokal e'lonlar
    rib = {n: {} for n in spk}   # prefix -> (as_path, next_hop|None, src: local|ebgp|ibgp, from_ip)
    for n, b in spk.items():
        redis = set(b.get("redistribute") or [])
        nets = set()
        for x in b.get("networks") or []:
            pn = ipaddress.ip_network(x, strict=False)
            if any(r[0] == pn for r in base[n]):        # import-check
                nets.add(pn)
        for netw, _via, _ifn, proto in base[n]:
            p = proto.split(" ")[0].lower()
            if (p == "connected" and "connected" in redis) or (p == "static" and "static" in redis) or \
               (p == "ospf" and "ospf" in redis) or (p == "rip" and "rip" in redis) or \
               (p == "is-is" and "isis" in redis):
                if netw.prefixlen > 0:
                    nets.add(netw)
        for pn in nets:
            rib[n][pn] = ((), None, "local", None)

    def better(new, old):
        if old is None:
            return True
        if old[2] == "local":
            return False
        if new[2] == "local":
            return True
        if len(new[0]) != len(old[0]):
            return len(new[0]) < len(old[0])
        if new[2] != old[2]:
            return new[2] == "ebgp"
        return ipaddress.ip_address(new[3]) < ipaddress.ip_address(old[3])

    for _ in range(32):
        changed = False
        new_rib = {n: dict(r) for n, r in rib.items()}
        # Adj-RIB-In qayta hisoblanadi: lokal bo'lmaganlarni qayta tanlaymiz
        for n in new_rib:
            new_rib[n] = {p: v for p, v in rib[n].items() if v[2] == "local"}
        for a in spk:
            for st in sessions[a]:
                if st["state"] != "Established":
                    continue
                b_ = st["peer"]
                for pfx, (path, nh, src, _frm) in rib[a].items():
                    if st["type"] == "ebgp":
                        if spk[b_]["asn"] in path:
                            continue                      # AS loop
                        cand = ((spk[a]["asn"],) + path, st["local_ip"], "ebgp", st["local_ip"])
                    else:
                        if src == "ibgp":
                            continue                      # iBGP split horizon
                        nh2 = st["local_ip"] if (st["next_hop_self"] or src == "local") else nh
                        cand = (path, nh2, "ibgp", st["local_ip"])
                    if better(cand, new_rib[b_].get(pfx)):
                        new_rib[b_][pfx] = cand
        if new_rib != rib:
            rib, changed = new_rib, True
        if not changed:
            break

    out = {}
    for n in spk:
        rows = []
        for pfx, (path, nh, src, _frm) in sorted(rib[n].items(), key=lambda kv: str(kv[0])):
            if src == "local" or nh is None:
                continue
            nhip = ipaddress.ip_address(nh)
            r = _base_lookup(base[n], nhip)
            if not r:
                continue                                  # next-hop hal qilinmadi
            via, ifn = (nhip, r[2]) if r[1] is None else (r[1], r[2])   # rekursiv
            rows.append((pfx, via, ifn, f"BGP {'e' if src == 'ebgp' else 'i'} [{' '.join(map(str, path)) or 'i'}]"))
        out[n] = rows
    for n, b in spk.items():
        for st in sessions[n]:
            st["prefixes"] = sum(1 for v in rib[n].values() if v[2] != "local" and v[3] == st["neighbor"])
    return out, sessions


def merge_routes(base, bgp_rows):
    """Base (connected/static/IGP) + BGP: AD bo'yicha bir prefiks uchun bitta marshrut."""
    def ad(proto):
        p = proto.split(" ")[0].lower()
        if p == "bgp":
            return AD["ebgp"] if proto.startswith("BGP e") else AD["ibgp"]
        return AD.get(p, 110)
    best = {}
    order = []
    for r in list(base) + list(bgp_rows):
        k = r[0]
        if k not in best:
            order.append(k)
            best[k] = r
        elif ad(r[3]) < ad(best[k][3]):
            best[k] = r
    return [best[k] for k in order]


_BGP_REDIST = frozenset({
    "kernel", "connected", "static", "rip", "ospf", "isis",
    "eigrp", "nhrp", "table", "vnc", "babel", "sharp", "openfabric",
})


def _parse_asn(raw, field="ASN"):
    if isinstance(raw, bool) or not isinstance(raw, (int, str)) or (isinstance(raw, str) and not raw.strip().isdigit()):
        raise ValueError(f"BGP {field} butun son bo'lishi kerak: {raw!r}")
    asn = int(raw)
    if not 1 <= asn <= 4294967295:
        raise ValueError(f"BGP {field} 1..4294967295 oralig'ida bo'lishi kerak: {asn}")
    return asn


def frr_config(b):
    """config.bgp -> FRR konfiguratsiyasi (vtysh -f). eBGP uchun FRR >= 7.4 policy talabini o'chiradi."""
    if not isinstance(b, dict):
        raise ValueError(f"BGP config dict bo'lishi kerak: {b!r}")
    if "asn" not in b or b["asn"] in (None, ""):
        raise ValueError("BGP ASN talab qilinadi")
    asn = _parse_asn(b["asn"], "ASN")
    lines = [f"router bgp {asn}"]
    if b.get("router_id"):
        try:
            rid_ip = ipaddress.IPv4Address(str(b["router_id"]))
            if rid_ip == ipaddress.IPv4Address("0.0.0.0"):
                raise ValueError("0.0.0.0 mumkin emas")
        except ValueError as exc:
            raise ValueError(f"BGP router_id noto'g'ri IPv4: {b['router_id']!r} ({exc})") from exc
        lines.append(f" bgp router-id {rid_ip}")
    lines += [" no bgp ebgp-requires-policy", " no bgp default ipv4-unicast"]

    neighbors = []
    seen_nb = {}
    for nb in b.get("neighbors") or []:
        if not isinstance(nb, dict):
            raise ValueError(f"BGP neighbor yozuvi dict bo'lishi kerak: {nb!r}")
        if "ip" not in nb or nb["ip"] in (None, ""):
            raise ValueError(f"BGP neighbor IP noto'g'ri: {nb.get('ip')!r}")
        try:
            nb_ip_obj = ipaddress.ip_address(str(nb["ip"]))
            if nb_ip_obj.is_unspecified:
                raise ValueError("unspecified IP mumkin emas")
        except ValueError as exc:
            raise ValueError(f"BGP neighbor IP noto'g'ri: {nb.get('ip')!r} ({exc})") from exc
        if "remote_as" not in nb or nb["remote_as"] in (None, ""):
            raise ValueError(f"BGP neighbor remote_as noto'g'ri: {nb.get('remote_as')!r}")
        nb_asn = _parse_asn(nb["remote_as"], "remote_as")
        nb_ip = str(nb_ip_obj)
        nhs = bool(nb.get("next_hop_self"))
        if nb_ip in seen_nb:
            idx = seen_nb[nb_ip]
            if neighbors[idx][1] != nb_asn:
                raise ValueError(f"BGP neighbor {nb_ip} takrorlangan (har xil remote_as)")
            neighbors[idx] = (nb_ip, nb_asn, neighbors[idx][2] or nhs, nb_ip_obj.version)
        else:
            seen_nb[nb_ip] = len(neighbors)
            neighbors.append((nb_ip, nb_asn, nhs, nb_ip_obj.version))
            lines.append(f" neighbor {nb_ip} remote-as {nb_asn}")
            lines.append(f" neighbor {nb_ip} timers connect 5")

    v4_nets, v6_nets = [], []
    seen_nets = set()
    for n in b.get("networks") or []:
        if not isinstance(n, str) or not n.strip():
            raise ValueError(f"BGP network bo'sh yoki noto'g'ri prefiks: {n!r}")
        try:
            net_obj = ipaddress.ip_network(str(n).strip(), strict=False)
        except ValueError:
            raise ValueError(f"BGP network noto'g'ri prefiks: {n!r}")
        net_str = str(net_obj)
        if net_str not in seen_nets:
            seen_nets.add(net_str)
            (v6_nets if net_obj.version == 6 else v4_nets).append(net_str)

    redist = []
    seen_redist = set()
    for r in b.get("redistribute") or []:
        if not isinstance(r, str) or not r.strip():
            raise ValueError(f"BGP redistribute bo'sh yoki noto'g'ri: {r!r}")
        r_clean = " ".join(r.split())
        proto = r_clean.split()[0]
        if proto not in _BGP_REDIST:
            raise ValueError(f"BGP redistribute noma'lum protokol: {proto!r}")
        if r_clean not in seen_redist:
            seen_redist.add(r_clean)
            redist.append(r_clean)

    lines.append(" address-family ipv4 unicast")
    for net_str in v4_nets:
        lines.append(f"  network {net_str}")
    for r_clean in redist:
        lines.append(f"  redistribute {r_clean}")
    for nb_ip, _asn, nhs, ver in neighbors:
        if ver == 4:
            lines.append(f"  neighbor {nb_ip} activate")
            if nhs:
                lines.append(f"  neighbor {nb_ip} next-hop-self")
    lines.append(" exit-address-family")

    if v6_nets or any(ver == 6 for _ip, _asn, _nhs, ver in neighbors):
        lines.append(" address-family ipv6 unicast")
        for net_str in v6_nets:
            lines.append(f"  network {net_str}")
        for r_clean in redist:
            lines.append(f"  redistribute {r_clean}")
        for nb_ip, _asn, nhs, ver in neighbors:
            if ver == 6:
                lines.append(f"  neighbor {nb_ip} activate")
                if nhs:
                    lines.append(f"  neighbor {nb_ip} next-hop-self")
        lines.append(" exit-address-family")

    lines += ["exit", ""]
    # OPNET BGP policy/RR/confederation/timers extension (no-op unless extension keys are present)
    from lab.opnet.bgp_mpls_mcast.bgp_policy import wrap
    return wrap(b, "\n".join(lines))
