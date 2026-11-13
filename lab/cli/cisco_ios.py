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
  * 'show ip bgp summary'
  * 'show running-config'
- Live Device State Mutation (IP, Netmask, OSPF, BGP, Static Routes, Hostname)
- Full State Synchronization with NetLab Device Dicts (from_device_dict, sync_to_device_dict)
"""

from __future__ import annotations

from dataclasses import dataclass, field
import enum
import ipaddress
import os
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
    switchport_mode: Optional[str] = None  # access / trunk
    access_vlan: Optional[int] = None      # 1-4094
    trunk_vlans: Optional[str] = None      # e.g. "10,20" or "1-4094"
    is_switchport: bool = False

    @property
    def is_up(self) -> bool:
        return self.status == "up" and self.protocol == "up"


def clean_cisco_command(cmd_raw: str) -> str:
    """Cisco IOS buyruqlarini tozalash:
    - Boshidagi va oxiridagi bo'sh joylarni tozalash
    - Yopilmagan yoki ortiqcha tirnoqlarni (' va \") to'liq tozalash (masalan: show ip interface brief')
    - Typographic/smart tirnoqlarni to'g'irlash
    """
    if not cmd_raw:
        return ""

    cmd = (
        cmd_raw.replace("‘", "'")
        .replace("’", "'")
        .replace("“", '"')
        .replace("”", '"')
        .strip()
    )

    # 1. Boshidagi va oxiridagi qo'shtirnoqlarni tozalash
    while len(cmd) >= 2 and (
        (cmd[0] == "'" and cmd[-1] == "'") or (cmd[0] == '"' and cmd[-1] == '"')
    ):
        cmd = cmd[1:-1].strip()

    # 2. Chetdagi yopilmagan/ortiqcha tirnoqlarni tozalash (masalan: show ip interface brief')
    cmd = cmd.strip("'\"").strip()

    # 3. Description komandalaridan tashqari barcha buyruqlardan ortiqcha tirnoqlarni tozalash
    tokens = cmd.split(maxsplit=2)
    first_token = tokens[0].lower() if tokens else ""
    is_desc = first_token in ("desc", "description") or (
        len(tokens) > 1 and tokens[0].lower() == "do" and tokens[1].lower() in ("desc", "description")
    )

    if not is_desc:
        cmd = cmd.replace("'", "").replace('"', "")
    else:
        # Description buyrug'ida yopilmagan yoki ortiqcha tirnoqlarni tozalash
        if cmd.count("'") % 2 != 0:
            cmd = cmd.replace("'", "")
        if cmd.count('"') % 2 != 0:
            cmd = cmd.replace('"', "")
        desc_parts = cmd.split(maxsplit=1)
        if len(desc_parts) == 2 and desc_parts[0].lower() in ("desc", "description"):
            val = desc_parts[1].strip().strip("'\"").strip()
            cmd = f"{desc_parts[0]} {val}"
        elif len(desc_parts) == 2 and desc_parts[0].lower() == "do":
            sub_parts = desc_parts[1].split(maxsplit=1)
            if len(sub_parts) == 2 and sub_parts[0].lower() in ("desc", "description"):
                val = sub_parts[1].strip().strip("'\"").strip()
                cmd = f"do {sub_parts[0]} {val}"

    # Ortiqcha bo'shliqlarni normalizatsiya qilish
    return " ".join(cmd.split())


class _FromDeviceDictDescriptor:
    """Supports both CiscoIOSEmulator.from_device_dict(d) and emu.from_device_dict(d)."""
    def __get__(self, instance, owner):
        if instance is None:
            def _classmethod_impl(device_data: Dict[str, Any]) -> CiscoIOSEmulator:
                inst = owner()
                inst.load_from_device_dict(device_data)
                return inst
            return _classmethod_impl
        else:
            def _method_impl(device_data: Dict[str, Any]) -> CiscoIOSEmulator:
                instance.load_from_device_dict(device_data)
                return instance
            return _method_impl


class CiscoIOSEmulator:
    """Haqiqiy Cisco IOS buyruqlar interpretatori va qurilma holati menejeri."""

    from_device_dict = _FromDeviceDictDescriptor()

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
            "Loopback0": InterfaceConfig(
                "Loopback0",
                ip_address="1.1.1.1",
                subnet_mask="255.255.255.255",
                status="up",
                protocol="up",
            ),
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
            full = f"GigabitEthernet{m.group(2)}"
            for k in self.interfaces:
                if k.lower() == full.lower():
                    return k
            return full

        m = re.match(r"^(f|fa|fast|fastethernet)(\d+[\/\d\.]*)$", name_clean, re.I)
        if m:
            full = f"FastEthernet{m.group(2)}"
            for k in self.interfaces:
                if k.lower() == full.lower():
                    return k
            return full

        m = re.match(r"^(lo|loop|loopback)(\d+)$", name_clean, re.I)
        if m:
            full = f"Loopback{m.group(2)}"
            for k in self.interfaces:
                if k.lower() == full.lower():
                    return k
            return full

        m = re.match(r"^(eth|e)(\d+)$", name_clean, re.I)
        if m:
            suffix = m.group(2)
            # Try to match e.g. r1-eth1
            for k in self.interfaces:
                if k.lower().endswith(f"eth{suffix}"):
                    return k

        return name_clean

    def _is_linux_command(self, cmd: str) -> bool:
        """Foydalanuvchi Cisco CLI ichida Linux buyrug'ini kiritganini aniqlaydi."""
        parts = cmd.split()
        if not parts:
            return False
        first = parts[0].lower()

        # Standart Linux buyruqlari
        linux_cmds = {
            "ls", "cat", "pwd", "cd", "grep", "mkdir", "ifconfig",
            "rm", "rmdir", "chmod", "chown", "sudo", "top", "htop",
            "ps", "nano", "vim", "vi", "touch", "apt", "apt-get",
            "systemctl", "uname", "whoami", "df", "free", "netstat", "ss",
        }
        if first in linux_cmds:
            return True

        # Linux 'ip' buyruqlari ('ip a', 'ip addr', 'ip link', etc.)
        if first == "ip":
            if len(parts) == 1:
                return True
            second = parts[1].lower()
            if second in ("address", "add", "addr"):
                if self.mode == PromptMode.CONFIG_IF:
                    return False
                return True
            if second in ("route", "ro"):
                if len(parts) > 2 and parts[2].lower() in ("show", "list", "get"):
                    return True
                if self.mode != PromptMode.CONFIG:
                    return True
                return False
            if second in ("a", "link", "-br", "-c"):
                return True

        return False

    def execute(self, cmd_raw: str) -> Dict[str, Any]:
        """Cisco IOS buyrug'ini tahlil qiladi va ijro etadi."""
        # 1. Buyruqni tozalash: Yopilmagan yoki ortiqcha tirnoqlar (' va ") to'liq tozalanadi
        cmd = clean_cisco_command(cmd_raw)
        if not cmd or cmd.startswith("!"):
            return {"output": "", "prompt": self.get_prompt(), "mode": self.mode.value}

        # 2. Linux buyruqlari kiritilsa tushunarli yo'naltiruvchi xabar berish
        if self._is_linux_command(cmd):
            return {
                "output": f"% Noma'lum Cisco buyrug'i: '{cmd}'. Bu Cisco IOS qobig'i. Linux buyruqlari uchun terminal qobig'ini 'bash' ga o'tkazing.",
                "prompt": self.get_prompt(),
                "mode": self.mode.value,
            }

        self.command_history.append(cmd)
        parts = cmd.split()
        first = parts[0].lower()

        # ───────────── Global buyruqlar: exit, end, enable, do ─────────────
        if first in ("exit", "ex"):
            return self._handle_exit()
        elif first == "end":
            self.mode = PromptMode.PRIV_EXEC
            self.current_intf = None
            return {"output": "", "prompt": self.get_prompt(), "mode": self.mode.value}
        elif first in ("en", "enable"):
            if self.mode == PromptMode.USER_EXEC:
                self.mode = PromptMode.PRIV_EXEC
            # Agar allaqachon PRIV_EXEC yoki CONFIG/SUB-CONFIG rejimlarida bo'lsa xatosiz no-op
            return {"output": "", "prompt": self.get_prompt(), "mode": self.mode.value}
        elif first == "do":
            if len(parts) == 1:
                return {
                    "output": "% Incomplete command.",
                    "prompt": self.get_prompt(),
                    "mode": self.mode.value,
                }
            saved_mode = self.mode
            saved_intf = self.current_intf
            self.mode = PromptMode.PRIV_EXEC
            try:
                res = self.execute(" ".join(parts[1:]))
            finally:
                self.mode = saved_mode
                self.current_intf = saved_intf
            res["prompt"] = self.get_prompt()
            res["mode"] = self.mode.value
            return res

        # ───────────── USER EXEC MODE (Router>) ─────────────
        if self.mode == PromptMode.USER_EXEC:
            if first in ("disable", "dis"):
                # USER_EXEC (>) rejimida 'disable' no-op bo'lsin
                return {"output": "", "prompt": self.get_prompt(), "mode": self.mode.value}
            elif first in ("sh", "show"):
                return self._handle_show(parts[1:])
            elif first == "ping":
                return self._handle_ping(parts[1:])
            elif first in ("traceroute", "trace"):
                return self._handle_traceroute(parts[1:])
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
            elif first in ("conf", "con", "config", "configure") and (len(parts) == 1 or parts[1].lower().startswith("t")):
                self.mode = PromptMode.CONFIG
                return {
                    "output": "Enter configuration commands, one per line.  End with CNTL/Z.",
                    "prompt": self.get_prompt(),
                    "mode": self.mode.value,
                }
            elif first in ("sh", "show"):
                return self._handle_show(parts[1:])
            elif first == "ping":
                return self._handle_ping(parts[1:])
            elif first in ("traceroute", "trace"):
                return self._handle_traceroute(parts[1:])
            elif (
                first in ("wr", "write")
                or (first == "copy" and len(parts) >= 3 and parts[1].lower().startswith("run") and parts[2].lower().startswith("start"))
            ):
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

            elif first == "ip" and len(parts) >= 4 and parts[1].lower() in ("route", "ro"):
                # Support: ip route 10.0.0.0 255.0.0.0 192.168.1.2 OR ip route 10.0.0.0/8 192.168.1.2
                if len(parts) >= 5:
                    prefix, mask, next_hop = parts[2], parts[3], parts[4]
                else:
                    target_net, next_hop = parts[2], parts[3]
                    if "/" in target_net:
                        try:
                            net_obj = ipaddress.IPv4Network(target_net, strict=False)
                            prefix = str(net_obj.network_address)
                            mask = str(net_obj.netmask)
                        except Exception:
                            prefix, mask = target_net, "255.255.255.0"
                    else:
                        prefix, mask = target_net, "255.255.255.0"
                self.static_routes.append({"prefix": prefix, "mask": mask, "next_hop": next_hop})
                return {"output": "", "prompt": self.get_prompt(), "mode": self.mode.value}

            elif first == "no" and len(parts) > 1:
                sub = parts[1].lower()
                if sub == "ip" and len(parts) >= 4 and parts[2].lower() in ("route", "ro"):
                    prefix = parts[3]
                    self.static_routes = [r for r in self.static_routes if r.get("prefix") != prefix]
                    return {"output": "", "prompt": self.get_prompt(), "mode": self.mode.value}
                elif sub == "router" and len(parts) >= 3:
                    proto = parts[2].lower()
                    if proto == "ospf":
                        self.ospf_process_id = None
                        self.ospf_networks = []
                        return {"output": "", "prompt": self.get_prompt(), "mode": self.mode.value}
                    elif proto == "bgp":
                        self.bgp_asn = None
                        self.bgp_neighbors = []
                        return {"output": "", "prompt": self.get_prompt(), "mode": self.mode.value}
                elif sub == "hostname":
                    self.hostname = "Router"
                    return {"output": "", "prompt": self.get_prompt(), "mode": self.mode.value}

            elif first == "do" and len(parts) > 1:
                # 'do show ...' qo'llab-quvvatlash
                return self.execute(" ".join(parts[1:]))

            elif first in ("sh", "show"):
                return self._handle_show(parts[1:])

            elif first == "ping":
                return self._handle_ping(parts[1:])

            elif first in ("traceroute", "trace"):
                return self._handle_traceroute(parts[1:])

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

            # To'g'ridan-to'g'ri boshqa interfeysga o'tish (masalan 'int g0/1')
            if first in ("int", "interface") and len(parts) > 1:
                intf_resolved = self._resolve_intf_name(parts[1])
                if not intf_resolved:
                    intf_resolved = parts[1]
                if intf_resolved not in self.interfaces:
                    self.interfaces[intf_resolved] = InterfaceConfig(intf_resolved)
                self.current_intf = intf_resolved
                return {"output": "", "prompt": self.get_prompt(), "mode": self.mode.value}

            # Config-if rejimida to'g'ridan-to'g'ri show buyruqlari
            if first in ("sh", "show"):
                return self._handle_show(parts[1:])

            # Config-if rejimida ping va traceroute
            if first == "ping":
                return self._handle_ping(parts[1:])
            elif first in ("traceroute", "trace"):
                return self._handle_traceroute(parts[1:])

            # 5. ip add, ip address
            if first == "ip" and len(parts) >= 3 and parts[1].lower().startswith("add"):
                if len(parts) >= 4:
                    ip_addr, netmask = parts[2], parts[3]
                else:
                    # CIDR format: ip address 10.0.0.1/24
                    arg = parts[2]
                    if "/" in arg:
                        try:
                            iface_obj = ipaddress.IPv4Interface(arg)
                            ip_addr = str(iface_obj.ip)
                            netmask = str(iface_obj.netmask)
                        except ValueError:
                            return {"output": f"% Noto'g'ri IP manzil: {arg}", "prompt": self.get_prompt(), "mode": self.mode.value}
                    else:
                        ip_addr, netmask = arg, "255.255.255.0"

                try:
                    ipaddress.IPv4Address(ip_addr)
                    ipaddress.IPv4Address(netmask)
                    intf.ip_address = ip_addr
                    intf.subnet_mask = netmask
                    return {"output": "", "prompt": self.get_prompt(), "mode": self.mode.value}
                except ValueError:
                    return {"output": f"% Noto'g'ri IP manzil yoki maska: {ip_addr} {netmask}", "prompt": self.get_prompt(), "mode": self.mode.value}

            # 5. no sh, no shut, no shutdown, no ip add, no switchport
            elif first == "no" and len(parts) > 1:
                sub = parts[1].lower()
                if sub in ("sh", "shut", "shutdown"):
                    intf.status = "up"
                    intf.protocol = "up"
                    return {
                        "output": f"%LINK-3-UPDOWN: Interface {intf.name}, changed state to up\n%LINEPROTO-5-UPDOWN: Line protocol on Interface {intf.name}, changed state to up",
                        "prompt": self.get_prompt(),
                        "mode": self.mode.value,
                    }
                elif sub == "ip" and len(parts) > 2 and parts[2].lower().startswith("add"):
                    intf.ip_address = "unassigned"
                    intf.subnet_mask = ""
                    return {"output": "", "prompt": self.get_prompt(), "mode": self.mode.value}
                elif sub in ("desc", "description"):
                    intf.description = ""
                    return {"output": "", "prompt": self.get_prompt(), "mode": self.mode.value}
                elif sub in ("switchport", "sw", "switch"):
                    if len(parts) == 2:
                        intf.is_switchport = False
                        intf.switchport_mode = None
                        intf.access_vlan = None
                        return {"output": "", "prompt": self.get_prompt(), "mode": self.mode.value}
                    sub2 = parts[2].lower()
                    if sub2.startswith("acc"):
                        intf.access_vlan = None
                        return {"output": "", "prompt": self.get_prompt(), "mode": self.mode.value}
                    elif sub2.startswith("mo"):
                        intf.switchport_mode = None
                        return {"output": "", "prompt": self.get_prompt(), "mode": self.mode.value}
                    elif sub2.startswith("tr"):
                        intf.trunk_vlans = None
                        return {"output": "", "prompt": self.get_prompt(), "mode": self.mode.value}

            # 5. shut, shutdown -> administratively down
            elif first in ("shut", "shutdown"):
                intf.status = "administratively down"
                intf.protocol = "down"
                return {
                    "output": f"%LINK-5-CHANGED: Interface {intf.name}, changed state to administratively down",
                    "prompt": self.get_prompt(),
                    "mode": self.mode.value,
                }

            # 5. switchport mode access/trunk, switchport access vlan X
            elif first in ("switchport", "sw", "switch"):
                return self._handle_switchport(intf, parts[1:])

            elif first in ("desc", "description") and len(parts) > 1:
                intf.description = " ".join(parts[1:])
                return {"output": "", "prompt": self.get_prompt(), "mode": self.mode.value}

            elif first == "encapsulation" and len(parts) >= 3 and parts[1].lower() == "dot1q":
                try:
                    intf.dot1q_vlan = int(parts[2])
                    return {"output": "", "prompt": self.get_prompt(), "mode": self.mode.value}
                except ValueError:
                    pass

            elif first == "do" and len(parts) > 1:
                return self.execute(" ".join(parts[1:]))

            return {"output": f"% Noto'g'ri konfiguratsiya buyrug'i: '{cmd}'", "prompt": self.get_prompt(), "mode": self.mode.value}

        # ───────────── ROUTER OSPF CONFIG MODE ─────────────
        elif self.mode == PromptMode.CONFIG_ROUTER_OSPF:
            if first in ("sh", "show"):
                return self._handle_show(parts[1:])
            elif first == "ping":
                return self._handle_ping(parts[1:])
            elif first in ("traceroute", "trace"):
                return self._handle_traceroute(parts[1:])
            elif first == "network" and len(parts) >= 5 and parts[3].lower() == "area":
                net, wildcard, area = parts[1], parts[2], parts[4]
                self.ospf_networks.append({"network": net, "wildcard": wildcard, "area": area})
                return {"output": "", "prompt": self.get_prompt(), "mode": self.mode.value}
            elif first in ("router-id", "ospf") and len(parts) > 1:
                rid = parts[-1]
                self.ospf_router_id = rid
                return {"output": "", "prompt": self.get_prompt(), "mode": self.mode.value}
            elif first == "passive-interface" and len(parts) > 1:
                return {"output": "", "prompt": self.get_prompt(), "mode": self.mode.value}
            elif first == "no" and len(parts) > 1:
                if parts[1].lower() == "network" and len(parts) >= 3:
                    net = parts[2]
                    self.ospf_networks = [n for n in self.ospf_networks if n.get("network") != net]
                    return {"output": "", "prompt": self.get_prompt(), "mode": self.mode.value}
            elif first == "do" and len(parts) > 1:
                return self.execute(" ".join(parts[1:]))
            return {"output": f"% OSPF buyrug'ida xatolik: '{cmd}'", "prompt": self.get_prompt(), "mode": self.mode.value}

        # ───────────── ROUTER BGP CONFIG MODE ─────────────
        elif self.mode == PromptMode.CONFIG_ROUTER_BGP:
            if first in ("sh", "show"):
                return self._handle_show(parts[1:])
            elif first == "ping":
                return self._handle_ping(parts[1:])
            elif first in ("traceroute", "trace"):
                return self._handle_traceroute(parts[1:])
            elif first == "neighbor" and len(parts) >= 4 and parts[2].lower() == "remote-as":
                peer_ip, asn = parts[1], int(parts[3])
                existing = next((n for n in self.bgp_neighbors if n["peer_ip"] == peer_ip), None)
                if existing:
                    existing["remote_as"] = asn
                else:
                    self.bgp_neighbors.append({"peer_ip": peer_ip, "remote_as": asn})
                return {"output": "", "prompt": self.get_prompt(), "mode": self.mode.value}
            elif first in ("router-id", "bgp") and len(parts) > 1:
                rid = parts[-1]
                self.bgp_router_id = rid
                return {"output": "", "prompt": self.get_prompt(), "mode": self.mode.value}
            elif first == "network" and len(parts) >= 2:
                # BGP network advertising
                return {"output": "", "prompt": self.get_prompt(), "mode": self.mode.value}
            elif first == "no" and len(parts) > 1:
                if parts[1].lower() == "neighbor" and len(parts) >= 3:
                    peer_ip = parts[2]
                    self.bgp_neighbors = [n for n in self.bgp_neighbors if n.get("peer_ip") != peer_ip]
                    return {"output": "", "prompt": self.get_prompt(), "mode": self.mode.value}
            elif first == "do" and len(parts) > 1:
                return self.execute(" ".join(parts[1:]))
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
            return {
                "output": "% Incomplete command. Masalan: show ip interface brief, show running-config, show ip route, show version, show interfaces",
                "prompt": self.get_prompt(),
                "mode": self.mode.value,
            }

        sub = " ".join(args).strip().lower()
        parts = [a.lower() for a in args]

        # Incomplete commands check
        if sub in ("ip", "cdp", "lldp", "tcp", "ipv6"):
            return {
                "output": "% Incomplete command.",
                "prompt": self.get_prompt(),
                "mode": self.mode.value,
            }

        # 1. show ip interface brief
        # sh ip int br, sh ip int brief, sh ip brief, sh int br
        if sub in (
            "ip int br",
            "ip int brief",
            "ip brief",
            "ip interface brief",
            "ip interface br",
            "int br",
            "int brief",
            "interface brief",
            "interface br",
            "interfaces brief",
            "interfaces br",
        ):
            return {"output": self._show_ip_interface_brief(), "prompt": self.get_prompt(), "mode": self.mode.value}

        # 2. show ip route: sh ip ro, sh ip route, sh ip route ospf, sh ip route bgp, sh ip route connected, sh ip route static
        if parts[0] == "ip" and len(parts) >= 2 and parts[1] in ("ro", "route", "r"):
            if len(parts) == 2:
                return {"output": self._show_ip_route(), "prompt": self.get_prompt(), "mode": self.mode.value}
            elif len(parts) == 3:
                proto_filter = parts[2]
                if proto_filter in ("ospf", "o"):
                    return {"output": self._show_ip_route("ospf"), "prompt": self.get_prompt(), "mode": self.mode.value}
                elif proto_filter in ("bgp", "b"):
                    return {"output": self._show_ip_route("bgp"), "prompt": self.get_prompt(), "mode": self.mode.value}
                elif proto_filter in ("connected", "conn", "c"):
                    return {"output": self._show_ip_route("connected"), "prompt": self.get_prompt(), "mode": self.mode.value}
                elif proto_filter in ("static", "s"):
                    return {"output": self._show_ip_route("static"), "prompt": self.get_prompt(), "mode": self.mode.value}
                else:
                    return {"output": "% Invalid input detected at '^' marker.", "prompt": self.get_prompt(), "mode": self.mode.value}
            else:
                return {"output": "% Invalid input detected at '^' marker.", "prompt": self.get_prompt(), "mode": self.mode.value}

        # 3. show running-config: sh run, sh running, sh run int <name>
        if parts[0] in ("run", "running", "running-config", "run-config"):
            if len(parts) == 1:
                return {"output": self.get_running_config(), "prompt": self.get_prompt(), "mode": self.mode.value}
            elif len(parts) >= 3 and parts[1] in ("int", "interface"):
                intf_target = args[2]
                out = self.get_running_config_interface(intf_target)
                return {"output": out, "prompt": self.get_prompt(), "mode": self.mode.value}
            elif len(parts) == 2 and parts[1] not in ("int", "interface"):
                out = self.get_running_config_interface(args[1])
                return {"output": out, "prompt": self.get_prompt(), "mode": self.mode.value}
            elif len(parts) == 2 and parts[1] in ("int", "interface"):
                return {"output": "% Incomplete command.", "prompt": self.get_prompt(), "mode": self.mode.value}
            else:
                return {"output": "% Invalid input detected at '^' marker.", "prompt": self.get_prompt(), "mode": self.mode.value}

        # 4. show startup-config: sh start
        if sub in ("start", "startup", "startup-config"):
            return {"output": self.get_startup_config(), "prompt": self.get_prompt(), "mode": self.mode.value}

        # 5. show version: sh ver
        if sub in ("version", "ver"):
            return {
                "output": (
                    f"Cisco IOS Software, NetLab Virtual Router Software (NETLAB-K9), Version 15.7(3)M\n"
                    f"Technical Support: http://netlab.local/support\n"
                    f"Compiled 2026 by NetLab System\n"
                    f"{self.hostname} uptime is 14 hours, 28 minutes\n"
                    f"System image file is 'flash:c7200-adventerprisek9-mz.157-3.M.bin'"
                ),
                "prompt": self.get_prompt(),
                "mode": self.mode.value,
            }

        # 6. show ip ospf neighbor: sh ip ospf nei, sh ip ospf neighbor
        if sub in (
            "ip ospf nei",
            "ip ospf neighbor",
            "ip ospf neighbor detail",
            "ip ospf neighbours",
            "ospf nei",
            "ospf neighbor",
        ):
            return {"output": self._show_ip_ospf_neighbor(), "prompt": self.get_prompt(), "mode": self.mode.value}

        # 7. show ip bgp summary: sh ip bgp sum, sh ip bgp
        if sub in (
            "ip bgp sum",
            "ip bgp summary",
            "ip bgp",
            "ip bgp neighbors",
            "bgp sum",
            "bgp summary",
            "bgp",
        ):
            return {"output": self._show_ip_bgp_summary(), "prompt": self.get_prompt(), "mode": self.mode.value}

        # 8. show vlan: sh vlan, sh vlan br, sh vlan brief
        if sub in ("vlan", "vlans", "vlan br", "vlan brief", "vlans brief"):
            return {"output": self._show_vlan(), "prompt": self.get_prompt(), "mode": self.mode.value}

        # 9. show mac address-table: sh mac, sh mac addr, sh mac-address-table
        if sub in (
            "mac",
            "mac addr",
            "mac address",
            "mac address-table",
            "mac-address-table",
            "mac-addr-table",
            "mac-address",
        ):
            return {"output": self._show_mac_address_table(), "prompt": self.get_prompt(), "mode": self.mode.value}

        # 10. show arp: sh arp, sh ip arp
        if sub in ("arp", "ip arp"):
            return {"output": self._show_arp(), "prompt": self.get_prompt(), "mode": self.mode.value}

        # 11. show cdp neighbors / show lldp neighbors
        if sub in (
            "cdp nei",
            "cdp neighbor",
            "cdp neighbors",
            "cdp neighbours",
            "cdp neighbors detail",
        ):
            return {"output": self._show_cdp_neighbors(), "prompt": self.get_prompt(), "mode": self.mode.value}

        if sub in (
            "lldp nei",
            "lldp neighbor",
            "lldp neighbors",
            "lldp neighbours",
            "lldp neighbors detail",
        ):
            return {"output": self._show_lldp_neighbors(), "prompt": self.get_prompt(), "mode": self.mode.value}

        # 12. show ip protocols: sh ip proto, sh ip protocols
        if sub in ("ip protocols", "ip proto", "ip protocol"):
            lines = ["Routing Protocol is:"]
            if self.ospf_process_id:
                lines.append(f"  ospf {self.ospf_process_id} (Router ID {self.ospf_router_id})")
            if self.bgp_asn:
                lines.append(f"  bgp {self.bgp_asn} (Router ID {self.bgp_router_id})")
            return {"output": "\n".join(lines), "prompt": self.get_prompt(), "mode": self.mode.value}

        # 13. show interfaces [name]: sh int [name]
        if parts[0] in ("int", "interface", "interfaces"):
            if len(parts) == 1:
                return {"output": self._show_interface_detail(), "prompt": self.get_prompt(), "mode": self.mode.value}
            elif len(parts) == 2:
                if parts[1] in ("br", "brief"):
                    return {"output": self._show_ip_interface_brief(), "prompt": self.get_prompt(), "mode": self.mode.value}
                else:
                    out = self._show_interface_detail(args[1])
                    return {"output": out, "prompt": self.get_prompt(), "mode": self.mode.value}
            else:
                return {"output": "% Invalid input detected at '^' marker.", "prompt": self.get_prompt(), "mode": self.mode.value}

        # Noto'g'ri show parametrida Cisco standarti
        return {"output": "% Invalid input detected at '^' marker.", "prompt": self.get_prompt(), "mode": self.mode.value}

    def _show_ip_interface_brief(self) -> str:
        lines = [
            f"{'Interface':<24} {'IP-Address':<16} {'OK?':<5} {'Method':<8} {'Status':<25} {'Protocol'}",
        ]
        for name, intf in self.interfaces.items():
            lines.append(
                f"{name:<24} {intf.ip_address:<16} {'YES':<5} {'manual':<8} {intf.status:<25} {intf.protocol}"
            )
        return "\n".join(lines)

    def _show_ip_route(self, filter_proto: Optional[str] = None) -> str:
        codes = [
            "Codes: L - local, C - connected, S - static, R - RIP, M - mobile, B - BGP",
            "       D - EIGRP, EX - EIGRP external, O - OSPF, IA - OSPF inter area",
            "Gateway of last resort is not set",
            "",
        ]
        routes: List[str] = []

        # Connected routes
        if not filter_proto or filter_proto in ("connected", "conn", "c"):
            for name, intf in self.interfaces.items():
                if intf.ip_address != "unassigned" and intf.is_up:
                    routes.append(f"C    {intf.ip_address}/24 is directly connected, {name}")
                    routes.append(f"L    {intf.ip_address}/32 is directly connected, {name}")

        # Static routes
        if not filter_proto or filter_proto in ("static", "s"):
            for s in self.static_routes:
                routes.append(f"S    {s['prefix']}/{s['mask']} [1/0] via {s['next_hop']}")

        # OSPF routes simulation
        if not filter_proto or filter_proto in ("ospf", "o"):
            if self.ospf_networks:
                routes.append("O    10.200.1.0/24 [110/2] via 192.168.1.2, 00:04:12, GigabitEthernet0/0")

        # BGP routes simulation
        if not filter_proto or filter_proto in ("bgp", "b"):
            if self.bgp_neighbors:
                routes.append(f"B    192.168.100.0/24 [20/0] via {self.bgp_neighbors[0]['peer_ip']}, 00:02:15")

        if filter_proto and not routes:
            return "\n".join(codes + [f"% No matching routes found for protocol '{filter_proto}'"])

        return "\n".join(codes + routes)

    def _show_ip_ospf_neighbor(self) -> str:
        if not self.ospf_networks and not self.ospf_process_id:
            return "% OSPF jarayoni sozlanmagan"
        lines = [
            f"{'Neighbor ID':<16} {'Pri':<5} {'State':<18} {'Dead Time':<12} {'Address':<16} {'Interface'}",
            f"{'2.2.2.2':<16} {'1':<5} {'FULL/BDR':<18} {'00:00:36':<12} {'192.168.1.2':<16} {'GigabitEthernet0/0'}",
        ]
        return "\n".join(lines)

    def _show_ip_bgp_summary(self) -> str:
        if not self.bgp_asn:
            return "% BGP jarayoni sozlanmagan"
        lines = [
            f"BGP router identifier {self.bgp_router_id}, local AS number {self.bgp_asn}",
            "BGP table version is 1, main routing table version 1",
            "",
            f"{'Neighbor':<16} {'V':<4} {'AS':<8} {'MsgRcvd':<8} {'MsgSent':<8} {'TblVer':<8} {'InQ':<5} {'OutQ':<5} {'Up/Down':<10} {'State/PfxRcd'}",
        ]
        for nbr in self.bgp_neighbors:
            lines.append(
                f"{nbr['peer_ip']:<16} {'4':<4} {nbr['remote_as']:<8} {'12':<8} {'12':<8} {'1':<8} {'0':<5} {'0':<5} {'00:05:22':<10} {'1'}"
            )
        return "\n".join(lines)

    def _show_vlan(self) -> str:
        lines = [
            f"{'VLAN':<5} {'Name':<32} {'Status':<9} {'Ports'}",
            f"{'----':<5} {'--------------------------------':<32} {'---------':<9} {'-------------------------------'}",
        ]
        vlans: Dict[int, List[str]] = {1: []}
        for name, intf in self.interfaces.items():
            short = self._short_intf_name(name)
            v = intf.dot1q_vlan or 1
            if v not in vlans:
                vlans[v] = []
            vlans[v].append(short)

        for v in sorted(vlans.keys()):
            ports_str = ", ".join(vlans[v]) if vlans[v] else ""
            vlan_name = "default" if v == 1 else f"VLAN{v:04d}"
            lines.append(f"{v:<5} {vlan_name:<32} {'active':<9} {ports_str}")

        return "\n".join(lines)

    def _show_mac_address_table(self) -> str:
        lines = [
            "          Mac Address Table",
            "-------------------------------------------",
            "",
            f"{'Vlan':<7} {'Mac Address':<17} {'Type':<11} {'Ports'}",
            f"{'----':<7} {'-----------':<17} {'--------':<11} {'-----'}",
        ]
        count = 0
        idx = 1
        for name, intf in self.interfaces.items():
            if intf.status == "up" and not name.lower().startswith("lo"):
                vlan_id = intf.dot1q_vlan or 1
                short = self._short_intf_name(name)
                mac_addr = f"5254.0012.{idx:02d}01"
                lines.append(f"{vlan_id:<7} {mac_addr:<17} {'DYNAMIC':<11} {short}")
                count += 1
                idx += 1
        lines.append(f"Total Mac Addresses for this criterion: {count}")
        return "\n".join(lines)

    def _show_arp(self) -> str:
        lines = [
            f"{'Protocol':<10} {'Address':<16} {'Age (min)':<11} {'Hardware Addr':<17} {'Type':<7} {'Interface'}",
        ]
        idx = 1
        for name, intf in self.interfaces.items():
            if intf.ip_address != "unassigned" and intf.status == "up":
                mac = f"5254.0012.{idx:02d}01"
                lines.append(
                    f"{'Internet':<10} {intf.ip_address:<16} {'-':<11} {mac:<17} {'ARPA':<7} {name}"
                )
                idx += 1

        for s in self.static_routes:
            nh = s.get("next_hop")
            if nh:
                mac = f"5254.0012.{idx:02d}fe"
                lines.append(
                    f"{'Internet':<10} {nh:<16} {'5':<11} {mac:<17} {'ARPA':<7} GigabitEthernet0/0"
                )
                idx += 1
        return "\n".join(lines)

    def _show_interface_detail(self, intf_name: Optional[str] = None) -> str:
        target_interfaces = []
        if intf_name:
            resolved = self._resolve_intf_name(intf_name)
            if not resolved or resolved not in self.interfaces:
                return "% Invalid input detected at '^' marker."
            target_interfaces.append(self.interfaces[resolved])
        else:
            target_interfaces = list(self.interfaces.values())

        blocks = []
        for idx, intf in enumerate(target_interfaces, start=1):
            proto_state = "up" if intf.is_up else "down"
            line_status = intf.status
            mac = f"5254.0012.{idx:02d}01"
            ip_str = (
                f"  Internet address is {intf.ip_address}/{intf.subnet_mask or '24'}"
                if intf.ip_address != "unassigned"
                else "  Internet protocol processing disabled"
            )
            desc_line = f"  Description: {intf.description}\n" if intf.description else ""
            block = (
                f"{intf.name} is {line_status}, line protocol is {proto_state}\n"
                f"  Hardware is GigabitEthernet, address is {mac} (bia {mac})\n"
                f"{desc_line}"
                f"{ip_str}\n"
                f"  MTU 1500 bytes, BW 1000000 Kbit/sec, DLY 10 usec,\n"
                f"     reliability 255/255, txload 1/255, rxload 1/255\n"
                f"  Encapsulation ARPA, loopback not set\n"
                f"  Keepalive set (10 sec)\n"
                f"  Full-duplex, 1000Mb/s, media type is RJ45\n"
                f"  5 minute input rate 1000 bits/sec, 2 packets/sec\n"
                f"  5 minute output rate 1000 bits/sec, 2 packets/sec\n"
                f"     152 packets input, 12160 bytes, 0 no buffer\n"
                f"     Received 0 broadcasts (0 IP multicasts)\n"
                f"     0 runts, 0 giants, 0 throttles\n"
                f"     150 packets output, 12000 bytes, 0 underruns\n"
                f"     0 output errors, 0 collisions, 1 interface resets"
            )
            blocks.append(block)
        return "\n".join(blocks)

    def _show_cdp_neighbors(self) -> str:
        lines = [
            "Capability Codes: R - Router, T - Trans Bridge, B - Source Route Bridge",
            "                  S - Switch, H - Host, I - IGMP, r - Repeater, P - Phone,",
            "                  D - Remote, C - CVTA, M - Two-port Mac Relay",
            "",
            f"{'Device ID':<16} {'Local Intrfce':<17} {'Holdtme':<10} {'Capability':<11} {'Platform':<9} {'Port ID'}",
        ]
        if self.bgp_neighbors:
            for idx, nbr in enumerate(self.bgp_neighbors):
                lines.append(
                    f"{f'R{idx+2}':<16} {'Gig 0/0':<17} {'164':<10} {'R':<11} {'C7200':<9} {'Gig 0/0'}"
                )
        elif self.ospf_networks:
            lines.append(
                f"{'R2':<16} {'Gig 0/0':<17} {'142':<10} {'R':<11} {'C7200':<9} {'Gig 0/0'}"
            )
        else:
            lines.append(
                f"{'Switch-Core':<16} {'Gig 0/0':<17} {'155':<10} {'S I':<11} {'WS-C3750':<9} {'Gig 1/0/1'}"
            )
        return "\n".join(lines)

    def _show_lldp_neighbors(self) -> str:
        lines = [
            "Capability codes:",
            "    (R) Router, (B) Bridge, (T) Telephone, (C) DOCSIS Cable Device",
            "    (W) WLAN Access Point, (P) Repeater, (S) Station, (O) Other",
            "",
            f"{'Device ID':<19} {'Local Intf':<14} {'Hold-time':<10} {'Capability':<15} {'Port ID'}",
        ]
        count = 1
        if self.bgp_neighbors:
            for idx, nbr in enumerate(self.bgp_neighbors):
                lines.append(f"{f'r{idx+2}':<19} {'Gi0/0':<14} {'120':<10} {'R':<15} {'Gi0/0'}")
                count += 1
        else:
            lines.append(f"{'sw1':<19} {'Gi0/0':<14} {'120':<10} {'B,R':<15} {'Gi0/1'}")
        lines.append("")
        lines.append(f"Total entries displayed: {count}")
        return "\n".join(lines)

    def get_startup_config(self) -> str:
        """Cisco IOS startup-config tekstini qaytaradi."""
        run_cfg = self.get_running_config()
        lines = run_cfg.splitlines()
        if lines and lines[0] == "Building configuration...":
            lines[0] = "Using 1420 out of 262136 bytes"
        return "\n".join(lines)

    def get_running_config_interface(self, intf_name: str) -> str:
        """Cisco IOS running-config interface qismini qaytaradi."""
        resolved = self._resolve_intf_name(intf_name)
        if not resolved or resolved not in self.interfaces:
            return "% Invalid input detected at '^' marker."
        intf = self.interfaces[resolved]
        lines = [
            "Building configuration...",
            "",
            "Current configuration : 150 bytes",
            "!",
            f"interface {intf.name}",
        ]
        if intf.description:
            lines.append(f" description {intf.description}")
        if intf.dot1q_vlan and not intf.is_switchport:
            lines.append(f" encapsulation dot1Q {intf.dot1q_vlan}")
        if intf.is_switchport or intf.switchport_mode:
            if intf.switchport_mode:
                lines.append(f" switchport mode {intf.switchport_mode}")
            if intf.access_vlan:
                lines.append(f" switchport access vlan {intf.access_vlan}")
            if intf.trunk_vlans:
                lines.append(f" switchport trunk allowed vlan {intf.trunk_vlans}")
        if intf.ip_address != "unassigned":
            lines.append(f" ip address {intf.ip_address} {intf.subnet_mask or '255.255.255.0'}")
        elif not (intf.is_switchport or intf.switchport_mode):
            lines.append(" no ip address")
        if intf.status == "up":
            lines.append(" no shutdown")
        else:
            lines.append(" shutdown")
        lines.extend(["!", "end"])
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

    def _handle_traceroute(self, args: List[str]) -> Dict[str, Any]:
        target = args[0] if args else "127.0.0.1"
        out = (
            f"Type escape sequence to abort.\n"
            f"Tracing the route to {target}\n\n"
            f"  1 {target} 1 msec 2 msec 1 msec"
        )
        return {"output": out, "prompt": self.get_prompt(), "mode": self.mode.value}

    def _handle_switchport(self, intf: InterfaceConfig, parts: List[str]) -> Dict[str, Any]:
        """Cisco IOS switchport konfiguratsiyasini qayta ishlaydi."""
        if not parts:
            intf.is_switchport = True
            return {"output": "", "prompt": self.get_prompt(), "mode": self.mode.value}

        sub = parts[0].lower()
        if sub.startswith("mo"):  # mode
            if len(parts) < 2:
                return {"output": "% Incomplete command: 'switchport mode [access|trunk]'", "prompt": self.get_prompt(), "mode": self.mode.value}
            target_mode = parts[1].lower()
            if target_mode.startswith("acc"):
                intf.switchport_mode = "access"
                intf.is_switchport = True
                return {"output": "", "prompt": self.get_prompt(), "mode": self.mode.value}
            elif target_mode.startswith("tr"):
                intf.switchport_mode = "trunk"
                intf.is_switchport = True
                return {"output": "", "prompt": self.get_prompt(), "mode": self.mode.value}
            else:
                return {"output": f"% Noto'g'ri switchport rejimi: '{parts[1]}'. Faqat 'access' yoki 'trunk'.", "prompt": self.get_prompt(), "mode": self.mode.value}

        elif sub.startswith("acc"):  # access
            # switchport access vlan X
            if len(parts) >= 3 and parts[1].lower().startswith("vl"):
                try:
                    vlan_id = int(parts[2])
                    if not (1 <= vlan_id <= 4094):
                        return {"output": "% VLAN ID 1 dan 4094 gacha bo'lishi kerak.", "prompt": self.get_prompt(), "mode": self.mode.value}
                    intf.access_vlan = vlan_id
                    intf.dot1q_vlan = vlan_id
                    intf.is_switchport = True
                    if not intf.switchport_mode:
                        intf.switchport_mode = "access"
                    return {"output": "", "prompt": self.get_prompt(), "mode": self.mode.value}
                except ValueError:
                    return {"output": f"% Noto'g'ri VLAN ID: '{parts[2]}'", "prompt": self.get_prompt(), "mode": self.mode.value}
            elif len(parts) == 2 and parts[1].isdigit():
                vlan_id = int(parts[1])
                intf.access_vlan = vlan_id
                intf.dot1q_vlan = vlan_id
                intf.is_switchport = True
                if not intf.switchport_mode:
                    intf.switchport_mode = "access"
                return {"output": "", "prompt": self.get_prompt(), "mode": self.mode.value}
            else:
                return {"output": "% Incomplete command: 'switchport access vlan <1-4094>'", "prompt": self.get_prompt(), "mode": self.mode.value}

        elif sub.startswith("tr"):  # trunk
            # switchport trunk allowed vlan 10,20
            if len(parts) >= 4 and parts[1].lower().startswith("all") and parts[2].lower().startswith("vl"):
                intf.trunk_vlans = parts[3]
            intf.switchport_mode = "trunk"
            intf.is_switchport = True
            return {"output": "", "prompt": self.get_prompt(), "mode": self.mode.value}

        return {"output": f"% Noto'g'ri switchport buyrug'i: 'switchport {' '.join(parts)}'", "prompt": self.get_prompt(), "mode": self.mode.value}

    def get_running_config(self) -> str:
        """Cisco IOS running-config tekstini qaytaradi."""
        lines = [
            "Building configuration...",
            "Current configuration : 1420 bytes",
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
            if intf.dot1q_vlan and not intf.is_switchport:
                lines.append(f" encapsulation dot1Q {intf.dot1q_vlan}")
            if intf.is_switchport or intf.switchport_mode:
                if intf.switchport_mode:
                    lines.append(f" switchport mode {intf.switchport_mode}")
                if intf.access_vlan:
                    lines.append(f" switchport access vlan {intf.access_vlan}")
                if intf.trunk_vlans:
                    lines.append(f" switchport trunk allowed vlan {intf.trunk_vlans}")
            if intf.ip_address != "unassigned":
                lines.append(f" ip address {intf.ip_address} {intf.subnet_mask or '255.255.255.0'}")
            elif not (intf.is_switchport or intf.switchport_mode):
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

    def complete(self, partial_line: str) -> Tuple[str, List[str]]:
        """Tab auto-completion helper: returns (completed_line, candidate_matches)."""
        has_trailing_space = partial_line.endswith(" ")
        tokens = partial_line.strip().split()
        if not partial_line:
            has_trailing_space = False

        if has_trailing_space:
            current_word = ""
            context_tokens = tokens
        else:
            current_word = tokens[-1] if tokens else ""
            context_tokens = tokens[:-1] if tokens else []

        available: List[str] = []
        if len(context_tokens) == 0:
            if self.mode == PromptMode.USER_EXEC:
                available = ["enable", "exit", "ping", "traceroute", "show"]
            elif self.mode == PromptMode.PRIV_EXEC:
                available = ["configure", "disable", "exit", "ping", "traceroute", "show", "write"]
            elif self.mode == PromptMode.CONFIG:
                available = ["hostname", "interface", "router", "ip", "no", "do", "exit", "end", "show"]
            elif self.mode == PromptMode.CONFIG_IF:
                available = ["ip", "no", "shutdown", "switchport", "description", "encapsulation", "exit", "end", "do", "show"]
            elif self.mode == PromptMode.CONFIG_ROUTER_OSPF:
                available = ["network", "router-id", "passive-interface", "no", "exit", "end", "do", "show"]
            elif self.mode == PromptMode.CONFIG_ROUTER_BGP:
                available = ["neighbor", "network", "router-id", "no", "exit", "end", "do", "show"]
            else:
                available = ["exit", "end"]

        elif len(context_tokens) == 1:
            cmd0 = context_tokens[0].lower()
            if cmd0 in ("sh", "show"):
                available = [
                    "ip",
                    "running-config",
                    "startup-config",
                    "version",
                    "interfaces",
                    "vlan",
                    "mac",
                    "arp",
                    "cdp",
                    "lldp",
                ]
            elif cmd0 in ("conf", "config", "configure"):
                available = ["terminal"]
            elif cmd0 in ("int", "interface"):
                available = list(self.interfaces.keys())
            elif cmd0 == "router":
                available = ["ospf", "bgp"]
            elif cmd0 == "ip":
                if self.mode == PromptMode.CONFIG:
                    available = ["route"]
                elif self.mode == PromptMode.CONFIG_IF:
                    available = ["address"]
            elif cmd0 == "no":
                if self.mode == PromptMode.CONFIG_IF:
                    available = ["shutdown", "ip", "description", "switchport"]
                elif self.mode == PromptMode.CONFIG:
                    available = ["ip", "router", "hostname"]
                elif self.mode in (PromptMode.CONFIG_ROUTER_OSPF, PromptMode.CONFIG_ROUTER_BGP):
                    available = ["network", "neighbor"]
            elif cmd0 in ("sw", "switchport"):
                available = ["mode", "access", "trunk"]
            elif cmd0 == "encapsulation":
                available = ["dot1q"]
            elif cmd0 == "do":
                available = ["show", "ping", "traceroute"]

        elif len(context_tokens) == 2:
            cmd0 = context_tokens[0].lower()
            cmd1 = context_tokens[1].lower()
            if cmd0 in ("sh", "show") and cmd1 == "ip":
                available = ["interface", "route", "ospf", "bgp", "protocols", "arp"]
            elif cmd0 in ("sw", "switchport") and cmd1 in ("mo", "mode"):
                available = ["access", "trunk"]
            elif cmd0 in ("sw", "switchport") and cmd1 in ("acc", "access"):
                available = ["vlan"]
            elif cmd0 in ("sw", "switchport") and cmd1 in ("tr", "trunk"):
                available = ["allowed"]
            elif cmd0 == "no" and cmd1 == "ip":
                if self.mode == PromptMode.CONFIG:
                    available = ["route"]
                elif self.mode == PromptMode.CONFIG_IF:
                    available = ["address"]
            elif cmd0 == "no" and cmd1 in ("sw", "switchport"):
                available = ["mode", "access", "trunk"]
            elif cmd0 == "no" and cmd1 == "router":
                available = ["ospf", "bgp"]
            elif cmd0 == "do" and cmd1 in ("sh", "show"):
                available = ["ip", "running-config", "version"]

        elif len(context_tokens) == 3:
            cmd0 = context_tokens[0].lower()
            cmd1 = context_tokens[1].lower()
            cmd2 = context_tokens[2].lower()
            if cmd0 in ("sh", "show") and cmd1 == "ip":
                if cmd2 in ("int", "interface"):
                    available = ["brief"]
                elif cmd2 == "ospf":
                    available = ["neighbor"]
                elif cmd2 == "bgp":
                    available = ["summary", "neighbors"]
            elif cmd0 == "neighbor":
                available = ["remote-as"]

        matches = [a for a in available if a.lower().startswith(current_word.lower())]
        if not matches:
            return (partial_line, [])

        prefix = (" ".join(context_tokens) + " ") if context_tokens else ""
        if len(matches) == 1:
            completed = prefix + matches[0] + " "
            return (completed, matches)
        else:
            common = os.path.commonprefix(matches)
            completed = prefix + common
            return (completed, matches)

    def context_help(self, partial_line: str = "") -> List[Dict[str, str]]:
        """'?' yordam tizimi: joriy rejim va kiritilgan qator kontekstiga mos buyruqlar."""
        has_space_before_q = partial_line.rstrip("?").endswith(" ")
        raw = partial_line.rstrip("?").strip()
        tokens = raw.split()

        # Specific subcommands help
        if tokens:
            cmd0 = tokens[0].lower()
            if cmd0 in ("sh", "show"):
                if len(tokens) == 1 and has_space_before_q:
                    return [
                        {"command": "ip", "description": "IP information"},
                        {"command": "running-config", "description": "Current operating configuration"},
                        {"command": "startup-config", "description": "Saved operating configuration"},
                        {"command": "version", "description": "System hardware and software status"},
                        {"command": "interfaces", "description": "Interface status and configuration"},
                        {"command": "vlan", "description": "VLAN status and configuration"},
                        {"command": "mac", "description": "MAC address table"},
                        {"command": "arp", "description": "ARP table entries"},
                        {"command": "cdp", "description": "CDP neighbor information"},
                        {"command": "lldp", "description": "LLDP neighbor information"},
                    ]
                elif len(tokens) >= 2 and tokens[1].lower() == "ip" and has_space_before_q:
                    return [
                        {"command": "interface brief", "description": "IP interface status and configuration"},
                        {"command": "route", "description": "IP routing table"},
                        {"command": "ospf neighbor", "description": "OSPF neighbor information"},
                        {"command": "bgp summary", "description": "BGP neighbors and status summary"},
                    ]
            elif cmd0 in ("conf", "config", "configure") and has_space_before_q:
                return [{"command": "terminal", "description": "Configure from the terminal"}]
            elif cmd0 in ("int", "interface") and has_space_before_q:
                return [{"command": k, "description": f"Interface {k}"} for k in self.interfaces]
            elif cmd0 == "router" and has_space_before_q:
                return [
                    {"command": "ospf", "description": "Open Shortest Path First (OSPF)"},
                    {"command": "bgp", "description": "Border Gateway Protocol (BGP)"},
                ]

        if self.mode == PromptMode.USER_EXEC:
            all_cmds = [
                {"command": "enable", "description": "Turn on privileged commands"},
                {"command": "exit", "description": "Exit from the EXEC"},
                {"command": "ping", "description": "Send echo messages"},
                {"command": "traceroute", "description": "Trace route to destination"},
                {"command": "show", "description": "Show running system information"},
            ]
        elif self.mode == PromptMode.PRIV_EXEC:
            all_cmds = [
                {"command": "configure terminal", "description": "Enter configuration mode"},
                {"command": "disable", "description": "Turn off privileged commands"},
                {"command": "exit", "description": "Exit from the EXEC"},
                {"command": "ping", "description": "Send echo messages"},
                {"command": "traceroute", "description": "Trace route to destination"},
                {"command": "show ip interface brief", "description": "IP interface status and configuration"},
                {"command": "show ip route", "description": "IP routing table"},
                {"command": "show ip ospf neighbor", "description": "OSPF neighbor list"},
                {"command": "show ip bgp summary", "description": "BGP status and summary"},
                {"command": "show running-config", "description": "Current operating configuration"},
                {"command": "write", "description": "Save running configuration to NVRAM"},
            ]
        elif self.mode == PromptMode.CONFIG:
            all_cmds = [
                {"command": "hostname", "description": "Set system's network name"},
                {"command": "interface", "description": "Select an interface to configure"},
                {"command": "router ospf", "description": "Enable OSPF routing process"},
                {"command": "router bgp", "description": "Enable BGP routing process"},
                {"command": "ip route", "description": "Establish static routes"},
                {"command": "no", "description": "Negate a command or set its defaults"},
                {"command": "do", "description": "To run an EXEC command in config mode"},
                {"command": "exit", "description": "Exit from configure mode"},
                {"command": "end", "description": "Exit to privileged EXEC mode"},
            ]
        elif self.mode == PromptMode.CONFIG_IF:
            all_cmds = [
                {"command": "ip address", "description": "Set the IP address of an interface"},
                {"command": "no shutdown", "description": "Restart an interface"},
                {"command": "shutdown", "description": "Shut down the selected interface"},
                {"command": "switchport mode access", "description": "Set trunking mode to ACCESS"},
                {"command": "switchport mode trunk", "description": "Set trunking mode to TRUNK"},
                {"command": "switchport access vlan", "description": "Set elevation of the access port to specific VLAN"},
                {"command": "description", "description": "Interface specific description"},
                {"command": "encapsulation dot1q", "description": "Set 802.1Q VLAN encapsulation"},
                {"command": "no", "description": "Negate a command or set its defaults"},
                {"command": "do", "description": "To run an EXEC command in config mode"},
                {"command": "exit", "description": "Exit from interface configuration mode"},
                {"command": "end", "description": "Exit to privileged EXEC mode"},
            ]
        elif self.mode == PromptMode.CONFIG_ROUTER_OSPF:
            all_cmds = [
                {"command": "network", "description": "Enable routing on an IP network"},
                {"command": "router-id", "description": "OSPF router-id in IPv4 address format"},
                {"command": "passive-interface", "description": "Suppress routing updates on an interface"},
                {"command": "no", "description": "Negate a command or set its defaults"},
                {"command": "do", "description": "To run an EXEC command in config mode"},
                {"command": "exit", "description": "Exit from routing protocol configuration mode"},
                {"command": "end", "description": "Exit to privileged EXEC mode"},
            ]
        elif self.mode == PromptMode.CONFIG_ROUTER_BGP:
            all_cmds = [
                {"command": "neighbor", "description": "Specify a neighbor router"},
                {"command": "network", "description": "Specify a network to announce via BGP"},
                {"command": "router-id", "description": "BGP router-id"},
                {"command": "no", "description": "Negate a command or set its defaults"},
                {"command": "do", "description": "To run an EXEC command in config mode"},
                {"command": "exit", "description": "Exit from routing protocol configuration mode"},
                {"command": "end", "description": "Exit to privileged EXEC mode"},
            ]
        else:
            all_cmds = [{"command": "exit", "description": "Exit current mode"}]

        if raw and not partial_line.endswith(" "):
            prefix = tokens[-1].lower()
            filtered = [c for c in all_cmds if c["command"].lower().startswith(prefix)]
            return filtered if filtered else all_cmds

        return all_cmds

    def load_from_device_dict(self, device_data: Dict[str, Any]) -> "CiscoIOSEmulator":
        """Loads and synchronizes internal state from a NetLab device dict."""
        cfg = device_data.get("config") if "config" in device_data else device_data
        if not isinstance(cfg, dict):
            cfg = {}

        # Hostname & device type
        h = (
            device_data.get("hostname")
            or device_data.get("name")
            or cfg.get("hostname")
        )
        if h:
            self.hostname = str(h)

        if "type" in device_data:
            self.device_type = str(device_data["type"])

        # Interfaces
        ifs = cfg.get("interfaces")
        if isinstance(ifs, dict) and ifs:
            self.interfaces = {}
            for if_name, if_cfg in ifs.items():
                if isinstance(if_cfg, dict):
                    raw_ip = str(if_cfg.get("ip") or if_cfg.get("ip_address") or "unassigned")
                    raw_mask = str(if_cfg.get("mask") or if_cfg.get("subnet_mask") or "")
                    if "/" in raw_ip:
                        try:
                            iface_obj = ipaddress.IPv4Interface(raw_ip)
                            ip_addr = str(iface_obj.ip)
                            netmask = str(iface_obj.netmask)
                        except Exception:
                            ip_addr = raw_ip
                            netmask = raw_mask
                    else:
                        ip_addr = raw_ip
                        netmask = raw_mask

                    status = if_cfg.get("status")
                    if status is None:
                        enabled = if_cfg.get("enabled")
                        shutdown = if_cfg.get("shutdown")
                        if enabled is False or shutdown is True:
                            status = "administratively down"
                        else:
                            status = "up"

                    protocol = if_cfg.get("protocol")
                    if protocol is None:
                        protocol = "up" if status == "up" else "down"

                    desc = str(if_cfg.get("description") or "")
                    vlan_val = if_cfg.get("vlan") or if_cfg.get("dot1q_vlan") or if_cfg.get("access_vlan")
                    vlan = int(vlan_val) if vlan_val is not None and str(vlan_val).isdigit() else None
                    sw_mode = if_cfg.get("switchport_mode") or if_cfg.get("mode")
                    acc_vlan = if_cfg.get("access_vlan")
                    if acc_vlan is None and vlan is not None and sw_mode == "access":
                        acc_vlan = vlan
                    trunk_vlans = if_cfg.get("trunk_vlans") or if_cfg.get("allowed_vlans")
                    is_sw = bool(if_cfg.get("is_switchport") or sw_mode or acc_vlan or trunk_vlans)

                    self.interfaces[if_name] = InterfaceConfig(
                        name=if_name,
                        ip_address=ip_addr,
                        subnet_mask=netmask,
                        status=status,
                        protocol=protocol,
                        description=desc,
                        dot1q_vlan=vlan,
                        switchport_mode=str(sw_mode) if sw_mode else None,
                        access_vlan=int(acc_vlan) if acc_vlan is not None and str(acc_vlan).isdigit() else None,
                        trunk_vlans=str(trunk_vlans) if trunk_vlans else None,
                        is_switchport=is_sw,
                    )

        # OSPF configuration
        ospf_cfg = cfg.get("ospf")
        if isinstance(ospf_cfg, dict) and ospf_cfg:
            self.ospf_process_id = int(ospf_cfg.get("process_id", 1))
            if "router_id" in ospf_cfg:
                self.ospf_router_id = str(ospf_cfg["router_id"])
            self.ospf_networks = []
            for n in ospf_cfg.get("networks", []):
                if isinstance(n, dict):
                    net = n.get("network") or n.get("prefix", "")
                    wildcard = n.get("wildcard", "")
                    area = str(n.get("area", 0))
                    if "/" in str(net) and not wildcard:
                        try:
                            net_obj = ipaddress.IPv4Network(net, strict=False)
                            net = str(net_obj.network_address)
                            wildcard = str(ipaddress.IPv4Address(int(net_obj.hostmask)))
                        except Exception:
                            wildcard = "0.0.0.255"
                    elif not wildcard:
                        wildcard = "0.0.0.255"
                    self.ospf_networks.append({"network": str(net), "wildcard": str(wildcard), "area": area})
                elif isinstance(n, (list, tuple)) and len(n) >= 2:
                    self.ospf_networks.append({"network": str(n[0]), "wildcard": "0.0.0.255", "area": str(n[1])})
                elif isinstance(n, str):
                    parts = n.split()
                    if len(parts) >= 4 and parts[2] == "area":
                        self.ospf_networks.append({"network": parts[0], "wildcard": parts[1], "area": parts[3]})
                    elif len(parts) >= 3 and parts[1] == "area":
                        if "/" in parts[0]:
                            try:
                                net_obj = ipaddress.IPv4Network(parts[0], strict=False)
                                self.ospf_networks.append({
                                    "network": str(net_obj.network_address),
                                    "wildcard": str(ipaddress.IPv4Address(int(net_obj.hostmask))),
                                    "area": parts[2],
                                })
                            except Exception:
                                self.ospf_networks.append({"network": parts[0], "wildcard": "0.0.0.255", "area": parts[2]})
                        else:
                            self.ospf_networks.append({"network": parts[0], "wildcard": "0.0.0.255", "area": parts[2]})

        # BGP configuration
        bgp_cfg = cfg.get("bgp")
        if isinstance(bgp_cfg, dict) and bgp_cfg:
            if bgp_cfg.get("asn"):
                self.bgp_asn = int(bgp_cfg["asn"])
            if bgp_cfg.get("router_id"):
                self.bgp_router_id = str(bgp_cfg["router_id"])
            self.bgp_neighbors = []
            for nbr in bgp_cfg.get("neighbors", []):
                if isinstance(nbr, dict):
                    peer_ip = nbr.get("peer_ip") or nbr.get("ip", "")
                    remote_as = int(nbr.get("remote_as") or nbr.get("as", 65001))
                    self.bgp_neighbors.append({"peer_ip": str(peer_ip), "remote_as": remote_as})

        # Static routes
        routes = cfg.get("routes") or cfg.get("static_routes") or []
        if isinstance(routes, list):
            self.static_routes = []
            for r in routes:
                if isinstance(r, dict):
                    pfx = str(r.get("prefix", ""))
                    nh = str(r.get("next_hop") or r.get("via", ""))
                    mask = str(r.get("mask", ""))
                    if "/" in pfx:
                        try:
                            net_obj = ipaddress.IPv4Network(pfx, strict=False)
                            prefix = str(net_obj.network_address)
                            mask = str(net_obj.netmask)
                        except Exception:
                            prefix = pfx
                    else:
                        prefix = pfx
                    self.static_routes.append({"prefix": prefix, "mask": mask or "255.255.255.0", "next_hop": nh})

        # Startup config inspection for additional settings
        startup = cfg.get("startup")
        if startup and isinstance(startup, str):
            for line in startup.splitlines():
                line = line.strip()
                if line.startswith("hostname ") and not h:
                    self.hostname = line.split()[1]
                elif line.startswith("router ospf ") and self.ospf_process_id is None:
                    try:
                        self.ospf_process_id = int(line.split()[2])
                    except (IndexError, ValueError):
                        self.ospf_process_id = 1
                elif line.startswith("router bgp ") and self.bgp_asn is None:
                    try:
                        self.bgp_asn = int(line.split()[2])
                    except (IndexError, ValueError):
                        self.bgp_asn = 65001

        return self

    def sync_to_device_dict(self, device_data: Optional[Dict[str, Any]] = None) -> Dict[str, Any]:
        """Synchronizes emulator state into a NetLab device dict, mutating and returning it."""
        if device_data is None:
            device_data = {
                "id": self.hostname,
                "name": self.hostname,
                "type": self.device_type,
                "config": {},
            }

        if "name" in device_data:
            device_data["name"] = self.hostname
        if "type" in device_data:
            device_data["type"] = self.device_type

        cfg = device_data.setdefault("config", {})
        cfg["hostname"] = self.hostname

        # Interfaces
        cfg_ifs = cfg.setdefault("interfaces", {})
        for name, intf in self.interfaces.items():
            intf_dict = cfg_ifs.setdefault(name, {})
            if intf.ip_address and intf.ip_address != "unassigned":
                if intf.subnet_mask:
                    try:
                        cidr = ipaddress.IPv4Network(f"0.0.0.0/{intf.subnet_mask}").prefixlen
                        intf_dict["ip"] = f"{intf.ip_address}/{cidr}"
                    except Exception:
                        intf_dict["ip"] = intf.ip_address
                else:
                    intf_dict["ip"] = intf.ip_address
            else:
                intf_dict["ip"] = ""

            intf_dict["status"] = intf.status
            intf_dict["protocol"] = intf.protocol
            intf_dict["enabled"] = (intf.status == "up")
            if intf.description:
                intf_dict["description"] = intf.description
            if intf.dot1q_vlan is not None:
                intf_dict["vlan"] = intf.dot1q_vlan
            if intf.switchport_mode:
                intf_dict["switchport_mode"] = intf.switchport_mode
                intf_dict["mode"] = intf.switchport_mode
            if intf.access_vlan is not None:
                intf_dict["access_vlan"] = intf.access_vlan
                intf_dict["vlan"] = intf.access_vlan
            if intf.trunk_vlans:
                intf_dict["trunk_vlans"] = intf.trunk_vlans
            if intf.is_switchport:
                intf_dict["is_switchport"] = True

        # OSPF
        if self.ospf_process_id is not None or self.ospf_networks:
            cfg["ospf"] = {
                "process_id": self.ospf_process_id or 1,
                "router_id": self.ospf_router_id,
                "networks": [dict(n) for n in self.ospf_networks],
            }
            daemons = cfg.setdefault("daemons", [])
            if "ospfd" not in daemons:
                daemons.append("ospfd")
            if "zebra" not in daemons:
                daemons.append("zebra")

        # BGP
        if self.bgp_asn is not None:
            cfg["bgp"] = {
                "asn": self.bgp_asn,
                "router_id": self.bgp_router_id,
                "neighbors": [dict(n) for n in self.bgp_neighbors],
            }
            daemons = cfg.setdefault("daemons", [])
            if "bgpd" not in daemons:
                daemons.append("bgpd")
            if "zebra" not in daemons:
                daemons.append("zebra")

        # Static routes
        cfg_routes = []
        for r in self.static_routes:
            pfx = r.get("prefix", "")
            mask = r.get("mask", "")
            nh = r.get("next_hop", "") or r.get("via", "")
            if mask:
                try:
                    cidr = ipaddress.IPv4Network(f"0.0.0.0/{mask}").prefixlen
                    pfx_cidr = f"{pfx}/{cidr}"
                except Exception:
                    pfx_cidr = pfx
            else:
                pfx_cidr = pfx
            cfg_routes.append({"prefix": pfx_cidr, "via": nh, "next_hop": nh, "mask": mask})
        cfg["routes"] = cfg_routes

        # Running config / startup
        cfg["startup"] = self.get_running_config()

        return device_data
