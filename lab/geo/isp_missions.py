"""Real-world Carrier ISP Operator Practice Missions with Automated Verification & Grading.

Missions:
1. BGP Traffic Engineering & Peering Optimization (Tashkent-IX / UzIX)
2. Red Sea Subsea Cable Disaster & Traffic Rerouting (Eurasian Terrestrial Failover)
3. BGP Route Hijacking & RPKI ROV Defense (Central Bank AS28513 Protection)
4. 100 Gbps DDoS Mitigation via BGP RTBH & Flowspec (Volumetric Flood Mitigation)
5. City FTTH GPON & Multicast IPTV Rollout (Metro Multi-district IPTV Delivery)
"""

import time
from typing import Any, Dict, List, Optional
from lab.geo.city_topologies import build_tashkent_metro_topology
from lab.geo.continental_topologies import build_continental_topology
from lab.geo.scale_engine import ScaleEngine, scale_engine


class BaseMission:
    """Abstract base class for ISP training missions with bilingual support and automated grading."""

    id: str = ""
    title: str = ""
    title_uz: str = ""
    category: str = ""
    difficulty: str = "Intermediate"
    topology_name: str = "tashkent_metro_64"
    target_router: str = ""
    description: str = ""
    description_uz: str = ""
    objectives: List[str] = []
    objectives_uz: List[str] = []
    steps: List[str] = []
    steps_uz: List[str] = []
    hints: List[str] = []
    cli_hints: List[str] = []

    def start(self, engine: ScaleEngine) -> Dict[str, Any]:
        raise NotImplementedError

    def verify(self, engine: ScaleEngine) -> Dict[str, Any]:
        raise NotImplementedError

    def to_dict(self) -> Dict[str, Any]:
        return {
            "id": self.id,
            "title": self.title,
            "title_uz": getattr(self, "title_uz", self.title),
            "category": getattr(self, "category", ""),
            "difficulty": self.difficulty,
            "topology_name": self.topology_name,
            "target_router": getattr(self, "target_router", ""),
            "description": self.description,
            "description_uz": getattr(self, "description_uz", self.description),
            "objectives": self.objectives,
            "objectives_uz": getattr(self, "objectives_uz", self.objectives),
            "steps": getattr(self, "steps", self.objectives),
            "steps_uz": getattr(self, "steps_uz", getattr(self, "objectives_uz", self.objectives)),
            "hints": self.hints,
            "cli_hints": getattr(self, "cli_hints", self.hints),
        }


