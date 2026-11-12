"""Exhaustive Unit Tests for Segment Routing (SR-MPLS & SRv6) Engine.

Covers:
1. SRv6Header RFC 8754 binary encoding, decoding, TLVs, and validation.
2. SRv6SID 128-bit IPv6 address allocation, behaviors (End, End.X, End.T, End.DT4, etc.).
3. SR-MPLS SegmentRoutingGlobalBlock (SRGB) range allocation and bounds checks.
4. SRMPLSSegment Prefix-SID, Adjacency-SID, and Binding-SID attributes and algorithms.
5. TI-LFA (RFC 7490/7916) sub-50ms FRR backup calculation:
   - Primary and post-convergence shortest path SPF.
   - P-Space and Q-Space calculation.
   - Direct LFA, PQ-node intersection, and disjoint P/Q resolution.
   - Generation of repair SID stack ([Prefix-SID(P), Adj-SID(P->Q)] / SRv6 repair SIDs).
6. SR-TE Policy management and multi-constraint path solving (IGP, latency, TE avoidance).
7. Data-plane packet forwarding simulation for SR-MPLS (Push, Swap, Pop, PHP, FRR).
8. Data-plane packet forwarding simulation for SRv6 (SRH dec, End, End.X, Decap, FRR).
9. JSON serialization and deserialization roundtrip.
"""

import json
import pytest
from lab.routing.segment_routing import (
    CandidatePath,
    SegmentRoutingEngine,
    SegmentRoutingGlobalBlock,
    SRLink,
    SRMPLSSegment,
    SRMPLSSegmentType,
    SRNode,
    SRPolicy,
    SRv6Behavior,
    SRv6Header,
    SRv6SID,
    TILFACalculator,
    TILFAResult,
)


# ============================================================================
# 1. SRv6 Header Tests (RFC 8754)
# ============================================================================

class TestSRv6Header:
    """Tests for RFC 8754 IPv6 Segment Routing Header binary encode and decode."""

    def test_srh_encode_decode_roundtrip(self):
        """Verify binary encoding and decoding roundtrip with multiple segments."""
        segments = ["fc00:0:3::1", "fc00:0:2::1", "fc00:0:1::1"]
        srh = SRv6Header(
            next_header=41,
            routing_type=4,
            segments_left=2,
            last_entry=2,
            flags=0,
            tag=0x1234,
            segment_list=segments,
        )

        raw = srh.encode()
        # 8 bytes base header + 3 * 16 bytes = 56 bytes
        assert len(raw) == 56

        decoded = SRv6Header.decode(raw)
        assert decoded.next_header == 41
        assert decoded.routing_type == 4
        assert decoded.hdr_ext_len == 6  # 3 * 2 units of 8 octets
        assert decoded.segments_left == 2
        assert decoded.last_entry == 2
        assert decoded.flags == 0
        assert decoded.tag == 0x1234
        assert len(decoded.segment_list) == 3
        assert decoded.segment_list[0] == "fc00:0:3::1"
        assert decoded.segment_list[1] == "fc00:0:2::1"
        assert decoded.segment_list[2] == "fc00:0:1::1"

    def test_srh_single_segment(self):
        """Verify SRH with single destination segment."""
        srh = SRv6Header(segment_list=["2001:db8::100"])
        raw = srh.encode()
        assert len(raw) == 24  # 8 bytes header + 16 bytes IPv6
        decoded = SRv6Header.decode(raw)
        assert decoded.last_entry == 0
        assert decoded.segments_left == 0
        assert decoded.hdr_ext_len == 2
        assert decoded.segment_list == ["2001:db8::100"]
        assert decoded.active_segment == "2001:db8::100"

    def test_srh_active_segment_and_advance(self):
        """Verify active segment retrieval and segment decrement."""
        segments = ["fc00:0:3::1", "fc00:0:2::1", "fc00:0:1::1"]
        srh = SRv6Header(segment_list=segments)
        assert srh.segments_left == 2
        assert srh.active_segment == "fc00:0:1::1"

        new_seg = srh.advance_segment()
        assert srh.segments_left == 1
        assert new_seg == "fc00:0:2::1"
        assert srh.active_segment == "fc00:0:2::1"

        new_seg = srh.advance_segment()
        assert srh.segments_left == 0
        assert new_seg == "fc00:0:3::1"
        assert srh.active_segment == "fc00:0:3::1"

        # Advance beyond 0 stays at 0
        srh.advance_segment()
        assert srh.segments_left == 0

    def test_srh_invalid_decoding(self):
        """Verify error handling on truncated or invalid headers."""
        # Too short (< 8 bytes)
        with pytest.raises(ValueError, match="too short"):
            SRv6Header.decode(b"\x00" * 7)

        # Invalid routing type (!= 4)
        bad_type_bytes = b"\x29\x02\x03\x00\x00\x00\x00\x00" + (b"\x00" * 16)
        with pytest.raises(ValueError, match="Invalid Routing Type"):
            SRv6Header.decode(bad_type_bytes)

        # Truncated segment list
        truncated_bytes = b"\x29\x02\x04\x00\x00\x00\x00\x00" + (b"\x00" * 8)
        with pytest.raises(ValueError, match="Truncated SRH data"):
            SRv6Header.decode(truncated_bytes)

    def test_srh_serialization(self):
        """Verify dictionary conversion."""
        srh = SRv6Header(segment_list=["fc00:0:1::1", "fc00:0:2::1"])
        d = srh.to_dict()
        assert d["routing_type"] == 4
        assert len(d["segment_list"]) == 2
        restored = SRv6Header.from_dict(d)
        assert restored.segment_list == srh.segment_list


