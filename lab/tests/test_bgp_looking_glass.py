"""Unit tests for NetLab BGP Looking Glass and Global AS-Path Visualizer.

Exhaustively verifies:
1. RFC 4271 Best Path Decision Algorithm across all 9 standard tie-breakers.
2. BGP Community handling (well-known: no-export, no-advertise, blackhole; standard).
3. Looking Glass text formatting (show ip bgp, show ip bgp summary, show ip bgp <prefix>).
4. RPKI Route Origin Validation (ROV: Valid, Invalid, NotFound).
5. AS-Path traceroute and graph visualization export (JSON, DOT, Mermaid).
6. Security anomaly detection (Route Leaks and BGP Hijacks).
"""

import pytest

from lab.routing.bgp_looking_glass import (
    ASPathVisualizer,
    AutonomousSystem,
    BGPCommunity,
    BGPLookingGlassEngine,
    BGPNeighbor,
    BGPNeighborState,
    BGPOrigin,
    BGPPathAttribute,
    BGPRoute,
    RPKIStatus,
    RPKIValidator,
    looking_glass_engine,
    select_best_path,
)


@pytest.fixture
def engine():
    """Provides a fresh BGPLookingGlassEngine instance for each test."""
    eng = BGPLookingGlassEngine(local_as=65000, router_id="10.0.0.1")
    return eng


# =====================================================================
# 1. RFC 4271 Best Path Decision Algorithm (9 Tie-Breakers)
# =====================================================================

def test_best_path_single_candidate():
    """Single valid route should immediately win as the only valid path."""
    attr = BGPPathAttribute(as_path=[65001], next_hop="192.168.1.1")
    r1 = BGPRoute("10.0.0.0/24", attr, peer_ip="192.168.1.1", peer_as=65001)

    winner, reasons = select_best_path([r1], local_as=65000)
    assert winner is r1
    assert r1.is_best is True
    assert "Only valid path" in reasons[r1]


def test_best_path_invalid_candidate_ignored():
    """Invalid routes must be filtered out and never selected as best."""
    attr1 = BGPPathAttribute(as_path=[65001], next_hop="192.168.1.1", weight=1000)
    r1 = BGPRoute("10.0.0.0/24", attr1, peer_ip="192.168.1.1", peer_as=65001, is_valid=False)

    attr2 = BGPPathAttribute(as_path=[65002], next_hop="192.168.2.1", weight=0)
    r2 = BGPRoute("10.0.0.0/24", attr2, peer_ip="192.168.2.1", peer_as=65002, is_valid=True)

    winner, reasons = select_best_path([r1, r2], local_as=65000)
    assert winner is r2
    assert r2.is_best is True
    assert "Invalid path" in reasons[r1]


def test_tiebreaker_step1_weight():
    """Step 1: Route with higher Cisco weight wins."""
    r1 = BGPRoute("10.0.0.0/24", BGPPathAttribute(weight=100, as_path=[65001, 65002]), "192.168.1.1", 65001)
    r2 = BGPRoute("10.0.0.0/24", BGPPathAttribute(weight=300, as_path=[65003, 65004, 65005]), "192.168.2.1", 65003)

    winner, reasons = select_best_path([r1, r2], local_as=65000)
    assert winner is r2
    assert r2.is_best is True
    assert "Step 1: Highest Weight" in winner.reason
    assert "Lost at Step 1: Lower Weight" in reasons[r1]


def test_tiebreaker_step2_local_pref():
    """Step 2: Equal weight, route with higher Local Preference wins."""
    r1 = BGPRoute("10.0.0.0/24", BGPPathAttribute(weight=0, local_pref=100, as_path=[65001]), "192.168.1.1", 65001)
    r2 = BGPRoute("10.0.0.0/24", BGPPathAttribute(weight=0, local_pref=200, as_path=[65002, 65003]), "192.168.2.1", 65002)

    winner, reasons = select_best_path([r1, r2], local_as=65000)
    assert winner is r2
    assert r2.is_best is True
    assert "Step 2: Highest Local Preference" in winner.reason
    assert "Lost at Step 2: Lower Local Preference" in reasons[r1]


