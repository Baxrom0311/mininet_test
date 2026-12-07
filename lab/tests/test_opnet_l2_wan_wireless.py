"""OPNET slice l2-wan-wireless: catalog, framing, CSMA/CD, DCF, satellite, Mobile IP, API, model hook."""
import math

import pytest
from fastapi.testclient import TestClient

from lab.model import normalize_link_params
from lab.opnet.l2_wan_wireless import catalog, emulation, ethernet, framing, wireless


def test_catalog_exact_rates():
    exp = {"10BaseT": 10e6, "100BaseT": 100e6, "1000BaseX": 1e9, "PPP_DS0": 64e3, "PPP_DS1": 1.544e6,
           "PPP_DS3": 44.736e6, "PPP_E1": 2.048e6, "PPP_E3": 34.368e6, "T1": 1.544e6, "T3": 44.736e6,
           "PPP_SONET_OC1": 51.84e6, "PPP_SONET_OC3": 155.52e6, "PPP_SONET_OC12": 622.08e6,
           "PPP_SONET_OC24": 1244.16e6, "PPP_SONET_OC48": 2488.32e6, "PPP_SONET_OC192": 9953.28e6}
    for n, r in exp.items():
        assert catalog.LINK_TYPES[n]["rate_bps"] == int(r), n
    for n, s in catalog.LINK_TYPES.items():          # OC-n == n * 51.84 Mbit/s
        if s["sonet_n"]:
            assert s["rate_bps"] == s["sonet_n"] * 51_840_000


def test_framing_values():
    assert framing.wire_bytes("ethernet", 1500) == 1538
    assert framing.efficiency("ppp_hdlc", 1500) == pytest.approx(1500 / 1508)
    # AAL5: 1500+16=1516 -> 32 cells -> 1696 B on the wire
    assert framing.wire_bytes("atm_aal5", 1500) == 32 * 53
    assert framing.sonet_payload_factor(3) * 155.52 == pytest.approx(149.76)


def test_resolve_labels_and_rates():
    r = emulation.resolve("PPP_DS1")
    assert r["label"] == "emulated-technology" and r["source"] == "analytic"
    assert r["bw"] == pytest.approx(1.544 * 1500 / 1508)
    assert emulation.resolve("PPP_DS1", framing_overhead=False)["bw"] == pytest.approx(1.544)
    e = emulation.resolve("100BaseT")
    assert e["label"] == "native-linux" and e["bw"] == 100.0 and e["source"] == "native"
    assert emulation.resolve("PPP_DS1", distance_km=1000)["delay"] == "5ms"   # 1000 km / 2e8 m/s
    with pytest.raises(ValueError):
        emulation.resolve("NoSuch")


def test_ber_to_loss():
    r = emulation.resolve("PPP_DS1", ber=1e-6)
    expect = 100 * (1 - (1 - 1e-6) ** (8 * 1508))
    assert r["loss"] == pytest.approx(expect)


def test_netem_command_atm_cells():
    cmd = emulation.netem_command("s1-eth1", "ATM_OC3")
    assert "rate 155520000bit 16 48 5" in cmd and cmd.startswith("tc qdisc replace dev s1-eth1")
    assert "16 48 5" not in emulation.netem_command("d", "100BaseT")


def test_csma_cd_analytic():
    full = ethernet.csma_cd(10e6, 10, duplex="full")
    assert full["collisions_per_frame"] == 0 and full["source"] == "analytic"
    h2 = ethernet.csma_cd(10e6, 2)
    assert h2["p_acquire"] == pytest.approx(0.5) and h2["collisions_per_frame"] == pytest.approx(1.0)
    effs = [ethernet.csma_cd(10e6, n)["efficiency"] for n in (2, 5, 20, 100)]
    assert effs == sorted(effs, reverse=True) and 0 < effs[-1] < effs[0] < 1
    assert ethernet.csma_cd(10e6, 1)["collisions_per_frame"] == 0
    # slower frames (small) are less efficient
    assert ethernet.csma_cd(10e6, 5, 64)["efficiency"] < ethernet.csma_cd(10e6, 5, 1500)["efficiency"]


