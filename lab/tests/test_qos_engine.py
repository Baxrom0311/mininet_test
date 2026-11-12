"""Unit and integration tests for Cisco Modular QoS CLI (MQC) Engine."""

from __future__ import annotations

import time
import pytest
from fastapi.testclient import TestClient

from lab.qos.mqc_engine import (
    DSCP_MAP,
    PRECEDENCE_MAP,
    ClassMap,
    MatchRule,
    PolicyClass,
    PolicyMap,
    QoSEngine,
    TokenBucket,
    WREDQueue,
    default_qos_engine,
    get_qos_engine,
    parse_dscp,
    parse_precedence,
)
from lab.server import create_app


# ─────────────────────────────────────────────────────────────────────────────
# ClassMap & Match Rule Tests
# ─────────────────────────────────────────────────────────────────────────────

class TestClassMap:
    def test_dscp_and_precedence_parsers(self):
        assert parse_dscp("ef") == 46
        assert parse_dscp("af41") == 34
        assert parse_dscp("af11") == 10
        assert parse_dscp("cs3") == 24
        assert parse_dscp("default") == 0
        assert parse_dscp("be") == 0
        assert parse_dscp(46) == 46
        assert parse_dscp("46") == 46

        assert parse_precedence("critical") == 5
        assert parse_precedence("routine") == 0
        assert parse_precedence("network") == 7
        assert parse_precedence(5) == 5
        assert parse_precedence("5") == 5

        with pytest.raises(ValueError):
            parse_dscp("nonexistent_dscp")

        with pytest.raises(ValueError):
            parse_precedence("nonexistent_precedence")

    def test_match_all_semantics(self):
        cm = ClassMap("VOIP-CRITICAL", match_type="match-all")
        cm.add_rule("match dscp ef")
        cm.add_rule("match protocol voip")

        # Matches both
        assert cm.matches({"dscp": "ef", "protocol": "voip"}) is True
        assert cm.matches({"dscp": 46, "protocol": "voip"}) is True

        # Fails if one does not match
        assert cm.matches({"dscp": "ef", "protocol": "http"}) is False
        assert cm.matches({"dscp": "af41", "protocol": "voip"}) is False

    def test_match_any_semantics(self):
        cm = ClassMap("MULTIMEDIA", match_type="match-any")
        cm.add_rule("match dscp af41")
        cm.add_rule("match protocol video")

        assert cm.matches({"dscp": "af41", "protocol": "tcp"}) is True
        assert cm.matches({"dscp": "default", "protocol": "video"}) is True
        assert cm.matches({"dscp": "default", "protocol": "http"}) is False

    def test_match_ip_precedence(self):
        cm = ClassMap("CRITICAL-DATA", match_type="match-all")
        cm.add_rule("match ip precedence 5")

        # Explicit precedence field
        assert cm.matches({"ip_precedence": 5}) is True
        assert cm.matches({"precedence": 5}) is True
        assert cm.matches({"ip_precedence": 3}) is False

        # Derived from DSCP (DSCP 40 is CS5 -> 40 >> 3 == 5)
        assert cm.matches({"dscp": "cs5"}) is True

        # Derived from ToS byte (ToS = (5 << 5) = 160)
        assert cm.matches({"tos": 160}) is True

    def test_match_access_group(self):
        cm = ClassMap("ACL-MATCH", match_type="match-all")
        cm.add_rule("match access-group 101")

        assert cm.matches({"access_group": "101"}) is True
        assert cm.matches({"acl": "101"}) is True
        assert cm.matches({"matched_acls": ["100", "101", "102"]}) is True
        assert cm.matches({"access_group": "102"}) is False

    def test_match_cos(self):
        cm = ClassMap("COS-VOICE", match_type="match-all")
        cm.add_rule("match cos 5")

        assert cm.matches({"cos": 5}) is True
        assert cm.matches({"vlan_cos": 5}) is True
        assert cm.matches({"cos": 0}) is False

    def test_match_rule_parsing_formats(self):
        r1 = MatchRule.parse("match dscp af31")
        assert r1.rule_type == "dscp"
        assert r1.value == "af31"

        r2 = MatchRule.parse("match ip precedence critical")
        assert r2.rule_type == "ip_precedence"
        assert r2.value == "critical"

        r3 = MatchRule.parse("match protocol sip")
        assert r3.rule_type == "protocol"
        assert r3.value == "sip"

        r4 = MatchRule.parse("match any")
        assert r4.rule_type == "any"
        assert r4.matches({}) is True

    def test_class_default(self):
        cm = ClassMap("class-default")
        assert cm.matches({"anything": 123}) is True

    def test_serialization(self):
        cm = ClassMap("CM-TEST", match_type="match-any", description="Test class")
        cm.add_rule("match dscp ef")
        data = cm.to_dict()

        restored = ClassMap.from_dict(data)
        assert restored.name == "CM-TEST"
        assert restored.match_type == "match-any"
        assert len(restored.rules) == 1
        assert restored.rules[0].value == "ef"