def test_tiebreaker_step3_locally_originated():
    """Step 3: Equal weight & local_pref, locally originated route preferred over learned route."""
    # Locally originated route
    r_local = BGPRoute(
        "10.0.0.0/24",
        BGPPathAttribute(weight=0, local_pref=100, locally_originated=True, as_path=[]),
        peer_ip="0.0.0.0",
        peer_as=65000,
    )
    # Learned route
    r_learned = BGPRoute(
        "10.0.0.0/24",
        BGPPathAttribute(weight=0, local_pref=100, locally_originated=False, as_path=[65001]),
        peer_ip="192.168.1.1",
        peer_as=65001,
    )

    winner, reasons = select_best_path([r_learned, r_local], local_as=65000)
    assert winner is r_local
    assert r_local.is_best is True
    assert "Step 3: Locally Originated" in winner.reason
    assert "Lost at Step 3" in reasons[r_learned]


def test_tiebreaker_step4_as_path_length_and_prepends():
    """Step 4: Shortest AS-Path length wins (counting prepends by default, option to ignore)."""
    # Path length 1 vs Path length 3
    r_short = BGPRoute("10.0.0.0/24", BGPPathAttribute(as_path=[65001]), "192.168.1.1", 65001)
    r_long = BGPRoute("10.0.0.0/24", BGPPathAttribute(as_path=[65002, 65003, 65004]), "192.168.2.1", 65002)

    winner, reasons = select_best_path([r_long, r_short], local_as=65000)
    assert winner is r_short
    assert "Step 4: Shortest AS-Path length" in winner.reason
    assert "Lost at Step 4: Longer AS-Path length" in reasons[r_long]

    # Prepend test: r_prepended has [65001, 65001, 65001] (len 3), r_normal has [65002, 65003] (len 2)
    r_prepended = BGPRoute("10.0.0.0/24", BGPPathAttribute(as_path=[65001, 65001, 65001]), "192.168.1.1", 65001)
    r_normal = BGPRoute("10.0.0.0/24", BGPPathAttribute(as_path=[65002, 65003]), "192.168.2.1", 65002)

    # By default, prepends count -> r_normal (len 2) beats r_prepended (len 3)
    winner_default, _ = select_best_path([r_prepended, r_normal], local_as=65000, ignore_prepends=False)
    assert winner_default is r_normal

    # If ignore_prepends=True -> r_prepended deduplicated len 1 beats r_normal len 2
    winner_ignored, _ = select_best_path([r_prepended, r_normal], local_as=65000, ignore_prepends=True)
    assert winner_ignored is r_prepended


def test_tiebreaker_step5_origin():
    """Step 5: Lowest Origin code (IGP < EGP < INCOMPLETE)."""
    r_igp = BGPRoute("10.0.0.0/24", BGPPathAttribute(origin=BGPOrigin.IGP, as_path=[65001]), "192.168.1.1", 65001)
    r_egp = BGPRoute("10.0.0.0/24", BGPPathAttribute(origin=BGPOrigin.EGP, as_path=[65002]), "192.168.2.1", 65002)
    r_inc = BGPRoute("10.0.0.0/24", BGPPathAttribute(origin=BGPOrigin.INCOMPLETE, as_path=[65003]), "192.168.3.1", 65003)

    winner, reasons = select_best_path([r_egp, r_inc, r_igp], local_as=65000)
    assert winner is r_igp
    assert "Step 5: Lowest Origin code (IGP)" in winner.reason
    assert "Lost at Step 5: Higher Origin code (EGP > IGP)" in reasons[r_egp]
    assert "Lost at Step 5: Higher Origin code (INCOMPLETE > IGP)" in reasons[r_inc]


def test_tiebreaker_step6_med_same_as():
    """Step 6: Lowest MED when comparing paths from the same neighbor AS."""
    # Both paths come from neighbor AS 65001
    r_med10 = BGPRoute("10.0.0.0/24", BGPPathAttribute(med=10, as_path=[65001]), "192.168.1.1", 65001)
    r_med50 = BGPRoute("10.0.0.0/24", BGPPathAttribute(med=50, as_path=[65001]), "192.168.1.2", 65001)

    winner, reasons = select_best_path([r_med50, r_med10], local_as=65000)
    assert winner is r_med10
    assert "Step 6: Lowest MED (10)" in winner.reason
    assert "Lost at Step 6: Higher MED" in reasons[r_med50]


