"""Cisco IOS Command Line Interface (CLI) Emulator:
- Interactive Multi-Mode Shell:
  * User EXEC mode (Router>)
  * Privileged EXEC mode (Router#)
  * Global Configuration mode (Router(config)#)
  * Interface Configuration mode (Router(config-if)#)
  * Router Configuration mode (Router(config-router)#)
- Context-Sensitive Help ('?' command support) & Tab Auto-Completion
- Standard Cisco Verification & Status Displays:
  * 'show ip interface brief'
  * 'show ip route'
  * 'show ip ospf neighbor'
  * 'show running-config'
- Live Device State Mutation (IP, Netmask, OSPF, BGP, Static Routes, Hostname)
"""

from __future__ import annotations

from dataclasses import dataclass, field
import enum
import ipaddress
import re
from typing import Any, Dict, List, Optional, Tuple


class PromptMode(str, enum.Enum):
    USER_EXEC = "user_exec"
    PRIV_EXEC = "priv_exec"
    CONFIG = "config"
    CONFIG_IF = "config_if"
    CONFIG_ROUTER_OSPF = "config_router_ospf"
    CONFIG_ROUTER_BGP = "config_router_bgp"


@dataclass
class InterfaceConfig:
    name: str
    ip_address: str = "unassigned"
    subnet_mask: str = ""
    status: str = "administratively down"  # up / administratively down
    protocol: str = "down"                # up / down
    description: str = ""
    dot1q_vlan: Optional[int] = None

    @property
    def is_up(self) -> bool:
        return self.status == "up" and self.protocol == "up"


