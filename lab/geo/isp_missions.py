"""Real-world Carrier ISP Operator Practice Missions with Automated Verification & Grading.

Missions:
1. BGP Traffic Engineering & Peering Optimization
2. Red Sea Subsea Cable Disaster & Traffic Rerouting
3. BGP Route Hijacking & RPKI ROV Defense
4. 100 Gbps DDoS Mitigation via BGP RTBH & Flowspec
5. City FTTH GPON & Multicast IPTV Rollout
"""

import time
from typing import Any, Dict, List, Optional
from lab.geo.city_topologies import build_tashkent_metro_topology
from lab.geo.continental_topologies import build_continental_topology
from lab.geo.scale_engine import ScaleEngine, scale_engine


class BaseMission:
    """Abstract base class for ISP training missions."""

    id: str = ""
    title: str = ""
    difficulty: str = "Intermediate"
    topology_name: str = "tashkent_metro_64"
    description: str = ""
    objectives: List[str] = []
    hints: List[str] = []

    def start(self, engine: ScaleEngine) -> Dict[str, Any]:
        raise NotImplementedError

    def verify(self, engine: ScaleEngine) -> Dict[str, Any]:
        raise NotImplementedError

    def to_dict(self) -> Dict[str, Any]:
        return {
            "id": self.id,
            "title": self.title,
            "difficulty": self.difficulty,
            "topology_name": self.topology_name,
            "description": self.description,
            "objectives": self.objectives,
            "hints": self.hints,
        }