def test_tiebreaker_step6_med_different_as_and_always_compare():
    """Step 6: MED comparison across different ASes behavior."""
    # Paths from different ASes: AS 65001 (MED 50) and AS 65002 (MED 10)
    r_as1 = BGPRoute("10.0.0.0/24", BGPPathAttribute(med=50, as_path=[65001]), "192.168.1.1", 65001)
    r_as2 = BGPRoute("10.0.0.0/24", BGPPathAttribute(med=10, as_path=[65002]), "192.168.2.1", 65002)

    # By default, RFC 4271 does not compare MED between different ASes -> ties MED, proceeds to router-id
    # r_as1 has lower router-id/peer_ip "192.168.1.1" vs "192.168.2.1", so r_as1 wins at Step 9
    res_default = select_best_path([r_as1, r_as2], local_as=65000, always_compare_med=False)
    assert res_default.winner is r_as1
    assert "Step 9" in res_default.decision_step

    # With always_compare_med=True -> r_as2 with MED 10 wins at Step 6
    res_always = select_best_path([r_as1, r_as2], local_as=65000, always_compare_med=True)
    assert res_always.winner is r_as2
    assert "Step 6: MED" in res_always.decision_step


def test_tiebreaker_step7_ebgp_vs_ibgp():
    """Step 7: eBGP path is preferred over iBGP path."""
    # eBGP route from AS 65001
    r_ebgp = BGPRoute("10.0.0.0/24", BGPPathAttribute(as_path=[65001]), "192.168.1.1", 65001)
    # iBGP route from AS 65000
    r_ibgp = BGPRoute("10.0.0.0/24", BGPPathAttribute(as_path=[65001]), "10.0.0.2", 65000)

    winner, reasons = select_best_path([r_ibgp, r_ebgp], local_as=65000)
    assert winner is r_ebgp
    assert "Step 7: eBGP preferred over iBGP" in winner.reason
    assert "Lost at Step 7" in reasons[r_ibgp]


def test_tiebreaker_step8_igp_metric():
    """Step 8: Lowest IGP metric to next hop wins."""
    r_metric10 = BGPRoute("10.0.0.0/24", BGPPathAttribute(igp_metric=10, as_path=[65001]), "192.168.1.1", 65001)
    r_metric40 = BGPRoute("10.0.0.0/24", BGPPathAttribute(igp_metric=40, as_path=[65001]), "192.168.1.2", 65001)

    winner, reasons = select_best_path([r_metric40, r_metric10], local_as=65000)
    assert winner is r_metric10
    assert "Step 8: Lowest IGP metric" in winner.reason
    assert "Lost at Step 8: Higher IGP metric" in reasons[r_metric40]


def test_tiebreaker_step9_router_id_and_peer_ip():
    """Step 9: Lowest BGP Router-ID / Peer IP wins."""
    # Router-ID via peer_router_id
    r1 = BGPRoute("10.0.0.0/24", BGPPathAttribute(as_path=[65001]), "192.168.1.10", 65001, peer_router_id="1.1.1.1")
    r2 = BGPRoute("10.0.0.0/24", BGPPathAttribute(as_path=[65001]), "192.168.1.20", 65001, peer_router_id="2.2.2.2")

    winner, reasons = select_best_path([r2, r1], local_as=65000)
    assert winner is r1
    assert "Step 9: Lowest Router-ID/Peer IP (1.1.1.1)" in winner.reason
    assert "Lost at Step 9" in reasons[r2]

    # Originator ID takes precedence over router ID
    r3 = BGPRoute(
        "10.0.0.0/24",
        BGPPathAttribute(as_path=[65001], originator_id="0.0.0.1"),
        "192.168.1.30",
        65001,
        peer_router_id="9.9.9.9",
    )
    winner_orig, _ = select_best_path([r1, r3], local_as=65000)
    assert winner_orig is r3


# =====================================================================
# 2. BGP Communities (Well-Known and Custom)
# =====================================================================

def test_bgp_community_constants():
    """Verify standard and well-known BGP community representations."""
    assert BGPCommunity.NO_EXPORT == "no-export"
    assert BGPCommunity.NO_ADVERTISE == "no-advertise"
    assert BGPCommunity.BLACKHOLE == "blackhole"
    assert BGPCommunity.is_no_export("no-export")
    assert BGPCommunity.is_no_export("65535:65281")
    assert BGPCommunity.is_no_advertise("no-advertise")
    assert BGPCommunity.is_blackhole("blackhole")
    assert BGPCommunity.is_blackhole("65535:666")


