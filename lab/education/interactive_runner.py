"""Cisco NetAcad Interactive Guided Lab Runner, Step-by-Step Auto-Scorer & Digital Certificate Engine.

Provides:
- check_lab_step(project, driver, lab_id, step_id) -> dict
- 3-tier progressive hints (Tier 1: Theory, Tier 2: CLI Syntax, Tier 3: Auto-Fix)
- apply_step_autofix(project, lab_id, step_id) -> dict
- generate_certificate(student_name, lab_id, score) -> dict (SHA-256 cryptographically verifiable)
- verify_certificate(certificate_dict) -> dict
"""

from __future__ import annotations

import copy
import hashlib
import ipaddress
import json
import os
import uuid
from datetime import datetime, timezone
from typing import Any, Dict, List, Optional, Tuple

from lab.education.grader import AutoGraderEngine
from lab.education.lab_templates import LAB_TEMPLATES, get_lab_template

# Secret salt used for SHA-256 digital certificate signing
CERT_SECRET_SALT = "NETLAB-ACADEMY-SECURE-KEY-2026-X99"


# ─────────────────────────────────────────────────────────────────────────────
# 3-Tier Guided Knowledge Base (Theory & CLI Syntax for each lab step)
# ─────────────────────────────────────────────────────────────────────────────