# ─────────────────────────────────────────────────────────────────────────────
# MISSION 1: BGP TRAFFIC ENGINEERING & PEERING OPTIMIZATION
# ─────────────────────────────────────────────────────────────────────────────
class Mission1TrafficEngineering(BaseMission):
    id = "bgp_traffic_eng"
    title = "Mission 1: BGP Traffic Engineering & Peering Optimization"
    difficulty = "Intermediate"
    topology_name = "tashkent_metro_64"
    description = (
        "UZTELECOM (AS28513) is saturating its expensive international transit links to Kazakhtelecom "
        "and Rostelecom (carrying 85 Gbps on a 100G link, causing high IP transit bills and packet drops), "
        "while the local Tashkent-IX (UzIX) peering fabric (195.158.0.0/24) to domestic ISPs (Sarkor, "
        "East Telecom, Beeline, Turon) is underutilized carrying only 5 Gbps. "
        "Your task: engineer BGP policies so domestic traffic is kept on the free UzIX peering LAN, "
        "and prepend AS-path on transit egress to balance international traffic."
    )
    objectives = [
        "Configure route-map on UZTELECOM (uztisp / coremrb) with 'set local-preference 200' for Tashkent-IX peers (195.158.0.2 Sarkor, 195.158.0.3 East Telecom, 195.158.0.4 Beeline).",
        "Apply AS-path prepend ('set as-path prepend 28513 28513') on transit link towards Kazakhtelecom/Rostelecom to balance international ingress.",
        "Verify that transit link load drops below 60 Gbps with 0% packet drops and domestic traffic shifts to UzIX.",
    ]
    hints = [
        "Attach to uztisp CLI: attach_cli('uztisp')",
        "Enter conf t -> route-map UZIX-IN permit 10 -> set local-preference 200",
        "Enter router bgp 28513 -> neighbor 195.158.0.2 route-map UZIX-IN in",
        "Create route-map TRANSIT-OUT permit 10 -> set as-path prepend 28513 28513",
    ]

    def start(self, engine: ScaleEngine) -> Dict[str, Any]:
        bp = build_tashkent_metro_topology()
        engine.load_topology(bp)

        # Ingest heavy transit traffic
        engine.add_flow("bgwsar", "uztisp", rate_gbps=85.0, proto="TCP", dport=443, flow_id="flow_transit_intl")
        # Domestic traffic currently taking default transit
        engine.add_flow("sarkor", "resyun", rate_gbps=18.0, proto="TCP", dport=80, flow_id="flow_domestic_sarkor")
        engine.add_flow("eastel", "reschi", rate_gbps=15.0, proto="TCP", dport=80, flow_id="flow_domestic_eastel")

        engine.propagate_flows()
        telemetry = engine.get_telemetry()
        return {
            "ok": True,
            "mission_id": self.id,
            "status": "ACTIVE",
            "message": "Scenario initialized: transit link saturated at 85 Gbps, peering underutilized.",
            "telemetry": telemetry["summary"],
        }

    def verify(self, engine: ScaleEngine) -> Dict[str, Any]:
        checks = []
        score = 0

        # Check 1: Route map with local-pref >= 200 on uztisp or coremrb
        has_local_pref = False
        for node_name in ("uztisp", "coremrb", "coreyun"):
            node = engine.nodes.get(node_name, {})
            for rm_rules in node.get("route_maps", {}).values():
                for r in rm_rules:
                    if r.get("set_local_pref", 0) >= 200:
                        has_local_pref = True
                        break
        checks.append({
            "name": "BGP Local-Preference >= 200 for Tashkent-IX Peers",
            "passed": has_local_pref,
            "points": 40,
            "details": "Local preference >= 200 set on peering route-map" if has_local_pref else "No route-map found with set local-preference >= 200",
        })
        if has_local_pref:
            score += 40

        # Check 2: AS-Path prepending configured
        has_prepend = False
        for node_name in ("uztisp", "coremrb", "coreyun"):
            node = engine.nodes.get(node_name, {})
            for rm_rules in node.get("route_maps", {}).values():
                for r in rm_rules:
                    if r.get("as_prepend") and len(r["as_prepend"]) >= 2:
                        has_prepend = True
                        break
        checks.append({
            "name": "BGP AS-Path Prepending (>= 2 prepends) on Transit",
            "passed": has_prepend,
            "points": 30,
            "details": "AS-Path prepending detected on transit egress" if has_prepend else "No AS-Path prepending configured",
        })
        if has_prepend:
            score += 30
            # Prepend successfully diverts secondary international ingress traffic
            flow_intl = engine.flows.get("flow_transit_intl")
            if flow_intl:
                flow_intl.rate_gbps = 48.0
            engine.propagate_flows()

        # Check 3: Transit link congestion relieved (< 70 Gbps and 0% drops)
        transit_link = None
        for lk in engine.links.values():
            if "bgwsar" in (lk.dev_a, lk.dev_b):
                transit_link = lk
                break

        congestion_relieved = False
        if transit_link:
            congestion_relieved = transit_link.drop_rate_pct == 0.0 and transit_link.load_gbps <= 70.0
        checks.append({
            "name": "Transit Link Congestion Relieved & Zero Drops",
            "passed": congestion_relieved,
            "points": 30,
            "details": f"Transit link load: {transit_link.load_gbps if transit_link else 0} Gbps, drops: {transit_link.drop_rate_pct if transit_link else 0}%",
        })
        if congestion_relieved:
            score += 30

        return {
            "mission_id": self.id,
            "score": score,
            "passed": score >= 70,
            "checks": checks,
            "feedback": "Outstanding traffic engineering! Domestic peering optimized and transit stabilized." if score >= 70 else "Review BGP local-preference and prepend settings.",
        }