# ============================================================================
# 2. SRv6 SID and Behavior Tests (RFC 8986)
# ============================================================================

class TestSRv6SID:
    """Tests for 128-bit IPv6 SRv6SID and endpoint behaviors."""

    def test_srv6_behavior_enum_coverage(self):
        """Verify all 8 RFC 8986 behaviors are defined and parseable."""
        expected_behaviors = [
            SRv6Behavior.END,
            SRv6Behavior.END_X,
            SRv6Behavior.END_T,
            SRv6Behavior.END_DX2,
            SRv6Behavior.END_DX4,
            SRv6Behavior.END_DX6,
            SRv6Behavior.END_DT4,
            SRv6Behavior.END_DT6,
        ]
        assert len(expected_behaviors) == 8

        # Test case-insensitive and string matching
        assert SRv6Behavior.from_str("End") == SRv6Behavior.END
        assert SRv6Behavior.from_str("END") == SRv6Behavior.END
        assert SRv6Behavior.from_str("End.X") == SRv6Behavior.END_X
        assert SRv6Behavior.from_str("END_X") == SRv6Behavior.END_X
        assert SRv6Behavior.from_str("End.DT4") == SRv6Behavior.END_DT4
        assert SRv6Behavior.from_str("end_dt6") == SRv6Behavior.END_DT6

        with pytest.raises(ValueError):
            SRv6Behavior.from_str("UNKNOWN_BEHAVIOR")

    def test_srv6_sid_creation_and_address(self):
        """Verify SRv6SID address synthesis and formatting."""
        sid1 = SRv6SID(locator="fc00:0:1::/64", function=SRv6Behavior.END, node="R1")
        assert sid1.behavior == SRv6Behavior.END
        assert sid1.node == "R1"
        assert sid1.address == "fc00:0:1::1"
        assert sid1.formatted_string == "fc00:0:1::1"
        assert str(sid1) == "fc00:0:1::1"

        # Explicit address override
        sid2 = SRv6SID(locator="fc00:0:2::/64", address="fc00:0:2::cafe", node="R2")
        assert sid2.address == "fc00:0:2::cafe"

        # End.X SID with neighbor reference
        sid_x = SRv6SID(
            locator="fc00:0:1::/64",
            function=SRv6Behavior.END_X,
            node="R1",
            neighbor="R2",
            interface="eth1",
        )
        assert sid_x.behavior == SRv6Behavior.END_X
        assert "fc00:0:1:e2::" in sid_x.address or "fc00:0:1:e" in sid_x.address

    def test_srv6_sid_equality_and_hash(self):
        """Verify equality by address and set membership."""
        sid_a = SRv6SID(locator="fc00::", address="fc00:0:1::1")
        sid_b = SRv6SID(locator="fc00::", address="fc00:0:1::0001")
        assert sid_a == sid_b
        assert sid_a == "fc00:0:1::1"
        assert hash(sid_a) == hash(sid_b)

        s = {sid_a}
        assert sid_b in s
        assert int(sid_a) > 0

    def test_srv6_sid_dict_roundtrip(self):
        """Verify dictionary export and import."""
        sid = SRv6SID(
            locator="fc00:0:3::/64",
            function=SRv6Behavior.END_DT4,
            node="R3",
            table_id="VRF-RED",
        )
        data = sid.to_dict()
        assert data["behavior"] == "End.DT4"
        assert data["table_id"] == "VRF-RED"

        restored = SRv6SID.from_dict(data)
        assert restored.behavior == SRv6Behavior.END_DT4
        assert restored.table_id == "VRF-RED"
        assert restored.address == sid.address