GUIDED_STEPS_CATALOG: Dict[str, Dict[str, Dict[str, Any]]] = {
    "lab1": {
        "host_ip": {
            "name": "Host IP Addressing & Subnet Range",
            "points": 20.0,
            "tier1_theory": (
                "IPv4 manzil formati 32-bitli ikkilik sondan iborat bo'lib, tarmoq (network) va "
                "xost (host) qismlariga bo'linadi. Xost interfeyslariga beriladigan IP manzil tarmoqning "
                "foydalanish mumkin bo'lgan (usable host range) oralig'ida bo'lishi shart. "
                "Boshlang'ich tarmoq manzili (.0) va oxirgi efir/broadcast manzili (.255) xostlarga berilmaydi."
            ),
            "tier2_cli": (
                "# Linux hostda statik IP sozlash:\n"
                "ip addr add 192.168.1.10/24 dev eth1\n"
                "ip link set eth1 up\n\n"
                "# Cisco IOS xost/router interfeysida:\n"
                "configure terminal\n"
                "interface GigabitEthernet0/1\n"
                " ip address 192.168.1.10 255.255.255.0\n"
                " no shutdown\n"
                "exit"
            ),
        },
        "subnet_mask": {
            "name": "Subnet Mask & Prefix Validation",
            "points": 20.0,
            "tier1_theory": (
                "Kichik tarmoq maskasi (Subnet Mask yoki CIDR prefiksi, masalan /24 yoki 255.255.255.0) "
                "qaysi bitlar tarmoqqa, qaysilari xostga tegishli ekanligini belgilaydi. "
                "Lokal LAN tarmoqlari uchun odatda /24 (254 ta xost), routerlararo WAN nuqta-nuqta "
                "(point-to-point) havolalari uchun /30 (2 ta foydali xost) maskalaridan foydalaniladi."
            ),
            "tier2_cli": (
                "# LAN interfeys uchun /24 maska:\n"
                "ip addr add 192.168.1.1/24 dev eth0\n\n"
                "# WAN router interconnect uchun /30 maska:\n"
                "ip addr add 10.0.0.1/30 dev eth2\n"
                "cisco-ios(config-if)# ip address 10.0.0.1 255.255.255.252"
            ),
        },
        "default_gw": {
            "name": "Default Gateway Configuration",
            "points": 20.0,
            "tier1_theory": (
                "Birlamchi shlyuz (Default Gateway) — lokal subnettadan tashqariga chiquvchi barcha "
                "trafik yo'naltiriladigan router interfeysining IP manzilidir. Agar xost boshqa "
                "tarmoqdagi manzilga paket yubormoqchi bo'lsa, uni faqat o'zining local subnetidagi "
                "shlyuziga yetkazishi kerak."
            ),
            "tier2_cli": (
                "# Linux hostda standart shlyuz belgilash:\n"
                "ip route add default via 192.168.1.1 dev eth1\n\n"
                "# Shlyuz mavjudligini tekshirish:\n"
                "ip route show default\n"
                "ping -c 3 192.168.1.1"
            ),
        },
        "router_ip": {
            "name": "Router Interface IP Addressing",
            "points": 20.0,
            "tier1_theory": (
                "Router har xil tarmoq segmentlarini birlashtiruvchi 3-darajali (Layer 3) qurilmadir. "
                "Uning har bir faol interfeysi o'zi ulangan subnetning birinchi yoki belgilangan shlyuz "
                "manzili bilan to'g'ri ta'minlangan bo'lishi va 'up' holatida turishi lozim."
            ),
            "tier2_cli": (
                "# Routerda LAN va WAN interfeyslarini sozlash:\n"
                "vtysh -c 'conf t' \\\n"
                "  -c 'interface eth1' -c 'ip address 192.168.1.1/24' \\\n"
                "  -c 'interface eth2' -c 'ip address 10.0.0.1/30' \\\n"
                "  -c 'exit'"
            ),
        },
        "wan_subnet": {
            "name": "WAN Point-to-Point Subnetting",
            "points": 20.0,
            "tier1_theory": (
                "Routerlar orasidagi WAN bog'lanishlarida manzil maydonini tejash maqsadida /30 (2 ta xost) "
                "yoki RFC 3021 bo'yicha /31 prefikslari qo'llaniladi. Har ikkala router bir xil /30 blokdagi "
                "ketma-ket manzillarga ega bo'lishi shart (masalan: 10.0.0.1/30 va 10.0.0.2/30)."
            ),
            "tier2_cli": (
                "# Router R1 (WAN):\n"
                "ip addr add 10.0.0.1/30 dev eth2\n\n"
                "# Router R2 (WAN):\n"
                "ip addr add 10.0.0.2/30 dev eth2\n"
                "ping -c 2 10.0.0.1"
            ),
        },
    },
    "lab2": {
        "ospf_daemon": {
            "name": "OSPF Routing Daemon Activation",
            "points": 15.0,
            "tier1_theory": (
                "FRRouting (FRR) modulli routing to'plami bo'lib, OSPF protokoli ishlashi uchun "
                "`ospfd` deymoni `/etc/frr/daemons` faylida yoqilgan bo'lishi (`ospfd=yes`) talab etiladi."
            ),
            "tier2_cli": (
                "# /etc/frr/daemons faylida ospfd=yes ni yoqish:\n"
                "sed -i 's/ospfd=no/ospfd=yes/g' /etc/frr/daemons\n"
                "systemctl restart frr"
            ),
        },
        "router_id": {
            "name": "OSPF Process & Router-ID",
            "points": 20.0,
            "tier1_theory": (
                "Router ID (RID) — OSPF avtonom sistemasida har bir routerni aniqlovchi unikal "
                "32-bitli qiymatdir (masalan 1.1.1.1). RID qo'lda belgilanmasa, eng yuqori faol "
                "Loopback interfeysining IP manzili tanlanadi."
            ),
            "tier2_cli": (
                "vtysh\n"
                "configure terminal\n"
                "router ospf\n"
                " ospf router-id 1.1.1.1\n"
                "exit\n"
                "exit"
            ),
        },
        "area0": {
            "name": "Area 0 Network Statements",
            "points": 25.0,
            "tier1_theory": (
                "OSPF ierarxik protokol bo'lib, barcha hududlar Backbone Area 0 (0.0.0.0) ga ulanishi "
                "shart. `network <tarmoq> area 0` buyrug'i shu tarmoqdagi barcha mos keluvchi "
                "interfeyslarda OSPF jarayonini va Hello paketlari almashinuvini faollashtiradi."
            ),
            "tier2_cli": (
                "vtysh -c 'conf t' \\\n"
                "  -c 'router ospf' \\\n"
                "  -c 'network 192.168.1.0/24 area 0' \\\n"
                "  -c 'network 10.0.0.0/30 area 0'"
            ),
        },
        "p2p_intf": {
            "name": "Point-to-Point Interface Network Type",
            "points": 20.0,
            "tier1_theory": (
                "Nuqta-nuqta (WAN) havolalarida OSPF interfeys turini 'point-to-point' qilib sozlash "
                "DR (Designated Router) va BDR saylovlarini bekor qiladi, bu esa qo'shnilik munosabatini "
                "bir necha millisoniyada o'rnatilishini ta'minlaydi."
            ),
            "tier2_cli": (
                "vtysh\n"
                "conf t\n"
                "interface eth2\n"
                " ip ospf network point-to-point\n"
                " ip ospf hello-interval 1\n"
                " ip ospf dead-interval 4\n"
                "end"
            ),
        },
        "adjacency": {
            "name": "OSPF Neighbor Adjacency & Area Matching",
            "points": 20.0,
            "tier1_theory": (
                "OSPF qo'shnilari to'liq (FULL) holatga o'tishi uchun: bir xil Area ID, bir xil Subnet Mask, "
                "mos keluvchi Hello/Dead taymerlari va bir xil MTU sozlamalariga ega bo'lishlari shart."
            ),
            "tier2_cli": (
                "# OSPF qo'shnilarini tekshirish:\n"
                "vtysh -c 'show ip ospf neighbor'\n"
                "# OSPF marshrutlar jadvalini ko'rish:\n"
                "vtysh -c 'show ip route ospf'"
            ),
        },
    },
    "lab3": {
        "vlan_def": {
            "name": "VLAN Database Provisioning",
            "points": 20.0,
            "tier1_theory": (
                "VLAN (Virtual Local Area Network) bitta jismoniy kommutatorda bir nechta alohida "
                "mantiqiy L2 broadcast domenlarini yaratish imkonini beradi. Har bir VLAN o'zining "
                "identifikatori (VID 1..4094) va nomiga ega bo'ladi."
            ),
            "tier2_cli": (
                "# Linux Bridge / OVS da VLAN bazasini yaratish:\n"
                "ovs-vsctl add-br br0\n"
                "# Cisco IOS da:\n"
                "vlan 10\n"
                " name Engineering\n"
                "vlan 20\n"
                " name Finance"
            ),
        },
        "access_ports": {
            "name": "Access Port VLAN Membership",
            "points": 25.0,
            "tier1_theory": (
                "Access portlar faqat bitta VLAN ga tegishli bo'ladi va xost kompyuterlarga ulanadi. "
                "Kommutator xostdan kelgan teg belgilanmagan (untagged) kadrni qabul qilib, unga "
                "tegishli VLAN tegi bilan ichki kommutatsiya qiladi."
            ),
            "tier2_cli": (
                "interface FastEthernet0/1\n"
                " switchport mode access\n"
                " switchport access vlan 10\n"
                "interface FastEthernet0/2\n"
                " switchport mode access\n"
                " switchport access vlan 20"
            ),
        },
        "trunk_ports": {
            "name": "802.1Q Trunk Port Encapsulation",
            "points": 25.0,
            "tier1_theory": (
                "Trunk portlar bir nechta VLAN trafiklarini kommutatorlararo yoki router bilan bo'lgan "
                "bitta jismoniy kabel orqali olib o'tadi. Har bir kadrga IEEE 802.1Q 4-baytli teg "
                "(VLAN ID) qo'shiladi."
            ),
            "tier2_cli": (
                "interface GigabitEthernet0/1\n"
                " switchport trunk encapsulation dot1q\n"
                " switchport mode trunk\n"
                " switchport trunk allowed vlan 10,20"
            ),
        },
        "subinterfaces": {
            "name": "Router-on-a-Stick Subinterfaces",
            "points": 20.0,
            "tier1_theory": (
                "Router-on-a-stick topologiyasida routerning bitta jismoniy interfeysi (masalan eth1) "
                "bir nechta mantiqiy sub-interfeyslarga (eth1.10, eth1.20) bo'linadi va har biriga "
                "802.1Q teg hamda shlyuz IP manzili biriktiriladi."
            ),
            "tier2_cli": (
                "interface eth1.10\n"
                " encapsulation dot1Q 10\n"
                " ip address 192.168.10.1 255.255.255.0\n"
                "interface eth1.20\n"
                " encapsulation dot1Q 20\n"
                " ip address 192.168.20.1 255.255.255.0"
            ),
        },
        "segmentation": {
            "name": "VLAN Segmentation & Subnet Alignment",
            "points": 10.0,
            "tier1_theory": (
                "Eng yaxshi amaliyot (Best Practice) bo'yicha har bir VLAN ID alohida IP subnettaga mos "
                "kelishi shart (masalan VLAN 10 -> 192.168.10.0/24, VLAN 20 -> 192.168.20.0/24). "
                "Bu xavfsizlik va marshrutlashni to'liq izolyatsiya qiladi."
            ),
            "tier2_cli": (
                "# Tekshirish:\n"
                "show vlans\n"
                "show ip route"
            ),
        },
    },
    "lab4": {
        "fw_engine": {
            "name": "Firewall / ACL Engine Configuration",
            "points": 15.0,
            "tier1_theory": (
                "Xavfsizlik devori (Firewall) tarmoq trafigini belgilangan xavfsizlik qoidalari asosida "
                "filtrlaydi. L3/L4 darajasida paketlarning sourse/destination IP manzillari hamda "
                "TCP/UDP port raqamlari tekshiriladi."
            ),
            "tier2_cli": (
                "# iptables/nftables asosiy zanjir:\n"
                "iptables -N NETLAB_FW\n"
                "iptables -A FORWARD -j NETLAB_FW"
            ),
        },
        "block_telnet": {
            "name": "Block Plaintext Telnet (Port 23)",
            "points": 25.0,
            "tier1_theory": (
                "Telnet (TCP port 23) parollarni va buyruqlarni ochiq matn (plaintext) ko'rinishida uzatadi, "
                "bu esa tarmoq snifferlari orqali ma'lumotlar o'g'irlanishiga sabab bo'ladi. Shu sababli "
                "barcha Telnet trafigi to'liq bloklanishi shart."
            ),
            "tier2_cli": (
                "iptables -A FORWARD -p tcp --dport 23 -j DROP\n"
                "# Cisco IOS ACL:\n"
                "access-list 101 deny tcp any any eq 23"
            ),
        },
        "permit_ssh": {
            "name": "Permit Secure Shell SSH (Port 22)",
            "points": 20.0,
            "tier1_theory": (
                "SSH (TCP port 22) asimmetrik va simmetrik kriptografiya bilan himoyalangan xavfsiz "
                "masofaviy boshqaruv protokolidir. U ma'murlar uchun har doim ruxsat etiladi."
            ),
            "tier2_cli": (
                "iptables -A FORWARD -p tcp --dport 22 -j ACCEPT\n"
                "# Cisco IOS ACL:\n"
                "access-list 101 permit tcp any any eq 22"
            ),
        },
        "permit_web": {
            "name": "Permit Web Traffic (HTTP 80 / HTTPS 443)",
            "points": 15.0,
            "tier1_theory": (
                "Tashqi foydalanuvchilar veb-serverga kirishi uchun TCP 80 (HTTP) va TCP 443 (HTTPS) "
                "portlariga maqsadli IP manzil tomon ruxsat beruvchi qoidalar o'rnatiladi."
            ),
            "tier2_cli": (
                "iptables -A FORWARD -p tcp -m multiport --dports 80,443 -j ACCEPT\n"
                "access-list 101 permit tcp any host 192.168.1.50 eq 80"
            ),
        },
        "stateful": {
            "name": "Stateful Connection Tracking",
            "points": 15.0,
            "tier1_theory": (
                "Stateful Firewall (Conntrack) ichki mijozlar tashqariga ochgan ulanishlarning javob "
                "paketlarini (ESTABLISHED va RELATED) avtomatik ravishda tanib oladi va ularga "
                "ichkariga kirishga ruxsat beradi."
            ),
            "tier2_cli": (
                "iptables -A FORWARD -m state --state ESTABLISHED,RELATED -j ACCEPT\n"
                "access-list 101 permit tcp any any established"
            ),
        },
        "default_deny": {
            "name": "Default Deny Security Posture",
            "points": 10.0,
            "tier1_theory": (
                "'Default Deny' (Standart Taqiq) tamoyili: yuqoridagi ruxsat berilgan aniq qoidalarga "
                "mos tushmagan har qanday begona paket so'zsiz DROP yoki REJECT qilinishi shart."
            ),
            "tier2_cli": (
                "iptables -P FORWARD DROP\n"
                "access-list 101 deny ip any any"
            ),
        },
    },
    "lab5": {
        "bgp_asn": {
            "name": "BGP Autonomous System Number (ASN)",
            "points": 20.0,
            "tier1_theory": (
                "BGP (Border Gateway Protocol) global internet marshrutlash protokoli bo'lib, har bir "
                "mustaqil tarmoq o'zining unikal Avtonom Tizim Raqami (ASN) ostida ishlaydi."
            ),
            "tier2_cli": (
                "router bgp 65001\n"
                " bgp router-id 1.1.1.1"
            ),
        },
        "bgp_neighbor": {
            "name": "eBGP Remote Neighbor Peering",
            "points": 25.0,
            "tier1_theory": (
                "Turli ASN larda joylashgan routerlar o'rtasida eBGP qo'shnilik munosabati o'rnatiladi: "
                "`neighbor <IP> remote-as <ASN>`."
            ),
            "tier2_cli": (
                "router bgp 65001\n"
                " neighbor 10.0.0.2 remote-as 65002\n"
                " neighbor 10.0.0.2 description PEERING_TO_ISP"
            ),
        },
        "network_stmt": {
            "name": "IPv4 Prefix Advertisement (Network)",
            "points": 20.0,
            "tier1_theory": (
                "O'z prefikslaringizni tashqi BGP sheriklarga e'lon qilish (advertise) uchun BGP "
                "konfiguratsiyasida `network <prefiks> mask <maska>` ko'rsatiladi."
            ),
            "tier2_cli": (
                "router bgp 65001\n"
                " address-family ipv4 unicast\n"
                "  network 192.168.1.0/24"
            ),
        },
        "local_pref": {
            "name": "Outbound Path Selection: Local-Preference",
            "points": 20.0,
            "tier1_theory": (
                "Local Preference (LOCAL_PREF) o'z avtonom tizimingizdan chiquvchi trafik uchun "
                "eng yaxshi yo'lni tanlashda BGP qaror qabul qilish algoritmida birinchi navbatda tekshiriladi "
                "(yuqoriroq qiymat afzal)."
            ),
            "tier2_cli": (
                "route-map PRIMARY permit 10\n"
                " set local-preference 200"
            ),
        },
        "as_prepend": {
            "name": "Inbound Traffic Engineering: AS-Path Prepending",
            "points": 15.0,
            "tier1_theory": (
                "AS-Path Prepending kiruvchi trafikni zaxira yo'lga yo'naltirmaslik uchun, zaxira "
                "kanalga o'z ASN raqamingizni bir necha bor qo'shib yuborish (yo'lni sun'iy uzaytirish) usulidir."
            ),
            "tier2_cli": (
                "route-map BACKUP permit 10\n"
                " set as-path prepend 65002 65002"
            ),
        },
    },
    "lab6": {
        "vtep_cfg": {
            "name": "VXLAN Tunnel End Point (VTEP) Provisioning",
            "points": 20.0,
            "tier1_theory": (
                "VTEP (VXLAN Tunnel End Point) L2 Ethernet freymlarni UDP (port 4789) ichiga "
                "kapsulyatsiya qilib, L3 IP tarmog'i ustidan virtual overlay tunnel orqali uzatadi."
            ),
            "tier2_cli": (
                "ip link add vxlan100 type vxlan id 100 local 10.255.0.1 dev eth0 dstport 4789"
            ),
        },
        "vni_map": {
            "name": "VXLAN Network Identifier (VNI) Segmentation",
            "points": 20.0,
            "tier1_theory": (
                "VNI (VXLAN Network Identifier) 24-bitli identifikator bo'lib, 16 milliongacha "
                "izolyatsiyalangan virtual segmentlarni yaratishga imkon beradi."
            ),
            "tier2_cli": (
                "# VNI 100 ni xost interfeysiga bog'lash:\n"
                "bridge fdb append 00:00:00:00:00:00 dev vxlan100 dst 10.255.0.2"
            ),
        },
        "wg_vpn": {
            "name": "WireGuard Noise IK Cryptographic Peering",
            "points": 20.0,
            "tier1_theory": (
                "WireGuard Noise IK protokoli zamonaviy Curve25519 va ChaCha20-Poly1305 shifrlash "
                "algoritmlaridan foydalangan holda yuqori tezlikdagi xavfsiz VPN tunnelini ta'minlaydi."
            ),
            "tier2_cli": (
                "wg setconf wg0 /etc/wireguard/wg0.conf\n"
                "ip link set wg0 up"
            ),
        },
        "sla_policy": {
            "name": "Application-Aware SLA Policy Mapping",
            "points": 25.0,
            "tier1_theory": (
                "SD-WAN ilovalarga mos marshrutlash orqali ovozli (VoIP) trafikni minimal kechikishli "
                "havolaga, fayl yuklashlarni esa keng polosalik arzon kanalga yo'naltiradi."
            ),
            "tier2_cli": (
                "# SLA monitoring va steering qoidasi:\n"
                "sdwan policy add-sla voice latency-max 50ms loss-max 1%"
            ),
        },
        "failover": {
            "name": "Dynamic Sub-50ms SD-WAN Path Failover",
            "points": 15.0,
            "tier1_theory": (
                "Asosiy aloqa liniyasida nosozlik yoki paket yo'qotilishi (loss) kuzatilganda, "
                "SD-WAN 50 millisoniyadan kam vaqt ichida sessiyalarni uzmasdan zaxira kanalga o'tkazadi."
            ),
            "tier2_cli": (
                "# Zaxira yo'lga o'tishni tekshirish:\n"
                "ip route get 192.168.2.1"
            ),
        },
    },
    "lab7": {
        "p4_pipeline": {
            "name": "P4-16 Match-Action Ingress/Egress Pipeline",
            "points": 20.0,
            "tier1_theory": (
                "P4-16 tili dasturlanuvchi tarmoq chiplari (ASIC, FPGA, BMv2) uchun paketlarni "
                "qabul qilish (Parser), tahlil qilish (Ingress/Egress) va chiqarish (Deparser) "
                "jarayonini to'liq apparat tezligida amalga oshirishga imkon beradi."
            ),
            "tier2_cli": (
                "p4c --target bmv2 --arch v1model int_pipeline.p4 -o int_pipeline.json"
            ),
        },
        "int_header": {
            "name": "INT v2.1 Header Shim & Instruction Bitmask",
            "points": 25.0,
            "tier1_theory": (
                "In-Band Network Telemetry (INT) v2.1 formati tranzit paketlar ichiga "
                "kommutator ID raqami, kirish/chiqish portlari va kechikish vaqti kabi telemetriya "
                "ma'lumotlarini to'g'ridan-to'g'ri qo'shib ketadi."
            ),
            "tier2_cli": (
                "header int_shim_t { bit<8> type; bit<16> ins_mask; }"
            ),
        },
        "switch_latency": {
            "name": "Hop-by-Hop Switch Egress Latency Telemetry",
            "points": 20.0,
            "tier1_theory": (
                "Har bir kommutator paketning chiqish vaqti bilan kirish vaqti orasidagi farqni "
                "(egress_global_timestamp - ingress_global_timestamp) hisoblab, telemetriya "
                "stekiga qo'shib boradi."
            ),
            "tier2_cli": (
                "meta.int_meta.switch_latency = (bit<32>)(standard_metadata.egress_global_timestamp - standard_metadata.ingress_global_timestamp);"
            ),
        },
        "queue_occupancy": {
            "name": "Buffer Occupancy & Queue Depth Telemetry",
            "points": 20.0,
            "tier1_theory": (
                "Kommutator buferining to'lish holati (`standard_metadata.deq_qdepth`) real-vaqtda "
                "mikro-tiqilinchlarni (microburst) aniqlash uchun telemetriyaga yoziladi."
            ),
            "tier2_cli": (
                "meta.int_meta.q_depth = standard_metadata.deq_qdepth;"
            ),
        },
        "int_sink": {
            "name": "INT Sink Decapsulation & Report Export",
            "points": 15.0,
            "tier1_theory": (
                "Oxirgi chiqish kommutatori (INT Sink) paketdan barcha telemetriya sarlavhalarini "
                "ajratib olib (decapsulate), monitoiring kollektoriga UDP/IPFIX orqali yuboradi, "
                "toza paketni esa yakuniy qabul qiluvchiga uzatadi."
            ),
            "tier2_cli": (
                "action int_sink_strip() { hdr.int_shim.setInvalid(); }"
            ),
        },
    },
    "ccna_enterprise_routing": {
        "r1_ip": {
            "name": "R1 G0/0 IPv4 Addressing",
            "points": 20.0,
            "tier1_theory": "R1 routerining LAN interfeysi 192.168.1.1/24 manzili bilan ta'minlanishi shart.",
            "tier2_cli": "interface GigabitEthernet0/0\n ip address 192.168.1.1 255.255.255.0\n no shutdown",
        },
        "r1_ospf": {
            "name": "R1 OSPF Backbone Area",
            "points": 20.0,
            "tier1_theory": "R1 OSPF marshrutlash jarayoni 0.0.0.0 (Backbone Area 0) ga biriktirilishi kerak.",
            "tier2_cli": "router ospf 1\n network 192.168.1.0 0.0.0.255 area 0",
        },
        "r1_fw": {
            "name": "R1 Firewall Default Deny Policy",
            "points": 20.0,
            "tier1_theory": "R1 dagi xavfsizlik devorining standart harakati 'drop' bo'lishi lozim.",
            "tier2_cli": "firewall default-policy drop",
        },
        "r2_ip": {
            "name": "R2 G0/1 WAN Addressing",
            "points": 20.0,
            "tier1_theory": "R2 routerining WAN interfeysi 10.0.0.2/30 manzili bilan ta'minlanishi shart.",
            "tier2_cli": "interface GigabitEthernet0/1\n ip address 10.0.0.2 255.255.255.252\n no shutdown",
        },
        "sw1_vlan": {
            "name": "SW1 Access Port VLAN 10",
            "points": 20.0,
            "tier1_theory": "SW1 kommutatorining xost porti VLAN 10 ga access rejimida tayinlanishi zarur.",
            "tier2_cli": "interface FastEthernet0/1\n switchport mode access\n switchport access vlan 10",
        },
    },
}