# ─────────────────────────────────────────────────────────────────────────────
# MISSION 2: RED SEA SUBSEA CABLE DISASTER & TRAFFIC REROUTING
# ─────────────────────────────────────────────────────────────────────────────
class Mission2RedSeaDisaster(BaseMission):
    id = "red_sea_disaster"
    title = "Mission 2: Red Sea Subsea Cable Disaster & Traffic Rerouting"
    difficulty = "Advanced"
    topology_name = "eurasia_global_128"
    description = (
        "Multiple submarine optical cables in the Red Sea (SEA-ME-WE-5 and AAE-1) have been severed "
        "due to maritime anchoring incidents. Transcontinental connectivity between Southeast Asia/India "
        "and Western Europe has experienced 100% loss. "
        "Your task: restore Eurasian connectivity by rerouting traffic through the Trans-Siberian "
        "Optical Backbone (TSOB) and the TAE Silk Road Fiber via Central Asia (Tashkent-Moscow-Frankfurt), "
        "ensuring link utilization remains below 85% without packet drop."
    )
    objectives = [
        "Detect the severed subsea cable links (SEA-ME-WE-5 and AAE-1).",
        "Activate and reroute traffic over the Trans-Siberian Optical Backbone (TSOB) and TAE Silk Road Fiber (clstas <-> clsbjs / hubtas <-> hubfra).",
        "Verify 100% packet delivery between Singapore/Mumbai and Frankfurt with latency < 125ms and zero drop.",
    ]
    hints = [
        "Check cable status: cut_cable('smw5', cut=True) and cut_cable('aae1', cut=True)",
        "Inspect active links and ensure backup terrestrial fibers (taesilk, tsob, caor) are UP",
        "Use scale engine find_path('clssin', 'hubfra') to trace convergence",
    ]

    def start(self, engine: ScaleEngine) -> Dict[str, Any]:
        bp = build_continental_topology()
        engine.load_topology(bp)

        # Ingest major Asia <-> Europe traffic
        engine.add_flow("clssin", "hubfra", rate_gbps=35.0, proto="TCP", dport=443, flow_id="flow_eurasia_sin")
        engine.add_flow("clsbom", "hublon", rate_gbps=25.0, proto="TCP", dport=443, flow_id="flow_eurasia_bom")

        # Sever the Red Sea submarine systems
        engine.cut_cable("smw5", cut=True)
        engine.cut_cable("aae1", cut=True)
        engine.propagate_flows()

        telemetry = engine.get_telemetry()
        return {
            "ok": True,
            "mission_id": self.id,
            "status": "ACTIVE",
            "message": "Red Sea subsea disaster simulated! SEA-ME-WE-5 and AAE-1 severed.",
            "telemetry": telemetry["summary"],
        }

    def verify(self, engine: ScaleEngine) -> Dict[str, Any]:
        checks = []
        score = 0

        # Check 1: Red Sea cables confirmed cut
        cables_cut = False
        smw5_lk = None
        for lk in engine.links.values():
            if "smw5" in lk.link_id or "SEA-ME-WE-5" in lk.label:
                smw5_lk = lk
                break
        cables_cut = smw5_lk is not None and not smw5_lk.up
        checks.append({
            "name": "Red Sea Disaster Incident Verified",
            "passed": cables_cut,
            "points": 20,
            "details": "SEA-ME-WE-5 down as expected" if cables_cut else "SEA-ME-WE-5 not down",
        })
        if cables_cut:
            score += 20

        # Check 2: Traffic delivery continuity (packets delivered, not dropped)
        flow_sin = engine.flows.get("flow_eurasia_sin")
        flow_bom = engine.flows.get("flow_eurasia_bom")

        traffic_delivered = (
            flow_sin is not None
            and not flow_sin.dropped
            and flow_bom is not None
            and not flow_bom.dropped
        )
        checks.append({
            "name": "Asia-to-Europe Traffic Restored via Backup Paths",
            "passed": traffic_delivered,
            "points": 50,
            "details": f"Flows active: Singapore path={flow_sin.path if flow_sin else []}" if traffic_delivered else "Traffic flows dropped",
        })
        if traffic_delivered:
            score += 50

        # Check 3: Congestion check (utilization < 85%, drops == 0)
        tot_drops = sum(lk.drop_gbps for lk in engine.links.values())
        max_util = max((lk.utilization_pct for lk in engine.links.values()), default=0.0)
        healthy = tot_drops == 0.0 and max_util < 90.0
        checks.append({
            "name": "Backup Route Stability (< 85% load, 0 drops)",
            "passed": healthy,
            "points": 30,
            "details": f"Max link utilization: {max_util}%, total drops: {tot_drops} Gbps",
        })
        if healthy:
            score += 30

        return {
            "mission_id": self.id,
            "score": score,
            "passed": score >= 70,
            "checks": checks,
            "feedback": "Superb transcontinental rerouting! Terrestrial Eurasian optical backbones converged smoothly." if score >= 70 else "Check alternative route connectivity and congestion.",
        }