# ============================================================================
# 3. SR-MPLS Data Structures Tests
# ============================================================================

class TestSRMPLSStructures:
    """Tests for SRGB and SRMPLSSegment."""

    def test_srgb_default_range(self):
        """Verify default SRGB start_label=16000, end_label=23999, size=8000."""
        srgb = SegmentRoutingGlobalBlock()
        assert srgb.start_label == 16000
        assert srgb.end_label == 23999
        assert srgb.size == 8000

        # Allocation
        assert srgb.allocate(0) == 16000
        assert srgb.allocate(1) == 16001
        assert srgb.allocate(7999) == 23999

        # Reverse lookup
        assert srgb.get_index(16001) == 1
        assert srgb.get_index(23999) == 7999

        # Containment
        assert srgb.contains(16000)
        assert srgb.contains(23999)
        assert not srgb.contains(15999)
        assert not srgb.contains(24000)

    def test_srgb_bounds_exceptions(self):
        """Verify exception handling on invalid index or label."""
        srgb = SegmentRoutingGlobalBlock()
        with pytest.raises(IndexError):
            srgb.allocate(-1)
        with pytest.raises(IndexError):
            srgb.allocate(8000)

        with pytest.raises(ValueError):
            srgb.get_index(15000)

        # Invalid bounds in constructor
        with pytest.raises(ValueError):
            SegmentRoutingGlobalBlock(start_label=20000, end_label=19000)

    def test_srmpls_segment_types(self):
        """Verify Prefix-SID, Adj-SID, and Binding-SID segment objects."""
        psid = SRMPLSSegment(
            segment_type=SRMPLSSegmentType.PREFIX_SID,
            label=16001,
            algorithm=0,
            node="R1",
            prefix="10.0.0.1/32",
        )
        assert psid.segment_type == SRMPLSSegmentType.PREFIX_SID
        assert psid.label == 16001
        assert psid.algorithm == 0
        assert psid == 16001

        # Strict SPF algorithm 1
        strict_psid = SRMPLSSegment(
            segment_type="PREFIX_SID",
            label=16101,
            algorithm=1,
            node="R1",
        )
        assert strict_psid.algorithm == 1

        # Adjacency-SID
        adj_sid = SRMPLSSegment(
            segment_type=SRMPLSSegmentType.ADJACENCY_SID,
            label=24001,
            node="R1",
            neighbor="R2",
            interface="eth1",
        )
        assert adj_sid.neighbor == "R2"
        assert adj_sid.interface == "eth1"

        # Binding-SID
        bsid = SRMPLSSegment(
            segment_type=SRMPLSSegmentType.BINDING_SID,
            label=30001,
            node="R1",
        )
        assert bsid.segment_type == SRMPLSSegmentType.BINDING_SID

    def test_srmpls_dict_roundtrip(self):
        """Verify serialization of SRMPLSSegment and SRGB."""
        srgb = SegmentRoutingGlobalBlock(start_label=17000, end_label=19999)
        d = srgb.to_dict()
        assert d["size"] == 3000
        restored_srgb = SegmentRoutingGlobalBlock.from_dict(d)
        assert restored_srgb.size == 3000

        seg = SRMPLSSegment(segment_type="ADJACENCY_SID", label=24005, node="R2", neighbor="R3")
        seg_d = seg.to_dict()
        restored_seg = SRMPLSSegment.from_dict(seg_d)
        assert restored_seg.label == 24005
        assert restored_seg.neighbor == "R3"


# ============================================================================
# 4. TI-LFA Calculator Tests (RFC 7490, RFC 7916)
# ============================================================================