def test_community_no_export_filtering(engine):
    """Routes with 'no-export' must not be advertised to eBGP peers, but can be advertised to iBGP."""
    # Register an eBGP neighbor and an iBGP neighbor
    n_ebgp = BGPNeighbor("192.168.1.2", peer_as=65001, local_as=65000, peering_type="ebgp")
    n_ibgp = BGPNeighbor("10.0.0.2", peer_as=65000, local_as=65000, peering_type="ibgp")
    engine.add_neighbor(n_ebgp)
    engine.add_neighbor(n_ibgp)

    # Route with NO_EXPORT community
    r_no_export = BGPRoute(
        prefix="172.16.0.0/24",
        attributes=BGPPathAttribute(
            as_path=[65002],
            communities=[BGPCommunity.NO_EXPORT, "65000:100"],
            locally_originated=True,
        ),
        peer_ip="0.0.0.0",
        peer_as=65000,
    )
    engine.add_route(r_no_export)

    # Advertised to eBGP: should be filtered out
    adv_ebgp = engine.query_neighbor_routes("192.168.1.2", direction="advertised")
    assert len(adv_ebgp) == 0

    # Advertised to iBGP: should be permitted
    adv_ibgp = engine.query_neighbor_routes("10.0.0.2", direction="advertised")
    assert len(adv_ibgp) == 1
    assert adv_ibgp[0].prefix == "172.16.0.0/24"


def test_community_no_advertise_filtering(engine):
    """Routes with 'no-advertise' must never be advertised to any peer."""
    n_ebgp = BGPNeighbor("192.168.1.2", peer_as=65001, local_as=65000, peering_type="ebgp")
    n_ibgp = BGPNeighbor("10.0.0.2", peer_as=65000, local_as=65000, peering_type="ibgp")
    engine.add_neighbor(n_ebgp)
    engine.add_neighbor(n_ibgp)

    r_no_adv = BGPRoute(
        prefix="172.17.0.0/24",
        attributes=BGPPathAttribute(
            as_path=[],
            communities=[BGPCommunity.NO_ADVERTISE],
            locally_originated=True,
        ),
        peer_ip="0.0.0.0",
        peer_as=65000,
    )
    engine.add_route(r_no_adv)

    assert len(engine.query_neighbor_routes("192.168.1.2", direction="advertised")) == 0
    assert len(engine.query_neighbor_routes("10.0.0.2", direction="advertised")) == 0


def test_community_custom_strings(engine):
    """Custom standard communities are stored, queried, and displayed."""
    r = BGPRoute(
        prefix="192.168.100.0/24",
        attributes=BGPPathAttribute(
            as_path=[65001],
            communities=["65000:100", "65000:200", "blackhole"],
        ),
        peer_ip="192.168.1.2",
        peer_as=65001,
    )
    engine.add_route(r)

    details = engine.query_route("192.168.100.0/24")
    assert "Community: 65000:100, 65000:200, blackhole" in details


# =====================================================================
# 3. Looking Glass Query Engine & Output Formatting
# =====================================================================

def test_query_summary_formatting(engine):
    """Test 'show ip bgp summary' output format and AS filtering."""
    n1 = BGPNeighbor("192.168.1.2", peer_as=65001, local_as=65000, uptime_sec=3665, state="ESTABLISHED")
    n2 = BGPNeighbor("192.168.2.2", peer_as=65002, local_as=65000, uptime_sec=120, state="ACTIVE")
    engine.add_neighbor(n1)
    engine.add_neighbor(n2)

    # Route received on n1
    engine.add_route(BGPRoute("10.1.0.0/24", BGPPathAttribute(as_path=[65001]), "192.168.1.2", 65001))

    summary = engine.query_summary()
    assert "BGP router identifier 10.0.0.1, local AS number 65000" in summary
    assert "Neighbor        V  AS       MsgRcvd" in summary
    assert "192.168.1.2     4  65001" in summary
    assert "01:01:05" in summary  # 3665 sec
    assert "192.168.2.2     4  65002" in summary
    assert "ACTIVE" in summary

    # Test as_filter
    filt_summary = engine.query_summary(as_filter=65001)
    assert "192.168.1.2" in filt_summary
    assert "192.168.2.2" not in filt_summary