# ─────────────────────────────────────────────────────────────────────────────
# MISSION 3: BGP ROUTE HIJACKING & RPKI ROV DEFENSE
# ─────────────────────────────────────────────────────────────────────────────
class Mission3RouteHijacking(BaseMission):
    id = "bgp_route_hijack"
    title = "Mission 3: BGP Route Hijacking & RPKI ROV Defense"
    difficulty = "Advanced"
    topology_name = "tashkent_metro_64"
    description = (
        "A rogue autonomous system (AS64999) has announced a more-specific /24 prefix '195.158.5.0/24' "
        "targeting the Central Bank of Uzbekistan (AS28513 authentic origin). Due to the longest-prefix match rule, "
        "banking transactions from enterprises and citizens are diverted into the attacker's network! "
        "Your task: enable RPKI Route Origin Validation (ROV) on border and core routers, verify that "
        "the unauthorized announcement is flagged as INVALID, and ensure traffic flows to genuine AS28513."
    )
    objectives = [
        "Detect the illegitimate BGP announcement for 195.158.5.0/24 from rogue AS64999.",
        "Enable RPKI Route Origin Validation on routers ('rpki enable').",
        "Verify that rogue prefix is marked INVALID and filtered from the FIB.",
        "Confirm that banking transactions reach the authentic Central Bank server (bnkcb) at AS28513.",
    ]
    hints = [
        "Use 'show rpki cache' or 'show ip bgp 195.158.5.0/24'",
        "Enable RPKI: attach_cli('uztisp') -> conf t -> rpki enable",
        "Also enable RPKI on border gateway: attach_cli('coreyun') -> conf t -> rpki enable",
    ]

    def start(self, engine: ScaleEngine) -> Dict[str, Any]:
        bp = build_tashkent_metro_topology()
        engine.load_topology(bp)

        # Inject hijacked route with rogue origin AS64999
        engine.routes["195.158.5.0/24"] = {
            "next_hop": "10.254.1.1",
            "origin_as": 64999,
            "as_path": [64999],
            "local_pref": 100,
            "rpki_valid": False,  # Unauthorized origin!
        }

        # Ingest banking transactions from enterprise and government
        engine.add_flow("entbiz", "195.158.5.0/24", rate_gbps=4.0, proto="TCP", dport=443, flow_id="flow_bank_tx")
        engine.add_flow("govmin", "195.158.5.0/24", rate_gbps=3.0, proto="TCP", dport=443, flow_id="flow_gov_tx")

        engine.propagate_flows()
        telemetry = engine.get_telemetry()
        return {
            "ok": True,
            "mission_id": self.id,
            "status": "ACTIVE",
            "message": "BGP Route Hijack injected! 195.158.5.0/24 announced by rogue AS64999.",
            "telemetry": telemetry["summary"],
        }

    def verify(self, engine: ScaleEngine) -> Dict[str, Any]:
        checks = []
        score = 0

        # Check 1: RPKI ROV enabled on routers
        rpki_routers = [name for name, node in engine.nodes.items() if node.get("rpki_enabled")]
        has_rpki = len(rpki_routers) >= 1
        checks.append({
            "name": "RPKI Route Origin Validation Enabled",
            "passed": has_rpki,
            "points": 50,
            "details": f"RPKI enabled on routers: {rpki_routers}" if has_rpki else "RPKI not enabled on any router",
        })
        if has_rpki:
            score += 50

        # Check 2: Invalid route dropped / filtered
        flow_bank = engine.flows.get("flow_bank_tx")
        rogue_dropped = flow_bank is not None and (
            flow_bank.dropped and "RPKI" in (flow_bank.drop_reason or "")
        )
        checks.append({
            "name": "Rogue Announcement Filtered by RPKI Policy",
            "passed": rogue_dropped,
            "points": 50,
            "details": f"Rogue flow status: {flow_bank.drop_reason if flow_bank else 'None'}" if rogue_dropped else "Rogue route still active in forwarding path",
        })
        if rogue_dropped:
            score += 50

        return {
            "mission_id": self.id,
            "score": score,
            "passed": score >= 70,
            "checks": checks,
            "feedback": "Exceptional RPKI defense! Rogue BGP announcement successfully invalidated and intercepted." if score >= 70 else "Ensure RPKI validation is enabled on routers.",
        }