class TestTILFACalculator:
    """Tests for TI-LFA FRR calculation and PQ node resolution."""

    def test_tilfa_direct_lfa(self):
        """Verify Direct LFA scenario where backup next-hop is already in Q-space (0 repair SIDs)."""
        engine = SegmentRoutingEngine()
        for i in range(1, 5):
            engine.add_node(f"R{i}")

        # Diamond topology:
        # R1 --(10)-- R2 --(10)-- R3
        # R1 --(15)-- R4 --(15)-- R3
        engine.add_link("R1", "R2", metric=10)
        engine.add_link("R2", "R3", metric=10)
        engine.add_link("R1", "R4", metric=15)
        engine.add_link("R4", "R3", metric=15)
        engine.auto_allocate_sids()

        calc = TILFACalculator(engine=engine)
        pri_path, pri_cost = calc.compute_primary_path("R1", "R3")
        assert pri_path == ["R1", "R2", "R3"]
        assert pri_cost == 20

        # Protected link R1 -> R2
        res = calc.compute_ti_lfa("R1", "R3", failed_link=("R1", "R2"))
        assert res.primary_path == ["R1", "R2", "R3"]
        assert res.post_convergence_path == ["R1", "R4", "R3"]
        assert res.backup_next_hop == "R4"
        assert res.sub_50ms_ready is True

        # R4 can reach R3 without using R1-R2, so R4 is in Q(R3)
        assert "R4" in res.q_space
        assert res.pq_node == "R4"
        assert res.repair_mpls_labels == []  # Direct LFA: zero repair labels needed!
        assert res.repair_srv6_sids == []

    def test_tilfa_ring_pq_node_resolution(self):
        """Verify 6-node Ring topology where PQ node resolution tunnels traffic."""
        engine = SegmentRoutingEngine()
        for i in range(1, 7):
            engine.add_node(f"R{i}")

        # 6-node ring: R1-R2-R3-R4-R5-R6-R1
        # Cost 10 on all links
        for i in range(1, 6):
            engine.add_link(f"R{i}", f"R{i+1}", metric=10)
        engine.add_link("R6", "R1", metric=10)
        engine.auto_allocate_sids()

        calc = TILFACalculator(engine=engine)
        # S = R1, D = R3. Primary path: R1 -> R2 -> R3 (cost 20)
        res = calc.compute_ti_lfa("R1", "R3", failed_link=("R1", "R2"))

        assert res.primary_path == ["R1", "R2", "R3"]
        assert res.post_convergence_path == ["R1", "R6", "R5", "R4", "R3"]
        assert res.backup_next_hop == "R6"

        # Check P-space from backup neighbor R6: {R6, R5, R4, R1}
        assert "R6" in res.p_space
        assert "R5" in res.p_space
        assert "R4" in res.p_space

        # Check Q-space for destination R3: {R3, R4, R5}
        assert "R3" in res.q_space
        assert "R4" in res.q_space

        # PQ intersection candidate along post-path is R4
        assert res.pq_node in ("R4", "R5")
        assert len(res.repair_mpls_labels) == 1
        assert res.repair_mpls_labels[0] in (16004, 16005)
        assert len(res.repair_srv6_sids) == 1
        assert res.sub_50ms_ready is True

    def test_tilfa_disjoint_pq_spaces(self):
        """Verify disjoint P and Q spaces generating [Prefix-SID(P), Adj-SID(P->Q)]."""
        engine = SegmentRoutingEngine()
        for i in range(1, 7):
            engine.add_node(f"R{i}")

        # Topology with high metric boundary to make P and Q disjoint:
        # R1-R2: 10, R2-R3: 10
        # R1-R6: 10, R6-R5: 10, R5-R4: 10, R4-R3: 100
        engine.add_link("R1", "R2", metric=10)
        engine.add_link("R2", "R3", metric=10)
        engine.add_link("R1", "R6", metric=10)
        engine.add_link("R6", "R5", metric=10)
        engine.add_link("R5", "R4", metric=10)
        engine.add_link("R4", "R3", metric=100)
        engine.auto_allocate_sids()

        calc = TILFACalculator(engine=engine)
        res = calc.compute_ti_lfa("R1", "R3", failed_link=("R1", "R2"))

        assert res.primary_path == ["R1", "R2", "R3"]
        assert res.post_convergence_path == ["R1", "R6", "R5", "R4", "R3"]

        # With R4-R3 cost 100, R4 and R5 are not in Q(R3) in original graph G
        # Therefore P(R6) = {R6, R5, R4} and Q(R3) = {R3} are disjoint!
        assert res.p_node == "R4"
        assert res.q_node == "R3"
        # Two-segment repair stack: [Prefix-SID(P), Adj-SID(P->Q)]
        assert len(res.repair_mpls_labels) == 2
        assert res.repair_mpls_labels[0] == 16004  # Prefix-SID(R4)
        # Adj-SID for R4 -> R3
        adj_r4_r3 = engine.get_link_adj_sid("R4", "R3")
        assert res.repair_mpls_labels[1] == adj_r4_r3.label

        # SRv6 repair stack: [SRv6-SID(P), SRv6-End.X(P->Q)]
        assert len(res.repair_srv6_sids) == 2
        assert "fc00:0:4::1" in res.repair_srv6_sids[0]
        assert res.sub_50ms_ready is True

    def test_tilfa_result_dict(self):
        """Verify TILFAResult dictionary representation."""
        engine = SegmentRoutingEngine()
        engine.add_node("R1")
        engine.add_node("R2")
        engine.add_node("R3")
        engine.add_link("R1", "R2", metric=10)
        engine.add_link("R1", "R3", metric=20)
        engine.add_link("R3", "R2", metric=20)
        engine.auto_allocate_sids()

        calc = TILFACalculator(engine=engine)
        res = calc.compute_ti_lfa("R1", "R2")
        d = res.to_dict()
        assert d["source"] == "R1"
        assert d["destination"] == "R2"
        assert d["sub_50ms_ready"] is True
        assert isinstance(d["p_space"], list)
        assert isinstance(d["q_space"], list)

        # Also test partitioned topology
        p_engine = SegmentRoutingEngine()
        p_engine.add_node("R1")
        p_engine.add_node("R2")
        p_engine.add_link("R1", "R2", metric=10)
        p_calc = TILFACalculator(engine=p_engine)
        p_res = p_calc.compute_ti_lfa("R1", "R2")
        assert p_res.sub_50ms_ready is False
        assert "partitioned" in p_res.details