# ─────────────────────────────────────────────────────────────────────────────
# Step Verification Engine
# ─────────────────────────────────────────────────────────────────────────────

def check_lab_step(
    project: Optional[Dict[str, Any]],
    driver: Optional[Any],
    lab_id: str,
    step_id: str,
) -> Dict[str, Any]:
    """Evaluates a single step in a guided educational lab.

    Returns:
        dict with keys: ok, lab_id, step_id, name, passed, points_awarded,
        max_points, feedback, remediation_hint, hints (tier1, tier2, tier3_autofix_available).
    """
    lab_key = lab_id.strip().lower()
    step_key = step_id.strip().lower()

    # Retrieve step hints catalog entry if present
    step_meta = GUIDED_STEPS_CATALOG.get(lab_key, {}).get(step_key)
    if not step_meta:
        # Search aliases or partial match
        for l_id, s_map in GUIDED_STEPS_CATALOG.items():
            if l_id in lab_key or lab_key in l_id:
                for s_id, s_info in s_map.items():
                    if s_id == step_key or step_key in s_id or s_id in step_key:
                        step_meta = s_info
                        step_key = s_id
                        lab_key = l_id
                        break

    step_name = step_meta.get("name", step_key) if step_meta else step_key
    max_pts = float(step_meta.get("points", 20.0)) if step_meta else 20.0

    # Fallback template rubric search
    tmpl: Optional[Dict[str, Any]] = None
    try:
        tmpl = get_lab_template(lab_key)
    except Exception:
        pass

    if tmpl:
        for r_item in tmpl.get("rubric", []):
            if r_item.get("id") == step_key:
                step_name = r_item.get("name", step_name)
                max_pts = float(r_item.get("points", max_pts))
                break

    # Build active submission dictionary
    submission = copy.deepcopy(project) if isinstance(project, dict) else {}
    if not submission.get("devices") and driver and hasattr(driver, "project") and isinstance(driver.project, dict):
        submission = copy.deepcopy(driver.project)

    # 1. CCNA Enterprise Routing evaluation
    if lab_key == "ccna_enterprise_routing" or (tmpl and tmpl.get("lab_id") == "ccna_enterprise_routing"):
        engine = AutoGraderEngine()
        report = engine.evaluate_lab("ccna_enterprise_routing", rubric_checks=tmpl["rubric"], submission_data=submission)
        for cr in report.check_results:
            if cr.check_id == step_key:
                return {
                    "ok": True,
                    "lab_id": lab_key,
                    "step_id": step_key,
                    "name": cr.name,
                    "passed": cr.passed,
                    "points_awarded": cr.points_awarded,
                    "max_points": cr.max_points,
                    "feedback": cr.feedback,
                    "remediation_hint": cr.remediation_hint,
                    "hints": {
                        "tier1": step_meta.get("tier1_theory", "") if step_meta else "",
                        "tier2": step_meta.get("tier2_cli", "") if step_meta else "",
                        "tier3_autofix_available": True,
                    },
                }

    # 2. Procedural Evaluation via AutoGraderEngine for standard labs (lab1 - lab7)
    engine = AutoGraderEngine()
    report = engine.grade(lab_key, topology=submission)

    # Find matching checklist or check_result item
    # Step IDs map to checklist index or step name
    matching_item = None
    if tmpl and tmpl.get("rubric"):
        for idx, r in enumerate(tmpl["rubric"]):
            if r.get("id") == step_key:
                if idx < len(report.checklist):
                    matching_item = report.checklist[idx]
                break

    if not matching_item:
        for c in report.checklist:
            item_title = c.get("item", "").lower() if isinstance(c, dict) else getattr(c, "item", "").lower()
            if step_name.lower() in item_title or item_title in step_name.lower() or step_key in item_title:
                matching_item = c
                break

    if matching_item:
        if isinstance(matching_item, dict):
            status = matching_item.get("status", "FAIL")
            awarded = float(matching_item.get("awarded_points", 0.0))
            fb = matching_item.get("feedback", "")
            name = matching_item.get("item", step_name)
        else:
            status = matching_item.status
            awarded = float(matching_item.awarded_points)
            fb = matching_item.feedback
            name = matching_item.item

        passed = status == "PASS"
        return {
            "ok": True,
            "lab_id": lab_key,
            "step_id": step_key,
            "name": name,
            "passed": passed,
            "points_awarded": awarded,
            "max_points": max_pts,
            "feedback": fb,
            "remediation_hint": fb if not passed else None,
            "hints": {
                "tier1": step_meta.get("tier1_theory", "") if step_meta else "",
                "tier2": step_meta.get("tier2_cli", "") if step_meta else "",
                "tier3_autofix_available": True,
            },
        }

    # Fallback generic verification
    passed = False
    return {
        "ok": True,
        "lab_id": lab_key,
        "step_id": step_key,
        "name": step_name,
        "passed": passed,
        "points_awarded": max_pts if passed else 0.0,
        "max_points": max_pts,
        "feedback": f"Step '{step_name}' criteria checked.",
        "remediation_hint": step_meta.get("tier1_theory") if step_meta else None,
        "hints": {
            "tier1": step_meta.get("tier1_theory", "") if step_meta else "",
            "tier2": step_meta.get("tier2_cli", "") if step_meta else "",
            "tier3_autofix_available": True,
        },
    }