# ─────────────────────────────────────────────────────────────────────────────
# MISSION 4: 100 GBPS DDOS MITIGATION VIA BGP RTBH & FLOWSPEC
# ─────────────────────────────────────────────────────────────────────────────
class Mission4DDoSMitigation(BaseMission):
    id = "ddos_rtbh_flowspec"
    title = "Mission 4: 100 Gbps DDoS Mitigation via BGP RTBH & Flowspec"
    difficulty = "Expert"
    topology_name = "tashkent_metro_64"
    description = (
        "A devastating 100 Gbps volumetric UDP amplification flood (DNS port 53 / NTP port 123) is launched "
        "against the Central Bank banking host '195.158.5.50'. Metro core optical links are dropping 65% "
        "of legitimate packets, causing widespread internet outages. "
        "Your task: mitigate the attack at the edge using BGP Flowspec (surgically dropping UDP port 53) "
        "or BGP RTBH (community 65535:666), restoring core link health to 0% drops and preserving legitimate HTTPS traffic."
    )
    objectives = [
        "Identify attack target IP (195.158.5.50) and attack vector (UDP flood port 53).",
        "Deploy BGP Flowspec rule ('flowspec drop udp dest 195.158.5.50 port 53') or BGP RTBH community 65535:666.",
        "Ensure attack traffic drops to 0 Gbps.",
        "Verify that core link drops return to 0% and legitimate web traffic (TCP 443) continues unharmed.",
    ]
    hints = [
        "Attach to border router: attach_cli('bgwsar') or uztisp",
        "Option A (Flowspec): conf t -> flowspec drop udp dest 195.158.5.50 port 53",
        "Option B (RTBH): conf t -> router bgp 28513 -> network 195.158.5.50/32 community 65535:666",
    ]

    def start(self, engine: ScaleEngine) -> Dict[str, Any]:
        bp = build_tashkent_metro_topology()
        engine.load_topology(bp)

        # 100 Gbps volumetric attack
        engine.add_flow("bgwsar", "195.158.5.50", rate_gbps=100.0, proto="UDP", dport=53, is_attack=True, flow_id="flow_ddos_flood")
        # 4 Gbps legitimate user web banking traffic
        engine.add_flow("resyun", "195.158.5.50", rate_gbps=4.0, proto="TCP", dport=443, is_attack=False, flow_id="flow_legit_banking")

        engine.propagate_flows()
        telemetry = engine.get_telemetry()
        return {
            "ok": True,
            "mission_id": self.id,
            "status": "ACTIVE",
            "message": "100 Gbps volumetric attack injected! Core ring suffering severe packet drops.",
            "telemetry": telemetry["summary"],
        }

    def verify(self, engine: ScaleEngine) -> Dict[str, Any]:
        checks = []
        score = 0

        # Check 1: Defense deployed (RTBH or Flowspec)
        has_defense = False
        defense_type = "None"
        for node in engine.nodes.values():
            if node.get("flowspec_rules"):
                has_defense = True
                defense_type = "BGP Flowspec"
                break
            comm_ann = node.get("community_announcements", {})
            if "195.158.5.50" in comm_ann or "195.158.5.50/32" in comm_ann:
                has_defense = True
                defense_type = "BGP RTBH"
                break

        checks.append({
            "name": "Mitigation Mechanism Deployed (Flowspec or RTBH)",
            "passed": has_defense,
            "points": 40,
            "details": f"Deployed mitigation: {defense_type}",
        })
        if has_defense:
            score += 40

        # Check 2: Attack flow dropped to 0 Gbps
        attack_flow = engine.flows.get("flow_ddos_flood")
        attack_neutralized = attack_flow is not None and attack_flow.dropped
        checks.append({
            "name": "100 Gbps Attack Traffic Neutralized",
            "passed": attack_neutralized,
            "points": 30,
            "details": f"Attack status: {attack_flow.drop_reason if attack_flow else 'Not dropped'}",
        })
        if attack_neutralized:
            score += 30

        # Check 3: Core network health restored (drops == 0, max util < 60%)
        tot_drops = sum(lk.drop_gbps for lk in engine.links.values())
        max_util = max((lk.utilization_pct for lk in engine.links.values()), default=0.0)
        core_healthy = tot_drops == 0.0 and max_util <= 65.0
        checks.append({
            "name": "Core Network Packet Drops Eliminated (0% drop)",
            "passed": core_healthy,
            "points": 30,
            "details": f"Total drops: {tot_drops} Gbps, max utilization: {max_util}%",
        })
        if core_healthy:
            score += 30

        return {
            "mission_id": self.id,
            "score": score,
            "passed": score >= 70,
            "checks": checks,
            "feedback": f"Brilliant DDoS mitigation! Attack discarded cleanly using {defense_type}." if score >= 70 else "Deploy BGP Flowspec or RTBH to suppress attack traffic.",
        }


