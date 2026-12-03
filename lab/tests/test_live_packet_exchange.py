"""End-to-end verification test for live packet exchange over WebSocket.

Opt-in: runs only with NETLAB_LIVE_SERVER=1 against a server started with --no-token
(default http://127.0.0.1:8080, override with NETLAB_LIVE_URL). WARNING: it stops the
project currently running on that server and starts enterprise_backbone_lab.

Connects to the server's /ws/events and asserts:
1. Continuous packet events (type: 'packet') are received.
2. Core protocols (OSPF, STP, ICMP, ARP) are present and dropped packets are reported.
3. Link traffic utilization stats (type: 'stats') reflect active traffic.
"""

import asyncio
import json
import os
import unittest
import httpx
import websockets

SERVER_HTTP_URL = os.environ.get("NETLAB_LIVE_URL", "http://127.0.0.1:8080").rstrip("/")
SERVER_WS_URL = "ws" + SERVER_HTTP_URL[len("http"):] + "/ws/events"
LAB_TOPOLOGY_PATH = os.path.join(
    os.path.dirname(os.path.dirname(os.path.abspath(__file__))),
    "examples", "enterprise_backbone_lab.json",
)


@unittest.skipUnless(os.environ.get("NETLAB_LIVE_SERVER") == "1",
                     "live server test: set NETLAB_LIVE_SERVER=1 to run")
class TestLivePacketExchange(unittest.TestCase):
    """End-to-end live packet exchange verification suite."""

    def test_live_packet_exchange_stream(self):
        async def run_ws_verification():
            with open(LAB_TOPOLOGY_PATH, "r", encoding="utf-8") as f:
                project = json.load(f)

            async with httpx.AsyncClient() as client:
                st_resp = await client.get(f"{SERVER_HTTP_URL}/api/net/status", timeout=5.0)
                self.assertEqual(st_resp.status_code, 200, st_resp.text)
                st = st_resp.json()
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

            # Core control-plane protocols must always be present.
            required = {"OSPF", "STP", "ICMP", "ARP"}
            missing = required - protocols
            self.assertFalse(
                missing,
                f"Missing expected protocols in live stream: {missing}. Observed: {protocols}",
            )
            drops = [p for p in packets if p.get("dropped") is True]
            self.assertGreater(len(drops), 0, "Expected dropped packets in stream, got 0")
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