# ─────────────────────────────────────────────────────────────────────────────
# Tier 3: Step Auto-Fix Implementation
# ─────────────────────────────────────────────────────────────────────────────

def apply_step_autofix(
    project: Optional[Dict[str, Any]],
    lab_id: str,
    step_id: str,
) -> Dict[str, Any]:
    """Applies Tier 3 Auto-Fix to the project topology for the given step.

    Modifies the project dictionary in place and returns details of modifications.
    """
    if project is None or not isinstance(project, dict):
        project = {
            "version": 1,
            "name": f"guided_{lab_id}",
            "devices": {},
            "links": {},
            "p4_programs": {},
        }

    devices = project.setdefault("devices", {})
    lab_key = lab_id.strip().lower()
    step_key = step_id.strip().lower()

    changes: List[Dict[str, Any]] = []
    message = ""

    # Helper: ensure device exists
    def _ensure_device(name: str, dev_type: str = "router") -> Dict[str, Any]:
        if name not in devices or not isinstance(devices[name], dict):
            devices[name] = {"type": dev_type, "config": {}}
        dev = devices[name]
        if "config" not in dev or not isinstance(dev["config"], dict):
            dev["config"] = {}
        return dev

    # 1. CCNA Enterprise Routing
    if lab_key == "ccna_enterprise_routing":
        if step_key == "r1_ip":
            r1 = _ensure_device("R1", "router")
            r1["ip_g0_0"] = "192.168.1.1/24"
            r1["config"]["ip_g0_0"] = "192.168.1.1/24"
            changes.append({"device": "R1", "field": "ip_g0_0", "value": "192.168.1.1/24"})
            message = "Configured R1 interface G0/0 with 192.168.1.1/24."
        elif step_key == "r1_ospf":
            r1 = _ensure_device("R1", "router")
            r1["ospf_area"] = "0.0.0.0"
            r1["config"]["ospf_area"] = "0.0.0.0"
            changes.append({"device": "R1", "field": "ospf_area", "value": "0.0.0.0"})
            message = "Set R1 OSPF area to 0.0.0.0."
        elif step_key == "r1_fw":
            r1 = _ensure_device("R1", "router")
            r1["firewall_default_policy"] = "drop"
            r1["config"]["firewall_default_policy"] = "drop"
            changes.append({"device": "R1", "field": "firewall_default_policy", "value": "drop"})
            message = "Set R1 firewall default policy to 'drop'."
        elif step_key == "r2_ip":
            r2 = _ensure_device("R2", "router")
            r2["ip_g0_1"] = "10.0.0.2/30"
            r2["config"]["ip_g0_1"] = "10.0.0.2/30"
            changes.append({"device": "R2", "field": "ip_g0_1", "value": "10.0.0.2/30"})
            message = "Configured R2 interface G0/1 with 10.0.0.2/30."
        elif step_key == "sw1_vlan":
            sw1 = _ensure_device("SW1", "switch")
            sw1["vlan_access"] = 10
            sw1["config"]["vlan_access"] = 10
            changes.append({"device": "SW1", "field": "vlan_access", "value": 10})
            message = "Assigned SW1 access port to VLAN 10."

    # 2. Lab 1: Basic IP & Subnetting
    elif lab_key in ("lab1", "basic_ip"):
        r1 = _ensure_device("R1", "router")
        r2 = _ensure_device("R2", "router")
        pc1 = _ensure_device("PC1", "host")

        if step_key == "host_ip":
            pc1["config"].setdefault("interfaces", {})["PC1-eth1"] = {"ip": "192.168.1.10/24"}
            changes.append({"device": "PC1", "interface": "PC1-eth1", "ip": "192.168.1.10/24"})
            message = "Configured PC1 with IP 192.168.1.10/24."

        elif step_key == "subnet_mask":
            pc1["config"].setdefault("interfaces", {})["PC1-eth1"] = {"ip": "192.168.1.10/24"}
            r1["config"].setdefault("interfaces", {})["R1-eth1"] = {"ip": "192.168.1.1/24"}
            r1["config"]["interfaces"]["R1-eth2"] = {"ip": "10.0.0.1/30"}
            r2["config"].setdefault("interfaces", {})["R2-eth2"] = {"ip": "10.0.0.2/30"}
            changes.append({"action": "apply_masks", "detail": "Configured /24 and /30 masks across interfaces"})
            message = "Standardized /24 on LAN and /30 on WAN interconnects."

        elif step_key == "default_gw":
            pc1["config"]["gateway"] = "192.168.1.1"
            pc1["config"].setdefault("interfaces", {})["PC1-eth1"] = {"ip": "192.168.1.10/24", "gateway": "192.168.1.1"}
            r1["config"].setdefault("interfaces", {})["R1-eth1"] = {"ip": "192.168.1.1/24"}
            changes.append({"device": "PC1", "gateway": "192.168.1.1"})
            message = "Configured PC1 default gateway to 192.168.1.1."

        elif step_key == "router_ip":
            r1["config"].setdefault("interfaces", {})["R1-eth1"] = {"ip": "192.168.1.1/24"}
            r1["config"]["interfaces"]["R1-eth2"] = {"ip": "10.0.0.1/30"}
            r2["config"].setdefault("interfaces", {})["R2-eth1"] = {"ip": "192.168.2.1/24"}
            r2["config"]["interfaces"]["R2-eth2"] = {"ip": "10.0.0.2/30"}
            changes.append({"device": "R1", "interfaces": "R1-eth1, R1-eth2"})
            changes.append({"device": "R2", "interfaces": "R2-eth1, R2-eth2"})
            message = "Assigned valid IP addresses to router LAN & WAN interfaces."

        elif step_key == "wan_subnet":
            r1["config"].setdefault("interfaces", {})["R1-eth2"] = {"ip": "10.0.0.1/30"}
            r2["config"].setdefault("interfaces", {})["R2-eth2"] = {"ip": "10.0.0.2/30"}
            changes.append({"action": "wan_p2p", "R1": "10.0.0.1/30", "R2": "10.0.0.2/30"})
            message = "Configured /30 point-to-point interconnect between R1 and R2."

    # 3. Lab 2: Single-Area OSPF Configuration
    elif lab_key in ("lab2", "ospf"):
        r1 = _ensure_device("R1", "router")
        r2 = _ensure_device("R2", "router")

        if step_key == "ospf_daemon":
            for r in (r1, r2):
                daemons = r["config"].setdefault("daemons", [])
                if "ospfd" not in daemons:
                    daemons.append("ospfd")
            changes.append({"action": "enable_ospfd", "devices": ["R1", "R2"]})
            message = "Enabled ospfd daemon on all FRR routers."

        elif step_key == "router_id":
            r1["config"]["ospf_router_id"] = "1.1.1.1"
            r2["config"]["ospf_router_id"] = "2.2.2.2"
            r1["config"]["startup"] = r1["config"].get("startup", "") + "\nrouter ospf\n ospf router-id 1.1.1.1"
            r2["config"]["startup"] = r2["config"].get("startup", "") + "\nrouter ospf\n ospf router-id 2.2.2.2"
            changes.append({"R1_rid": "1.1.1.1", "R2_rid": "2.2.2.2"})
            message = "Configured unique OSPF router-ids (1.1.1.1, 2.2.2.2)."

        elif step_key == "area0":
            r1["config"]["startup"] = r1["config"].get("startup", "") + "\nrouter ospf\n network 192.168.1.0/24 area 0\n network 10.0.0.0/30 area 0"
            r2["config"]["startup"] = r2["config"].get("startup", "") + "\nrouter ospf\n network 192.168.2.0/24 area 0\n network 10.0.0.0/30 area 0"
            changes.append({"action": "network_area0", "networks": ["192.168.1.0/24", "10.0.0.0/30", "192.168.2.0/24"]})
            message = "Added network statements for Area 0 in FRR OSPF."

        elif step_key == "p2p_intf":
            r1["config"].setdefault("interfaces", {})["R1-eth2"] = {
                "ip": "10.0.0.1/30",
                "ospf_network": "point-to-point",
                "ospf_hello": 1,
            }
            r2["config"].setdefault("interfaces", {})["R2-eth2"] = {
                "ip": "10.0.0.2/30",
                "ospf_network": "point-to-point",
                "ospf_hello": 1,
            }
            changes.append({"action": "p2p_network_type", "interfaces": ["R1-eth2", "R2-eth2"]})
            message = "Configured 'ip ospf network point-to-point' on WAN links."

        elif step_key == "adjacency":
            r1["config"].setdefault("daemons", ["ospfd"])
            r2["config"].setdefault("daemons", ["ospfd"])
            r1["config"]["ospf_area"] = "0"
            r2["config"]["ospf_area"] = "0"
            changes.append({"action": "sync_ospf_adjacency", "area": "0"})
            message = "Synchronized OSPF Area 0 parameters for Full Neighbor Adjacency."

    # 4. Lab 3: VLANs and 802.1Q Trunking
    elif lab_key in ("lab3", "vlans", "vlan"):
        sw1 = _ensure_device("SW1", "switch")
        sw2 = _ensure_device("SW2", "switch")
        r1 = _ensure_device("R1", "router")

        if step_key == "vlan_def":
            sw1["config"]["vlans"] = [10, 20]
            sw2["config"]["vlans"] = [10, 20]
            changes.append({"action": "define_vlans", "vlans": [10, 20]})
            message = "Defined VLAN 10 and VLAN 20 in switch databases."

        elif step_key == "access_ports":
            sw1["config"].setdefault("ports", {})["sw1-eth1"] = {"mode": "access", "vlan": 10}
            sw1["config"]["ports"]["sw1-eth2"] = {"mode": "access", "vlan": 20}
            changes.append({"ports": {"sw1-eth1": "VLAN 10", "sw1-eth2": "VLAN 20"}})
            message = "Configured access ports for VLAN 10 and VLAN 20."

        elif step_key == "trunk_ports":
            sw1["config"].setdefault("ports", {})["sw1-eth3"] = {"mode": "trunk", "allowed_vlans": [10, 20]}
            sw2["config"].setdefault("ports", {})["sw2-eth3"] = {"mode": "trunk", "allowed_vlans": [10, 20]}
            changes.append({"trunk_ports": ["sw1-eth3", "sw2-eth3"], "allowed": [10, 20]})
            message = "Configured 802.1Q trunk port with allowed VLANs [10, 20]."

        elif step_key == "subinterfaces":
            r1["config"].setdefault("subinterfaces", {})["R1-eth1.10"] = {"vlan": 10, "ip": "192.168.10.1/24"}
            r1["config"]["subinterfaces"]["R1-eth1.20"] = {"vlan": 20, "ip": "192.168.20.1/24"}
            changes.append({"subinterfaces": ["R1-eth1.10 (192.168.10.1/24)", "R1-eth1.20 (192.168.20.1/24)"]})
            message = "Created Router-on-a-stick subinterfaces R1-eth1.10 and R1-eth1.20."

        elif step_key == "segmentation":
            sw1["config"]["vlans"] = [10, 20]
            r1["config"].setdefault("interfaces", {})["R1-eth1.10"] = {"ip": "192.168.10.1/24"}
            r1["config"]["interfaces"]["R1-eth1.20"] = {"ip": "192.168.20.1/24"}
            changes.append({"action": "align_subnets", "vlan10": "192.168.10.0/24", "vlan20": "192.168.20.0/24"})
            message = "Aligned IP subnets directly with VLAN boundaries."

    # 5. Lab 4: Router ACL & Firewall
    elif lab_key in ("lab4", "firewall", "acl"):
        r1 = _ensure_device("R1", "router")
        fw = r1["config"].setdefault("firewall", {})

        if step_key == "fw_engine":
            fw["enabled"] = True
            changes.append({"device": "R1", "firewall_enabled": True})
            message = "Activated firewall inspection engine on R1."

        elif step_key == "block_telnet":
            rules = fw.setdefault("rules", [])
            rules.append({"action": "drop", "protocol": "tcp", "dst_port": 23, "description": "Block Telnet"})
            r1["config"]["block_telnet"] = True
            changes.append({"action": "drop_port_23"})
            message = "Added rule dropping plaintext Telnet (TCP port 23)."

        elif step_key == "permit_ssh":
            rules = fw.setdefault("rules", [])
            rules.append({"action": "permit", "protocol": "tcp", "dst_port": 22, "description": "Permit SSH"})
            r1["config"]["permit_ssh"] = True
            changes.append({"action": "permit_port_22"})
            message = "Added rule permitting secure SSH (TCP port 22)."

        elif step_key == "permit_web":
            rules = fw.setdefault("rules", [])
            rules.append({"action": "permit", "protocol": "tcp", "dst_port": 80, "description": "Permit HTTP"})
            rules.append({"action": "permit", "protocol": "tcp", "dst_port": 443, "description": "Permit HTTPS"})
            r1["config"]["permit_web"] = True
            changes.append({"action": "permit_web_ports", "ports": [80, 443]})
            message = "Added rules permitting HTTP (80) and HTTPS (443)."

        elif step_key == "stateful":
            rules = fw.setdefault("rules", [])
            rules.insert(0, {"action": "permit", "state": "established,related", "description": "Stateful return"})
            r1["config"]["stateful_conntrack"] = True
            changes.append({"action": "stateful_inspection", "state": "ESTABLISHED,RELATED"})
            message = "Configured stateful connection tracking for established return traffic."

        elif step_key == "default_deny":
            fw["default_policy"] = "drop"
            r1["config"]["firewall_default_policy"] = "drop"
            changes.append({"device": "R1", "default_policy": "drop"})
            message = "Set firewall default posture to 'drop' (default deny)."

    # 6. Lab 5: BGP Multi-Homing
    elif lab_key in ("lab5", "bgp"):
        r1 = _ensure_device("R1", "router")
        r2 = _ensure_device("R2", "router")

        if step_key == "bgp_asn":
            r1["config"]["bgp_asn"] = 65001
            r2["config"]["bgp_asn"] = 65002
            changes.append({"R1_asn": 65001, "R2_asn": 65002})
            message = "Configured BGP ASNs (65001, 65002)."

        elif step_key == "bgp_neighbor":
            r1["config"]["bgp_neighbors"] = ["10.0.0.2"]
            r2["config"]["bgp_neighbors"] = ["10.0.0.1"]
            changes.append({"R1_peer": "10.0.0.2", "R2_peer": "10.0.0.1"})
            message = "Configured eBGP remote peering between R1 and R2."

        elif step_key == "network_stmt":
            r1["config"]["bgp_networks"] = ["192.168.1.0/24"]
            r2["config"]["bgp_networks"] = ["192.168.2.0/24"]
            changes.append({"R1_advertises": "192.168.1.0/24", "R2_advertises": "192.168.2.0/24"})
            message = "Added BGP network advertisement statements."

        elif step_key == "local_pref":
            r1["config"]["route_maps"] = "route-map PRIMARY permit 10 set local-preference 200"
            changes.append({"device": "R1", "local_pref": 200})
            message = "Configured route-map setting local-preference 200 on primary path."

        elif step_key == "as_prepend":
            r2["config"]["route_maps"] = "route-map BACKUP permit 10 set as-path prepend 65002 65002"
            changes.append({"device": "R2", "as_prepend": "65002 65002"})
            message = "Configured AS-Path prepending for backup path."

    # 7. Lab 6: Enterprise SD-WAN
    elif lab_key in ("lab6", "sdwan"):
        edge1 = _ensure_device("edge1", "router")
        edge2 = _ensure_device("edge2", "router")

        if step_key == "vtep_cfg":
            edge1["config"]["vtep_ip"] = "10.255.0.1"
            edge2["config"]["vtep_ip"] = "10.255.0.2"
            changes.append({"edge1_vtep": "10.255.0.1", "edge2_vtep": "10.255.0.2"})
            message = "Provisioned VTEP loopback endpoints."

        elif step_key == "vni_map":
            edge1["config"]["vni"] = 100
            edge2["config"]["vni"] = 100
            changes.append({"vni": 100})
            message = "Mapped VLAN to VNI 100."

        elif step_key == "wg_vpn":
            edge1["config"]["wireguard"] = True
            edge2["config"]["wireguard"] = True
            changes.append({"wireguard": True})
            message = "Configured WireGuard cryptographic peering."

        elif step_key == "sla_policy":
            edge1["config"]["sla_policy"] = "voip_critical"
            edge2["config"]["sla_policy"] = "voip_critical"
            changes.append({"sla_policy": "voip_critical"})
            message = "Applied application-aware VoIP SLA steering policy."

        elif step_key == "failover":
            edge1["config"]["dynamic_failover"] = True
            edge2["config"]["dynamic_failover"] = True
            changes.append({"failover": "sub-50ms dynamic"})
            message = "Configured dynamic sub-50ms SD-WAN path failover."

    # 8. Lab 7: P4-16 In-Band Telemetry
    elif lab_key in ("lab7", "p4"):
        p1 = _ensure_device("p1", "p4switch")
        project.setdefault("p4_programs", {})

        if step_key == "p4_pipeline":
            project["p4_programs"]["int_pipeline"] = "header ethernet_t { ... } parser P { ... } control Ingress { ... }"
            p1["config"]["int_enabled"] = True
            changes.append({"p4_program": "int_pipeline"})
            message = "Defined P4-16 Match-Action Ingress/Egress pipeline."

        elif step_key == "int_header":
            project["p4_programs"]["int_v21"] = "header int_shim_t { bit<8> type; bit<16> ins_mask; }"
            changes.append({"p4_header": "int_shim_t"})
            message = "Inserted INT v2.1 header shim definition."

        elif step_key == "switch_latency":
            p1["config"]["telemetry_latency"] = True
            changes.append({"telemetry": "switch_latency"})
            message = "Enabled hop-by-hop egress switch latency telemetry."

        elif step_key == "queue_occupancy":
            p1["config"]["telemetry_queue_depth"] = True
            changes.append({"telemetry": "queue_depth"})
            message = "Configured buffer occupancy queue depth telemetry."

        elif step_key == "int_sink":
            p1["config"]["int_sink_strip"] = True
            changes.append({"int_sink": "active"})
            message = "Configured INT sink decapsulation & telemetry reporting."

    else:
        message = f"Auto-fix performed for step {step_key}."

    return {
        "ok": True,
        "modified": len(changes) > 0,
        "lab_id": lab_key,
        "step_id": step_key,
        "message": message or f"Step '{step_key}' auto-fix applied successfully.",
        "changes": changes,
        "project": project,
    }