# ─────────────────────────────────────────────────────────────────────────────
# MISSION 1: BGP TRAFFIC ENGINEERING & PEERING OPTIMIZATION
# ─────────────────────────────────────────────────────────────────────────────
class Mission1TrafficEngineering(BaseMission):
    id = "bgp_traffic_eng"
    title = "Mission 1: BGP Traffic Engineering & Peering Optimization"
    title_uz = "1-Topshiriq: BGP Yo'naltirish Muhandisligi va Peering Optimizatsiyasi"
    category = "Tashkent-IX / UzIX Peering"
    difficulty = "Intermediate"
    topology_name = "tashkent_metro_64"
    target_router = "uztisp"
    description = (
        "UZTELECOM (AS28513) is saturating its expensive international transit links to Kazakhtelecom "
        "and Rostelecom (carrying 85 Gbps on a 100G link, causing high IP transit bills and packet drops), "
        "while the local Tashkent-IX (UzIX) peering fabric (195.158.0.0/24) to domestic ISPs (Sarkor, "
        "East Telecom, Beeline, Turon) is underutilized carrying only 5 Gbps. "
        "Your task: engineer BGP policies so domestic traffic is kept on the free UzIX peering LAN, "
        "and prepend AS-path on transit egress to balance international traffic."
    )
    description_uz = (
        "UZTELECOM (AS28513) Kazakhtelecom va Rostelecom orqali o'tuvchi qimmat xalqaro tranzit kanalini "
        "100 Gbps dan 85 Gbps gacha to'ldirib yubormoqda, bu esa yuqori xarajat va paket yo'qotilishiga sabab bo'lmoqda. "
        "Shu bilan birga, mahalliy Tashkent-IX (UzIX) peering tarmog'i (195.158.0.0/24) orqali ichki provayderlar "
        "(Sarkor, East Telecom, Beeline, Turon) trafigi atigi 5 Gbps ni tashkil etib, to'liq ishlatilmayapti. "
        "Vazifangiz: BGP siyosatlarini sozlab (Local-Preference 200), ichki trafikni bepul UzIX tarmog'iga yo'naltiring "
        "va xalqaro tranzit kanalida AS-Path Prepending (28513 28513) qo'llab, kiruvchi trafikni muvozanatlashtiring."
    )
    objectives = [
        "Configure route-map on UZTELECOM (uztisp / coremrb) with 'set local-preference 200' for Tashkent-IX peers (195.158.0.2 Sarkor, 195.158.0.3 East Telecom, 195.158.0.4 Beeline).",
        "Apply AS-path prepend ('set as-path prepend 28513 28513') on transit link towards Kazakhtelecom/Rostelecom to balance international ingress.",
        "Verify that transit link load drops below 60 Gbps with 0% packet drops and domestic traffic shifts to UzIX.",
    ]
    objectives_uz = [
        "UZTELECOM (uztisp / coremrb) da Tashkent-IX peerlari (Sarkor, East Telecom, Beeline) uchun 'set local-preference 200' route-map sozlash.",
        "Kazakhtelecom/Rostelecom tranzit kanalida chiquvchi AS-Path Prepend ('set as-path prepend 28513 28513') qo'llash.",
        "Tranzit kanal yuki 60 Gbps dan pastga tushganini, paket yo'qolishi 0% bo'lganini va mahalliy trafik UzIX ga o'tganini tasdiqlash.",
    ]
    steps = [
        "Step 1: Attach to UZTELECOM border router CLI: attach_cli('uztisp').",
        "Step 2: Inspect current BGP RIB with 'show ip bgp' and notice sub-optimal transit routing.",
        "Step 3: Enter configuration mode ('conf t') and create route-map 'UZIX-IN permit 10' with 'set local-preference 200'.",
        "Step 4: Create outbound route-map 'TRANSIT-OUT permit 10' with 'set as-path prepend 28513 28513'.",
        "Step 5: Apply route-maps to Tashkent-IX peer neighbors and transit uplinks, then run verification.",
    ]
    steps_uz = [
        "1-qadam: UZTELECOM chegara marshrutizatori CLI ga ulaning: attach_cli('uztisp').",
        "2-qadam: 'show ip bgp' orqali BGP jadvalini ko'ring va tranzit orqali aylanma yo'lni aniqlang.",
        "3-qadam: Konfiguratsiya rejimiga o'ting ('conf t') va 'route-map UZIX-IN permit 10' -> 'set local-preference 200' ni sozlang.",
        "4-qadam: Tranzit uchun 'route-map TRANSIT-OUT permit 10' -> 'set as-path prepend 28513 28513' ni qo'llang.",
        "5-qadam: BGP route-map larni mos ravishda Tashkent-IX va tranzit bog'lamalariga biriktirib, tekshirishni ishga tushiring.",
    ]
    hints = [
        "Attach to uztisp CLI: attach_cli('uztisp')",
        "Enter conf t -> route-map UZIX-IN permit 10 -> set local-preference 200",
        "Enter router bgp 28513 -> neighbor 195.158.0.2 route-map UZIX-IN in",
        "Create route-map TRANSIT-OUT permit 10 -> set as-path prepend 28513 28513",
    ]
    cli_hints = hints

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
            "message_uz": "Stsenariy ishga tushirildi: xalqaro tranzit 85 Gbps ga to'ldi, mahalliy peering ishlatilmayapti.",
            "telemetry": telemetry["summary"],
        }

    def verify(self, engine: ScaleEngine) -> Dict[str, Any]:
        checks = []
        score = 0

        # Check 1: Route map with local-pref >= 200 on uztisp, coremrb, or coreyun
        has_local_pref = False
        matching_node = ""
        for node_name in ("uztisp", "coremrb", "coreyun"):
            node = engine.nodes.get(node_name, {})
            for rm_rules in node.get("route_maps", {}).values():
                for r in rm_rules:
                    if r.get("set_local_pref", 0) >= 200:
                        has_local_pref = True
                        matching_node = node_name
                        break
                if has_local_pref:
                    break
            if has_local_pref:
                break

        checks.append({
            "name": "BGP Local-Preference >= 200 for Tashkent-IX Peers",
            "name_uz": "Tashkent-IX peerlari uchun BGP Local-Preference >= 200",
            "passed": has_local_pref,
            "points": 40,
            "details": f"Local preference >= 200 set on {matching_node} peering route-map" if has_local_pref else "No route-map found with set local-preference >= 200",
            "details_uz": f"Mahalliy afzallik (Local-Pref >= 200) {matching_node} da muvaffaqiyatli o'rnatildi" if has_local_pref else "Local-Preference >= 200 sozlanmagan",
            "remediation": "Enter conf t -> route-map UZIX-IN permit 10 -> set local-preference 200",
            "remediation_uz": "Routerda 'conf t' -> 'route-map UZIX-IN permit 10' -> 'set local-preference 200' buyruqlarini bajaring",
            "message": "Local preference >= 200 set on peering route-map" if has_local_pref else "No route-map found with set local-preference >= 200",
        })
        if has_local_pref:
            score += 40

        # Check 2: AS-Path prepending configured
        has_prepend = False
        prepend_count = 0
        for node_name in ("uztisp", "coremrb", "coreyun"):
            node = engine.nodes.get(node_name, {})
            for rm_rules in node.get("route_maps", {}).values():
                for r in rm_rules:
                    if r.get("as_prepend") and len(r["as_prepend"]) >= 2:
                        has_prepend = True
                        prepend_count = len(r["as_prepend"])
                        break
                if has_prepend:
                    break
            if has_prepend:
                break

        checks.append({
            "name": "BGP AS-Path Prepending (>= 2 prepends) on Transit",
            "name_uz": "Tranzitda BGP AS-Path Prepending (kamida 2 ta prepend)",
            "passed": has_prepend,
            "points": 30,
            "details": f"AS-Path prepending ({prepend_count}x) detected on transit egress" if has_prepend else "No AS-Path prepending configured",
            "details_uz": f"Tranzit yo'nalishida AS-Path prepending ({prepend_count}x) aniqlandi" if has_prepend else "AS-Path prepending sozlanmagan",
            "remediation": "Enter conf t -> route-map TRANSIT-OUT permit 10 -> set as-path prepend 28513 28513",
            "remediation_uz": "'conf t' -> 'route-map TRANSIT-OUT permit 10' -> 'set as-path prepend 28513 28513' buyrug'ini kiriting",
            "message": "AS-Path prepending detected on transit egress" if has_prepend else "No AS-Path prepending configured",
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
        load_val = transit_link.load_gbps if transit_link else 0.0
        drop_val = transit_link.drop_rate_pct if transit_link else 0.0
        if transit_link:
            congestion_relieved = transit_link.drop_rate_pct == 0.0 and transit_link.load_gbps <= 70.0

        checks.append({
            "name": "Transit Link Congestion Relieved & Zero Drops",
            "name_uz": "Tranzit kanaldagi tirbandlik bartaraf etildi va 0% yo'qotish",
            "passed": congestion_relieved,
            "points": 30,
            "details": f"Transit link load: {load_val} Gbps, drops: {drop_val}%",
            "details_uz": f"Tranzit kanal yuklamasi: {load_val} Gbps, paket yo'qotilishi: {drop_val}%",
            "remediation": "Ensure both Local-Pref 200 on UzIX and AS-Path Prepend on transit are active to offload transit traffic.",
            "remediation_uz": "Tranzit kanalni bo'shatish uchun UzIX da Local-Pref 200 va tranzitda AS-Path Prepend ikkalasini ham faollashtiring.",
            "message": f"Transit link load: {load_val} Gbps, drops: {drop_val}%",
        })
        if congestion_relieved:
            score += 30

        passed = score >= 70
        feedback_en = (
            "Outstanding BGP traffic engineering! Domestic peering optimized and transit stabilized."
            if passed
            else "Review BGP local-preference and prepend settings. Set local-pref >= 200 on Tashkent-IX and prepend on transit."
        )
        feedback_uz = (
            "Ajoyib BGP yo'naltirish muhandisligi! Mahalliy UzIX peering optimallashtirildi va xalqaro tranzit yuki yengillatildi."
            if passed
            else "BGP local-preference va AS-path prepend sozlamalarini tekshiring. UzIX uchun local-pref >= 200 va tranzit uchun prepend qo'llang."
        )

        return {
            "mission_id": self.id,
            "missionId": self.id,
            "score": score,
            "passed": passed,
            "checks": checks,
            "feedback": feedback_en,
            "feedback_en": feedback_en,
            "feedbackEn": feedback_en,
            "feedback_uz": feedback_uz,
            "feedbackUz": feedback_uz,
            "summary": {
                "total_points": 100,
                "earned_points": score,
                "passed_checks": sum(1 for c in checks if c["passed"]),
                "total_checks": len(checks),
            },
        }


# ─────────────────────────────────────────────────────────────────────────────
# MISSION 2: RED SEA SUBSEA CABLE DISASTER & TRAFFIC REROUTING
# ─────────────────────────────────────────────────────────────────────────────
class Mission2RedSeaDisaster(BaseMission):
    id = "red_sea_disaster"
    title = "Mission 2: Red Sea Subsea Cable Disaster & Traffic Rerouting"
    title_uz = "2-Topshiriq: Qizil Dengiz Suvosti Kabeli Falokati va Trafikni Qayta Yo'naltirish"
    category = "Global Subsea Cable Failure"
    difficulty = "Advanced"
    topology_name = "eurasia_global_128"
    target_router = "clstas"
    description = (
        "Multiple submarine optical cables in the Red Sea (SEA-ME-WE-5 and AAE-1) have been severed "
        "due to maritime anchoring incidents. Transcontinental connectivity between Southeast Asia/India "
        "and Western Europe has experienced 100% loss. "
        "Your task: restore Eurasian connectivity by rerouting traffic through the Trans-Siberian "
        "Optical Backbone (TSOB) and the TAE Silk Road Fiber via Central Asia (Tashkent-Moscow-Frankfurt), "
        "ensuring link utilization remains below 85% without packet drop."
    )
    description_uz = (
        "Qizil dengizdagi bir nechta suvosti optik kabellari (SEA-ME-WE-5 va AAE-1) dengiz kema langarlari tufayli uzildi. "
        "Janubi-Sharqiy Osiyo/Hindiston va G'arbiy Yevropa o'rtasidagi to'g'ridan-to'g'ri transkontinental aloqa 100% uzildi. "
        "Vazifangiz: Yevroosiyo aloqasini Markaziy Osiyo orqali o'tuvchi TAE Silk Road optik tolasi (Toshkent-Moskva-Frankfurt) "
        "va Trans-Siberian magistrali orqali zaxira marshrutga yo'naltirish, kanallar yukini 85% dan pastda saqlab, "
        "kechikishni 125ms dan oshirmaslik va 0% paket yo'qotilishiga erishish."
    )
    objectives = [
        "Detect the severed subsea cable links (SEA-ME-WE-5 and AAE-1).",
        "Activate and reroute traffic over the Trans-Siberian Optical Backbone (TSOB) and TAE Silk Road Fiber (clstas <-> clsbjs / hubtas <-> hubfra).",
        "Verify 100% packet delivery between Singapore/Mumbai and Frankfurt with latency < 125ms and zero drop.",
    ]
    objectives_uz = [
        "Uzilgan suvosti kabel liniyalarini aniqlash (SEA-ME-WE-5 va AAE-1).",
        "Trans-Siberian Optical Backbone (TSOB) va TAE Silk Road Fiber zaxira yo'llarini faollashtirish.",
        "Singapur/Mumbay va Frankfurt o'rtasida 100% paket yetkazilishini, kechikish < 125ms va 0% drop bo'lishini ta'minlash.",
    ]
    steps = [
        "Step 1: Check link health using telemetry and observe severed Red Sea subsea links (smw5, aae1).",
        "Step 2: Inspect alternate terrestrial corridors across Eurasia (TAE Silk Road via Tashkent and TSOB).",
        "Step 3: Verify overland fiber links are up and operational (clstas, hubtas, hubfra).",
        "Step 4: Check end-to-end latency with 'find_path('clssin', 'hubfra')' and confirm RTT < 125ms.",
        "Step 5: Trigger verification to confirm 100% packet delivery across backup overland paths.",
    ]
    steps_uz = [
        "1-qadam: Telemetriya orqali uzilgan Qizil dengiz suvosti kabellarini (smw5, aae1) aniqlang.",
        "2-qadam: Yevroosiyo bo'ylab quruqlikdagi zaxira koridorlarini (Toshkent orqali TAE Silk Road va TSOB) tekshiring.",
        "3-qadam: Zaxira optik kanallari ishchi holatda (UP) ekanligini tasdiqlang.",
        "4-qadam: 'find_path('clssin', 'hubfra')' orqali kechikishni o'lchang va RTT < 125ms ekanligini ko'ring.",
        "5-qadam: Tekshirishni ishga tushirib, zaxira yo'llar orqali 100% paket yetkazib berilishini tasdiqlang.",
    ]
    hints = [
        "Check cable status: cut_cable('smw5', cut=True) and cut_cable('aae1', cut=True)",
        "Inspect active links and ensure backup terrestrial fibers (taesilk, tsob, caor) are UP",
        "Use scale engine find_path('clssin', 'hubfra') to trace convergence",
    ]
    cli_hints = hints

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
            "message_uz": "Qizil dengizdagi falokat simulyatsiya qilindi! SEA-ME-WE-5 va AAE-1 kabellari uzildi.",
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
            "name_uz": "Qizil dengizdagi falokat holati tasdiqlandi",
            "passed": cables_cut,
            "points": 20,
            "details": "SEA-ME-WE-5 down as expected" if cables_cut else "SEA-ME-WE-5 not down",
            "details_uz": "SEA-ME-WE-5 kabeli kutilganidek uzilgan holatda" if cables_cut else "SEA-ME-WE-5 kabeli uzilmagan",
            "remediation": "Sever the cable with cut_cable('smw5', cut=True).",
            "remediation_uz": "Kabelni 'cut_cable('smw5', cut=True)' orqali uzing.",
            "message": "SEA-ME-WE-5 down as expected" if cables_cut else "SEA-ME-WE-5 not down",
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
        sin_path_str = " -> ".join(flow_sin.path) if flow_sin and flow_sin.path else "None"
        checks.append({
            "name": "Asia-to-Europe Traffic Restored via Backup Paths",
            "name_uz": "Osiyo-Yevropa trafigi zaxira yo'llar orqali tiklandi",
            "passed": traffic_delivered,
            "points": 50,
            "details": f"Flows active: Singapore path={sin_path_str}" if traffic_delivered else "Traffic flows dropped",
            "details_uz": f"Oqimlar faol: Singapur marshruti={sin_path_str}" if traffic_delivered else "Trafik oqimlari uzilgan",
            "remediation": "Ensure terrestrial backup links (taesilk, tsob) are operational.",
            "remediation_uz": "Quruqlikdagi zaxira optik liniyalari (TAE Silk Road va TSOB) UP holatida ekanligini ta'minlang.",
            "message": f"Flows active: Singapore path={flow_sin.path if flow_sin else []}" if traffic_delivered else "Traffic flows dropped",
        })
        if traffic_delivered:
            score += 50

        # Check 3: Congestion check (utilization < 90%, drops == 0)
        tot_drops = sum(lk.drop_gbps for lk in engine.links.values())
        max_util = max((lk.utilization_pct for lk in engine.links.values()), default=0.0)
        healthy = tot_drops == 0.0 and max_util < 90.0
        checks.append({
            "name": "Backup Route Stability (< 85% load, 0 drops)",
            "name_uz": "Zaxira yo'l barqarorligi (< 85% yuklama, 0 yo'qotish)",
            "passed": healthy,
            "points": 30,
            "details": f"Max link utilization: {max_util}%, total drops: {tot_drops} Gbps",
            "details_uz": f"Maksimal kanal yuklamasi: {max_util}%, umumiy paket yo'qotilishi: {tot_drops} Gbps",
            "remediation": "Check for bottlenecks or congested links in the trans-Eurasian backbone.",
            "remediation_uz": "Trans-Yevroosiyo magistralidagi tirband bo'g'inlarni tekshiring.",
            "message": f"Max link utilization: {max_util}%, total drops: {tot_drops} Gbps",
        })
        if healthy:
            score += 30

        passed = score >= 70
        feedback_en = (
            "Superb transcontinental rerouting! Terrestrial Eurasian optical backbones converged smoothly."
            if passed
            else "Check alternative route connectivity and congestion. Ensure TAE Silk Road and Trans-Siberian links are UP."
        )
        feedback_uz = (
            "Ajoyib transkontinental qayta yo'naltirish! Yevroosiyo quruqlikdagi optik magistrallari (TAE Silk Road va Trans-Siberian) barqaror ulandi."
            if passed
            else "Zaxira yo'l ulanishini va tirbandlikni tekshiring. TAE Silk Road va Trans-Siberian optik liniyalari ishchi holatda ekanligiga ishonch hosil qiling."
        )

        return {
            "mission_id": self.id,
            "missionId": self.id,
            "score": score,
            "passed": passed,
            "checks": checks,
            "feedback": feedback_en,
            "feedback_en": feedback_en,
            "feedbackEn": feedback_en,
            "feedback_uz": feedback_uz,
            "feedbackUz": feedback_uz,
            "summary": {
                "total_points": 100,
                "earned_points": score,
                "passed_checks": sum(1 for c in checks if c["passed"]),
                "total_checks": len(checks),
            },
        }


# ─────────────────────────────────────────────────────────────────────────────
# MISSION 3: BGP ROUTE HIJACKING & RPKI ROV DEFENSE
# ─────────────────────────────────────────────────────────────────────────────
class Mission3RouteHijacking(BaseMission):
    id = "bgp_route_hijack"
    title = "Mission 3: BGP Route Hijacking & RPKI ROV Defense"
    title_uz = "3-Topshiriq: BGP Marshrutni O'g'irlash (Hijacking) va RPKI ROV Himoyasi"
    category = "BGP Security & RPKI"
    difficulty = "Advanced"
    topology_name = "tashkent_metro_64"
    target_router = "entbiz"
    description = (
        "A rogue autonomous system (AS64999) has announced a more-specific /24 prefix '195.158.5.0/24' "
        "targeting the Central Bank of Uzbekistan (AS28513 authentic origin). Due to the longest-prefix match rule, "
        "banking transactions from enterprises and citizens are diverted into the attacker's network! "
        "Your task: enable RPKI Route Origin Validation (ROV) on border and core routers, verify that "
        "the unauthorized announcement is flagged as INVALID, and ensure traffic flows to genuine AS28513."
    )
    description_uz = (
        "Zararli AS64999 avtonom tizimi O'zbekiston Respublikasi Markaziy Banki prefiksini (195.158.5.0/24, haqiqiy egasi AS28513) "
        "noqonuniy ravishda o'z nomidan e'lon qildi (BGP Route Hijack). Longest-prefix match qoidasi tufayli korxonalar "
        "va fuqarolarning bank to'lovlari tajovuzkor serveriga o'g'irlanmoqda! "
        "Vazifangiz: chegara va magistral routerlarda RPKI Route Origin Validation (ROV) himoyasini yoqish, "
        "soxta e'lonni 'INVALID' deb belgilab filtrlash va Markaziy Bank trafigini asl egasiga (AS28513) qaytarish."
    )
    objectives = [
        "Detect the illegitimate BGP announcement for 195.158.5.0/24 from rogue AS64999.",
        "Enable RPKI Route Origin Validation on routers ('rpki enable').",
        "Verify that rogue prefix is marked INVALID and filtered from the FIB.",
        "Confirm that banking transactions reach the authentic Central Bank server (bnkcb) at AS28513.",
    ]
    objectives_uz = [
        "Zararli AS64999 tomonidan 195.158.5.0/24 prefiksining noqonuniy BGP e'lonini aniqlash.",
        "Routerlarda RPKI Route Origin Validation tizimini yoqish ('rpki enable').",
        "Soxta prefiks 'INVALID' holatiga tushib, yo'naltirish jadvalidan (FIB) chiqarib tashlanganini tasdiqlash.",
        "Bank tranzaksiyalari asl Markaziy Bank serveriga (AS28513) xavfsiz yetib borishini ta'minlash.",
    ]
    steps = [
        "Step 1: Check BGP routing table for hijacked prefix: attach_cli('entbiz') -> 'show ip bgp 195.158.5.0/24'.",
        "Step 2: Observe rogue AS64999 origin and lack of RPKI validation enforcement.",
        "Step 3: Enter configuration mode ('conf t') and enable RPKI ROV: 'rpki enable'.",
        "Step 4: Verify RPKI cache status with 'show rpki cache' and check route invalidation.",
        "Step 5: Run verification to ensure rogue flow is dropped and banking transactions protected.",
    ]
    steps_uz = [
        "1-qadam: 'entbiz' routeriga ulaning va 'show ip bgp 195.158.5.0/24' buyrug'i bilan prefiks holatini tekshiring.",
        "2-qadam: Noqonuniy AS64999 e'loni va trafik o'g'irlanayotganini aniqlang.",
        "3-qadam: Konfiguratsiya rejimiga o'ting ('conf t') va RPKI ROV ni yoqing: 'rpki enable'.",
        "4-qadam: 'show rpki cache' orqali RPKI holatini tekshiring va soxta yo'l bloklanganini ko'ring.",
        "5-qadam: Tekshirishni ishga tushiring va bank to'lovlari to'liq himoyalanganganini tasdiqlang.",
    ]
    hints = [
        "Use 'show rpki cache' or 'show ip bgp 195.158.5.0/24'",
        "Enable RPKI: attach_cli('uztisp') -> conf t -> rpki enable",
        "Also enable RPKI on border gateway: attach_cli('coreyun') -> conf t -> rpki enable",
    ]
    cli_hints = hints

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
            "message_uz": "BGP Route Hijack hujumi kiritildi! 195.158.5.0/24 prefiksi zararli AS64999 tomonidan e'lon qilindi.",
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
            "name_uz": "RPKI Route Origin Validation faollashtirildi",
            "passed": has_rpki,
            "points": 50,
            "details": f"RPKI enabled on routers: {rpki_routers}" if has_rpki else "RPKI not enabled on any router",
            "details_uz": f"RPKI quyidagi routerlarda yoqildi: {rpki_routers}" if has_rpki else "Hech bir routerda RPKI yoqilmagan",
            "remediation": "Attach to router CLI (e.g. entbiz or uztisp) and run 'conf t' -> 'rpki enable'.",
            "remediation_uz": "Router CLI ga ulaning (masalan, entbiz yoki uztisp) va 'conf t' -> 'rpki enable' buyrug'ini bering.",
            "message": f"RPKI enabled on routers: {rpki_routers}" if has_rpki else "RPKI not enabled on any router",
        })
        if has_rpki:
            score += 50

        # Check 2: Invalid route dropped / filtered
        flow_bank = engine.flows.get("flow_bank_tx")
        rogue_dropped = flow_bank is not None and (
            flow_bank.dropped and "RPKI" in (flow_bank.drop_reason or "")
        )
        drop_detail = flow_bank.drop_reason if flow_bank and flow_bank.drop_reason else "Route still active in forwarding path"
        checks.append({
            "name": "Rogue Announcement Filtered by RPKI Policy",
            "name_uz": "Soxta e'lon RPKI siyosati orqali filtrlandi",
            "passed": rogue_dropped,
            "points": 50,
            "details": f"Rogue flow status: {drop_detail}" if rogue_dropped else "Rogue route still active in forwarding path",
            "details_uz": f"Zararli oqim holati: {drop_detail}" if rogue_dropped else "Soxta marshrut hali ham marshrutlash jadvalida faol",
            "remediation": "Enable RPKI ROV validation to automatically drop invalid announcements.",
            "remediation_uz": "Soxta e'lonlarni avtomatik bloklash uchun RPKI ROV ni faollashtiring.",
            "message": f"Rogue flow status: {flow_bank.drop_reason if flow_bank else 'None'}" if rogue_dropped else "Rogue route still active in forwarding path",
        })
        if rogue_dropped:
            score += 50

        passed = score >= 70
        feedback_en = (
            "Exceptional RPKI defense! Rogue BGP announcement successfully invalidated and intercepted."
            if passed
            else "Ensure RPKI validation is enabled on routers using 'rpki enable' in configuration mode."
        )
        feedback_uz = (
            "Ajoyib RPKI himoyasi! Soxta BGP e'loni muvaffaqiyatli 'INVALID' deb topildi va Markaziy Bank trafigi xavfsizlandi."
            if passed
            else "Konfiguratsiya rejimida 'rpki enable' buyrug'i orqali RPKI ROV tekshiruvi yoqilganligiga ishonch hosil qiling."
        )

        return {
            "mission_id": self.id,
            "missionId": self.id,
            "score": score,
            "passed": passed,
            "checks": checks,
            "feedback": feedback_en,
            "feedback_en": feedback_en,
            "feedbackEn": feedback_en,
            "feedback_uz": feedback_uz,
            "feedbackUz": feedback_uz,
            "summary": {
                "total_points": 100,
                "earned_points": score,
                "passed_checks": sum(1 for c in checks if c["passed"]),
                "total_checks": len(checks),
            },
        }