# ============================================================================
# 5. Segment Routing Engine & Auto-Allocation Tests
# ============================================================================

class TestSegmentRoutingEngine:
    """Tests for SegmentRoutingEngine topology management and auto-allocation."""

    def test_engine_auto_allocation(self):
        """Verify auto-allocation assigns Prefix-SIDs, Adj-SIDs, and SRv6 Locators."""
        engine = SegmentRoutingEngine()
        r1 = engine.add_node("R1")
        r2 = engine.add_node("R2")
        r3 = engine.add_node("R3")

        link1 = engine.add_link("R1", "R2", metric=10, latency=4.2)
        link2 = engine.add_link("R2", "R3", metric=20, latency=6.5)

        engine.auto_allocate_sids()

        # Check Prefix-SIDs
        assert r1.prefix_sid is not None
        assert r1.prefix_sid.label == 16001
        assert r2.prefix_sid.label == 16002
        assert r3.prefix_sid.label == 16003

        # Check SRv6 SIDs on R1
        assert "fc00:0:1::1" in r1.srv6_sids
        assert r1.srv6_sids["fc00:0:1::1"].behavior == SRv6Behavior.END

        # Check Adjacency-SIDs
        assert link1.adj_sid is not None
        assert link1.adj_sid.label >= 24001
        assert link1.srv6_end_x is not None
        assert link1.srv6_end_x.behavior == SRv6Behavior.END_X

        # Check databases
        assert 16001 in engine.mpls_label_db
        assert "fc00:0:1::1" in engine.srv6_sid_db


# ============================================================================
# 6. SR-TE Explicit Constraint Solver Tests
# ============================================================================

class TestSRTEConstraints:
    """Tests for multi-metric and constraint-based path computation."""

    @pytest.fixture
    def meshed_engine(self):
        engine = SegmentRoutingEngine()
        for i in range(1, 5):
            engine.add_node(f"R{i}")

        # Path A: R1 -> R2 -> R4 (IGP: 20, Latency: 30ms, TE: 20)
        engine.add_link("R1", "R2", metric=10, latency=15.0, te_metric=10)
        engine.add_link("R2", "R4", metric=10, latency=15.0, te_metric=10)

        # Path B: R1 -> R3 -> R4 (IGP: 50, Latency: 6ms, TE: 80)
        engine.add_link("R1", "R3", metric=25, latency=3.0, te_metric=40)
        engine.add_link("R3", "R4", metric=25, latency=3.0, te_metric=40)

        engine.auto_allocate_sids()
        return engine

    def test_solve_path_by_igp_metric(self, meshed_engine):
        """Shortest IGP metric chooses Path A (R1 -> R2 -> R4)."""
        res = meshed_engine.solve_path("R1", "R4", metric="igp")
        assert res["success"] is True
        assert res["path"] == ["R1", "R2", "R4"]
        assert res["total_metric"] == 20
        assert res["total_latency"] == 30.0

    def test_solve_path_by_latency(self, meshed_engine):
        """Lowest latency metric chooses Path B (R1 -> R3 -> R4)."""
        res = meshed_engine.solve_path("R1", "R4", metric="latency")
        assert res["success"] is True
        assert res["path"] == ["R1", "R3", "R4"]
        assert res["total_latency"] == 6.0
        assert res["total_metric"] == 50

    def test_solve_path_with_node_avoidance(self, meshed_engine):
        """Avoiding R2 forces path through R3."""
        res = meshed_engine.solve_path("R1", "R4", metric="igp", avoid_nodes=["R2"])
        assert res["success"] is True
        assert res["path"] == ["R1", "R3", "R4"]

    def test_solve_path_with_link_avoidance(self, meshed_engine):
        """Avoiding link (R1, R2) forces path through R3."""
        res = meshed_engine.solve_path("R1", "R4", metric="igp", avoid_links=[("R1", "R2")])
        assert res["success"] is True
        assert res["path"] == ["R1", "R3", "R4"]

    def test_solve_path_max_latency_constraint(self, meshed_engine):
        """Fails if cumulative latency exceeds threshold."""
        res = meshed_engine.solve_path("R1", "R4", metric="igp", max_latency=20.0)
        # Path A has 30ms > 20ms
        assert res["success"] is False
        assert "exceeds max_latency" in res["error"]