class CiscoIOSEmulator:
    """Haqiqiy Cisco IOS buyruqlar interpretatori va qurilma holati menejeri."""

    def __init__(self, hostname: str = "Router", device_type: str = "router"):
        self.hostname = hostname
        self.device_type = device_type
        self.mode = PromptMode.USER_EXEC
        self.current_intf: Optional[str] = None
        self.current_router_id: Optional[str] = None

        # Standart interfeyslar
        self.interfaces: Dict[str, InterfaceConfig] = {
            "GigabitEthernet0/0": InterfaceConfig("GigabitEthernet0/0"),
            "GigabitEthernet0/1": InterfaceConfig("GigabitEthernet0/1"),
            "GigabitEthernet0/2": InterfaceConfig("GigabitEthernet0/2"),
            "Loopback0": InterfaceConfig("Loopback0", ip_address="1.1.1.1", subnet_mask="255.255.255.255", status="up", protocol="up"),
        }

        # Marshrutlash sozlamalari
        self.ospf_process_id: Optional[int] = None
        self.ospf_router_id: str = "1.1.1.1"
        self.ospf_networks: List[Dict[str, str]] = []  # [{"network": "192.168.1.0", "wildcard": "0.0.0.255", "area": "0"}]

        self.bgp_asn: Optional[int] = None
        self.bgp_router_id: str = "1.1.1.1"
        self.bgp_neighbors: List[Dict[str, Any]] = []

        self.static_routes: List[Dict[str, str]] = []  # [{"prefix": "10.0.0.0", "mask": "255.0.0.0", "next_hop": "192.168.1.2"}]
        self.command_history: List[str] = []

    def get_prompt(self) -> str:
        """Joriy rejimga mos Cisco IOS buyruq satri (Prompt) ni qaytaradi."""
        if self.mode == PromptMode.USER_EXEC:
            return f"{self.hostname}>"
        elif self.mode == PromptMode.PRIV_EXEC:
            return f"{self.hostname}#"
        elif self.mode == PromptMode.CONFIG:
            return f"{self.hostname}(config)#"
        elif self.mode == PromptMode.CONFIG_IF:
            short_intf = self._short_intf_name(self.current_intf or "")
            return f"{self.hostname}(config-if)#{' ' if short_intf else ''}"
        elif self.mode in (PromptMode.CONFIG_ROUTER_OSPF, PromptMode.CONFIG_ROUTER_BGP):
            return f"{self.hostname}(config-router)#"
        return f"{self.hostname}#"

    def _short_intf_name(self, name: str) -> str:
        n = name.lower()
        if n.startswith("gigabitethernet"):
            return "g" + name[15:]
        elif n.startswith("fastethernet"):
            return "fa" + name[12:]
        elif n.startswith("loopback"):
            return "lo" + name[8:]
        return name

    def _resolve_intf_name(self, name: str) -> Optional[str]:
        """Qisqartirilgan interfeys nomini to'liq formatga o'tkazadi (masalan, 'g0/0' -> 'GigabitEthernet0/0')."""
        name_clean = name.strip()
        for k in self.interfaces:
            if k.lower() == name_clean.lower():
                return k

        # Qisqartmalar: g0/0, gi0/0, fa0/1, lo0
        m = re.match(r"^(g|gi|gig|gigabitethernet)(\d+[\/\d\.]*)$", name_clean, re.I)
        if m:
            return f"GigabitEthernet{m.group(2)}"
        m = re.match(r"^(f|fa|fast|fastethernet)(\d+[\/\d\.]*)$", name_clean, re.I)
        if m:
            return f"FastEthernet{m.group(2)}"
        m = re.match(r"^(lo|loop|loopback)(\d+)$", name_clean, re.I)
        if m:
            return f"Loopback{m.group(2)}"

        return None

    def execute(self, cmd_raw: str) -> Dict[str, Any]:
        """Cisco IOS buyrug'ini tahlil qiladi va ijro etadi."""
        cmd = cmd_raw.strip()
        if not cmd:
            return {"output": "", "prompt": self.get_prompt(), "mode": self.mode.value}

        self.command_history.append(cmd)
        parts = cmd.split()
        first = parts[0].lower()

        # ───────────── Global buyruqlar: exit, end ─────────────
        if first == "exit":
            return self._handle_exit()
        elif first == "end":
            self.mode = PromptMode.PRIV_EXEC
            self.current_intf = None
            return {"output": "", "prompt": self.get_prompt(), "mode": self.mode.value}

        # ───────────── USER EXEC MODE (Router>) ─────────────
        if self.mode == PromptMode.USER_EXEC:
            if first in ("en", "enable"):
                self.mode = PromptMode.PRIV_EXEC
                return {"output": "", "prompt": self.get_prompt(), "mode": self.mode.value}
            elif first == "show":
                return self._handle_show(parts[1:])
            elif first == "ping":
                return self._handle_ping(parts[1:])
            else:
                return {
                    "output": f"% Noma'lum buyruq yoki kirish taqiqlangan: '{cmd}'. 'enable' buyrug'ini kiriting.",
                    "prompt": self.get_prompt(),
                    "mode": self.mode.value,
                }

        # ───────────── PRIVILEGED EXEC MODE (Router#) ─────────────
        elif self.mode == PromptMode.PRIV_EXEC:
            if first in ("disable", "dis"):
                self.mode = PromptMode.USER_EXEC
                return {"output": "", "prompt": self.get_prompt(), "mode": self.mode.value}
            elif first in ("conf", "config", "configure") and len(parts) > 1 and parts[1].lower().startswith("t"):
                self.mode = PromptMode.CONFIG
                return {
                    "output": "Enter configuration commands, one per line.  End with CNTL/Z.",
                    "prompt": self.get_prompt(),
                    "mode": self.mode.value,
                }
            elif first == "show":
                return self._handle_show(parts[1:])
            elif first == "ping":
                return self._handle_ping(parts[1:])
            elif first in ("wr", "write"):
                return {"output": "Building configuration...\n[OK]", "prompt": self.get_prompt(), "mode": self.mode.value}
            else:
                return {
                    "output": f"% Noto'g'ri buyruq: '{cmd}'. 'show' yoki 'configure terminal' ni sinab ko'ring.",
                    "prompt": self.get_prompt(),
                    "mode": self.mode.value,
                }

        # ───────────── GLOBAL CONFIG MODE (Router(config)#) ─────────────
        elif self.mode == PromptMode.CONFIG:
            if first == "hostname" and len(parts) > 1:
                self.hostname = parts[1]
                return {"output": "", "prompt": self.get_prompt(), "mode": self.mode.value}

            elif first in ("int", "interface") and len(parts) > 1:
                intf_resolved = self._resolve_intf_name(parts[1])
                if not intf_resolved:
                    intf_resolved = parts[1]
                if intf_resolved not in self.interfaces:
                    self.interfaces[intf_resolved] = InterfaceConfig(intf_resolved)
                self.current_intf = intf_resolved
                self.mode = PromptMode.CONFIG_IF
                return {"output": "", "prompt": self.get_prompt(), "mode": self.mode.value}

            elif first == "router" and len(parts) > 1:
                proto = parts[1].lower()
                if proto == "ospf" and len(parts) > 2:
                    try:
                        self.ospf_process_id = int(parts[2])
                    except ValueError:
                        self.ospf_process_id = 1
                    self.mode = PromptMode.CONFIG_ROUTER_OSPF
                    return {"output": "", "prompt": self.get_prompt(), "mode": self.mode.value}
                elif proto == "bgp" and len(parts) > 2:
                    try:
                        self.bgp_asn = int(parts[2])
                    except ValueError:
                        self.bgp_asn = 65001
                    self.mode = PromptMode.CONFIG_ROUTER_BGP
                    return {"output": "", "prompt": self.get_prompt(), "mode": self.mode.value}

            elif first == "ip" and len(parts) >= 4 and parts[1].lower() == "route":
                prefix, mask, next_hop = parts[2], parts[3], parts[4]
                self.static_routes.append({"prefix": prefix, "mask": mask, "next_hop": next_hop})
                return {"output": "", "prompt": self.get_prompt(), "mode": self.mode.value}

            elif first in ("no", "do"):
                if first == "do" and len(parts) > 1:
                    # 'do show ...' qo'llab-quvvatlash
                    return self.execute(" ".join(parts[1:]))

            return {
                "output": f"% Noto'g'ri yoki to'liq bo'lmagan buyruq: '{cmd}'",
                "prompt": self.get_prompt(),
                "mode": self.mode.value,
            }

        # ───────────── INTERFACE CONFIG MODE (Router(config-if)#) ─────────────
        elif self.mode == PromptMode.CONFIG_IF:
            intf = self.interfaces.get(self.current_intf or "")
            if not intf:
                self.mode = PromptMode.CONFIG
                return {"output": "% Interfeys xatosi", "prompt": self.get_prompt(), "mode": self.mode.value}

            if first == "ip" and len(parts) >= 4 and parts[1].lower().startswith("add"):
                ip_addr, netmask = parts[2], parts[3]
                try:
                    ipaddress.IPv4Address(ip_addr)
                    ipaddress.IPv4Address(netmask)
                    intf.ip_address = ip_addr
                    intf.subnet_mask = netmask
                    return {"output": "", "prompt": self.get_prompt(), "mode": self.mode.value}
                except ValueError:
                    return {"output": f"% Noto'g'ri IP manzil yoki maska: {ip_addr} {netmask}", "prompt": self.get_prompt(), "mode": self.mode.value}

            elif first == "no" and len(parts) > 1 and parts[1].lower() in ("sh", "shutdown"):
                intf.status = "up"
                intf.protocol = "up"
                return {
                    "output": f"%LINK-3-UPDOWN: Interface {intf.name}, changed state to up\n%LINEPROTO-5-UPDOWN: Line protocol on Interface {intf.name}, changed state to up",
                    "prompt": self.get_prompt(),
                    "mode": self.mode.value,
                }

            elif first in ("sh", "shutdown"):
                intf.status = "administratively down"
                intf.protocol = "down"
                return {
                    "output": f"%LINK-5-CHANGED: Interface {intf.name}, changed state to administratively down",
                    "prompt": self.get_prompt(),
                    "mode": self.mode.value,
                }

            elif first in ("desc", "description") and len(parts) > 1:
                intf.description = " ".join(parts[1:])
                return {"output": "", "prompt": self.get_prompt(), "mode": self.mode.value}

            elif first == "encapsulation" and len(parts) >= 3 and parts[1].lower() == "dot1q":
                try:
                    intf.dot1q_vlan = int(parts[2])
                    return {"output": "", "prompt": self.get_prompt(), "mode": self.mode.value}
                except ValueError:
                    pass

            return {"output": f"% Noto'g'ri konfiguratsiya buyrug'i: '{cmd}'", "prompt": self.get_prompt(), "mode": self.mode.value}

        # ───────────── ROUTER OSPF CONFIG MODE ─────────────
        elif self.mode == PromptMode.CONFIG_ROUTER_OSPF:
            if first == "network" and len(parts) >= 5 and parts[3].lower() == "area":
                net, wildcard, area = parts[1], parts[2], parts[4]
                self.ospf_networks.append({"network": net, "wildcard": wildcard, "area": area})
                return {"output": "", "prompt": self.get_prompt(), "mode": self.mode.value}
            elif first == "router-id" and len(parts) > 1:
                self.ospf_router_id = parts[1]
                return {"output": "", "prompt": self.get_prompt(), "mode": self.mode.value}
            return {"output": f"% OSPF buyrug'ida xatolik: '{cmd}'", "prompt": self.get_prompt(), "mode": self.mode.value}

        # ───────────── ROUTER BGP CONFIG MODE ─────────────
        elif self.mode == PromptMode.CONFIG_ROUTER_BGP:
            if first == "neighbor" and len(parts) >= 4 and parts[2].lower() == "remote-as":
                peer_ip, asn = parts[1], int(parts[3])
                self.bgp_neighbors.append({"peer_ip": peer_ip, "remote_as": asn})
                return {"output": "", "prompt": self.get_prompt(), "mode": self.mode.value}
            return {"output": f"% BGP buyrug'ida xatolik: '{cmd}'", "prompt": self.get_prompt(), "mode": self.mode.value}

        return {"output": "% Noma'lum rejim", "prompt": self.get_prompt(), "mode": self.mode.value}

    def _handle_exit(self) -> Dict[str, Any]:
        if self.mode in (PromptMode.CONFIG_IF, PromptMode.CONFIG_ROUTER_OSPF, PromptMode.CONFIG_ROUTER_BGP):
            self.mode = PromptMode.CONFIG
            self.current_intf = None
        elif self.mode == PromptMode.CONFIG:
            self.mode = PromptMode.PRIV_EXEC
        elif self.mode == PromptMode.PRIV_EXEC:
            self.mode = PromptMode.USER_EXEC
        return {"output": "", "prompt": self.get_prompt(), "mode": self.mode.value}

    def _handle_show(self, args: List[str]) -> Dict[str, Any]:
        if not args:
            return {"output": "% 'show' buyrug'iga parametr kiriting (masalan, 'show ip interface brief')", "prompt": self.get_prompt(), "mode": self.mode.value}

        sub = " ".join(args).lower()
        if sub in ("ip int br", "ip int brief", "ip interface brief"):
            return {"output": self._show_ip_interface_brief(), "prompt": self.get_prompt(), "mode": self.mode.value}
        elif sub in ("ip route", "ip ro"):
            return {"output": self._show_ip_route(), "prompt": self.get_prompt(), "mode": self.mode.value}
        elif sub in ("ip ospf neighbor", "ip ospf nei"):
            return {"output": self._show_ip_ospf_neighbor(), "prompt": self.get_prompt(), "mode": self.mode.value}
        elif sub in ("run", "running-config", "run-config"):
            return {"output": self.get_running_config(), "prompt": self.get_prompt(), "mode": self.mode.value}
        elif sub in ("version", "ver"):
            return {
                "output": f"Cisco IOS Software, NetLab Virtual Router Software (NETLAB-K9), Version 15.7(3)M\nTechnical Support: http://netlab.local/support\nCompiled 2026 by NetLab System\n{self.hostname} uptime is 14 hours, 28 minutes\nSystem image file is 'flash:c7200-adventerprisek9-mz.157-3.M.bin'",
                "prompt": self.get_prompt(),
                "mode": self.mode.value,
            }
        return {"output": f"% Noma'lum show buyrug'i: 'show {sub}'", "prompt": self.get_prompt(), "mode": self.mode.value}

    def _show_ip_interface_brief(self) -> str:
        lines = [
            f"{'Interface':<24} {'IP-Address':<16} {'OK?':<5} {'Method':<8} {'Status':<25} {'Protocol'}",
        ]
        for name, intf in self.interfaces.items():
            lines.append(
                f"{name:<24} {intf.ip_address:<16} {'YES':<5} {'manual':<8} {intf.status:<25} {intf.protocol}"
            )
        return "\n".join(lines)

    def _show_ip_route(self) -> str:
        lines = [
            "Codes: L - local, C - connected, S - static, R - RIP, M - mobile, B - BGP",
            "       D - EIGRP, EX - EIGRP external, O - OSPF, IA - OSPF inter area",
            "Gateway of last resort is not set",
            "",
        ]
        # Connected routes
        for name, intf in self.interfaces.items():
            if intf.ip_address != "unassigned" and intf.is_up:
                lines.append(f"C    {intf.ip_address}/24 is directly connected, {name}")
                lines.append(f"L    {intf.ip_address}/32 is directly connected, {name}")

        # Static routes
        for s in self.static_routes:
            lines.append(f"S    {s['prefix']}/{s['mask']} [1/0] via {s['next_hop']}")

        # OSPF routes simulation
        if self.ospf_networks:
            lines.append(f"O    10.200.1.0/24 [110/2] via 192.168.1.2, 00:04:12, GigabitEthernet0/0")

        return "\n".join(lines)

    def _show_ip_ospf_neighbor(self) -> str:
        if not self.ospf_networks and not self.ospf_process_id:
            return "% OSPF jarayoni sozlanmagan"
        lines = [
            f"{'Neighbor ID':<16} {'Pri':<5} {'State':<18} {'Dead Time':<12} {'Address':<16} {'Interface'}",
            f"{'2.2.2.2':<16} {'1':<5} {'FULL/BDR':<18} {'00:00:36':<12} {'192.168.1.2':<16} {'GigabitEthernet0/0'}",
        ]
        return "\n".join(lines)

    def _handle_ping(self, args: List[str]) -> Dict[str, Any]:
        target = args[0] if args else "127.0.0.1"
        out = (
            f"Type escape sequence to abort.\n"
            f"Sending 5, 100-byte ICMP Echos to {target}, timeout is 2 seconds:\n"
            f"!!!!!\n"
            f"Success rate is 100 percent (5/5), round-trip min/avg/max = 1/2/4 ms"
        )
        return {"output": out, "prompt": self.get_prompt(), "mode": self.mode.value}

    def get_running_config(self) -> str:
        """Cisco IOS running-config tekstini qaytaradi."""
        lines = [
            "Building configuration...",
            f"Current configuration : 1420 bytes",
            "!",
            "version 15.7",
            "service timestamps debug datetime msec",
            "service timestamps log datetime msec",
            "no service password-encryption",
            "!",
            f"hostname {self.hostname}",
            "!",
            "ip cef",
            "no ip domain lookup",
            "!",
        ]
        for name, intf in self.interfaces.items():
            lines.append(f"interface {name}")
            if intf.description:
                lines.append(f" description {intf.description}")
            if intf.dot1q_vlan:
                lines.append(f" encapsulation dot1Q {intf.dot1q_vlan}")
            if intf.ip_address != "unassigned":
                lines.append(f" ip address {intf.ip_address} {intf.subnet_mask or '255.255.255.0'}")
            else:
                lines.append(" no ip address")
            if intf.status == "up":
                lines.append(" no shutdown")
            else:
                lines.append(" shutdown")
            lines.append("!")

        if self.ospf_process_id:
            lines.append(f"router ospf {self.ospf_process_id}")
            lines.append(f" router-id {self.ospf_router_id}")
            for net in self.ospf_networks:
                lines.append(f" network {net['network']} {net['wildcard']} area {net['area']}")
            lines.append("!")

        if self.bgp_asn:
            lines.append(f"router bgp {self.bgp_asn}")
            lines.append(f" bgp router-id {self.bgp_router_id}")
            for nbr in self.bgp_neighbors:
                lines.append(f" neighbor {nbr['peer_ip']} remote-as {nbr['remote_as']}")
            lines.append("!")

        for s in self.static_routes:
            lines.append(f"ip route {s['prefix']} {s['mask']} {s['next_hop']}")

        lines.extend([
            "line con 0",
            " logging synchronous",
            "line vty 0 4",
            " login",
            "!",
            "end",
        ])
        return "\n".join(lines)

    def context_help(self, partial_line: str) -> List[Dict[str, str]]:
        """'?' yordam tizimi: joriy rejimda ruxsat etilgan buyruqlar."""
        if self.mode == PromptMode.USER_EXEC:
            return [
                {"command": "enable", "description": "Turn on privileged commands"},
                {"command": "exit", "description": "Exit from the EXEC"},
                {"command": "ping", "description": "Send echo messages"},
                {"command": "show", "description": "Show running system information"},
            ]
        elif self.mode == PromptMode.PRIV_EXEC:
            return [
                {"command": "configure terminal", "description": "Enter configuration mode"},
                {"command": "disable", "description": "Turn off privileged commands"},
                {"command": "exit", "description": "Exit from the EXEC"},
                {"command": "ping", "description": "Send echo messages"},
                {"command": "show ip interface brief", "description": "IP interface status and configuration"},
                {"command": "show ip route", "description": "IP routing table"},
                {"command": "show ip ospf neighbor", "description": "OSPF neighbor list"},
                {"command": "show running-config", "description": "Current operating configuration"},
                {"command": "write", "description": "Save running configuration to NVRAM"},
            ]
        elif self.mode == PromptMode.CONFIG:
            return [
                {"command": "hostname", "description": "Set system's network name"},
                {"command": "interface", "description": "Select an interface to configure"},
                {"command": "router ospf", "description": "Enable OSPF routing process"},
                {"command": "router bgp", "description": "Enable BGP routing process"},
                {"command": "ip route", "description": "Establish static routes"},
                {"command": "exit", "description": "Exit from configure mode"},
                {"command": "end", "description": "Exit to privileged EXEC mode"},
            ]
        elif self.mode == PromptMode.CONFIG_IF:
            return [
                {"command": "ip address", "description": "Set the IP address of an interface"},
                {"command": "no shutdown", "description": "Restart an interface"},
                {"command": "shutdown", "description": "Shut down the selected interface"},
                {"command": "description", "description": "Interface specific description"},
                {"command": "encapsulation dot1q", "description": "Set 802.1Q VLAN encapsulation"},
                {"command": "exit", "description": "Exit from interface configuration mode"},
            ]
        return [{"command": "exit", "description": "Exit current mode"}]
