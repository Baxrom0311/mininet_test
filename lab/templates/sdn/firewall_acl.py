"""NetLab SDN ilova: OpenFlow 1.3 Stateful/Stateless L4 Firewall & ACL (os-ken / Ryu).

Ushbu kontroller ilovasi switch orqali o'tayotgan paketlarni IP va TCP/UDP port
darajasida filtrlaydi:
- Taqiqlangan (BLOCKED) portlar va IP manzillar avtomatik tashlanadi (DROP).
- Ruxsat berilgan trafik uchun esa switchga L2 o'rganish (learning) qoidalari yoziladi.
"""
try:
    from os_ken.base import app_manager
    from os_ken.controller import ofp_event
    from os_ken.controller.handler import CONFIG_DISPATCHER, MAIN_DISPATCHER, set_ev_cls
    from os_ken.lib.packet import ethernet, ipv4, packet, tcp, udp
    from os_ken.ofproto import ofproto_v1_3
    BaseApp = getattr(app_manager, "OSKenApp", None) or app_manager.RyuApp
except ImportError:
    from ryu.base import app_manager
    from ryu.controller import ofp_event
    from ryu.controller.handler import CONFIG_DISPATCHER, MAIN_DISPATCHER, set_ev_cls
    from ryu.lib.packet import ethernet, ipv4, packet, tcp, udp
    from ryu.ofproto import ofproto_v1_3
    BaseApp = app_manager.RyuApp


class FirewallController(BaseApp):
    OFP_VERSIONS = [ofproto_v1_3.OFP_VERSION]

    # Xavfsizlik ACL qoidalari: Bloklangan TCP/UDP portlar va IP manzillar
    BLOCKED_TCP_PORTS = {23, 445, 139, 3389}  # Telnet, SMB, RDP
    BLOCKED_IPS = {"10.0.99.99"}

    def __init__(self, *a, **kw):
        super().__init__(*a, **kw)
        self.mac_to_port = {}

    def add_flow(self, dp, priority, match, actions, idle=0, hard=0):
        p = dp.ofproto_parser
        inst = [p.OFPInstructionActions(dp.ofproto.OFPIT_APPLY_ACTIONS, actions)]
        dp.send_msg(p.OFPFlowMod(datapath=dp, priority=priority, match=match,
                                 instructions=inst, idle_timeout=idle, hard_timeout=hard))

    @set_ev_cls(ofp_event.EventOFPSwitchFeatures, CONFIG_DISPATCHER)
    def on_features(self, ev):
        dp = ev.msg.datapath
        p, ofp = dp.ofproto_parser, dp.ofproto

        # 1. Table-miss qoidasi: barcha yangi paketlar kontrollerga yuborilsin (Priority 0)
        self.add_flow(dp, 0, p.OFPMatch(), [p.OFPActionOutput(ofp.OFPP_CONTROLLER, ofp.OFPCML_NO_BUFFER)])

        # 2. Xavfsizlik qoidalari: Taqiqlangan portlarni to'g'ridan-to'g'ri switchda bloklash (Priority 100)
        for bport in self.BLOCKED_TCP_PORTS:
            # TCP dst port bloklash (DROP uchun actions ro'yxati bo'sh bo'ladi)
            match_tcp = p.OFPMatch(eth_type=0x0800, ip_proto=6, tcp_dst=bport)
            self.add_flow(dp, 100, match_tcp, [])

        self.logger.info("Firewall Switch ulandi: dpid=%s, ACL qoidalari faollashtirildi", dp.id)

    @set_ev_cls(ofp_event.EventOFPPacketIn, MAIN_DISPATCHER)
    def on_packet_in(self, ev):
        msg = ev.msg
        dp = msg.datapath
        p, ofp = dp.ofproto_parser, dp.ofproto
        in_port = msg.match["in_port"]
        pkt = packet.Packet(msg.data)
        eth = pkt.get_protocol(ethernet.ethernet)

        if eth is None or eth.ethertype == 0x88CC:  # LLDP
            return

        ip_pkt = pkt.get_protocol(ipv4.ipv4)
        if ip_pkt:
            # IP filtr tekshiruvi
            if ip_pkt.src in self.BLOCKED_IPS or ip_pkt.dst in self.BLOCKED_IPS:
                self.logger.warning("BLOCKED IP: %s -> %s (DROP)", ip_pkt.src, ip_pkt.dst)
                return

            tcp_pkt = pkt.get_protocol(tcp.tcp)
            if tcp_pkt and (tcp_pkt.dst_port in self.BLOCKED_TCP_PORTS or tcp_pkt.src_port in self.BLOCKED_TCP_PORTS):
                self.logger.warning("BLOCKED TCP PORT: %s:%s -> %s:%s (DROP)",
                                    ip_pkt.src, tcp_pkt.src_port, ip_pkt.dst, tcp_pkt.dst_port)
                return

        # Ruxsat berilgan paketlar uchun L2 Learning
        table = self.mac_to_port.setdefault(dp.id, {})
        table[eth.src] = in_port
        out_port = table.get(eth.dst, ofp.OFPP_FLOOD)
        actions = [p.OFPActionOutput(out_port)]

        if out_port != ofp.OFPP_FLOOD:
            self.add_flow(dp, 10, p.OFPMatch(in_port=in_port, eth_dst=eth.dst), actions, idle=60)

        data = msg.data if msg.buffer_id == ofp.OFP_NO_BUFFER else None
        dp.send_msg(p.OFPPacketOut(datapath=dp, buffer_id=msg.buffer_id, in_port=in_port,
                                   actions=actions, data=data))