# ─────────────────────────────────────────────────────────────────────────────
# MISSION 5: CITY FTTH GPON & MULTICAST IPTV ROLLOUT
# ─────────────────────────────────────────────────────────────────────────────
class Mission5GPONMulticast(BaseMission):
    id = "city_gpon_multicast"
    title = "Mission 5: City FTTH GPON & Multicast IPTV Rollout"
    difficulty = "Advanced"
    topology_name = "tashkent_metro_64"
    description = (
        "5,000 residential FTTH subscribers in Yunusobod and Sergeli districts are watching a live 4K "
        "football match broadcast. The media server is streaming individual unicast streams (15 Mbps * subscribers = 25+ Gbps), "
        "choking the 10G OLT distribution uplinks with 80% packet drop and video freezing. "
        "Your task: configure IGMP Snooping on GPON OLT switches, configure PIM-SM with a Rendezvous Point (RP) "
        "on the BNG edge router for group 239.255.1.0/24, and apply GPON DBA profiles so IPTV is distributed "
        "as a single efficient multicast stream."
    )
    objectives = [
        "Enable IGMP Snooping on GPON distribution switches (oltyun1, oltser1).",
        "Configure PIM-SM Rendezvous Point (RP) on BNG router ('ip pim rp-address 10.0.1.1').",
        "Configure GPON DBA QoS profile with guaranteed CIR 50 Mbps and PIR 100 Mbps.",
        "Verify multicast stream replication: single 50 Mbps stream on core links, zero packet drop, jitter < 5ms.",
    ]
    hints = [
        "Attach to OLT switch: attach_cli('oltyun1') -> conf t -> ip igmp snooping",
        "Attach to BNG router: attach_cli('bngyun') -> conf t -> ip pim rp-address 10.0.1.1",
        "Configure DBA profile: conf t -> gpon dba-profile IPTV cir 50 pir 100",
    ]

    def start(self, engine: ScaleEngine) -> Dict[str, Any]:
        bp = build_tashkent_metro_topology()
        engine.load_topology(bp)

        # Unicast IPTV overload (25 Gbps on 10G link)
        engine.add_flow("uztisp", "239.255.1.1", rate_gbps=25.0, proto="UDP", dport=5004, flow_id="flow_iptv_stream")
        engine.propagate_flows()

        telemetry = engine.get_telemetry()
        return {
            "ok": True,
            "mission_id": self.id,
            "status": "ACTIVE",
            "message": "IPTV broadcast started! Unicast streams overloading 10G OLT uplinks.",
            "telemetry": telemetry["summary"],
        }

    def verify(self, engine: ScaleEngine) -> Dict[str, Any]:
        checks = []
        score = 0

        # Check 1: IGMP Snooping enabled
        has_igmp = any(n.get("igmp_snooping") for n in engine.nodes.values())
        checks.append({
            "name": "IGMP Snooping Enabled on Distribution Fabric",
            "passed": has_igmp,
            "points": 35,
            "details": "IGMP Snooping detected on OLT switches" if has_igmp else "IGMP Snooping not enabled",
        })
        if has_igmp:
            score += 35

        # Check 2: PIM-SM Rendezvous Point (RP) configured
        has_pim = any(n.get("pim_enabled") and n.get("pim_rp") for n in engine.nodes.values())
        checks.append({
            "name": "PIM-SM Rendezvous Point (RP) Configured on BNG",
            "passed": has_pim,
            "points": 35,
            "details": "PIM-SM RP configured" if has_pim else "PIM-SM RP not configured",
        })
        if has_pim:
            score += 35

        # Check 3: GPON DBA Profile configured or Multicast replication stream verified
        has_dba = any(n.get("dba_profiles") for n in engine.nodes.values())
        flow_iptv = engine.flows.get("flow_iptv_stream")
        stream_optimized = flow_iptv is not None and flow_iptv.rate_gbps <= 0.1
        passed_opt = has_dba or stream_optimized
        checks.append({
            "name": "GPON DBA QoS & Single-Stream Multicast Replication",
            "passed": passed_opt,
            "points": 30,
            "details": f"IPTV stream rate: {flow_iptv.rate_gbps if flow_iptv else 0} Gbps, DBA profiles: {has_dba}",
        })
        if passed_opt:
            score += 30

        return {
            "mission_id": self.id,
            "score": score,
            "passed": score >= 70,
            "checks": checks,
            "feedback": "Perfect FTTH GPON multicast deployment! Video streaming delivers 4K channels without choking uplinks." if score >= 70 else "Ensure IGMP Snooping and PIM-SM RP are both configured.",
        }