def test_query_table_formatting(engine):
    """Test 'show ip bgp' full routing table format and filter."""
    r1 = BGPRoute("10.0.1.0/24", BGPPathAttribute(as_path=[65001], next_hop="192.168.1.2", origin=BGPOrigin.IGP), "192.168.1.2", 65001)
    r2 = BGPRoute("10.0.2.0/24", BGPPathAttribute(as_path=[65002, 65003], next_hop="192.168.2.2", origin=BGPOrigin.INCOMPLETE), "192.168.2.2", 65002)
    engine.add_route(r1)
    engine.add_route(r2)

    table = engine.query_table()
    assert "Status codes: s suppressed, d damped, h history, * valid, > best" in table
    assert "Origin codes: i - IGP, e - EGP, ? - INCOMPLETE" in table
    assert "*> 10.0.1.0/24      192.168.1.2" in table
    assert "65001 i" in table
    assert "*> 10.0.2.0/24      192.168.2.2" in table
    assert "65002 65003 ?" in table

    # Test filtering by prefix
    filtered = engine.query_table(filter_str="10.0.1.0")
    assert "10.0.1.0/24" in filtered
    assert "10.0.2.0/24" not in filtered


def test_query_route_detail_formatting(engine):
    """Test 'show ip bgp <prefix>' with candidate paths and decision explanation."""
    r1 = BGPRoute(
        "192.0.2.0/24",
        BGPPathAttribute(as_path=[65001], next_hop="192.168.1.2", weight=100, communities=["65000:10"]),
        "192.168.1.2",
        65001,
    )
    r2 = BGPRoute(
        "192.0.2.0/24",
        BGPPathAttribute(as_path=[65002], next_hop="192.168.2.2", weight=0),
        "192.168.2.2",
        65002,
    )
    engine.add_route(r1)
    engine.add_route(r2)

    detail = engine.query_route("192.0.2.0/24")
    assert "BGP routing table entry for 192.0.2.0/24" in detail
    assert "Paths: (2 available, best #1)" in detail
    assert "*> (Best)" in detail
    assert "AS-Path: 65001" in detail
    assert "Community: 65000:10" in detail
    assert "Step 1: Highest Weight" in detail
    assert "Lost at Step 1: Lower Weight" in detail

    # Unknown prefix
    unknown = engine.query_route("198.51.100.0/24")
    assert "% Network not in table" in unknown


def test_query_neighbor_received_routes(engine):
    """Test querying routes received from a specific neighbor IP."""
    r1 = BGPRoute("10.1.0.0/24", BGPPathAttribute(as_path=[65001]), "192.168.1.2", 65001)
    r2 = BGPRoute("10.2.0.0/24", BGPPathAttribute(as_path=[65001]), "192.168.1.2", 65001)
    r3 = BGPRoute("10.3.0.0/24", BGPPathAttribute(as_path=[65002]), "192.168.2.2", 65002)
    engine.add_route(r1)
    engine.add_route(r2)
    engine.add_route(r3)

    rcvd_1 = engine.query_neighbor_routes("192.168.1.2", direction="received")
    assert len(rcvd_1) == 2
    assert {r.prefix for r in rcvd_1} == {"10.1.0.0/24", "10.2.0.0/24"}


# =====================================================================
# 4. RPKI Route Origin Validation (ROV)
# =====================================================================