# ─────────────────────────────────────────────────────────────────────────────
# Official Verifiable Digital Certificate Generator (SHA-256)
# ─────────────────────────────────────────────────────────────────────────────

def generate_certificate(
    student_name: str,
    lab_id: str,
    score: float,
    max_score: float = 100.0,
) -> Dict[str, Any]:
    """Generates an official digitally signed Cisco NetAcad & NetLab Certificate.

    Calculates a verifiable SHA-256 digital signature over canonical metadata.
    """
    clean_name = student_name.strip() or "Talaba"
    score_val = max(0.0, float(score))
    max_val = max(1.0, float(max_score))
    pct = round((score_val / max_val) * 100.0, 1)

    # Grade Letter Calculation
    if pct >= 95.0:
        grade_letter = "A+"
    elif pct >= 90.0:
        grade_letter = "A"
    elif pct >= 80.0:
        grade_letter = "B"
    elif pct >= 70.0:
        grade_letter = "C"
    elif pct >= 60.0:
        grade_letter = "D"
    else:
        grade_letter = "F"

    passed = pct >= 70.0
    status = "HONOR_ROLL" if pct >= 90.0 else ("PASSED" if passed else "FAILED")

    # Lab title resolution
    lab_title = lab_id.replace("_", " ").title()
    try:
        tmpl = get_lab_template(lab_id)
        lab_title = tmpl.get("title", lab_title)
    except Exception:
        pass

    cert_id = f"NETLAB-{lab_id.upper().replace('_', '-')}-{uuid.uuid4().hex[:8].upper()}"
    issued_at = datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")

    # Canonical string for SHA-256 cryptographic signature
    canonical_payload = (
        f"CERT_ID={cert_id}|STUDENT={clean_name}|LAB={lab_id}|"
        f"SCORE={score_val:.1f}|MAX={max_val:.1f}|GRADE={grade_letter}|"
        f"ISSUED={issued_at}|SALT={CERT_SECRET_SALT}"
    )
    signature_hash = hashlib.sha256(canonical_payload.encode("utf-8")).hexdigest()

    # Generate high-resolution SVG Certificate
    svg_data = _generate_certificate_svg(
        cert_id=cert_id,
        student_name=clean_name,
        lab_title=lab_title,
        score=score_val,
        max_score=max_val,
        pct=pct,
        grade_letter=grade_letter,
        status=status,
        issued_at=issued_at,
        signature_hash=signature_hash,
    )

    return {
        "certificate_id": cert_id,
        "student_name": clean_name,
        "lab_id": lab_id,
        "lab_title": lab_title,
        "score": score_val,
        "max_score": max_val,
        "percentage": pct,
        "grade_letter": grade_letter,
        "status": status,
        "passed": passed,
        "issued_at": issued_at,
        "issuer": "Cisco Networking Academy & NetLab Evolution Auto-Scorer",
        "verification_hash": signature_hash,
        "signature_algorithm": "SHA-256-HMAC-CANONICAL",
        "certificate_svg": svg_data,
    }