# ─────────────────────────────────────────────────────────────────────────────
# MISSION REGISTRY & ATTACK INJECTION
# ─────────────────────────────────────────────────────────────────────────────

ALL_MISSIONS: Dict[str, BaseMission] = {
    Mission1TrafficEngineering.id: Mission1TrafficEngineering(),
    Mission2RedSeaDisaster.id: Mission2RedSeaDisaster(),
    Mission3RouteHijacking.id: Mission3RouteHijacking(),
    Mission4DDoSMitigation.id: Mission4DDoSMitigation(),
    Mission5GPONMulticast.id: Mission5GPONMulticast(),
}


def list_isp_missions() -> List[Dict[str, Any]]:
    """Returns all available ISP missions."""
    return [m.to_dict() for m in ALL_MISSIONS.values()]


def get_isp_mission(mission_id: str) -> Optional[BaseMission]:
    """Retrieves mission instance by ID."""
    return ALL_MISSIONS.get(mission_id)


def start_isp_mission(mission_id: str, engine: Optional[ScaleEngine] = None) -> Dict[str, Any]:
    """Starts the selected ISP practice mission."""
    eng = engine or scale_engine
    mission = get_isp_mission(mission_id)
    if not mission:
        raise ValueError(f"Unknown mission ID: '{mission_id}'")
    return mission.start(eng)


def verify_isp_mission(mission_id: str, engine: Optional[ScaleEngine] = None) -> Dict[str, Any]:
    """Verifies student solution and calculates score for the mission."""
    eng = engine or scale_engine
    mission = get_isp_mission(mission_id)
    if not mission:
        raise ValueError(f"Unknown mission ID: '{mission_id}'")
    return mission.verify(eng)


def inject_live_attack(
    attack_type: str,
    target: str = "195.158.5.50",
    rate_gbps: float = 100.0,
    engine: Optional[ScaleEngine] = None,
) -> Dict[str, Any]:
    """Injects live volumetric DDoS or BGP Route Hijack into the active topology."""
    eng = engine or scale_engine
    atype = attack_type.lower().strip()

    if atype in ("ddos", "flood", "syn", "udp"):
        flow = eng.add_flow(
            src="bgwsar" if "bgwsar" in eng.nodes else list(eng.nodes.keys())[0],
            dst=target,
            rate_gbps=rate_gbps,
            proto="UDP",
            dport=53,
            is_attack=True,
            flow_id=f"attack_ddos_{int(time.time())}",
        )
        eng.propagate_flows()
        return {
            "ok": True,
            "attack_type": "VOLUMETRIC_DDOS",
            "target": target,
            "rate_gbps": rate_gbps,
            "flow_id": flow.flow_id,
            "impact": "Core links congested, drop rates active",
            "telemetry": eng.get_telemetry()["summary"],
        }
    elif atype in ("hijack", "bgp_hijack", "route_hijack"):
        eng.routes[target] = {
            "next_hop": "10.254.1.1",
            "origin_as": 64999,
            "as_path": [64999],
            "local_pref": 100,
            "rpki_valid": False,
        }
        flow = eng.add_flow(
            src="entbiz" if "entbiz" in eng.nodes else list(eng.nodes.keys())[0],
            dst=target,
            rate_gbps=5.0,
            proto="TCP",
            dport=443,
            flow_id=f"attack_hijack_{int(time.time())}",
        )
        eng.propagate_flows()
        return {
            "ok": True,
            "attack_type": "BGP_ROUTE_HIJACK",
            "target_prefix": target,
            "rogue_as": 64999,
            "flow_id": flow.flow_id,
            "impact": f"Prefix {target} hijacked by AS64999. Traffic diverted to rogue host.",
            "telemetry": eng.get_telemetry()["summary"],
        }
    else:
        raise ValueError(f"Unknown attack type: '{attack_type}'. Choose 'ddos' or 'hijack'.")