def test_rpki_rov_validation_states():
    """Test RFC 6811 RPKI ROV logic: VALID, INVALID, NOT_FOUND."""
    validator = RPKIValidator()

    # Configure ROAs
    # ROA 1: 192.0.2.0/24 authorized origin AS 65001, max-len 24
    validator.add_roa("192.0.2.0/24", asn=65001, max_len=24)
    # ROA 2: 10.0.0.0/16 authorized origin AS 65002, max-len 22
    validator.add_roa("10.0.0.0/16", asn=65002, max_len=22)

    # 1. VALID: Prefix & origin AS match and prefixlen <= max_len
    assert validator.validate_origin("192.0.2.0/24", 65001) == RPKIStatus.VALID
    assert validator.validate_origin("10.0.0.0/20", 65002) == RPKIStatus.VALID

    # 2. INVALID (ASN Mismatch): Covering ROA exists, but origin AS is different
    assert validator.validate_origin("192.0.2.0/24", 65099) == RPKIStatus.INVALID
    assert validator.validate_origin("10.0.0.0/20", 65001) == RPKIStatus.INVALID

    # 3. INVALID (Max-Length Exceeded): Covering ROA exists and ASN matches, but prefix length > max_len
    # 10.0.0.0/24 has prefixlen 24 > max_len 22
    assert validator.validate_origin("10.0.0.0/24", 65002) == RPKIStatus.INVALID

    # 4. NOT_FOUND: No covering ROA exists
    assert validator.validate_origin("198.51.100.0/24", 65001) == RPKIStatus.NOT_FOUND
    assert validator.validate_origin("172.16.0.0/12", 65002) == RPKIStatus.NOT_FOUND


def test_rpki_integration_in_engine(engine):
    """Engine should automatically mark routes with RPKI validation status."""
    engine.add_roa("203.0.113.0/24", asn=65100, max_len=24)

    # Valid route
    r_valid = BGPRoute("203.0.113.0/24", BGPPathAttribute(as_path=[65001, 65100]), "192.168.1.2", 65001)
    engine.add_route(r_valid)
    assert r_valid.rpki_status == RPKIStatus.VALID

    # Hijacked / Invalid route
    r_invalid = BGPRoute("203.0.113.0/24", BGPPathAttribute(as_path=[65001, 65999]), "192.168.1.3", 65001)
    engine.add_route(r_invalid)
    assert r_invalid.rpki_status == RPKIStatus.INVALID

    # Unknown route
    r_unknown = BGPRoute("1.1.1.0/24", BGPPathAttribute(as_path=[13335]), "192.168.1.4", 13335)
    engine.add_route(r_unknown)
    assert r_unknown.rpki_status == RPKIStatus.NOT_FOUND


# =====================================================================
# 5. AS-Path Traceroute & Visualizer Graph Export
# =====================================================================

def test_traceroute_as(engine):
    """Test simulated AS traceroute mapping hops to AS details."""
    engine.load_sample_internet_topology()

    # Route to Cloudflare DNS via Transit AS 3356
    r = BGPRoute(
        "1.1.1.0/24",
        BGPPathAttribute(as_path=[3356, 13335], next_hop="192.0.2.1"),
        peer_ip="192.0.2.1",
        peer_as=3356,
    )
    engine.add_route(r)

    trace = engine.traceroute_as(src_as=65000, dst_ip="1.1.1.1")
    assert trace["reachable"] is True
    assert trace["prefix"] == "1.1.1.0/24"
    assert len(trace["hops"]) == 3

    # Check hops
    assert trace["hops"][0]["asn"] == 65000
    assert trace["hops"][1]["asn"] == 3356
    assert trace["hops"][1]["as_name"] == "Lumen / Level 3"
    assert trace["hops"][2]["asn"] == 13335
    assert trace["hops"][2]["as_name"] == "Cloudflare Inc."
    assert "traceroute to 1.1.1.1" in trace["output"]


def test_traceroute_unreachable(engine):
    """Unreachable destination IP returns reachable=False."""
    trace = engine.traceroute_as(src_as=65000, dst_ip="8.8.8.8")
    assert trace["reachable"] is False
    assert trace["prefix"] is None
    assert "Destination unreachable" in trace["output"]


def test_visualizer_graph_exports(engine):
    """Test JSON, DOT, and Mermaid topology graph exports with active path highlighting."""
    engine.load_sample_internet_topology()
    r = BGPRoute(
        "8.8.8.0/24",
        BGPPathAttribute(as_path=[3356, 15169], next_hop="192.0.2.1"),
        peer_ip="192.0.2.1",
        peer_as=3356,
    )
    engine.add_route(r)

    vis = engine.visualizer

    # 1. JSON Export
    g_json = vis.export_graph_json(highlight_prefix="8.8.8.0/24")
    assert "nodes" in g_json
    assert "edges" in g_json
    assert g_json["highlighted_prefix"] == "8.8.8.0/24"
    # AS 3356 and AS 15169 should have active=True
    node_3356 = next(n for n in g_json["nodes"] if n["asn"] == 3356)
    assert node_3356["active"] is True

    # 2. DOT Export
    dot_str = vis.export_dot(highlight_prefix="8.8.8.0/24")
    assert "digraph AS_Topology {" in dot_str
    assert '"AS3356"' in dot_str
    assert "fillcolor=" in dot_str

    # 3. Mermaid Export
    mermaid_str = vis.export_mermaid(highlight_prefix="8.8.8.0/24")
    assert "flowchart LR" in mermaid_str
    assert 'AS15169["AS15169: Google LLC"]' in mermaid_str
    assert "==>|Active Path|" in mermaid_str