# ─────────────────────────────────────────────────────────────────────────────
# PolicyMap Tests
# ─────────────────────────────────────────────────────────────────────────────

class TestPolicyMap:
    def test_policy_creation_and_serialization(self):
        pm = PolicyMap("PM-ENTERPRISE", description="Enterprise policy")
        pm.add_class(
            class_name="CM-VOICE",
            priority=True,
            police={"rate_bps": 1_000_000, "burst_bytes": 8000, "conform_action": "transmit", "exceed_action": "drop"},
        )
        pm.add_class(
            class_name="CM-VIDEO",
            bandwidth_percent=35.0,
            set_dscp="af41",
        )
        pm.add_class(
            class_name="class-default",
            bandwidth_percent=25.0,
            random_detect=True,
        )

        assert len(pm.classes) == 3
        assert pm.get_class("CM-VOICE").is_priority() is True
        assert pm.get_class("CM-VIDEO").bandwidth_percent == 35.0
        assert pm.get_class("CM-NONEXISTENT") is None

        data = pm.to_dict()
        restored = PolicyMap.from_dict(data)
        assert restored.name == "PM-ENTERPRISE"
        assert len(restored.classes) == 3
        assert restored.classes[0].is_priority() is True


# ─────────────────────────────────────────────────────────────────────────────
# Policer & WRED Algorithm Tests
# ─────────────────────────────────────────────────────────────────────────────

class TestPolicerAndWRED:
    def test_token_bucket_policer(self):
        # 8000 bps = 1000 bytes/sec, burst 2000 bytes
        bucket = TokenBucket(rate_bps=8000, burst_bytes=2000, excess_burst_bytes=4000)

        t0 = 1000.0
        bucket.last_update_time = t0

        # First packet of 1500 bytes conforms (burst is 2000)
        status, action = bucket.process(1500, current_time=t0)
        assert status == "conform"
        assert action == "transmit"

        # Next packet of 1000 bytes at same timestamp exceeds committed burst (500 left),
        # but fits in excess burst
        status, action = bucket.process(1000, current_time=t0)
        assert status == "exceed"
        assert action == "drop"

        # Both exhausted: violate
        status, action = bucket.process(5000, current_time=t0)
        assert status == "violate"
        assert action == "drop"

        # Advance time by 2.0 seconds -> 2000 bytes added, tokens replenished
        status, action = bucket.process(1000, current_time=t0 + 2.0)
        assert status == "conform"

    def test_wred_behavior(self):
        wred = WREDQueue(min_threshold=10, max_threshold=30, mark_probability=0.20, weight=1.0)

        # Depth 5: strictly below min threshold -> 0% drop
        drop, prob = wred.should_drop(current_depth=5, precedence=0)
        assert drop is False
        assert prob == 0.0

        # Depth 50: above max threshold -> 100% drop
        drop, prob = wred.should_drop(current_depth=50, precedence=0)
        assert drop is True
        assert prob == 1.0

        # Between min and max: drop probability scales linearly
        drop, prob = wred.should_drop(current_depth=20, precedence=0, random_val=0.01)
        assert 0.0 < prob < 1.0
        assert drop is True  # random_val 0.01 < prob

    def test_wred_precedence_weighting(self):
        wred = WREDQueue(min_threshold=10, max_threshold=30, mark_probability=0.20, weight=1.0)

        # At queue depth 12:
        # Precedence 0 threshold is min 10 -> drop probability > 0
        _, prob_prec0 = wred.should_drop(current_depth=12, precedence=0)

        # Precedence 5 threshold is min 10 * (1 + 5*0.15) = 17.5 -> depth 12 is below threshold!
        _, prob_prec5 = wred.should_drop(current_depth=12, precedence=5)

        assert prob_prec0 > 0.0
        assert prob_prec5 == 0.0