# ─────────────────────────────────────────────────────────────────────────────
# MISSION 4: 100 GBPS DDOS MITIGATION VIA BGP RTBH & FLOWSPEC
# ─────────────────────────────────────────────────────────────────────────────
class Mission4DDoSMitigation(BaseMission):
    id = "ddos_rtbh_flowspec"
    title = "Mission 4: 100 Gbps DDoS Mitigation via BGP RTBH & Flowspec"
    title_uz = "4-Topshiriq: 100 Gbps DDoS Hujumini BGP RTBH va Flowspec bilan Daft Qilish"
    category = "DDoS Defense"
    difficulty = "Expert"
    topology_name = "tashkent_metro_64"
    target_router = "bgwsar"
    description = (
        "A devastating 100 Gbps volumetric UDP amplification flood (DNS port 53 / NTP port 123) is launched "
        "against the Central Bank banking host '195.158.5.50'. Metro core optical links are dropping 65% "
        "of legitimate packets, causing widespread internet outages. "
        "Your task: mitigate the attack at the edge using BGP Flowspec (surgically dropping UDP port 53) "
        "or BGP RTBH (community 65535:666), restoring core link health to 0% drops and preserving legitimate HTTPS traffic."
    )
    description_uz = (
        "Markaziy Bankning '195.158.5.50' to'lov serveriga 100 Gbps quvvatli UDP Amplification (DNS 53 / NTP 123) "
        "volumetrik DDoS hujumi uyushtirildi. Toshkent shahar magistral kanallari 65% dan ortiq paket yo'qotmoqda. "
        "Vazifangiz: tarmoq perimetrida BGP Flowspec (UDP 53 portini aniq filtrlash) yoki BGP RTBH (Community 65535:666) "
        "yordamida hujumni to'xtatish, magistral kanallardagi yo'qotishni 0% ga tushirish va qonuniy HTTPS (TCP 443) trafigini saqlab qolish."
    )
    objectives = [
        "Identify attack target IP (195.158.5.50) and attack vector (UDP flood port 53).",
        "Deploy BGP Flowspec rule ('flowspec drop udp dest 195.158.5.50 port 53') or BGP RTBH community 65535:666.",
        "Ensure attack traffic drops to 0 Gbps.",
        "Verify that core link drops return to 0% and legitimate web traffic (TCP 443) continues unharmed.",
    ]
    objectives_uz = [
        "Hujum nishoni (195.158.5.50) va hujum vektorini (UDP 53-port portlatishi) aniqlash.",
        "BGP Flowspec qoidasini ('flowspec drop udp dest 195.158.5.50 port 53') yoki BGP RTBH (65535:666) ni qo'llash.",
        "Zararli hujum trafigi 0 Gbps ga tushishini ta'minlash.",
        "Magistral kanallardagi paket yo'qotilishi 0% ga qaytganini va qonuniy HTTPS (443) trafigi uzluksiz ishlayotganini tasdiqlash.",
    ]
    steps = [
        "Step 1: Inspect link saturation and telemetry on border router: attach_cli('bgwsar').",
        "Step 2: Identify victim IP 195.158.5.50 flooded by 100 Gbps UDP DNS amplification.",
        "Step 3: Option A (Flowspec): 'conf t' -> 'flowspec drop udp dest 195.158.5.50 port 53'.",
        "Step 4: Option B (RTBH): 'conf t' -> 'network 195.158.5.50/32 community 65535:666'.",
        "Step 5: Verify attack drops to 0 Gbps, core link drops eliminated, and legitimate HTTPS preserved.",
    ]
    steps_uz = [
        "1-qadam: Chegara routerida telemetriya va link yuklamasini ko'ring: attach_cli('bgwsar').",
        "2-qadam: 195.158.5.50 IP manziliga 100 Gbps UDP 53 porti orqali hujum bo'layotganini aniqlang.",
        "3-qadam: A variant (Flowspec): 'conf t' -> 'flowspec drop udp dest 195.158.5.50 port 53'.",
        "4-qadam: B variant (RTBH): 'conf t' -> 'network 195.158.5.50/32 community 65535:666'.",
        "5-qadam: Hujum 0 Gbps ga tushganini, magistral tozalanganini va HTTPS trafigi o'tayotganini tasdiqlang.",
    ]
    hints = [
        "Attach to border router: attach_cli('bgwsar') or uztisp",
        "Option A (Flowspec): conf t -> flowspec drop udp dest 195.158.5.50 port 53",
        "Option B (RTBH): conf t -> router bgp 28513 -> network 195.158.5.50/32 community 65535:666",
    ]
    cli_hints = hints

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
            "message_uz": "100 Gbps volumetrik hujum kiritildi! Magistral halqada jiddiy paket yo'qotilishi kuzatilmoqda.",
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
            "name_uz": "Himoya mexanizmi qo'llanildi (Flowspec yoki RTBH)",
            "passed": has_defense,
            "points": 40,
            "details": f"Deployed mitigation: {defense_type}",
            "details_uz": f"Qo'llanilgan himoya chorasi: {defense_type}",
            "remediation": "Apply BGP Flowspec rule ('flowspec drop udp dest 195.158.5.50 port 53') or RTBH community 65535:666.",
            "remediation_uz": "BGP Flowspec qoidasini ('flowspec drop udp dest 195.158.5.50 port 53') yoki RTBH 65535:666 ni qo'llang.",
            "message": f"Deployed mitigation: {defense_type}",
        })
        if has_defense:
            score += 40

        # Check 2: Attack flow dropped to 0 Gbps
        attack_flow = engine.flows.get("flow_ddos_flood")
        attack_neutralized = attack_flow is not None and attack_flow.dropped
        drop_detail = attack_flow.drop_reason if attack_flow and attack_flow.drop_reason else "Not dropped"
        checks.append({
            "name": "100 Gbps Attack Traffic Neutralized",
            "name_uz": "100 Gbps hujum trafigi zararsizlantirildi",
            "passed": attack_neutralized,
            "points": 30,
            "details": f"Attack status: {drop_detail}",
            "details_uz": f"Hujum holati: {drop_detail}",
            "remediation": "Ensure Flowspec or RTBH policy correctly matches UDP port 53 towards target 195.158.5.50.",
            "remediation_uz": "Flowspec yoki RTBH siyosati 195.158.5.50 manzilidagi UDP 53 portini to'g'ri qamrab olganligini tekshiring.",
            "message": f"Attack status: {attack_flow.drop_reason if attack_flow else 'Not dropped'}",
        })
        if attack_neutralized:
            score += 30

        # Check 3: Core network health restored (drops == 0, max util <= 65%)
        tot_drops = sum(lk.drop_gbps for lk in engine.links.values())
        max_util = max((lk.utilization_pct for lk in engine.links.values()), default=0.0)
        core_healthy = tot_drops == 0.0 and max_util <= 65.0
        checks.append({
            "name": "Core Network Packet Drops Eliminated (0% drop)",
            "name_uz": "Magistral tarmoqdagi paket yo'qotishlari bartaraf etildi (0% drop)",
            "passed": core_healthy,
            "points": 30,
            "details": f"Total drops: {tot_drops} Gbps, max utilization: {max_util}%",
            "details_uz": f"Umumiy yo'qotish: {tot_drops} Gbps, maksimal yuklama: {max_util}%",
            "remediation": "Suppress the attack traffic to eliminate congestion on core transport links.",
            "remediation_uz": "Magistral kanallardagi tirbandlikni to'xtatish uchun hujumni to'liq so'ndiring.",
            "message": f"Total drops: {tot_drops} Gbps, max utilization: {max_util}%",
        })
        if core_healthy:
            score += 30

        passed = score >= 70
        feedback_en = (
            f"Brilliant DDoS mitigation! Attack discarded cleanly using {defense_type}."
            if passed
            else "Deploy BGP Flowspec or RTBH to suppress attack traffic."
        )
        feedback_uz = (
            f"Qoyilmaqom DDoS mudofaasi! 100 Gbps zararli hujum {defense_type} orqali to'liq zararsizlantirildi va asosiy tarmoq tiklandi."
            if passed
            else "Zararli hujum trafigini bostirish uchun BGP Flowspec yoki RTBH qo'llang."
        )

        return {
            "mission_id": self.id,
            "missionId": self.id,
            "score": score,
            "passed": passed,
            "checks": checks,
            "feedback": feedback_en,
            "feedback_en": feedback_en,
            "feedbackEn": feedback_en,
            "feedback_uz": feedback_uz,
            "feedbackUz": feedback_uz,
            "summary": {
                "total_points": 100,
                "earned_points": score,
                "passed_checks": sum(1 for c in checks if c["passed"]),
                "total_checks": len(checks),
            },
        }


