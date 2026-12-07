"""OPNET queueing disciplines (FIFO, PQ, WFQ, CBWFQ, DiffServ/DSCP, RED) -> Linux tc argv lists.

Mapping (OPNET `IP QoS Parameters` / queueing scheme -> Linux):
  FIFO   -> pfifo limit N                       (exact)
  PQ     -> prio, 4 bands, DSCP->band filter    (strict priority, as OPNET Priority Queueing)
  WFQ    -> sfq (stochastic fair queueing)      (approximation: per-flow hashed fairness, not exact WFQ weights)
  CBWFQ  -> htb classes (rate=weight share) + sfq/fq_codel leaves + DSCP filters (class-based, as Cisco CBWFQ)
  DiffServ -> htb 3 classes EF/AF/BE + RED/ECN leaves on AF/BE (WRED approximated by one RED per class)
  RED    -> red limit/min/max/avpkt/burst/probability (+ ecn)
  FQ_CoDel -> fq_codel
All functions are pure: they return argv lists (shell=False) and never run anything.
"""

import re

_IF_RE = re.compile(r"^[A-Za-z0-9][A-Za-z0-9._-]{0,14}$")   # IFNAMSIZ-1 = 15
SCHEMES = ("fifo", "pq", "wfq", "cbwfq", "diffserv", "red", "fq_codel")
# Linux tc target of each OPNET scheme, for API/UI display
SCHEME_TC = {"fifo": "pfifo", "pq": "prio", "wfq": "sfq", "cbwfq": "htb+sfq", "diffserv": "htb+red",
             "red": "red", "fq_codel": "fq_codel"}
DSCP = {"be": 0, "cs0": 0, "cs1": 8, "af11": 10, "af12": 12, "af13": 14, "af21": 18, "af22": 20, "af23": 22,
        "cs2": 16, "af31": 26, "af32": 28, "af33": 30, "cs3": 24, "af41": 34, "af42": 36, "af43": 38,
        "cs4": 32, "cs5": 40, "ef": 46, "cs6": 48, "cs7": 56}


def parse_dscp(v):
    if isinstance(v, bool):
        raise ValueError(f"dscp: {v!r}")
    if isinstance(v, int) or (isinstance(v, str) and v.strip().isdigit()):
        n = int(v)
    else:
        n = DSCP.get(str(v).strip().lower())
        if n is None:
            raise ValueError(f"unknown DSCP {v!r}")
    if not 0 <= n <= 63:
        raise ValueError(f"DSCP out of range 0..63: {v!r}")
    return n


def _dev(dev):
    if not isinstance(dev, str) or not _IF_RE.match(dev):
        raise ValueError(f"invalid interface name {dev!r}")
    return dev


def _num(v, name, lo, hi, default=None):
    if v is None:
        if default is None:
            raise ValueError(f"{name} required")
        return default
    if isinstance(v, bool):
        raise ValueError(f"{name}: {v!r}")
    try:
        f = float(v)
    except (TypeError, ValueError):
        raise ValueError(f"{name}: not a number {v!r}")
    if not lo <= f <= hi:
        raise ValueError(f"{name} must be in {lo}..{hi}: {v!r}")
    return f


def _tos(dscp):
    return f"{dscp << 2:#04x}"