# ─────────────────────────────────────────────────────────────────────────────
# QoSEngine Core Functionality Tests
# ─────────────────────────────────────────────────────────────────────────────

class TestQoSEngine:
    @pytest.fixture
    def qos_setup(self):
        engine = QoSEngine(interface_speed_bps=1_000_000_000)

        # Register classes
        cm_voice = ClassMap("VOIP", "match-all")
        cm_voice.add_rule("match dscp ef")
        engine.register_class_map(cm_voice)

        cm_video = ClassMap("VIDEO", "match-all")
        cm_video.add_rule("match dscp af41")
        engine.register_class_map(cm_video)

        cm_mission = ClassMap("MISSION-CRITICAL", "match-all")
        cm_mission.add_rule("match ip precedence 5")
        engine.register_class_map(cm_mission)

        # Policy Map
        pm = PolicyMap("CORE-EDGE-QOS")
        pm.add_class(
            "VOIP",
            priority=True,
            police={"rate_bps": 500_000, "burst_bytes": 1000, "conform_action": "transmit", "exceed_action": "drop"},
        )
        pm.add_class(
            "VIDEO",
            bandwidth_percent=30.0,
            set_dscp="af42",  # remarking test
        )
        pm.add_class(
            "MISSION-CRITICAL",
            bandwidth_percent=20.0,
            set_precedence=5,
        )
        pm.add_class(
            "class-default",
            bandwidth_percent=10.0,
            random_detect=True,
        )

        engine.register_policy_map(pm)
        engine.attach_policy("R1", "GigabitEthernet0/1", "output", pm)
        return engine

    def test_llq_priority_queue_delay(self, qos_setup: QoSEngine):
        engine = qos_setup

        # VoIP packet matching EF
        pkt = {"dscp": "ef", "protocol": "voip", "size": 200, "timestamp": 100.0}
        decision = engine.process_packet("R1", "GigabitEthernet0/1", "output", pkt)

        assert decision["matched_class"] == "VOIP"
        assert decision["queue_type"] == "priority"
        assert decision["dropped"] is False
        assert decision["queue_delay_ms"] < 1.0  # LLQ ultra-low delay guarantee

        stats = engine.get_interface_stats("R1", "GigabitEthernet0/1")
        assert stats["llq_latency"] > 0
        assert stats["matched_packets"] == 1
        assert stats["conform_bytes"] == 200

    def test_policing_drop_on_burst(self, qos_setup: QoSEngine):
        engine = qos_setup

        # Burst exceeding 1000 byte burst limit on same timestamp
        pkt1 = {"dscp": "ef", "protocol": "voip", "size": 800, "timestamp": 200.0}
        res1 = engine.process_packet("R1", "GigabitEthernet0/1", "output", pkt1)
        assert res1["conform_status"] == "conform"
        assert res1["dropped"] is False

        pkt2 = {"dscp": "ef", "protocol": "voip", "size": 800, "timestamp": 200.0}
        res2 = engine.process_packet("R1", "GigabitEthernet0/1", "output", pkt2)
        assert res2["conform_status"] in ("exceed", "violate")
        assert res2["dropped"] is True

        stats = engine.get_interface_stats("R1", "GigabitEthernet0/1")
        assert stats["drop_counts"] >= 1

    def test_packet_remarking(self, qos_setup: QoSEngine):
        engine = qos_setup

        # Video packet matching AF41 should be remarked to AF42 (DSCP 36)
        pkt = {"dscp": "af41", "protocol": "video", "size": 1200, "timestamp": 300.0}
        res = engine.process_packet("R1", "GigabitEthernet0/1", "output", pkt)

        assert res["matched_class"] == "VIDEO"
        assert res["original_dscp"] == 34  # AF41
        assert res["remarked_dscp"] == 36  # AF42
        assert res["queue_type"] == "cbwfq"

    def test_unattached_interface_pass_through(self, qos_setup: QoSEngine):
        engine = qos_setup

        pkt = {"dscp": "default", "size": 1500}
        res = engine.process_packet("R2", "GigabitEthernet0/2", "output", pkt)

        assert res["matched_class"] == "default"
        assert res["queue_type"] == "fifo"
        assert res["dropped"] is False

    def test_stats_and_reset(self, qos_setup: QoSEngine):
        engine = qos_setup
        pkt = {"dscp": "default", "size": 500}
        engine.process_packet("R1", "GigabitEthernet0/1", "output", pkt)

        stats_before = engine.get_interface_stats("R1", "GigabitEthernet0/1")
        assert stats_before["matched_packets"] > 0

        engine.reset_stats("R1", "GigabitEthernet0/1")
        stats_after = engine.get_interface_stats("R1", "GigabitEthernet0/1")
        assert stats_after["matched_packets"] == 0
        assert stats_after["conform_bytes"] == 0