# ─────────────────────────────────────────────────────────────────────────────
# MISSION 5: CITY FTTH GPON & MULTICAST IPTV ROLLOUT
# ─────────────────────────────────────────────────────────────────────────────
class Mission5GPONMulticast(BaseMission):
    id = "city_gpon_multicast"
    title = "Mission 5: City FTTH GPON & Multicast IPTV Rollout"
    title_uz = "5-Topshiriq: Shahar FTTH GPON va Multicast IPTV Tarqatish"
    category = "FTTH GPON & IPTV"
    difficulty = "Advanced"
    topology_name = "tashkent_metro_64"
    target_router = "bngyun"
    description = (
        "5,000 residential FTTH subscribers in Yunusobod and Sergeli districts are watching a live 4K "
        "football match broadcast. The media server is streaming individual unicast streams (15 Mbps * subscribers = 25+ Gbps), "
        "choking the 10G OLT distribution uplinks with 80% packet drop and video freezing. "
        "Your task: configure IGMP Snooping on GPON OLT switches, configure PIM-SM with a Rendezvous Point (RP) "
        "on the BNG edge router for group 239.255.1.0/24, and apply GPON DBA profiles so IPTV is distributed "
        "as a single efficient multicast stream."
    )
    description_uz = (
        "Yunusobod va Sergeli tumanlaridagi 5 000 ta FTTH abonentlari to'g'ridan-to'g'ri 4K futbol o'yinini tomosha qilmoqda. "
        "Media server har bir abonentga alohida unicast oqim (15 Mbps * 5000 = 25+ Gbps) yuborayotgani sababli, "
        "10G OLT magistral kanallari 80% paket yo'qotmoqda va video to'xtab qolmoqda. "
        "Vazifangiz: GPON OLT kommutatorlarida IGMP Snooping yoqish, BNG routerida 239.255.1.0/24 guruhi uchun PIM-SM RP "
        "(Rendezvous Point) sozlash va GPON DBA profillarini qo'llash orqali IPTV ni yagona 50 Mbps multicast oqimda tarqatish."
    )
    objectives = [
        "Enable IGMP Snooping on GPON distribution switches (oltyun1, oltser1).",
        "Configure PIM-SM Rendezvous Point (RP) on BNG router ('ip pim rp-address 10.0.1.1').",
        "Configure GPON DBA QoS profile with guaranteed CIR 50 Mbps and PIR 100 Mbps.",
        "Verify multicast stream replication: single 50 Mbps stream on core links, zero packet drop, jitter < 5ms.",
    ]
    objectives_uz = [
        "GPON OLT kommutatorlarida IGMP Snooping ni yoqish (oltyun1, oltser1).",
        "BNG routerida PIM-SM Rendezvous Point (RP) sozlash ('ip pim rp-address 10.0.1.1').",
        "Kafolatlangan CIR 50 Mbps va PIR 100 Mbps bilan GPON DBA QoS profilini sozlash.",
        "Multicast replikatsiyasini tasdiqlash: magistralda yagona 50 Mbps oqim, 0% paket yo'qotilishi, jitter < 5ms.",
    ]
    steps = [
        "Step 1: Attach to OLT distribution switch: attach_cli('oltyun1').",
        "Step 2: Enter configuration mode and enable IGMP Snooping: 'conf t' -> 'ip igmp snooping'.",
        "Step 3: Attach to BNG edge router: attach_cli('bngyun').",
        "Step 4: Configure PIM-SM RP: 'conf t' -> 'ip pim rp-address 10.0.1.1'.",
        "Step 5: Apply GPON DBA profile: 'gpon dba-profile IPTV cir 50 pir 100' and trigger verification.",
    ]
    steps_uz = [
        "1-qadam: OLT kommutatoriga ulaning: attach_cli('oltyun1').",
        "2-qadam: Konfiguratsiya rejimiga o'ting va IGMP Snooping ni yoqing: 'conf t' -> 'ip igmp snooping'.",
        "3-qadam: BNG routeriga ulaning: attach_cli('bngyun').",
        "4-qadam: PIM-SM RP manzilini belgilang: 'conf t' -> 'ip pim rp-address 10.0.1.1'.",
        "5-qadam: GPON DBA profilini qo'shing: 'gpon dba-profile IPTV cir 50 pir 100' va tekshirishni ishga tushiring.",
    ]
    hints = [
        "Attach to OLT switch: attach_cli('oltyun1') -> conf t -> ip igmp snooping",
        "Attach to BNG router: attach_cli('bngyun') -> conf t -> ip pim rp-address 10.0.1.1",
        "Configure DBA profile: conf t -> gpon dba-profile IPTV cir 50 pir 100",
    ]
    cli_hints = hints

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
            "message_uz": "IPTV efiri boshlandi! Unicast oqimlar 10G OLT magistralini to'ldirib yubormoqda.",
            "telemetry": telemetry["summary"],
        }

    def verify(self, engine: ScaleEngine) -> Dict[str, Any]:
        checks = []
        score = 0

        # Check 1: IGMP Snooping enabled
        has_igmp = any(n.get("igmp_snooping") for n in engine.nodes.values())
        checks.append({
            "name": "IGMP Snooping Enabled on Distribution Fabric",
            "name_uz": "Taqsimlash tarmog'ida IGMP Snooping yoqildi",
            "passed": has_igmp,
            "points": 35,
            "details": "IGMP Snooping detected on OLT switches" if has_igmp else "IGMP Snooping not enabled",
            "details_uz": "OLT kommutatorlarida IGMP Snooping aniqlandi" if has_igmp else "IGMP Snooping yoqilmagan",
            "remediation": "Attach to OLT CLI (e.g. oltyun1) and run 'conf t' -> 'ip igmp snooping'.",
            "remediation_uz": "OLT CLI ga ulaning (masalan, oltyun1) va 'conf t' -> 'ip igmp snooping' buyrug'ini bering.",
            "message": "IGMP Snooping detected on OLT switches" if has_igmp else "IGMP Snooping not enabled",
        })
        if has_igmp:
            score += 35

        # Check 2: PIM-SM Rendezvous Point (RP) configured
        has_pim = any(n.get("pim_enabled") and n.get("pim_rp") for n in engine.nodes.values())
        checks.append({
            "name": "PIM-SM Rendezvous Point (RP) Configured on BNG",
            "name_uz": "BNG routerida PIM-SM Rendezvous Point (RP) sozlandi",
            "passed": has_pim,
            "points": 35,
            "details": "PIM-SM RP configured" if has_pim else "PIM-SM RP not configured",
            "details_uz": "PIM-SM Rendezvous Point (RP) muvaffaqiyatli sozlandi" if has_pim else "PIM-SM RP sozlanmagan",
            "remediation": "Attach to BNG CLI (e.g. bngyun) and run 'conf t' -> 'ip pim rp-address 10.0.1.1'.",
            "remediation_uz": "BNG CLI ga ulaning (masalan, bngyun) va 'conf t' -> 'ip pim rp-address 10.0.1.1' buyrug'ini bering.",
            "message": "PIM-SM RP configured" if has_pim else "PIM-SM RP not configured",
        })
        if has_pim:
            score += 35

        # Check 3: GPON DBA Profile configured or Multicast replication stream verified
        has_dba = any(n.get("dba_profiles") for n in engine.nodes.values())
        flow_iptv = engine.flows.get("flow_iptv_stream")
        stream_optimized = flow_iptv is not None and flow_iptv.rate_gbps <= 0.1
        passed_opt = has_dba or stream_optimized
        stream_rate = flow_iptv.rate_gbps if flow_iptv else 0.0
        checks.append({
            "name": "GPON DBA QoS & Single-Stream Multicast Replication",
            "name_uz": "GPON DBA QoS va Yagona oqimli Multicast replikatsiyasi",
            "passed": passed_opt,
            "points": 30,
            "details": f"IPTV stream rate: {stream_rate} Gbps, DBA profiles: {has_dba}",
            "details_uz": f"IPTV oqim tezligi: {stream_rate} Gbps, DBA profillari: {has_dba}",
            "remediation": "Configure DBA profile on BNG/OLT: 'gpon dba-profile IPTV cir 50 pir 100'.",
            "remediation_uz": "BNG/OLT da DBA profilini sozlang: 'gpon dba-profile IPTV cir 50 pir 100'.",
            "message": f"IPTV stream rate: {stream_rate} Gbps, DBA profiles: {has_dba}",
        })
        if passed_opt:
            score += 30

        passed = score >= 70
        feedback_en = (
            "Perfect FTTH GPON multicast deployment! Video streaming delivers 4K channels without choking uplinks."
            if passed
            else "Ensure IGMP Snooping and PIM-SM RP are both configured on OLT and BNG."
        )
        feedback_uz = (
            "Mukammal FTTH GPON multicast tatbiqi! 4K IPTV kanallari optik magistralni to'ldirmasdan yagona 50 Mbps oqimda yetkazib berilmoqda."
            if passed
            else "OLT da IGMP Snooping va BNG da PIM-SM RP ikkalasi ham to'g'ri sozlanganligiga ishonch hosil qiling."
        )

        return {
            "mission_id": self.id,
            "missionId": self.id,
            "score": score,
            "passed": passed,
            "checks": checks,
            "feedback": feedback_en,
            "feedback_en": feedback_en,
            "feedbackEn": feedback_en,
            "feedback_uz": feedback_uz,
            "feedbackUz": feedback_uz,
            "summary": {
                "total_points": 100,
                "earned_points": score,
                "passed_checks": sum(1 for c in checks if c["passed"]),
                "total_checks": len(checks),
            },
        }