def _red_args(spec, limit_bytes, rate_mbit):
    """RED parameters; defaults follow the tc-red(8) rule of thumb (max = 3*min, burst=(2*min+max)/(3*avpkt))."""
    avpkt = int(_num(spec.get("avpkt"), "avpkt", 64, 9000, 1000))
    lim = int(_num(spec.get("limit_bytes"), "limit_bytes", 4000, 1 << 28, limit_bytes))
    mn = int(_num(spec.get("min_bytes"), "min_bytes", 1000, lim, max(lim // 12, 1000)))
    mx = int(_num(spec.get("max_bytes"), "max_bytes", mn, lim, min(3 * mn, lim)))
    prob = _num(spec.get("probability"), "probability", 0.001, 1.0, 0.02)
    burst = int(_num(spec.get("burst"), "burst", 1, 100000, max(int((2 * mn + mx) / (3 * avpkt)) + 1, 2)))
    a = ["limit", str(lim), "min", str(mn), "max", str(mx), "avpkt", str(avpkt), "burst", str(burst),
         "probability", f"{prob:g}", "bandwidth", f"{max(rate_mbit, 0.1):g}mbit"]
    if spec.get("ecn", True):
        a.append("ecn")
    return a


def build_tc(dev, scheme, spec=None):
    """-> list of argv lists (tc ...) that install `scheme` as root qdisc on `dev`.
    spec keys: rate_mbit (htb based), limit (packets), classes (cbwfq), high/medium/normal DSCP lists (pq), red{}."""
    spec = dict(spec or {})
    dev = _dev(dev)
    scheme = (scheme or "fifo").lower()
    if scheme not in SCHEMES:
        raise ValueError(f"unknown queueing scheme {scheme!r}; use one of {SCHEMES}")
    limit = int(_num(spec.get("limit"), "limit", 1, 1_000_000, 1000))
    base = ["tc", "qdisc", "replace", "dev", dev]
    if scheme == "fifo":
        return [base + ["root", "pfifo", "limit", str(limit)]]
    if scheme == "fq_codel":
        return [base + ["root", "fq_codel", "limit", str(limit)]]
    if scheme == "wfq":
        return [base + ["root", "sfq", "perturb", "10", "limit", str(min(limit, 127))]]
    if scheme == "red":
        rate = _num(spec.get("rate_mbit"), "rate_mbit", 0.001, 1e6, 100.0)
        return [base + ["root", "red"] + _red_args(spec.get("red") or spec, limit * 1000, rate)]
    if scheme == "pq":
        hi = sorted({parse_dscp(x) for x in (spec.get("high") or ["ef", "cs5", "cs6", "cs7"])})
        mid = sorted({parse_dscp(x) for x in (spec.get("medium") or ["af41", "af31", "cs3", "cs4"])})
        low = sorted({parse_dscp(x) for x in (spec.get("normal") or ["af21", "af11", "cs2", "cs1"])})
        # tc prio: band 0 (class 1:1) served first. Explicit u32 DSCP filters; unmatched -> lowest band.
        cmds = [base + ["root", "handle", "1:", "prio", "bands", "4", "priomap", *["3"] * 16]]
        for band, group in ((1, hi), (2, mid), (3, low)):
            for d in group:
                cmds.append(["tc", "filter", "add", "dev", dev, "parent", "1:", "protocol", "ip", "prio", "1",
                             "u32", "match", "ip", "dsfield", _tos(d), "0xfc", "flowid", f"1:{band}"])
        for band in (1, 2, 3, 4):
            cmds.append(["tc", "qdisc", "replace", "dev", dev, "parent", f"1:{band}", "handle", f"{band * 10}:",
                         "pfifo", "limit", str(limit)])
        return cmds
    # htb based: cbwfq / diffserv
    rate = _num(spec.get("rate_mbit"), "rate_mbit", 0.001, 1e6)
    if scheme == "diffserv":
        classes = [
            {"name": "EF", "dscp": ["ef"], "share": 0.3, "prio": 0, "leaf": "pfifo"},
            {"name": "AF", "dscp": ["af11", "af21", "af31", "af41"], "share": 0.4, "prio": 1, "leaf": "red"},
            {"name": "BE", "dscp": ["be"], "share": 0.3, "prio": 2, "leaf": "red"},
        ]
    else:
        classes = spec.get("classes")
        if not classes or not isinstance(classes, list):
            raise ValueError("cbwfq needs classes=[{name,dscp,weight|share,leaf?}]")
    if len(classes) > 32:
        raise ValueError("too many classes (max 32)")
    norm, tot = [], 0.0
    for i, c in enumerate(classes):
        if not isinstance(c, dict):
            raise ValueError("class must be an object")
        share = _num(c.get("share", c.get("weight")), "class share/weight", 0.0001, 1e6)
        tot += share
        norm.append((i, c, share))
    cmds = [base + ["root", "handle", "1:", "htb", "default", "99"],
            ["tc", "class", "replace", "dev", dev, "parent", "1:", "classid", "1:1", "htb",
             "rate", f"{rate:g}mbit", "ceil", f"{rate:g}mbit"]]
    for i, c, share in norm:
        cid = 10 + i
        crate = max(rate * share / tot, 0.001)
        cmds.append(["tc", "class", "replace", "dev", dev, "parent", "1:1", "classid", f"1:{cid}", "htb",
                     "rate", f"{crate:.3f}mbit", "ceil", f"{rate:g}mbit", "prio", str(int(c.get("prio", 1)))])
        leaf = c.get("leaf") or "sfq"
        lp = ["tc", "qdisc", "replace", "dev", dev, "parent", f"1:{cid}", "handle", f"{cid}:"]
        if leaf == "red":
            cmds.append(lp + ["red"] + _red_args(c.get("red") or {}, limit * 1000, crate))
        elif leaf in ("sfq", "fq_codel", "pfifo"):
            cmds.append(lp + [leaf, "limit", str(min(limit, 127) if leaf == "sfq" else limit)])
        else:
            raise ValueError(f"unknown leaf qdisc {leaf!r}")
        for d in c.get("dscp") or []:
            cmds.append(["tc", "filter", "add", "dev", dev, "parent", "1:", "protocol", "ip", "prio", "1", "u32",
                         "match", "ip", "dsfield", _tos(parse_dscp(d)), "0xfc", "flowid", f"1:{cid}"])
    # unmatched traffic -> class 99 (default), so nothing is black-holed
    cmds.append(["tc", "class", "replace", "dev", dev, "parent", "1:1", "classid", "1:99", "htb",
                 "rate", "0.008mbit", "ceil", f"{rate:g}mbit", "prio", "7"])
    cmds.append(["tc", "qdisc", "replace", "dev", dev, "parent", "1:99", "handle", "99:", "pfifo",
                 "limit", str(limit)])
    return cmds


def parse_tc_queue_stats(tc_json):
    """`tc -s -j qdisc show dev X` (list of dicts) -> summed counters + OPNET-named queue stats (measured)."""
    tot = {"qlen": 0, "backlog": 0, "drops": 0, "packets": 0, "bytes": 0}
    per = []
    for q in tc_json or []:
        if not isinstance(q, dict):
            continue
        row = {"kind": q.get("kind"), "handle": q.get("handle"),
               **{k: int(q.get(k) or 0) for k in tot}}
        per.append(row)
        for k in tot:
            tot[k] += row[k]
    return {"source": "measured", "qdiscs": per, "totals": tot,
            "opnet": {"IP.Queue Size (packets)": tot["qlen"], "IP.Queue Size (bytes)": tot["backlog"],
                      "IP.Traffic Dropped (queue, packets)": tot["drops"]}}