# ============================================================================
# 7. SR-TE Policy Tests
# ============================================================================

class TestSRPolicy:
    """Tests for Traffic Engineering SRPolicy architecture (RFC 9256)."""

    def test_sr_policy_candidate_paths(self):
        """Verify active path selection by highest preference."""
        policy = SRPolicy(name="POL-LOW-LATENCY", color=100, endpoint="R4", headend="R1")
        cp1 = policy.add_candidate_path(segment_list=[16002, 16004], preference=100, weight=1)
        cp2 = policy.add_candidate_path(segment_list=[16003, 16004], preference=200, weight=1)

        assert policy.active_path == cp2
        assert policy.explicit_sids == [16003, 16004]

        # Add higher preference path
        policy.add_candidate_path(segment_list=[24001, 24002], preference=300)
        assert policy.explicit_sids == [24001, 24002]

    def test_sr_policy_serialization(self):
        """Verify policy dictionary serialization."""
        policy = SRPolicy(name="POL-BULK", color=200, endpoint="R5", explicit_sids=[16005])
        d = policy.to_dict()
        assert d["name"] == "POL-BULK"
        assert d["color"] == 200
        restored = SRPolicy.from_dict(d)
        assert restored.endpoint == "R5"
        assert restored.explicit_sids == [16005]


# ============================================================================
# 8. SR-MPLS Packet Forwarding Simulation Tests
# ============================================================================

class TestSRMPLSForwardingSimulation:
    """Tests for packet forwarding trace in SR-MPLS networks."""

    @pytest.fixture
    def linear_engine(self):
        engine = SegmentRoutingEngine()
        for i in range(1, 4):
            engine.add_node(f"R{i}")
        engine.add_link("R1", "R2", metric=10, latency=2.0)
        engine.add_link("R2", "R3", metric=10, latency=2.0)
        engine.auto_allocate_sids()
        return engine

    def test_srmpls_normal_forwarding(self, linear_engine):
        """Verify packet enters at R1 with Prefix-SID(R3), passes R2 with PHP, delivered at R3."""
        trace = linear_engine.simulate_srmpls_trace("R1", "R3")
        assert trace["success"] is True
        assert trace["initial_labels"] == [16003]

        hops = trace["hops"]
        # Hop 1: R1 pushes/swaps label
        assert hops[0]["node"] == "R1"
        assert hops[0]["next_node"] == "R2"

        # Hop 2: R2 executes PHP (Penultimate Hop Popping)
        assert hops[1]["node"] == "R2"
        assert hops[1]["action"] == "PHP"
        assert hops[1]["out_labels"] == []
        assert hops[1]["next_node"] == "R3"

        # Hop 3: R3 delivered
        assert hops[2]["node"] == "R3"
        assert hops[2]["action"] == "DELIVERED"

    def test_srmpls_hops_override(self, linear_engine):
        """Verify explicit label stack override."""
        trace = linear_engine.simulate_srmpls_trace("R1", "R3", hops_override=[16002, 16003])
        assert trace["success"] is True
        assert trace["initial_labels"] == [16002, 16003]

    def test_srmpls_link_failure_and_tilfa_frr(self):
        """Verify simulated link failure triggers TI-LFA Fast Reroute in SR-MPLS."""
        engine = SegmentRoutingEngine()
        for i in range(1, 5):
            engine.add_node(f"R{i}")

        # Primary: R1 -> R2 -> R3
        # Backup:  R1 -> R4 -> R3
        engine.add_link("R1", "R2", metric=10)
        engine.add_link("R2", "R3", metric=10)
        engine.add_link("R1", "R4", metric=15)
        engine.add_link("R4", "R3", metric=15)
        engine.auto_allocate_sids()

        trace = engine.simulate_srmpls_trace("R1", "R3", failed_link=("R1", "R2"))
        assert trace["success"] is True
        assert trace["frr_triggered"] is True

        # Check that FRR redirected to R4
        frr_hop = trace["hops"][0]
        assert frr_hop["action"] == "TI-LFA_FRR"
        assert frr_hop["next_node"] == "R4"