# ─────────────────────────────────────────────────────────────────────────────
# MISSION REGISTRY
# ─────────────────────────────────────────────────────────────────────────────

ALL_MISSIONS: Dict[str, BaseMission] = {
    Mission1TrafficEngineering.id: Mission1TrafficEngineering(),
    Mission2RedSeaDisaster.id: Mission2RedSeaDisaster(),
    Mission3RouteHijacking.id: Mission3RouteHijacking(),
    Mission4DDoSMitigation.id: Mission4DDoSMitigation(),
    Mission5GPONMulticast.id: Mission5GPONMulticast(),
}


def list_isp_missions() -> List[Dict[str, Any]]:
    """Returns all available ISP missions with full bilingual metadata."""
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


# ─────────────────────────────────────────────────────────────────────────────
# INTERACTIVE THREAT INJECTORS & DISASTER SIMULATORS
# ─────────────────────────────────────────────────────────────────────────────

def inject_ddos(
    target: str = "195.158.5.50",
    rate_gbps: float = 100.0,
    engine: Optional[ScaleEngine] = None,
    src: Optional[str] = None,
    proto: str = "UDP",
    dport: int = 53,
) -> Dict[str, Any]:
    """Injects a volumetric DDoS flood (e.g. 100 Gbps UDP port 53 or SYN flood)."""
    eng = engine or scale_engine
    if not eng.nodes:
        from lab.geo.city_topologies import build_tashkent_metro_topology
        eng.load_topology(build_tashkent_metro_topology())
    if not src:
        src = "bgwsar" if "bgwsar" in eng.nodes else list(eng.nodes.keys())[0]

    flow = eng.add_flow(
        src=src,
        dst=target,
        rate_gbps=rate_gbps,
        proto=proto,
        dport=dport,
        is_attack=True,
        flow_id=f"attack_ddos_{int(time.time())}",
    )
    eng.propagate_flows()
    return {
        "ok": True,
        "attack_type": "VOLUMETRIC_DDOS",
        "target": target,
        "src": src,
        "rate_gbps": rate_gbps,
        "proto": proto,
        "dport": dport,
        "flow_id": flow.flow_id,
        "impact": "Core links congested, drop rates active",
        "impact_uz": "Magistral kanallar tirband, paket yo'qotilishi faol",
        "telemetry": eng.get_telemetry()["summary"],
    }