def test_dcf_bianchi():
    one = wireless.wlan_dcf(1, 54.0, 1500)
    assert 20 < one["aggregate_mbps"] < 36          # known ballpark for 54M 11g, 1500B basic access
    assert one["collision_prob"] == 0
    five = wireless.wlan_dcf(5)
    fifty = wireless.wlan_dcf(50)
    assert five["aggregate_mbps"] < one["aggregate_mbps"] * 1.05
    assert fifty["aggregate_mbps"] < five["aggregate_mbps"]      # contention loss grows with N
    assert fifty["collision_prob"] > five["collision_prob"] > 0
    assert fifty["source"] == "analytic" and "caveat" in fifty
    with pytest.raises(ValueError):
        wireless.wlan_dcf(0)


def test_satellite_delays():
    g = wireless.satellite_link("GEO", 90)
    assert g["slant_range_km"] == pytest.approx(35786, abs=1)
    assert g["one_way_ms"] == pytest.approx(2 * 35786e3 / 299792458 * 1e3, rel=1e-4)   # ~238.7 ms
    assert 475 < g["rtt_ms"] < 480
    low = wireless.satellite_link("GEO", 10)
    assert low["slant_range_km"] > g["slant_range_km"]
    assert wireless.satellite_link("LEO", 90)["one_way_ms"] < 5
    with pytest.raises(ValueError):
        wireless.satellite_link("XEO")


def test_mobile_ip():
    m = wireless.mobile_ip(rtt_mn_fa_ms=10, rtt_fa_ha_ms=50, adv_interval_s=1, l2_handoff_ms=50,
                           path_cn_ha_ms=20, path_ha_fa_ms=30, path_fa_mn_ms=5, path_cn_mn_direct_ms=10)
    assert m["handoff_ms"] == pytest.approx(50 + 500 + 10 + 50)
    assert m["inner_mtu"] == 1480 and m["triangle_penalty_ms"] == pytest.approx(45)


def test_manet_probe_honest():
    r = wireless.manet_daemons()
    assert r["source"] == "measured" and set(r["missing"]) | set(r["available"]) == set(wireless.MANET_DAEMONS)


def test_wlan_range_reuses_wifi():
    assert wireless.wlan_range()["range_m"] > 10


def test_model_hook_link_type():
    p = normalize_link_params({"link_type": "PPP_DS1"})
    assert p["bw"] == pytest.approx(1.544 * 1500 / 1508) and p["link_type"] == "PPP_DS1"
    assert p["label"] == "emulated-technology"
    p = normalize_link_params({"link_type": "PPP_DS1", "bw": 5, "delay": "7ms"})
    assert p["bw"] == 5 and p["delay"] == "7ms"
    assert "link_type" not in normalize_link_params({})     # unchanged default shape
    with pytest.raises(ValueError):
        normalize_link_params({"link_type": "Bogus"})
    p = normalize_link_params({"link_type": "PPP_SONET_OC192"})
    assert p["bw"] < 10000


def test_api():
    from lab.server import create_app
    c = TestClient(create_app("demo", token=""), raise_server_exceptions=False)
    r = c.get("/api/opnet/l2wan/link-types").json()
    assert any(x["name"] == "PPP_DS1" for x in r["link_types"])
    r = c.get("/api/opnet/l2wan/link-types/ATM_OC3").json()
    assert r["label"] == "emulated-technology" and "netem" in r["tc"]
    assert c.get("/api/opnet/l2wan/link-types/Nope").status_code == 400
    assert c.get("/api/opnet/l2wan/ethernet/csma-cd?n_stations=4").json()["source"] == "analytic"
    assert c.get("/api/opnet/l2wan/wlan/dcf?n_stations=3").json()["n_stations"] == 3
    assert c.get("/api/opnet/l2wan/satellite?orbit=LEO").status_code == 200
    assert c.get("/api/opnet/l2wan/satellite?orbit=ZZ").status_code == 400
    assert c.get("/api/opnet/l2wan/mobile-ip").status_code == 200
    assert c.get("/api/opnet/l2wan/manet").json()["source"] == "measured"