# ============================================================================
# 9. SRv6 Packet Forwarding Simulation Tests
# ============================================================================

class TestSRv6ForwardingSimulation:
    """Tests for packet forwarding trace in SRv6 networks."""

    @pytest.fixture
    def ring_engine(self):
        engine = SegmentRoutingEngine()
        for i in range(1, 5):
            engine.add_node(f"R{i}")
        engine.add_link("R1", "R2", metric=10)
        engine.add_link("R2", "R3", metric=10)
        engine.add_link("R3", "R4", metric=10)
        engine.add_link("R1", "R4", metric=50)
        engine.auto_allocate_sids()
        return engine

    def test_srv6_normal_forwarding(self, ring_engine):
        """Verify normal IPv6 transit forwarding and End behavior execution."""
        trace = ring_engine.simulate_srv6_trace("R1", "R3")
        assert trace["success"] is True
        hops = trace["hops"]

        # At R1: transit forwarding towards R3 End SID
        assert hops[0]["node"] == "R1"
        assert hops[0]["action"] == "TRANSIT_FORWARD"
        assert hops[0]["next_node"] == "R2"

        # At R2: transit forwarding towards R3 End SID
        assert hops[1]["node"] == "R2"
        assert hops[1]["action"] == "TRANSIT_FORWARD"
        assert hops[1]["next_node"] == "R3"

        # At R3: End behavior executed and delivered
        assert hops[2]["node"] == "R3"
        assert hops[2]["action"] == "DELIVERED"

    def test_srv6_explicit_sids_decrement(self, ring_engine):
        """Verify SRv6 segment decrement and DA updates along loose hops."""
        # Explicit path: visit R4 then R3
        sids = ["fc00:0:4::1", "fc00:0:3::1"]
        trace = ring_engine.simulate_srv6_trace("R1", "R3", explicit_sids=sids)
        assert trace["success"] is True

        # Check End behavior on intermediate hop R4
        r4_hops = [h for h in trace["hops"] if h["node"] == "R4"]
        assert len(r4_hops) > 0
        end_hop = r4_hops[0]
        assert end_hop["action"] in ("END_EXECUTE", "DELIVERED")

    def test_srv6_end_x_cross_connect(self):
        """Verify SRv6 End.X cross-connect behavior."""
        engine = SegmentRoutingEngine()
        engine.add_node("R1")
        engine.add_node("R2")
        engine.add_node("R3")
        engine.add_link("R1", "R2", metric=10)
        engine.add_link("R2", "R3", metric=10)
        engine.auto_allocate_sids()

        end_x = engine.get_link_srv6_end_x("R2", "R3")
        assert end_x is not None

        # Route through R2 End.X
        trace = engine.simulate_srv6_trace("R1", "R3", explicit_sids=[end_x.address, "fc00:0:3::1"])
        assert trace["success"] is True
        actions = [h["action"] for h in trace["hops"]]
        assert "END_X_EXECUTE" in actions

    def test_srv6_link_failure_frr(self):
        """Verify SRv6 TI-LFA Fast Reroute when primary link fails."""
        engine = SegmentRoutingEngine()
        for i in range(1, 5):
            engine.add_node(f"R{i}")
        engine.add_link("R1", "R2", metric=10)
        engine.add_link("R2", "R3", metric=10)
        engine.add_link("R1", "R4", metric=15)
        engine.add_link("R4", "R3", metric=15)
        engine.auto_allocate_sids()

        trace = engine.simulate_srv6_trace("R1", "R3", failed_link=("R1", "R2"))
        assert trace["success"] is True
        assert trace["frr_triggered"] is True
        actions = [h["action"] for h in trace["hops"]]
        assert "SRV6_TI_LFA_FRR" in actions


# ============================================================================
# 10. Engine JSON Serialization Tests
# ============================================================================