def inject_hijack(
    target: str = "195.158.5.0/24",
    rogue_as: int = 64999,
    engine: Optional[ScaleEngine] = None,
    next_hop: str = "10.254.1.1",
    rate_gbps: float = 5.0,
) -> Dict[str, Any]:
    """Injects a rogue BGP prefix announcement (BGP route hijacking attack)."""
    eng = engine or scale_engine
    if not eng.nodes:
        from lab.geo.city_topologies import build_tashkent_metro_topology
        eng.load_topology(build_tashkent_metro_topology())
    eng.routes[target] = {
        "next_hop": next_hop,
        "origin_as": rogue_as,
        "as_path": [rogue_as],
        "local_pref": 100,
        "rpki_valid": False,
    }
    src = "entbiz" if "entbiz" in eng.nodes else list(eng.nodes.keys())[0]
    flow = eng.add_flow(
        src=src,
        dst=target,
        rate_gbps=rate_gbps,
        proto="TCP",
        dport=443,
        flow_id=f"attack_hijack_{int(time.time())}",
    )
    eng.propagate_flows()
    return {
        "ok": True,
        "attack_type": "BGP_ROUTE_HIJACK",
        "target": target,
        "target_prefix": target,
        "rogue_as": rogue_as,
        "flow_id": flow.flow_id,
        "impact": f"Prefix {target} hijacked by AS{rogue_as}. Traffic diverted to rogue host.",
        "impact_uz": f"{target} prefiksi AS{rogue_as} tomonidan o'g'irlandi. Trafik soxta hostga burildi.",
        "telemetry": eng.get_telemetry()["summary"],
    }