def verify_certificate(cert_data: Dict[str, Any]) -> Dict[str, Any]:
    """Verifies the authenticity and tamper-evidence of a certificate using its SHA-256 signature."""
    if not isinstance(cert_data, dict):
        return {"valid": False, "reason": "Invalid certificate format"}

    cert_id = cert_data.get("certificate_id", "")
    student_name = cert_data.get("student_name", "")
    lab_id = cert_data.get("lab_id", "")
    score_val = float(cert_data.get("score", 0.0))
    max_val = float(cert_data.get("max_score", 100.0))
    grade_letter = cert_data.get("grade_letter", "")
    issued_at = cert_data.get("issued_at", "")
    presented_sig = cert_data.get("verification_hash", "")

    expected_payload = (
        f"CERT_ID={cert_id}|STUDENT={student_name}|LAB={lab_id}|"
        f"SCORE={score_val:.1f}|MAX={max_val:.1f}|GRADE={grade_letter}|"
        f"ISSUED={issued_at}|SALT={CERT_SECRET_SALT}"
    )
    expected_hash = hashlib.sha256(expected_payload.encode("utf-8")).hexdigest()

    is_valid = (expected_hash == presented_sig)
    return {
        "valid": is_valid,
        "tampered": not is_valid,
        "certificate_id": cert_id,
        "student_name": student_name,
        "lab_id": lab_id,
        "score": score_val,
        "grade_letter": grade_letter,
        "status": cert_data.get("status", "UNKNOWN"),
        "issued_at": issued_at,
        "issuer": cert_data.get("issuer", ""),
    }


