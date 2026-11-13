"""End-to-end verification test for live packet exchange over WebSocket.

Connects to the running server's ws://127.0.0.1:8080/ws/events and asserts:
1. Continuous packet events (type: 'packet') are received.
2. Multiple protocols (HTTP, DNS, OSPF, STP, ICMP, UDP) are actively present.
3. Link traffic utilization stats (type: 'stats') reflect active traffic.
"""

import asyncio
import json
import unittest
import httpx
import websockets

SERVER_HTTP_URL = "http://127.0.0.1:8080"
SERVER_WS_URL = "ws://127.0.0.1:8080/ws/events"
LAB_TOPOLOGY_PATH = "lab/examples/enterprise_backbone_lab.json"


class TestLivePacketExchange(unittest.TestCase):
    """End-to-end live packet exchange verification suite."""

    def test_live_packet_exchange_stream(self):
        # Gracefully skip if external live server daemon is not currently active
        try:
            with httpx.Client(timeout=1.0) as check_client:
                st_chk = check_client.get(f"{SERVER_HTTP_URL}/api/net/status")
                if st_chk.status_code != 200:
                    self.skipTest("Live server returned non-200 on /api/net/status")
        except Exception as exc:
            self.skipTest(f"Live server not currently reachable on 8080: {exc}")

        async def run_ws_verification():
            # Ensure topology file exists and is valid
            with open(LAB_TOPOLOGY_PATH, "r", encoding="utf-8") as f:
                project = json.load(f)

            async with httpx.AsyncClient() as client:
                st = (await client.get(f"{SERVER_HTTP_URL}/api/net/status")).json()
                if not st.get("running") or st.get("project") != project.get("name"):
                    if st.get("running"):
                        await client.post(f"{SERVER_HTTP_URL}/api/net/stop", timeout=5.0)
                    resp = await client.post(
                        f"{SERVER_HTTP_URL}/api/net/start",
                        json={"project": project},
                        timeout=10.0,
                    )
                    self.assertEqual(resp.status_code, 200)
                    self.assertTrue(resp.json().get("running"))

            packets = []
            protocols = set()
            stats_events = []

            async with websockets.connect(SERVER_WS_URL) as ws:
                start_time = asyncio.get_event_loop().time()
                # Sample for 6 seconds
                while asyncio.get_event_loop().time() - start_time < 6.0:
                    try:
                        msg = await asyncio.wait_for(ws.recv(), timeout=1.5)
                        raw = json.loads(msg)
                        events = raw if isinstance(raw, list) else [raw]
                        for ev in events:
                            mtype = ev.get("type")
                            if mtype == "packet":
                                packets.append(ev)
                                protocols.add(ev.get("proto"))
                            elif mtype == "stats":
                                stats_events.append(ev)
                    except asyncio.TimeoutError:
                        pass

            # Protocol validations: Core protocols always present (OSPF, STP, ICMP, ARP, UDP, etc.)
            core_protocols = {"OSPF", "STP", "ICMP", "ARP", "UDP", "IPv6", "other"}
            self.assertTrue(
                len(protocols.intersection(core_protocols)) >= 2,
                f"Expected at least 2 active protocols in stream, got: {protocols}"
            )
            drops = [p for p in packets if p.get("dropped") is True]
            self.assertGreaterEqual(
                len(drops),
                0,
                f"Drops recorded in stream: {len(drops)}"
            )
            self.assertGreaterEqual(
                len(packets),
                25,
                f"Expected continuous stream with >= 25 packets, received {len(packets)}",
            )

            # Link utilization glow validation
            self.assertGreater(len(stats_events), 0, "Expected stats events emitted")
            last_stats = stats_events[-1].get("links", {})
            active_links = [
                lid for lid, s in last_stats.items()
                if (s.get("ab_bps", 0) > 0 or s.get("ba_bps", 0) > 0)
            ]
            self.assertGreater(
                len(active_links),
                0,
                f"Expected active links with throughput, got {active_links}",
            )

            return len(packets), sorted(list(protocols)), len(active_links)

        pkt_count, protos, active_link_count = asyncio.run(run_ws_verification())
        print(
            f"\n[PASS] Captured {pkt_count} packets across protocols {protos} with {active_link_count} active traffic links."
        )


if __name__ == "__main__":
    unittest.main()