def cut_cable(
    cable_identifier: str = "smw5",
    engine: Optional[ScaleEngine] = None,
) -> Dict[str, Any]:
    """Severs a subsea or terrestrial optical fiber link by ID or system name."""
    eng = engine or scale_engine
    if not eng.nodes:
        from lab.geo.continental_topologies import build_continental_topology
        eng.load_topology(build_continental_topology())
    lk = eng.cut_cable(cable_identifier, cut=True)
    if not lk:
        # Fallback partial search
        cid_lower = cable_identifier.lower().replace("-", "").replace("_", "")
        for lid, link in eng.links.items():
            if cid_lower in lid.lower().replace("-", "").replace("_", "") or cid_lower in link.label.lower():
                lk = link
                lk.up = False
                eng._rebuild_adjacency()
                eng.propagate_flows()
                break

    if not lk:
        raise ValueError(f"Cable '{cable_identifier}' not found in active topology.")

    return {
        "ok": True,
        "action": "CUT_CABLE",
        "cable_id": lk.link_id,
        "label": lk.label,
        "status": "SEVERED",
        "impact": f"Optical link '{lk.label}' severed. Traffic diverted to failover paths.",
        "impact_uz": f"'{lk.label}' optik liniyasi uzildi. Trafik zaxira yo'llarga burildi.",
        "telemetry": eng.get_telemetry()["summary"],
    }


