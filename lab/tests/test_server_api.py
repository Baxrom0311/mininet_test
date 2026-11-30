"""Unit tests for Server API endpoints and DemoDriver background traffic generation."""

import json
import threading
import unittest

from lab.drivers.base import EventBus
from lab.drivers.demo_driver import DemoDriver


class TestTrafficEngineBackgroundFlows(unittest.TestCase):
    """Tests continuous realistic background packet traffic in DemoDriver."""

    def test_continuous_realistic_packet_traffic(self):
        with open("lab/examples/enterprise_backbone_lab.json", "r") as f:
            project = json.load(f)

        bus = EventBus()
        packets = []
        stats_events = []
        ready = threading.Event()
        lock = threading.Lock()
        required_protos = {"HTTP", "DNS", "UDP", "ICMP", "STP", "OSPF"}

        orig_publish = bus.publish

        def capture_publish(ev):
            with lock:
                if ev.get("type") == "packet":
                    packets.append(ev)
                elif ev.get("type") == "stats":
                    stats_events.append(ev)
                if not ready.is_set() and len(packets) > 10 and stats_events:
                    protos = {p.get("proto") for p in packets}
                    if required_protos <= protos:
                        http_pkts = [p for p in packets if p.get("proto") == "HTTP"]
                        dns_pkts = [p for p in packets if p.get("proto") == "DNS"]
                        udp_pkts = [p for p in packets if p.get("proto") == "UDP"]
                        icmp_pkts = [p for p in packets if p.get("proto") == "ICMP"]
                        if (any("GET" in p.get("summary", "") for p in http_pkts)
                                and any("200 OK" in p.get("summary", "") for p in http_pkts)
                                and any("query" in p.get("summary", "").lower() for p in dns_pkts)
                                and any("VoIP" in p.get("summary", "") or "RTP" in p.get("summary", "") for p in udp_pkts)
                                and any("echo request" in p.get("summary", "").lower() for p in icmp_pkts)):
                            ready.set()
            orig_publish(ev)

        bus.publish = capture_publish

        driver = DemoDriver(bus)
        orig_wait = driver._stop.wait
        driver._stop.wait = lambda timeout=None: orig_wait(min(timeout, 0.05) if timeout is not None else None)
        status = driver.start(project)
        self.assertTrue(status.get("running"))
        self.assertTrue(driver.running)

        # Wait until background loop emits required traffic and stats
        self.assertTrue(ready.wait(6.0), "Timed out waiting for DemoDriver background traffic")
        driver.stop()
        self.assertFalse(driver.running)

        # Assert packet events were emitted
        self.assertGreater(len(packets), 10, "Expected multiple packet events emitted")

        protos = {p.get("proto") for p in packets}
        # Verify required protocols are present
        self.assertIn("HTTP", protos, f"HTTP traffic missing from {protos}")
        self.assertIn("DNS", protos, f"DNS traffic missing from {protos}")
        self.assertIn("UDP", protos, f"UDP/VoIP traffic missing from {protos}")
        self.assertIn("ICMP", protos, f"ICMP traffic missing from {protos}")
        self.assertIn("STP", protos, f"STP traffic missing from {protos}")
        self.assertIn("OSPF", protos, f"OSPF traffic missing from {protos}")

        # Check packet contents: summary and size
        http_pkts = [p for p in packets if p.get("proto") == "HTTP"]
        self.assertTrue(any("GET" in p.get("summary", "") for p in http_pkts))
        self.assertTrue(any("200 OK" in p.get("summary", "") for p in http_pkts))

        dns_pkts = [p for p in packets if p.get("proto") == "DNS"]
        self.assertTrue(any("query" in p.get("summary", "").lower() for p in dns_pkts))

        udp_pkts = [p for p in packets if p.get("proto") == "UDP"]
        self.assertTrue(any("VoIP" in p.get("summary", "") or "RTP" in p.get("summary", "") for p in udp_pkts))

        icmp_pkts = [p for p in packets if p.get("proto") == "ICMP"]
        self.assertTrue(any("echo request" in p.get("summary", "").lower() for p in icmp_pkts))

        # Assert link traffic stats were published and utilization glow is active
        self.assertGreater(len(stats_events), 0, "Expected stats events to be published")
        latest_links = stats_events[-1].get("links", {})
        active_links = [
            lid for lid, st in latest_links.items()
            if (st.get("ab_bps", 0) > 0 or st.get("ba_bps", 0) > 0)
        ]
        self.assertGreater(len(active_links), 0, "Expected at least one active link with traffic")

        util_links = [
            lid for lid, st in latest_links.items()
            if st.get("util", 0) > 0.001
        ]
        self.assertGreater(len(util_links), 0, "Expected links with util > 0.001 for visual glow")


if __name__ == "__main__":
    unittest.main()