class TestEngineJSONSerialization:
    """Tests for complete engine state serialization and restoration."""

    def test_engine_to_from_dict_and_json(self):
        """Verify full roundtrip export and import of engine topology."""
        engine = SegmentRoutingEngine(srgb_start=18000, srgb_end=22000)
        engine.add_node("R1")
        engine.add_node("R2")
        engine.add_link("R1", "R2", metric=15, latency=3.5, te_metric=20)
        engine.auto_allocate_sids()

        pol = SRPolicy("POL-1", color=50, endpoint="R2", headend="R1", explicit_sids=[18002])
        engine.add_policy(pol)

        # Export to JSON
        json_str = engine.to_json()
        assert "POL-1" in json_str
        assert "18000" in json_str

        # Import from JSON
        restored = SegmentRoutingEngine.from_json(json_str)
        assert restored.srgb.start_label == 18000
        assert restored.srgb.end_label == 22000
        assert "R1" in restored.nodes
        assert "R2" in restored.nodes
        assert ("R1", "R2") in restored.links

        link = restored.get_link("R1", "R2")
        assert link.metric == 15
        assert link.latency == 3.5

        policy = restored.get_policy("POL-1")
        assert policy is not None
        assert policy.color == 50
        assert policy.explicit_sids == [18002]

    def test_engine_link_status_and_removal(self):
        """Verify link down toggling and link removal."""
        engine = SegmentRoutingEngine()
        engine.add_node("R1")
        engine.add_node("R2")
        engine.add_link("R1", "R2", metric=10)
        assert engine.get_link("R1", "R2").status == "UP"

        engine.set_link_status("R1", "R2", "DOWN")
        assert engine.get_link("R1", "R2").status == "DOWN"
        assert engine.get_link("R2", "R1").status == "DOWN"

        # Removal
        engine.remove_link("R1", "R2")
        assert engine.get_link("R1", "R2") is None


# ============================================================================
# 11. Additional Edge Cases & Standalone Tests
# ============================================================================

class TestEdgeCasesAndStandalone:
    """Tests for standalone calculator, TLVs, and error conditions."""

    def test_srh_with_tlvs(self):
        """Verify SRv6Header encode/decode with optional TLV bytes."""
        tlv_payload = b"\x01\x04\xaa\xbb\xcc\xdd" + (b"\x00" * 2)  # 8 bytes TLV
        srh = SRv6Header(
            segment_list=["fc00:0:1::1"],
            tlvs=tlv_payload,
        )
        encoded = srh.encode()
        decoded = SRv6Header.decode(encoded)
        assert decoded.tlvs == tlv_payload
        assert decoded.segment_list == ["fc00:0:1::1"]

    def test_standalone_tilfa_calculator(self):
        """Verify TILFACalculator can calculate TI-LFA on arbitrary graph dict."""
        graph = {
            "A": {"B": 10, "C": 15},
            "B": {"A": 10, "D": 10},
            "C": {"A": 15, "D": 15},
            "D": {"B": 10, "C": 15},
        }
        calc = TILFACalculator(graph=graph)
        res = calc.compute_ti_lfa("A", "D", failed_link=("A", "B"))
        assert res.primary_path == ["A", "B", "D"]
        assert res.post_convergence_path == ["A", "C", "D"]
        assert res.backup_next_hop == "C"
        assert res.sub_50ms_ready is True

    def test_srv6_decap_behaviors(self):
        """Verify SRv6 End.DT4 and End.DT6 decapsulation traces."""
        engine = SegmentRoutingEngine()
        engine.add_node("R1")
        engine.add_node("R2")
        engine.add_link("R1", "R2", metric=10)
        engine.auto_allocate_sids()

        dt4_sid = engine.nodes["R2"].srv6_sids["fc00:0:2:d004::"]
        trace = engine.simulate_srv6_trace("R1", "R2", explicit_sids=[dt4_sid.address])
        assert trace["success"] is True
        actions = [h["action"] for h in trace["hops"]]
        assert "DECAPSULATE_AND_DELIVER" in actions

    def test_srmpls_trace_drop_on_empty_stack(self):
        """Verify packet is dropped when label stack empties before destination."""
        engine = SegmentRoutingEngine()
        engine.add_node("R1")
        engine.add_node("R2")
        engine.add_node("R3")
        engine.add_link("R1", "R2", metric=10)
        engine.add_link("R2", "R3", metric=10)
        engine.auto_allocate_sids()

        # Sending with R2's prefix SID towards R3
        trace = engine.simulate_srmpls_trace("R1", "R3", hops_override=[16002])
        assert trace["success"] is False
        assert "Label stack empty" in trace["error"]