# ─────────────────────────────────────────────────────────────────────────────
# FastAPI Router Endpoints Tests
# ─────────────────────────────────────────────────────────────────────────────

class TestQoSRouterAPI:
    @pytest.fixture
    def client(self):
        app = create_app()
        return TestClient(app)

    def test_get_policies_endpoint(self, client: TestClient):
        res = client.get("/api/qos/policies")
        assert res.status_code == 200
        data = res.json()
        assert data["status"] == "ok"
        assert "class_maps" in data
        assert "policy_maps" in data

    def test_post_policy_and_attach(self, client: TestClient):
        # Register PolicyMap
        policy_payload = {
            "name": "PM-BRANCH-OFFICE",
            "description": "Branch QoS policy",
            "class_maps": [
                {
                    "name": "CM-VOIP-BRANCH",
                    "match_type": "match-all",
                    "rules": [{"rule_type": "dscp", "value": "ef"}],
                }
            ],
            "classes": [
                {
                    "class_name": "CM-VOIP-BRANCH",
                    "priority": True,
                },
                {
                    "class_name": "class-default",
                    "bandwidth_percent": 50.0,
                },
            ],
        }

        res = client.post("/api/qos/policy", json=policy_payload)
        assert res.status_code == 200
        assert res.json()["status"] == "ok"

        # Attach policy
        attach_payload = {
            "device": "Branch-R1",
            "interface": "GigabitEthernet0/0",
            "direction": "output",
            "policy_name": "PM-BRANCH-OFFICE",
        }
        res_attach = client.post("/api/qos/attach", json=attach_payload)
        assert res_attach.status_code == 200
        assert res_attach.json()["status"] == "attached"

        # Verify stats endpoint
        res_stats = client.get("/api/qos/stats/Branch-R1/GigabitEthernet0/0")
        assert res_stats.status_code == 200
        stats = res_stats.json()
        assert stats["policies"]["output"] == "PM-BRANCH-OFFICE"

    def test_simulate_burst_endpoint(self, client: TestClient):
        sim_payload = {
            "device": "R1",
            "interface": "GigabitEthernet0/1",
            "voip_count": 20,
            "video_count": 20,
            "be_count": 20,
        }
        res = client.post("/api/qos/simulate", json=sim_payload)
        assert res.status_code == 200
        data = res.json()
        assert data["total_packets"] == 60
        assert "summary" in data
        assert "voip" in data["summary"]
        assert "video" in data["summary"]
        assert "best_effort" in data["summary"]
        # LLQ average delay should be lower than Best-Effort delay
        assert data["summary"]["voip"]["avg_delay_ms"] <= data["summary"]["best_effort"]["avg_delay_ms"]

    def test_process_packet_endpoint(self, client: TestClient):
        req = {
            "device": "R1",
            "interface": "GigabitEthernet0/1",
            "direction": "output",
            "packet": {
                "dscp": "ef",
                "protocol": "voip",
                "size": 160,
            },
        }
        res = client.post("/api/qos/process", json=req)
        assert res.status_code == 200
        decision = res.json()
        assert decision["action"] in ("transmit", "remark", "drop")
        assert "queue_delay_ms" in decision

    def test_post_class_map_endpoint(self, client: TestClient):
        cmap_payload = {
            "name": "CM-CUSTOM-DB",
            "match_type": "match-all",
            "rules": [
                {"rule_type": "dscp", "value": "af21"},
                {"rule_type": "protocol", "value": "tcp"},
            ],
        }
        res = client.post("/api/qos/class-map", json=cmap_payload)
        assert res.status_code == 200
        assert res.json()["status"] == "ok"
        assert res.json()["class_map"]["name"] == "CM-CUSTOM-DB"

    def test_delete_stats_endpoint(self, client: TestClient):
        res = client.delete("/api/qos/stats/R1/GigabitEthernet0/1")
        assert res.status_code == 200
        assert res.json()["status"] == "ok"