# =====================================================================
# 6. BGP Security Anomaly Detection (Hijacks & Route Leaks)
# =====================================================================

def test_detect_bgp_hijack(engine):
    """Detects RPKI Invalid origin hijack and MOAS conflict."""
    engine.add_roa("198.51.100.0/24", asn=65002, max_len=24)

    # Legitimate announcement from AS 65002
    r_legit = BGPRoute("198.51.100.0/24", BGPPathAttribute(as_path=[65002]), "192.168.1.2", 65002)
    # Rogue announcement from AS 65666
    r_rogue = BGPRoute("198.51.100.0/24", BGPPathAttribute(as_path=[65666]), "192.168.2.2", 65666)
    engine.add_route(r_legit)
    engine.add_route(r_rogue)

    hijacks = engine.visualizer.detect_hijacks()
    assert len(hijacks) > 0

    types = [h["type"] for h in hijacks]
    assert "RPKI_INVALID_HIJACK" in types
    assert "MOAS_CONFLICT" in types
    assert "ORIGIN_HIJACK" in types


def test_detect_route_leak_valley_free(engine):
    """Detects RFC 7908 Valley-Free violation (stub providing transit between Tier 1/2 ASes)."""
    engine.load_sample_internet_topology()

    # Route where stub AS 65001 is acting as transit between Tier 1 AS 7018 and Tier 1 AS 3356
    leaked_route = BGPRoute(
        "12.1.0.0/16",
        BGPPathAttribute(as_path=[7018, 65001, 3356], next_hop="192.0.2.1"),
        peer_ip="192.0.2.1",
        peer_as=7018,
    )
    engine.add_route(leaked_route)

    leaks = engine.visualizer.detect_route_leaks()
    assert len(leaks) >= 1
    assert leaks[0]["type"] == "VALLEY_FREE_LEAK"
    assert leaks[0]["leaking_as"] == 65001
    assert "RFC 7908 Route Leak: Stub/Customer AS65001 is acting as transit" in leaks[0]["description"]


def test_detect_excessive_as_prepend_leak(engine):
    """Detects suspicious excessive AS prepending (> 6 duplicate ASes in path)."""
    prepended_path = [7018] + [65001] * 8 + [65002]
    r = BGPRoute(
        "10.99.0.0/24",
        BGPPathAttribute(as_path=prepended_path, next_hop="192.0.2.1"),
        peer_ip="192.0.2.1",
        peer_as=7018,
    )
    engine.add_route(r)

    leaks = engine.visualizer.detect_route_leaks()
    prepend_leaks = [l for l in leaks if l["type"] == "EXCESSIVE_PREPEND_LEAK"]
    assert len(prepend_leaks) == 1
    assert prepend_leaks[0]["offending_as"] == 65001


# =====================================================================
# 7. Engine Management & Global Singleton
# =====================================================================

def test_engine_route_removal_and_recompute(engine):
    """Removing a route triggers re-computation of the best path."""
    r1 = BGPRoute("10.0.0.0/24", BGPPathAttribute(as_path=[65001], weight=200), "192.168.1.1", 65001)
    r2 = BGPRoute("10.0.0.0/24", BGPPathAttribute(as_path=[65002], weight=100), "192.168.2.1", 65002)
    engine.add_route(r1)
    engine.add_route(r2)

    assert r1.is_best is True
    assert r2.is_best is False

    # Remove r1
    removed = engine.remove_route("10.0.0.0/24", "192.168.1.1")
    assert removed is True
    # Now r2 becomes the best route
    assert r2.is_best is True
    assert "Only valid path" in r2.reason