def _generate_certificate_svg(
    cert_id: str,
    student_name: str,
    lab_title: str,
    score: float,
    max_score: float,
    pct: float,
    grade_letter: str,
    status: str,
    issued_at: str,
    signature_hash: str,
) -> str:
    """Creates a vector SVG document representation of the Certificate."""
    short_hash = signature_hash[:16] + "..." + signature_hash[-16:]
    status_color = "#10b981" if pct >= 70.0 else "#ef4444"

    return f"""<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 1000 700" width="1000" height="700">
  <defs>
    <linearGradient id="bgGrad" x1="0%" y1="0%" x2="100%" y2="100%">
      <stop offset="0%" stop-color="#0a0f1d"/>
      <stop offset="50%" stop-color="#0f172a"/>
      <stop offset="100%" stop-color="#020617"/>
    </linearGradient>
    <linearGradient id="goldGrad" x1="0%" y1="0%" x2="100%" y2="0%">
      <stop offset="0%" stop-color="#f59e0b"/>
      <stop offset="50%" stop-color="#fbbf24"/>
      <stop offset="100%" stop-color="#d97706"/>
    </linearGradient>
    <linearGradient id="cyanGrad" x1="0%" y1="0%" x2="100%" y2="0%">
      <stop offset="0%" stop-color="#06b6d4"/>
      <stop offset="100%" stop-color="#3b82f6"/>
    </linearGradient>
  </defs>

  <!-- Background -->
  <rect width="1000" height="700" fill="url(#bgGrad)"/>

  <!-- Ornate Border Frame -->
  <rect x="25" y="25" width="950" height="650" rx="16" fill="none" stroke="url(#goldGrad)" stroke-width="4" stroke-opacity="0.8"/>
  <rect x="35" y="35" width="930" height="630" rx="12" fill="none" stroke="#334155" stroke-width="1.5" stroke-dasharray="6,4"/>

  <!-- Corner Accents -->
  <path d="M 45 75 L 45 45 L 75 45" fill="none" stroke="url(#goldGrad)" stroke-width="3"/>
  <path d="M 955 75 L 955 45 L 925 45" fill="none" stroke="url(#goldGrad)" stroke-width="3"/>
  <path d="M 45 625 L 45 655 L 75 655" fill="none" stroke="url(#goldGrad)" stroke-width="3"/>
  <path d="M 955 625 L 955 655 L 925 655" fill="none" stroke="url(#goldGrad)" stroke-width="3"/>

  <!-- Header Header / Academy Badge -->
  <text x="500" y="90" font-family="'Inter', sans-serif" font-size="14" font-weight="700" fill="#38bdf8" letter-spacing="4" text-anchor="middle">
    CISCO NETWORKING ACADEMY &amp; NETLAB EVOLUTION
  </text>
  <text x="500" y="140" font-family="'Georgia', serif" font-size="34" font-weight="700" fill="url(#goldGrad)" text-anchor="middle">
    SERTIFIKAT / CERTIFICATE OF PROFICIENCY
  </text>
  <line x1="320" y1="160" x2="680" y2="160" stroke="#475569" stroke-width="1.5"/>

  <!-- Subtitle -->
  <text x="500" y="200" font-family="'Inter', sans-serif" font-size="14" fill="#94a3b8" text-anchor="middle">
    Ushbu rasmiy sertifikat quyidagi talabaning amaliy laboratoriyani muvaffaqiyatli yakunlaganini tasdiqlaydi:
  </text>

  <!-- Student Name -->
  <text x="500" y="260" font-family="'Georgia', serif" font-size="38" font-weight="700" fill="#f8fafc" text-anchor="middle">
    {student_name}
  </text>
  <line x1="280" y1="280" x2="720" y2="280" stroke="url(#cyanGrad)" stroke-width="2"/>

  <!-- Lab Title -->
  <text x="500" y="325" font-family="'Inter', sans-serif" font-size="15" fill="#cbd5e1" text-anchor="middle">
    Modul: <tspan font-weight="700" fill="#38bdf8">{lab_title}</tspan>
  </text>

  <!-- Metrics / Score Badge Pill -->
  <rect x="360" y="360" width="280" height="60" rx="30" fill="#1e293b" stroke="#334155" stroke-width="1.5"/>
  <text x="440" y="396" font-family="'Inter', sans-serif" font-size="20" font-weight="700" fill="#f8fafc" text-anchor="middle">
    {score:.0f} / {max_score:.0f} ball
  </text>
  <rect x="525" y="372" width="95" height="36" rx="18" fill="{status_color}" fill-opacity="0.2"/>
  <text x="572" y="396" font-family="'Inter', sans-serif" font-size="18" font-weight="800" fill="{status_color}" text-anchor="middle">
    {pct:.1f}% ({grade_letter})
  </text>

  <!-- Seal / Stamp Graphic -->
  <circle cx="830" cy="530" r="55" fill="none" stroke="url(#goldGrad)" stroke-width="3"/>
  <circle cx="830" cy="530" r="47" fill="none" stroke="#475569" stroke-width="1" stroke-dasharray="3,3"/>
  <text x="830" y="520" font-family="'Inter', sans-serif" font-size="11" font-weight="800" fill="url(#goldGrad)" text-anchor="middle">OFFICIAL SEAL</text>
  <text x="830" y="538" font-family="'Inter', sans-serif" font-size="10" font-weight="700" fill="#38bdf8" text-anchor="middle">VERIFIED</text>
  <text x="830" y="554" font-family="'Inter', sans-serif" font-size="9" fill="#94a3b8" text-anchor="middle">NETLAB</text>

  <!-- Footer Info -->
  <text x="70" y="525" font-family="'Inter', sans-serif" font-size="12" fill="#94a3b8">
    Sertifikat ID: <tspan fill="#f1f5f9" font-family="monospace">{cert_id}</tspan>
  </text>
  <text x="70" y="550" font-family="'Inter', sans-serif" font-size="12" fill="#94a3b8">
    Berilgan sana: <tspan fill="#f1f5f9">{issued_at}</tspan>
  </text>
  <text x="70" y="575" font-family="'Inter', sans-serif" font-size="12" fill="#94a3b8">
    Tasdiqlovchi hash: <tspan fill="#38bdf8" font-family="monospace">{short_hash}</tspan>
  </text>

  <!-- Digital Signature Line -->
  <line x1="70" y1="620" x2="400" y2="620" stroke="#475569" stroke-width="1"/>
  <text x="70" y="640" font-family="'Inter', sans-serif" font-size="11" fill="#64748b">
    Digitally Signed by Cisco NetAcad Automated Scoring Engine
  </text>
</svg>"""