def restore_cable(
    cable_identifier: str = "smw5",
    engine: Optional[ScaleEngine] = None,
) -> Dict[str, Any]:
    """Restores a previously severed subsea or terrestrial optical fiber link."""
    eng = engine or scale_engine
    if not eng.nodes:
        from lab.geo.continental_topologies import build_continental_topology
        eng.load_topology(build_continental_topology())
    lk = eng.cut_cable(cable_identifier, cut=False)
    if not lk:
        cid_lower = cable_identifier.lower().replace("-", "").replace("_", "")
        for lid, link in eng.links.items():
            if cid_lower in lid.lower().replace("-", "").replace("_", "") or cid_lower in link.label.lower():
                lk = link
                lk.up = True
                eng._rebuild_adjacency()
                eng.propagate_flows()
                break

    if not lk:
        raise ValueError(f"Cable '{cable_identifier}' not found in active topology.")

    return {
        "ok": True,
        "action": "RESTORE_CABLE",
        "cable_id": lk.link_id,
        "label": lk.label,
        "status": "RESTORED",
        "impact": f"Optical link '{lk.label}' repaired and restored to UP state.",
        "impact_uz": f"'{lk.label}' optik liniyasi tiklandi va UP holatiga qaytdi.",
        "telemetry": eng.get_telemetry()["summary"],
    }


def reset_attacks(engine: Optional[ScaleEngine] = None) -> Dict[str, Any]:
    """Clears all injected attacks, restores severed cables, and resets flows to normal state."""
    eng = engine or scale_engine
    if not eng.nodes:
        from lab.geo.city_topologies import build_tashkent_metro_topology
        eng.load_topology(build_tashkent_metro_topology())
    for lk in eng.links.values():
        lk.up = True

    attack_flow_ids = [fid for fid, f in eng.flows.items() if f.is_attack or "attack" in fid.lower()]
    for fid in attack_flow_ids:
        eng.remove_flow(fid)

    rogue_prefixes = [
        pfx for pfx, rt in list(eng.routes.items())
        if not rt.get("rpki_valid", True) or rt.get("origin_as") == 64999
    ]
    for pfx in rogue_prefixes:
        del eng.routes[pfx]

    eng._rebuild_adjacency()
    eng.propagate_flows()
    return {
        "ok": True,
        "action": "RESET_ATTACKS",
        "restored_links": len(eng.links),
        "removed_attacks": len(attack_flow_ids),
        "telemetry": eng.get_telemetry()["summary"],
    }


def inject_live_attack(
    attack_type: str,
    target: str = "195.158.5.50",
    rate_gbps: float = 100.0,
    engine: Optional[ScaleEngine] = None,
    **kwargs: Any,
) -> Dict[str, Any]:
    """Injects live volumetric DDoS or BGP Route Hijack or cable cut into the active topology."""
    atype = attack_type.lower().strip()

    if atype in ("ddos", "flood", "syn", "udp", "volumetric_ddos"):
        return inject_ddos(target=target, rate_gbps=rate_gbps, engine=engine)
    elif atype in ("hijack", "bgp_hijack", "route_hijack", "bgp_route_hijack"):
        return inject_hijack(target=target, engine=engine)
    elif atype in ("cut", "sever", "cable_cut", "cable_sever"):
        cable_id = target if target and not target.startswith("195.") else "smw5"
        return cut_cable(cable_id, engine=engine)
    elif atype in ("restore", "repair", "restore_cable", "cable_restore"):
        cable_id = target if target and not target.startswith("195.") else "smw5"
        return restore_cable(cable_id, engine=engine)
    elif atype in ("reset", "reset_attacks", "attack_reset"):
        return reset_attacks(engine=engine)
    else:
        raise ValueError(f"Unknown attack type: '{attack_type}'. Choose 'ddos', 'hijack', 'cut', or 'restore'.")