def test_global_singleton():
    """Verify global looking_glass_engine instance availability."""
    assert isinstance(looking_glass_engine, BGPLookingGlassEngine)
    assert looking_glass_engine.local_as == 65000


def test_neighbor_peering_type_auto_detection():
    """Verify BGPNeighbor automatically detects ibgp vs ebgp and default timers."""
    n_ebgp = BGPNeighbor(peer_ip="192.168.1.1", peer_as=65001, local_as=65000)
    assert n_ebgp.peering_type == "ebgp"
    assert n_ebgp.hold_time == 180
    assert n_ebgp.keepalive == 60
    assert n_ebgp.state == "ESTABLISHED"

    n_ibgp = BGPNeighbor(peer_ip="10.0.0.2", peer_as=65000, local_as=65000)
    assert n_ibgp.peering_type == "ibgp"


def test_as_loop_prevention_in_advertisement(engine):
    """BGP AS-Path loop prevention: routes must not be advertised to a neighbor whose ASN is in AS-Path."""
    n_ebgp = BGPNeighbor("192.168.1.2", peer_as=65001, local_as=65000, peering_type="ebgp")
    engine.add_neighbor(n_ebgp)

    # Route that already traversed AS 65001
    r_loop = BGPRoute("10.0.0.0/24", BGPPathAttribute(as_path=[65002, 65001, 65003]), "192.168.2.2", 65002)
    engine.add_route(r_loop)

    advertised = engine.query_neighbor_routes("192.168.1.2", direction="advertised")
    assert len(advertised) == 0


def test_ibgp_split_horizon(engine):
    """iBGP split horizon: iBGP learned routes are not re-advertised to other iBGP peers."""
    n_ibgp1 = BGPNeighbor("10.0.0.2", peer_as=65000, local_as=65000, peering_type="ibgp")
    n_ibgp2 = BGPNeighbor("10.0.0.3", peer_as=65000, local_as=65000, peering_type="ibgp")
    engine.add_neighbor(n_ibgp1)
    engine.add_neighbor(n_ibgp2)

    # Route learned from iBGP peer n_ibgp1
    r_ibgp = BGPRoute("172.20.0.0/24", BGPPathAttribute(as_path=[65099]), "10.0.0.2", 65000)
    engine.add_route(r_ibgp)

    # Attempting to advertise to n_ibgp2 should be blocked by split-horizon
    adv = engine.query_neighbor_routes("10.0.0.3", direction="advertised")
    assert len(adv) == 0


def test_all_candidates_invalid():
    """When all candidate routes are invalid, best-path algorithm returns None."""
    r1 = BGPRoute("10.0.0.0/24", BGPPathAttribute(as_path=[65001]), "192.168.1.1", 65001, is_valid=False)
    r2 = BGPRoute("10.0.0.0/24", BGPPathAttribute(as_path=[65002]), "192.168.1.2", 65002, is_valid=False)

    winner, reasons = select_best_path([r1, r2], local_as=65000)
    assert winner is None
    assert "No valid candidates" in reasons[r1] or "Invalid path" in reasons[r1]


def test_autonomous_system_data_structure():
    """Verify AutonomousSystem model fields and properties."""
    as_obj = AutonomousSystem(
        asn=13335,
        name="Cloudflare Inc.",
        tier="tier2",
        country="US",
        prefixes=["1.1.1.0/24"],
        neighbors=[3356, 1299],
    )
    assert as_obj.asn == 13335
    assert as_obj.name == "Cloudflare Inc."
    assert as_obj.tier == "tier2"
    assert as_obj.country == "US"
    assert as_obj.prefixes == ["1.1.1.0/24"]
    assert as_obj.neighbors == [3356, 1299]


def test_engine_reset(engine):
    """Engine reset() clears all state."""
    engine.add_neighbor(BGPNeighbor("192.168.1.1", 65001, 65000))
    engine.add_route(BGPRoute("10.0.0.0/24", BGPPathAttribute(), "192.168.1.1", 65001))
    engine.add_roa("10.0.0.0/24", 65001)

    assert len(engine.neighbors) == 1
    assert len(engine.rib) == 1
    assert len(engine.rpki_validator.roas) == 1

    engine.reset()
    assert len(engine.neighbors) == 0
    assert len(engine.rib) == 0
    assert len(engine.rpki_validator.roas) == 0