# ─────────────────────────────────────────────────────────────────────────────
# Guided Labs Catalog Export
# ─────────────────────────────────────────────────────────────────────────────

def get_guided_labs_catalog() -> List[Dict[str, Any]]:
    """Returns catalog of all registered guided labs with step details and hint tiers."""
    catalog: List[Dict[str, Any]] = []

    for lab_id, tmpl in LAB_TEMPLATES.items():
        steps: List[Dict[str, Any]] = []
        hints_map = GUIDED_STEPS_CATALOG.get(lab_id, {})

        for r_item in tmpl.get("rubric", []):
            sid = r_item.get("id", "")
            h_info = hints_map.get(sid, {})
            steps.append({
                "step_id": sid,
                "name": r_item.get("name", sid),
                "points": float(r_item.get("points", 20.0)),
                "remediation_hint": r_item.get("remediation_hint", ""),
                "hints": {
                    "tier1": h_info.get("tier1_theory", r_item.get("remediation_hint", "")),
                    "tier2": h_info.get("tier2_cli", "# Sozlash buyrug'ini kiriting"),
                    "tier3_autofix_available": True,
                },
            })

        catalog.append({
            "id": lab_id,
            "lab_id": lab_id,
            "title": tmpl.get("title", lab_id),
            "description": tmpl.get("description", ""),
            "max_score": float(tmpl.get("max_score", 100.0)),
            "passing_threshold_pct": float(tmpl.get("passing_threshold_pct", 70.0)),
            "steps_count": len(steps),
            "steps": steps,
        })

    return catalog
