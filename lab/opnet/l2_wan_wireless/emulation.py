"""Link type -> concrete link parameters + tc/netem command (labelled `emulated-technology`)."""
from . import catalog, framing

PROP_SPEED_M_S = 2.0e8   # fibre/copper ~ 2e8 m/s


def frame_loss_pct(ber, length=1500, framing_name="none"):
    """P(frame hit by >=1 bit error) = 1-(1-BER)^(8*wire_bytes), analytic."""
    if ber <= 0:
        return 0.0
    return 100.0 * (1.0 - (1.0 - ber) ** (8 * framing.wire_bytes(framing_name, length)))


def resolve(link_type, *, distance_km=0.0, mtu=1500, framing_overhead=True, duplex=None, ber=None):
    """NetLab link params implied by an OPNET link type.

    bw (Mbit/s, what Mininet TCLink/HTB gets) = IP-layer capacity:
        line_rate * sonet payload factor * L/wire_bytes(L)  when framing_overhead else exact line rate.
    Native Ethernet is NOT scaled (a veth/bridge shows the nominal rate).
    """
    spec = catalog.get(link_type)
    rate = float(spec["rate_bps"])
    if spec["mode"] != "native" and framing_overhead:
        if spec["sonet_n"] and spec["family"] == "sonet":
            rate *= framing.sonet_payload_factor(spec["sonet_n"])
        rate *= framing.efficiency(spec["framing"], mtu)
    delay_ms = spec["delay_ms"] + float(distance_km) * 1000.0 / PROP_SPEED_M_S * 1000.0
    b = spec["ber"] if ber is None else float(ber)
    native = spec["mode"] == "native"
    out = {
        "link_type": link_type, "technology": spec["family"], "mode": spec["mode"],
        "line_rate_bps": spec["rate_bps"], "bw": rate / 1e6, "delay": f"{delay_ms:g}ms",
        "loss": frame_loss_pct(b, mtu, spec["framing"]),
        "duplex": duplex or spec["duplex"],
        "source": "native" if native else "analytic",
        "label": "native-linux" if native else "emulated-technology",
    }
    if spec["mode"] == "parameterised-profile":
        out["label"] = "emulated-technology (parameterised profile, nominal figures)"
    return out


def netem_command(dev, link_type, *, distance_km=0.0, mtu=1500):
    """Kernel emulation: netem `rate R packetoverhead cellsize celloverhead` applies the framing
    (incl. ATM 48/53 cell tax) in-kernel, so `rate` here is the LINE (payload-capacity) rate."""
    spec = catalog.get(link_type)
    f = framing.FRAMINGS[spec["framing"]]
    r = resolve(link_type, distance_km=distance_km, mtu=mtu)
    rate = spec["rate_bps"]
    if spec["sonet_n"] and spec["family"] == "sonet":
        rate = int(rate * framing.sonet_payload_factor(spec["sonet_n"]))
    cmd = f"tc qdisc replace dev {dev} root netem delay {r['delay']}"
    if r["loss"]:
        cmd += f" loss {r['loss']:.6g}%"
    cmd += f" rate {rate}bit"
    if spec["mode"] != "native" and (f["overhead"] or f["cell_size"]):
        cmd += f" {f['overhead']} {f['cell_size']} {f['cell_overhead']}"
    return cmd


def apply_to_params(params):
    """Hook for model.normalize_link_params: user params -> resolved dict (caller overlays explicit values)."""
    fo = params.get("framing_overhead", True)
    return resolve(params["link_type"], distance_km=params.get("distance_km") or 0.0,
                   mtu=int(params.get("mtu") or 1500), framing_overhead=fo not in (False, "false", 0),
                   duplex=params.get("duplex"), ber=params.get("ber"))
