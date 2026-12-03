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

from dataclasses import dataclass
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
    CONFIG_IF_RANGE = "config_if_range"
    CONFIG_VLAN = "config_vlan"
    CONFIG_LINE = "config_line"
    CONFIG_ROUTER_OSPF = "config_router_ospf"
    CONFIG_ROUTER_BGP = "config_router_bgp"
    CONFIG_ROUTER_EIGRP = "config_router_eigrp"
    CONFIG_STD_NACL = "config_std_nacl"
    CONFIG_EXT_NACL = "config_ext_nacl"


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
    native_vlan: Optional[int] = None
    is_switchport: bool = False
    duplex: str = "auto"
    speed: str = "auto"
    bandwidth: Optional[int] = None
    access_group_in: Optional[str] = None
    access_group_out: Optional[str] = None
    stp_portfast: Optional[bool] = None
    stp_bpduguard: Optional[bool] = None
    stp_cost: Optional[int] = None
    stp_port_priority: Optional[int] = None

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
        self.current_intf_range: List[str] = []
        self.current_vlan: Optional[int] = None
        self.current_line: Optional[str] = None
        self.current_router_id: Optional[str] = None
        self.current_acl: Optional[str] = None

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

        # VLAN bazasi va L3/global sozlamalar
        self.vlans: Dict[int, str] = {1: "default"}
        self.vlan_states: Dict[int, str] = {}
        self.ip_routing: bool = True
        self.default_gateway: Optional[str] = None
        self.ip_domain_lookup: bool = False
        self.service_password_encryption: bool = False
        self.enable_secret: Optional[str] = None
        self.enable_password: Optional[str] = None
        self.banner_motd: Optional[str] = None
        self.access_lists: Dict[int, List[str]] = {}
        self.named_access_lists: Dict[str, Dict[str, Any]] = {}
        self.terminal_length: int = 24
        self.terminal_width: int = 80
        self.lines_cfg: Dict[str, Dict[str, Any]] = {
            "con 0": {"logging_synchronous": True, "login": False},
            "vty 0 4": {"login": True},
        }

        # Spanning-Tree global sozlamalari
        self.stp_mode: str = "pvst"
        self.stp_vlan_priorities: Dict[int, int] = {}
        self.stp_vlan_root: Dict[int, str] = {}
        self.stp_portfast_default: bool = False
        self.stp_bpduguard_default: bool = False

        # Static MAC entries
        self.static_mac_entries: List[Dict[str, Any]] = []

        # Marshrutlash sozlamalari
        self.ospf_process_id: Optional[int] = None
        self.ospf_router_id: str = "1.1.1.1"
        self.ospf_networks: List[Dict[str, str]] = []  # [{"network": "192.168.1.0", "wildcard": "0.0.0.255", "area": "0"}]
        self.ospf_passive_interfaces: List[str] = []
        self.ospf_default_originate: bool = False

        self.bgp_asn: Optional[int] = None
        self.bgp_router_id: str = "1.1.1.1"
        self.bgp_neighbors: List[Dict[str, Any]] = []
        self.bgp_networks: List[Dict[str, str]] = []

        self.eigrp_asn: Optional[int] = None
        self.eigrp_router_id: str = "1.1.1.1"
        self.eigrp_networks: List[Dict[str, str]] = []
        self.eigrp_passive_interfaces: List[str] = []
        self.eigrp_auto_summary: bool = False

        self.static_routes: List[Dict[str, str]] = []  # [{"prefix": "10.0.0.0", "mask": "255.0.0.0", "next_hop": "192.168.1.2"}]
        self.command_history: List[str] = []

    def _ok(self, output: str = "") -> Dict[str, Any]:
        return {"output": output, "prompt": self.get_prompt(), "mode": self.mode.value}

    def _invalid_input(self) -> Dict[str, Any]:
        return self._ok("% Invalid input detected at '^' marker.")

    def _incomplete(self) -> Dict[str, Any]:
        return self._ok("% Incomplete command.")

    @staticmethod
    def _parse_vlan_list(spec: str) -> Optional[List[int]]:
        """Parses Cisco VLAN list syntax like '10', '10,20', '10-15', '10,20-22'."""
        vids: List[int] = []
        for chunk in spec.split(","):
            chunk = chunk.strip()
            if not chunk:
                return None
            if "-" in chunk:
                bounds = chunk.split("-", 1)
                if not bounds[0].isdigit() or not bounds[1].isdigit():
                    return None
                start, end = int(bounds[0]), int(bounds[1])
                if start > end or start < 1 or end > 4094 or (end - start) > 256:
                    return None
                for v in range(start, end + 1):
                    if v not in vids:
                        vids.append(v)
            else:
                if not chunk.isdigit():
                    return None
                v = int(chunk)
                if not (1 <= v <= 4094):
                    return None
                if v not in vids:
                    vids.append(v)
        return vids or None

    @staticmethod
    def _mask_to_prefixlen(mask: str, default: int = 24) -> int:
        if not mask:
            return default
        try:
            return ipaddress.IPv4Network(f"0.0.0.0/{mask}").prefixlen
        except Exception:
            return default

    def get_prompt(self) -> str:
        """Joriy rejimga mos Cisco IOS buyruq satri (Prompt) ni qaytaradi."""
        if self.mode == PromptMode.USER_EXEC:
            return f"{self.hostname}>"
        elif self.mode == PromptMode.PRIV_EXEC:
            return f"{self.hostname}#"
        elif self.mode == PromptMode.CONFIG:
            return f"{self.hostname}(config)#"
        elif self.mode == PromptMode.CONFIG_IF:
            if self.current_intf and "." in self.current_intf:
                return f"{self.hostname}(config-subif)#"
            return f"{self.hostname}(config-if)#"
        elif self.mode == PromptMode.CONFIG_IF_RANGE:
            return f"{self.hostname}(config-if-range)#"
        elif self.mode == PromptMode.CONFIG_VLAN:
            return f"{self.hostname}(config-vlan)#"
        elif self.mode == PromptMode.CONFIG_LINE:
            return f"{self.hostname}(config-line)#"
        elif self.mode in (
            PromptMode.CONFIG_ROUTER_OSPF,
            PromptMode.CONFIG_ROUTER_BGP,
            PromptMode.CONFIG_ROUTER_EIGRP,
        ):
            return f"{self.hostname}(config-router)#"
        elif self.mode == PromptMode.CONFIG_STD_NACL:
            return f"{self.hostname}(config-std-nacl)#"
        elif self.mode == PromptMode.CONFIG_EXT_NACL:
            return f"{self.hostname}(config-ext-nacl)#"
        return f"{self.hostname}#"

    def _short_intf_name(self, name: str) -> str:
        n = name.lower()
        if n.startswith("tengigabitethernet"):
            return "te" + name[18:]
        elif n.startswith("gigabitethernet"):
            return "gi" + name[15:]
        elif n.startswith("fastethernet"):
            return "fa" + name[12:]
        elif n.startswith("loopback"):
            return "lo" + name[8:]
        elif n.startswith("serial"):
            return "se" + name[6:]
        elif n.startswith("vlan"):
            return "vl" + name[4:]
        elif n.startswith("port-channel"):
            return "po" + name[12:]
        return name

    def _resolve_intf_name(self, name: str) -> Optional[str]:
        """Qisqartirilgan interfeys nomini to'liq formatga o'tkazadi (masalan, 'g0/0' -> 'GigabitEthernet0/0')."""
        name_clean = " ".join(name.strip().split())
        for k in self.interfaces:
            if k.lower() == name_clean.lower():
                return k

        # Qisqartmalar: g0/0, gi0/0, fa0/1, te0/0, se0/0/0, lo0, vl10, vlan 10, po1
        prefixes = [
            (r"^(te|ten|tengig|tengigabitethernet)\s*(\d+[\/\d\.]*)$", "TenGigabitEthernet"),
            (r"^(g|gi|gig|gigabitethernet)\s*(\d+[\/\d\.]*)$", "GigabitEthernet"),
            (r"^(f|fa|fast|fastethernet)\s*(\d+[\/\d\.]*)$", "FastEthernet"),
            (r"^(s|se|ser|serial)\s*(\d+[\/\d\.]*)$", "Serial"),
            (r"^(lo|loop|loopback)\s*(\d+)$", "Loopback"),
            (r"^(vl|vlan)\s*(\d+)$", "Vlan"),
            (r"^(po|port-channel)\s*(\d+)$", "Port-channel"),
        ]
        for pattern, canonical in prefixes:
            m = re.match(pattern, name_clean, re.I)
            if m:
                full = f"{canonical}{m.group(2)}"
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
                if self.mode in (PromptMode.CONFIG_IF, PromptMode.CONFIG_IF_RANGE):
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

    def _enter_interface(self, raw_name: str) -> Dict[str, Any]:
        intf_resolved = self._resolve_intf_name(raw_name) or raw_name
        if intf_resolved not in self.interfaces:
            self.interfaces[intf_resolved] = InterfaceConfig(intf_resolved)
        self.current_intf = intf_resolved
        self.current_intf_range = []
        self.mode = PromptMode.CONFIG_IF
        return self._ok()

    def _parse_interface_range(self, spec: str) -> Optional[List[str]]:
        result: List[str] = []
        for raw_chunk in spec.split(","):
            chunk = raw_chunk.strip()
            if not chunk:
                return None
            lower_chunk = chunk.lower()
            search_from = len("port-channel") if lower_chunk.startswith("port-channel") else 0
            if "-" in chunk[search_from:]:
                dash_idx = chunk.index("-", search_from)
                left = chunk[:dash_idx].strip()
                right = chunk[dash_idx + 1:].strip()
                if not left or not right:
                    return None
                left_resolved = self._resolve_intf_name(left)
                if not left_resolved:
                    return None
                m_left = re.match(r"^([A-Za-z\-]+(?:\d+/)*)(\d+)$", left_resolved)
                if not m_left:
                    return None
                prefix, start_str = m_left.group(1), m_left.group(2)
                start = int(start_str)
                if right.isdigit():
                    end = int(right)
                else:
                    right_resolved = self._resolve_intf_name(right)
                    if not right_resolved:
                        return None
                    m_right = re.match(r"^([A-Za-z\-]+(?:\d+/)*)(\d+)$", right_resolved)
                    if not m_right or m_right.group(1).lower() != prefix.lower():
                        return None
                    end = int(m_right.group(2))
                if start > end or (end - start) > 64:
                    return None
                for idx in range(start, end + 1):
                    cand = f"{prefix}{idx}"
                    for k in self.interfaces:
                        if k.lower() == cand.lower():
                            cand = k
                            break
                    if cand not in result:
                        result.append(cand)
            else:
                resolved = self._resolve_intf_name(chunk)
                if not resolved:
                    return None
                if resolved not in self.interfaces and not re.match(
                    r"^(GigabitEthernet|FastEthernet|TenGigabitEthernet|Serial|Loopback|Vlan|Port-channel)\d",
                    resolved,
                ):
                    return None
                if resolved not in result:
                    result.append(resolved)
        return result or None

    def _enter_interface_range(self, spec: str) -> Dict[str, Any]:
        targets = self._parse_interface_range(spec)
        if not targets:
            return self._invalid_input()
        for name in targets:
            if name not in self.interfaces:
                self.interfaces[name] = InterfaceConfig(name)
        self.current_intf_range = targets
        self.current_intf = None
        self.mode = PromptMode.CONFIG_IF_RANGE
        return self._ok()

    def _handle_exec_common(self, first: str, parts: List[str]) -> Optional[Dict[str, Any]]:
        if first in ("sh", "show"):
            return self._handle_show(parts[1:])
        if first == "ping":
            return self._handle_ping(parts[1:])
        if first in ("traceroute", "trace"):
            return self._handle_traceroute(parts[1:])
        return None

    def execute(self, cmd_raw: str) -> Dict[str, Any]:
        """Cisco IOS buyrug'ini tahlil qiladi va ijro etadi."""
        # 1. Buyruqni tozalash: Yopilmagan yoki ortiqcha tirnoqlar (' va ") to'liq tozalanadi
        cmd = clean_cisco_command(cmd_raw)
        if not cmd or cmd.startswith("!"):
            return self._ok()

        # 2. Linux buyruqlari kiritilsa tushunarli yo'naltiruvchi xabar berish
        if self._is_linux_command(cmd):
            return self._ok(
                f"% Noma'lum Cisco buyrug'i: '{cmd}'. Bu Cisco IOS qobig'i. Linux buyruqlari uchun terminal qobig'ini 'bash' ga o'tkazing."
            )

        self.command_history.append(cmd)
        parts = cmd.split()
        first = parts[0].lower()

        config_modes = (
            PromptMode.CONFIG,
            PromptMode.CONFIG_IF,
            PromptMode.CONFIG_IF_RANGE,
            PromptMode.CONFIG_VLAN,
            PromptMode.CONFIG_LINE,
            PromptMode.CONFIG_ROUTER_OSPF,
            PromptMode.CONFIG_ROUTER_BGP,
            PromptMode.CONFIG_ROUTER_EIGRP,
            PromptMode.CONFIG_STD_NACL,
            PromptMode.CONFIG_EXT_NACL,
        )

        # ───────────── Global buyruqlar: exit, end, enable, do ─────────────
        if first in ("exit", "ex"):
            return self._handle_exit()
        elif first == "end":
            if self.mode in config_modes:
                self.mode = PromptMode.PRIV_EXEC
                self.current_intf = None
                self.current_intf_range = []
                self.current_vlan = None
                self.current_line = None
                self.current_acl = None
            return self._ok()
        elif first in ("en", "enable") and (len(parts) == 1 or self.mode != PromptMode.CONFIG):
            if self.mode == PromptMode.USER_EXEC:
                self.mode = PromptMode.PRIV_EXEC
            # Agar allaqachon PRIV_EXEC yoki CONFIG/SUB-CONFIG rejimlarida bo'lsa xatosiz no-op
            return self._ok()
        elif first == "do":
            if self.mode not in config_modes:
                return self._invalid_input()
            if len(parts) == 1:
                return self._incomplete()
            sub_first = parts[1].lower()
            if sub_first in ("conf", "con", "config", "configure", "disable", "dis", "exit", "ex", "end"):
                return self._invalid_input()
            saved_mode = self.mode
            saved_intf = self.current_intf
            saved_range = list(self.current_intf_range)
            saved_vlan = self.current_vlan
            saved_line = self.current_line
            saved_acl = self.current_acl
            self.mode = PromptMode.PRIV_EXEC
            try:
                res = self.execute(" ".join(parts[1:]))
            finally:
                self.mode = saved_mode
                self.current_intf = saved_intf
                self.current_intf_range = saved_range
                self.current_vlan = saved_vlan
                self.current_line = saved_line
                self.current_acl = saved_acl
            res["prompt"] = self.get_prompt()
            res["mode"] = self.mode.value
            return res

        # ───────────── USER EXEC MODE (Router>) ─────────────
        if self.mode == PromptMode.USER_EXEC:
            if first in ("disable", "dis"):
                # USER_EXEC (>) rejimida 'disable' no-op bo'lsin
                return self._ok()
            common = self._handle_exec_common(first, parts)
            if common is not None:
                return common
            if first in ("term", "terminal"):
                return self._handle_terminal(parts[1:])
            return self._ok(
                f"% Noma'lum buyruq yoki kirish taqiqlangan: '{cmd}'. 'enable' buyrug'ini kiriting."
            )

        # ───────────── PRIVILEGED EXEC MODE (Router#) ─────────────
        elif self.mode == PromptMode.PRIV_EXEC:
            if first in ("disable", "dis"):
                self.mode = PromptMode.USER_EXEC
                return self._ok()
            elif first in ("conf", "con", "config", "configure") and (len(parts) == 1 or parts[1].lower().startswith("t")):
                self.mode = PromptMode.CONFIG
                return self._ok("Enter configuration commands, one per line.  End with CNTL/Z.")
            common = self._handle_exec_common(first, parts)
            if common is not None:
                return common
            if (
                first in ("wr", "write") and (len(parts) == 1 or parts[1].lower().startswith("m"))
                or (first == "copy" and len(parts) >= 3 and parts[1].lower().startswith("run") and parts[2].lower().startswith("start"))
            ):
                return self._ok("Building configuration...\n[OK]")
            elif (
                (first in ("wr", "write") and len(parts) >= 2 and parts[1].lower().startswith("e"))
                or (first == "erase" and len(parts) >= 2 and parts[1].lower().startswith("start"))
            ):
                return self._ok("Erasing the nvram filesystem will remove all configuration files! Continue? [confirm]\n[OK]\nErase of nvram: complete")
            elif first in ("term", "terminal"):
                return self._handle_terminal(parts[1:])
            elif first == "clear":
                return self._handle_clear(parts[1:])
            return self._invalid_input()

        # ───────────── GLOBAL CONFIG MODE (Router(config)#) ─────────────
        elif self.mode == PromptMode.CONFIG:
            common = self._handle_exec_common(first, parts)
            if common is not None:
                return common
            return self._execute_config_mode(cmd, first, parts)

        # ───────────── INTERFACE CONFIG MODE (Router(config-if)#) ─────────────
        elif self.mode == PromptMode.CONFIG_IF:
            intf = self.interfaces.get(self.current_intf or "")
            if not intf:
                self.mode = PromptMode.CONFIG
                return self._invalid_input()

            if first in ("int", "interface") and len(parts) > 1:
                if parts[1].lower() == "range":
                    if len(parts) < 3:
                        return self._incomplete()
                    return self._enter_interface_range(" ".join(parts[2:]))
                return self._enter_interface(" ".join(parts[1:]))

            common = self._handle_exec_common(first, parts)
            if common is not None:
                return common

            return self._execute_on_interface(intf, first, parts)

        # ───────────── INTERFACE RANGE CONFIG MODE (Router(config-if-range)#) ─────────────
        elif self.mode == PromptMode.CONFIG_IF_RANGE:
            if not self.current_intf_range:
                self.mode = PromptMode.CONFIG
                return self._invalid_input()

            if first in ("int", "interface") and len(parts) > 1:
                if parts[1].lower() == "range":
                    if len(parts) < 3:
                        return self._incomplete()
                    return self._enter_interface_range(" ".join(parts[2:]))
                return self._enter_interface(" ".join(parts[1:]))

            common = self._handle_exec_common(first, parts)
            if common is not None:
                return common

            outputs: List[str] = []
            for idx, if_name in enumerate(self.current_intf_range):
                intf = self.interfaces.get(if_name)
                if not intf:
                    continue
                res = self._execute_on_interface(intf, first, parts)
                out = res.get("output", "")
                if idx == 0 and (out.startswith("% Invalid input") or out.startswith("% Incomplete")):
                    return res
                if out:
                    outputs.append(out)
            return self._ok("\n".join(outputs))

        # ───────────── VLAN CONFIG MODE (Router(config-vlan)#) ─────────────
        elif self.mode == PromptMode.CONFIG_VLAN:
            common = self._handle_exec_common(first, parts)
            if common is not None:
                return common
            vid = self.current_vlan
            if vid is None:
                self.mode = PromptMode.CONFIG
                return self._ok()
            if first == "name":
                if len(parts) < 2:
                    return self._incomplete()
                self.vlans[vid] = " ".join(parts[1:])
                return self._ok()
            elif first == "state" and len(parts) >= 2 and parts[1].lower() in ("active", "suspend"):
                self.vlan_states[vid] = parts[1].lower()
                return self._ok()
            elif first in ("shut", "shutdown"):
                self.vlan_states[vid] = "act/lshut"
                return self._ok()
            elif first == "no" and len(parts) >= 2:
                sub = parts[1].lower()
                if sub == "name":
                    self.vlans[vid] = "default" if vid == 1 else f"VLAN{vid:04d}"
                    return self._ok()
                if sub in ("state", "shut", "shutdown"):
                    self.vlan_states[vid] = "active"
                    return self._ok()
            return self._invalid_input()

        # ───────────── LINE CONFIG MODE (Router(config-line)#) ─────────────
        elif self.mode == PromptMode.CONFIG_LINE:
            common = self._handle_exec_common(first, parts)
            if common is not None:
                return common
            lcfg = self.lines_cfg.setdefault(self.current_line or "con 0", {})
            if first == "password" and len(parts) >= 2:
                lcfg["password"] = parts[1]
                return self._ok()
            elif first == "login":
                lcfg["login"] = "local" if (len(parts) >= 2 and parts[1].lower() == "local") else True
                return self._ok()
            elif first == "logging" and len(parts) >= 2 and parts[1].lower().startswith("sync"):
                lcfg["logging_synchronous"] = True
                return self._ok()
            elif first == "exec-timeout" and len(parts) >= 2:
                lcfg["exec_timeout"] = " ".join(parts[1:3])
                return self._ok()
            elif first == "transport" and len(parts) >= 3 and parts[1].lower() == "input":
                lcfg["transport_input"] = " ".join(parts[2:])
                return self._ok()
            elif first == "no" and len(parts) >= 2:
                sub = parts[1].lower()
                if sub == "password":
                    lcfg.pop("password", None)
                    return self._ok()
                elif sub == "login":
                    lcfg["login"] = False
                    return self._ok()
                elif sub == "logging":
                    lcfg["logging_synchronous"] = False
                    return self._ok()
                elif sub == "exec-timeout":
                    lcfg.pop("exec_timeout", None)
                    return self._ok()
                elif sub == "transport":
                    lcfg.pop("transport_input", None)
                    return self._ok()
            return self._invalid_input()

        # ───────────── ROUTER OSPF CONFIG MODE ─────────────
        elif self.mode == PromptMode.CONFIG_ROUTER_OSPF:
            common = self._handle_exec_common(first, parts)
            if common is not None:
                return common
            if first == "network" and len(parts) >= 5 and parts[3].lower() == "area":
                net, wildcard, area = parts[1], parts[2], parts[4]
                try:
                    ipaddress.IPv4Address(net)
                    ipaddress.IPv4Address(wildcard)
                except ValueError:
                    return self._invalid_input()
                entry = {"network": net, "wildcard": wildcard, "area": area}
                if entry not in self.ospf_networks:
                    self.ospf_networks.append(entry)
                return self._ok()
            elif first in ("router-id", "ospf") and len(parts) > 1:
                rid = parts[-1]
                try:
                    ipaddress.IPv4Address(rid)
                except ValueError:
                    return self._invalid_input()
                self.ospf_router_id = rid
                return self._ok()
            elif first == "passive-interface" and len(parts) > 1:
                target = "default" if parts[1].lower() == "default" else (self._resolve_intf_name(" ".join(parts[1:])) or parts[1])
                if target not in self.ospf_passive_interfaces:
                    self.ospf_passive_interfaces.append(target)
                return self._ok()
            elif first == "default-information" and len(parts) >= 2 and parts[1].lower().startswith("orig"):
                self.ospf_default_originate = True
                return self._ok()
            elif first == "no" and len(parts) > 1:
                sub = parts[1].lower()
                if sub == "network" and len(parts) >= 3:
                    net = parts[2]
                    self.ospf_networks = [n for n in self.ospf_networks if n.get("network") != net]
                    return self._ok()
                elif sub == "passive-interface" and len(parts) >= 3:
                    target = "default" if parts[2].lower() == "default" else (self._resolve_intf_name(" ".join(parts[2:])) or parts[2])
                    self.ospf_passive_interfaces = [p for p in self.ospf_passive_interfaces if p != target]
                    return self._ok()
                elif sub == "default-information":
                    self.ospf_default_originate = False
                    return self._ok()
                elif sub == "router-id":
                    self.ospf_router_id = "1.1.1.1"
                    return self._ok()
            return self._invalid_input()

        # ───────────── ROUTER BGP CONFIG MODE ─────────────
        elif self.mode == PromptMode.CONFIG_ROUTER_BGP:
            common = self._handle_exec_common(first, parts)
            if common is not None:
                return common
            if first == "neighbor" and len(parts) >= 4:
                peer_ip = parts[1]
                attr = parts[2].lower()
                if attr == "remote-as":
                    try:
                        asn = int(parts[3])
                    except ValueError:
                        return self._invalid_input()
                    existing = next((n for n in self.bgp_neighbors if n["peer_ip"] == peer_ip), None)
                    if existing:
                        existing["remote_as"] = asn
                    else:
                        self.bgp_neighbors.append({"peer_ip": peer_ip, "remote_as": asn})
                    return self._ok()
                elif attr == "description":
                    existing = next((n for n in self.bgp_neighbors if n["peer_ip"] == peer_ip), None)
                    if existing:
                        existing["description"] = " ".join(parts[3:])
                        return self._ok()
                    return self._ok("% Specify remote-as or peer-group commands first")
            elif first == "neighbor" and len(parts) == 3 and parts[2].lower() == "shutdown":
                existing = next((n for n in self.bgp_neighbors if n["peer_ip"] == parts[1]), None)
                if existing:
                    existing["shutdown"] = True
                    return self._ok()
                return self._ok("% Specify remote-as or peer-group commands first")
            elif first in ("router-id", "bgp") and len(parts) > 1:
                rid = parts[-1]
                try:
                    ipaddress.IPv4Address(rid)
                except ValueError:
                    return self._invalid_input()
                self.bgp_router_id = rid
                return self._ok()
            elif first == "network" and len(parts) >= 2:
                pfx = parts[1]
                mask = parts[3] if len(parts) >= 4 and parts[2].lower() == "mask" else ""
                entry = {"prefix": pfx, "mask": mask}
                if entry not in self.bgp_networks:
                    self.bgp_networks.append(entry)
                return self._ok()
            elif first == "no" and len(parts) > 1:
                sub = parts[1].lower()
                if sub == "neighbor" and len(parts) >= 3:
                    peer_ip = parts[2]
                    if len(parts) >= 4 and parts[3].lower() == "shutdown":
                        existing = next((n for n in self.bgp_neighbors if n["peer_ip"] == peer_ip), None)
                        if existing:
                            existing["shutdown"] = False
                            return self._ok()
                    self.bgp_neighbors = [n for n in self.bgp_neighbors if n.get("peer_ip") != peer_ip]
                    return self._ok()
                elif sub == "network" and len(parts) >= 3:
                    pfx = parts[2]
                    self.bgp_networks = [
                        n for n in self.bgp_networks
                        if (n.get("prefix") if isinstance(n, dict) else n) != pfx
                    ]
                    return self._ok()
                elif sub in ("router-id", "bgp"):
                    self.bgp_router_id = "1.1.1.1"
                    return self._ok()
            return self._invalid_input()

        # ───────────── ROUTER EIGRP CONFIG MODE ─────────────
        elif self.mode == PromptMode.CONFIG_ROUTER_EIGRP:
            common = self._handle_exec_common(first, parts)
            if common is not None:
                return common
            return self._handle_eigrp_mode(first, parts)

        # ───────────── NAMED ACL CONFIG MODE ─────────────
        elif self.mode in (PromptMode.CONFIG_STD_NACL, PromptMode.CONFIG_EXT_NACL):
            common = self._handle_exec_common(first, parts)
            if common is not None:
                return common
            return self._handle_nacl_mode(cmd, first, parts)

        return self._invalid_input()

    def _execute_config_mode(self, cmd: str, first: str, parts: List[str]) -> Dict[str, Any]:
        """Handles commands in Global Configuration mode."""
        if first == "hostname":
            if len(parts) < 2:
                return self._incomplete()
            self.hostname = parts[1]
            return self._ok()

        elif first in ("int", "interface"):
            if len(parts) < 2:
                return self._incomplete()
            if parts[1].lower() == "range":
                if len(parts) < 3:
                    return self._incomplete()
                return self._enter_interface_range(" ".join(parts[2:]))
            return self._enter_interface(" ".join(parts[1:]))

        elif first == "vlan":
            if len(parts) < 2:
                return self._incomplete()
            vids = self._parse_vlan_list(parts[1])
            if not vids:
                return self._invalid_input()
            for vid in vids:
                if vid not in self.vlans:
                    self.vlans[vid] = "default" if vid == 1 else f"VLAN{vid:04d}"
            if len(vids) == 1 and parts[1].isdigit():
                self.current_vlan = vids[0]
                self.mode = PromptMode.CONFIG_VLAN
            return self._ok()

        elif first == "line":
            if len(parts) < 3:
                return self._incomplete()
            ltype = parts[1].lower()
            if ltype in ("con", "console"):
                line_key = f"con {parts[2]}"
            elif ltype == "vty":
                line_key = f"vty {' '.join(parts[2:])}"
            else:
                return self._invalid_input()
            self.lines_cfg.setdefault(line_key, {})
            self.current_line = line_key
            self.mode = PromptMode.CONFIG_LINE
            return self._ok()

        elif first == "router":
            if len(parts) < 2:
                return self._incomplete()
            proto = parts[1].lower()
            if proto == "ospf":
                if len(parts) < 3:
                    return self._incomplete()
                try:
                    pid = int(parts[2])
                    if not (1 <= pid <= 65535):
                        return self._invalid_input()
                    self.ospf_process_id = pid
                except ValueError:
                    return self._invalid_input()
                self.mode = PromptMode.CONFIG_ROUTER_OSPF
                return self._ok()
            elif proto == "bgp":
                if len(parts) < 3:
                    return self._incomplete()
                try:
                    asn = int(parts[2])
                    if not (1 <= asn <= 4294967295):
                        return self._invalid_input()
                    self.bgp_asn = asn
                except ValueError:
                    return self._invalid_input()
                self.mode = PromptMode.CONFIG_ROUTER_BGP
                return self._ok()
            elif proto == "eigrp":
                if len(parts) < 3:
                    return self._incomplete()
                try:
                    asn = int(parts[2])
                    if not (1 <= asn <= 65535):
                        return self._invalid_input()
                    self.eigrp_asn = asn
                except ValueError:
                    return self._invalid_input()
                self.mode = PromptMode.CONFIG_ROUTER_EIGRP
                return self._ok()
            return self._invalid_input()

        elif first == "ip" and len(parts) >= 2:
            sub_ip = parts[1].lower()
            if sub_ip in ("route", "ro"):
                if len(parts) < 4:
                    return self._incomplete()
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
                            return self._invalid_input()
                    else:
                        prefix, mask = target_net, "255.255.255.0"
                try:
                    ipaddress.IPv4Address(prefix)
                    ipaddress.IPv4Address(mask)
                    ipaddress.IPv4Address(next_hop)
                except ValueError:
                    return self._invalid_input()
                self.static_routes.append({"prefix": prefix, "mask": mask, "next_hop": next_hop})
                return self._ok()
            elif sub_ip == "routing":
                self.ip_routing = True
                return self._ok()
            elif sub_ip == "default-gateway":
                if len(parts) < 3:
                    return self._incomplete()
                try:
                    ipaddress.IPv4Address(parts[2])
                except ValueError:
                    return self._invalid_input()
                self.default_gateway = parts[2]
                return self._ok()
            elif sub_ip in ("domain-lookup", "domain") and (sub_ip == "domain-lookup" or (len(parts) >= 3 and parts[2].lower() == "lookup")):
                self.ip_domain_lookup = True
                return self._ok()
            elif sub_ip in ("access-list", "access-lists"):
                if len(parts) < 4:
                    return self._incomplete()
                acl_kind = parts[2].lower()
                acl_name = parts[3]
                if acl_kind in ("standard", "std"):
                    self.named_access_lists.setdefault(acl_name, {"type": "standard", "entries": []})
                    self.current_acl = acl_name
                    self.mode = PromptMode.CONFIG_STD_NACL
                    return self._ok()
                elif acl_kind in ("extended", "ext"):
                    self.named_access_lists.setdefault(acl_name, {"type": "extended", "entries": []})
                    self.current_acl = acl_name
                    self.mode = PromptMode.CONFIG_EXT_NACL
                    return self._ok()
                return self._invalid_input()
            return self._invalid_input()

        elif first in ("span", "spanning-tree"):
            return self._handle_spanning_tree_global(parts[1:], negate=False)

        elif first == "mac" and len(parts) >= 7 and parts[1].lower().startswith("addr") and parts[2].lower() == "static":
            mac_addr = parts[3]
            if parts[4].lower() == "vlan" and parts[5].isdigit():
                vid = int(parts[5])
                if len(parts) >= 8 and parts[6].lower().startswith("int"):
                    intf_name = self._resolve_intf_name(parts[7]) or parts[7]
                    entry = {"mac": mac_addr, "vlan": vid, "interface": intf_name}
                    if entry not in self.static_mac_entries:
                        self.static_mac_entries.append(entry)
                    return self._ok()
            return self._invalid_input()

        elif first == "service" and len(parts) >= 2 and parts[1].lower() == "password-encryption":
            self.service_password_encryption = True
            return self._ok()

        elif first in ("en", "enable") and len(parts) >= 3:
            sub_en = parts[1].lower()
            if sub_en == "secret":
                self.enable_secret = parts[2]
                return self._ok()
            elif sub_en == "password":
                self.enable_password = parts[2]
                return self._ok()

        elif first == "banner" and len(parts) >= 3 and parts[1].lower() == "motd":
            raw_rest = cmd.split(None, 2)[2]
            if len(raw_rest) >= 2 and raw_rest[0] == raw_rest[-1]:
                self.banner_motd = raw_rest[1:-1]
            else:
                self.banner_motd = raw_rest
            return self._ok()

        elif first == "access-list" and len(parts) >= 4:
            try:
                acl_num = int(parts[1])
            except ValueError:
                return self._invalid_input()
            rule = " ".join(parts[2:])
            self.access_lists.setdefault(acl_num, []).append(rule)
            return self._ok()

        elif first == "no":
            if len(parts) < 2:
                return self._incomplete()
            sub = parts[1].lower()
            if sub == "ip" and len(parts) >= 3:
                sub2 = parts[2].lower()
                if sub2 in ("route", "ro") and len(parts) >= 4:
                    raw_pfx = parts[3]
                    if "/" in raw_pfx:
                        try:
                            raw_pfx = str(ipaddress.IPv4Network(raw_pfx, strict=False).network_address)
                        except Exception:
                            pass
                    if len(parts) >= 6:
                        self.static_routes = [
                            r for r in self.static_routes
                            if not (r.get("prefix") == raw_pfx and r.get("mask") == parts[4] and r.get("next_hop") == parts[5])
                        ]
                    else:
                        self.static_routes = [r for r in self.static_routes if r.get("prefix") != raw_pfx]
                    return self._ok()
                elif sub2 == "routing":
                    self.ip_routing = False
                    return self._ok()
                elif sub2 == "default-gateway":
                    self.default_gateway = None
                    return self._ok()
                elif sub2 in ("domain-lookup", "domain"):
                    self.ip_domain_lookup = False
                    return self._ok()
                elif sub2 in ("access-list", "access-lists"):
                    if len(parts) < 4:
                        return self._incomplete()
                    if len(parts) >= 5 and parts[3].lower() in ("standard", "std", "extended", "ext"):
                        acl_name = parts[4]
                    else:
                        acl_name = parts[3]
                    self.named_access_lists.pop(acl_name, None)
                    if acl_name.isdigit():
                        self.access_lists.pop(int(acl_name), None)
                    return self._ok()
            elif sub in ("span", "spanning-tree"):
                return self._handle_spanning_tree_global(parts[2:], negate=True)
            elif sub == "mac" and len(parts) >= 5 and parts[2].lower().startswith("addr") and parts[3].lower() == "static":
                mac_addr = parts[4]
                self.static_mac_entries = [m for m in self.static_mac_entries if m.get("mac") != mac_addr]
                return self._ok()
            elif sub == "router" and len(parts) >= 3:
                proto = parts[2].lower()
                if proto == "ospf":
                    self.ospf_process_id = None
                    self.ospf_networks = []
                    self.ospf_passive_interfaces = []
                    self.ospf_default_originate = False
                    return self._ok()
                elif proto == "bgp":
                    self.bgp_asn = None
                    self.bgp_neighbors = []
                    self.bgp_networks = []
                    return self._ok()
                elif proto == "eigrp":
                    self.eigrp_asn = None
                    self.eigrp_networks = []
                    self.eigrp_passive_interfaces = []
                    self.eigrp_auto_summary = False
                    return self._ok()
            elif sub == "hostname":
                self.hostname = "Router"
                return self._ok()
            elif sub in ("int", "interface") and len(parts) >= 3:
                target = self._resolve_intf_name(" ".join(parts[2:]))
                if target and target in self.interfaces:
                    del self.interfaces[target]
                    return self._ok()
                return self._invalid_input()
            elif sub == "vlan" and len(parts) >= 3:
                vids = self._parse_vlan_list(parts[2])
                if not vids:
                    return self._invalid_input()
                for vid in vids:
                    if vid != 1:
                        self.vlans.pop(vid, None)
                        self.vlan_states.pop(vid, None)
                return self._ok()
            elif sub == "service" and len(parts) >= 3 and parts[2].lower() == "password-encryption":
                self.service_password_encryption = False
                return self._ok()
            elif sub in ("en", "enable") and len(parts) >= 3:
                if parts[2].lower() == "secret":
                    self.enable_secret = None
                    return self._ok()
                elif parts[2].lower() == "password":
                    self.enable_password = None
                    return self._ok()
            elif sub == "banner" and len(parts) >= 3 and parts[2].lower() == "motd":
                self.banner_motd = None
                return self._ok()
            elif sub == "access-list" and len(parts) >= 3:
                try:
                    acl_num = int(parts[2])
                except ValueError:
                    return self._invalid_input()
                self.access_lists.pop(acl_num, None)
                return self._ok()

        return self._invalid_input()

    def _execute_on_interface(self, intf: InterfaceConfig, first: str, parts: List[str]) -> Dict[str, Any]:
        """Executes an interface sub-command on the given InterfaceConfig."""
        if first == "ip" and len(parts) >= 2:
            sub_ip = parts[1].lower()
            if sub_ip.startswith("add"):
                if len(parts) < 3:
                    return self._incomplete()
                if len(parts) >= 4:
                    ip_addr, netmask = parts[2], parts[3]
                else:
                    arg = parts[2]
                    if "/" in arg:
                        try:
                            iface_obj = ipaddress.IPv4Interface(arg)
                            ip_addr = str(iface_obj.ip)
                            netmask = str(iface_obj.netmask)
                        except ValueError:
                            return self._invalid_input()
                    else:
                        ip_addr, netmask = arg, "255.255.255.0"
                try:
                    ipaddress.IPv4Address(ip_addr)
                    ipaddress.IPv4Address(netmask)
                    intf.ip_address = ip_addr
                    intf.subnet_mask = netmask
                    return self._ok()
                except ValueError:
                    return self._invalid_input()
            elif sub_ip == "access-group":
                if len(parts) < 4:
                    return self._incomplete()
                acl_ref = parts[2]
                direction = parts[3].lower()
                if direction == "in":
                    intf.access_group_in = acl_ref
                    return self._ok()
                elif direction == "out":
                    intf.access_group_out = acl_ref
                    return self._ok()
                return self._invalid_input()
            return self._invalid_input()

        elif first in ("span", "spanning-tree"):
            return self._handle_spanning_tree_interface(intf, parts[1:], negate=False)

        elif first == "no":
            if len(parts) < 2:
                return self._incomplete()
            sub = parts[1].lower()
            if sub in ("sh", "shut", "shutdown"):
                intf.status = "up"
                intf.protocol = "up"
                return self._ok(
                    f"%LINK-3-UPDOWN: Interface {intf.name}, changed state to up\n"
                    f"%LINEPROTO-5-UPDOWN: Line protocol on Interface {intf.name}, changed state to up"
                )
            elif sub == "ip" and len(parts) > 2:
                sub2 = parts[2].lower()
                if sub2.startswith("add"):
                    intf.ip_address = "unassigned"
                    intf.subnet_mask = ""
                    return self._ok()
                elif sub2 == "access-group":
                    if len(parts) >= 5 and parts[4].lower() == "in":
                        intf.access_group_in = None
                    elif len(parts) >= 5 and parts[4].lower() == "out":
                        intf.access_group_out = None
                    elif len(parts) == 4 and parts[3].lower() in ("in", "out"):
                        if parts[3].lower() == "in":
                            intf.access_group_in = None
                        else:
                            intf.access_group_out = None
                    else:
                        intf.access_group_in = None
                        intf.access_group_out = None
                    return self._ok()
            elif sub in ("desc", "description"):
                intf.description = ""
                return self._ok()
            elif sub == "duplex":
                intf.duplex = "auto"
                return self._ok()
            elif sub == "speed":
                intf.speed = "auto"
                return self._ok()
            elif sub == "bandwidth":
                intf.bandwidth = None
                return self._ok()
            elif sub in ("span", "spanning-tree"):
                return self._handle_spanning_tree_interface(intf, parts[2:], negate=True)
            elif sub in ("switchport", "sw", "switch"):
                if len(parts) == 2:
                    intf.is_switchport = False
                    intf.switchport_mode = None
                    intf.access_vlan = None
                    intf.trunk_vlans = None
                    intf.native_vlan = None
                    return self._ok()
                sub2 = parts[2].lower()
                if sub2.startswith("acc"):
                    intf.access_vlan = None
                    return self._ok()
                elif sub2.startswith("mo"):
                    intf.switchport_mode = None
                    return self._ok()
                elif sub2.startswith("tr"):
                    if len(parts) >= 4 and parts[3].lower().startswith("nat"):
                        intf.native_vlan = None
                    else:
                        intf.trunk_vlans = None
                    return self._ok()
            return self._invalid_input()

        elif first in ("shut", "shutdown"):
            was_up = intf.is_up
            intf.status = "administratively down"
            intf.protocol = "down"
            msg = f"%LINK-5-CHANGED: Interface {intf.name}, changed state to administratively down"
            if was_up:
                msg += f"\n%LINEPROTO-5-UPDOWN: Line protocol on Interface {intf.name}, changed state to down"
            return self._ok(msg)

        elif first in ("switchport", "sw", "switch"):
            return self._handle_switchport(intf, parts[1:])

        elif first in ("desc", "description"):
            if len(parts) < 2:
                return self._incomplete()
            intf.description = " ".join(parts[1:])
            return self._ok()

        elif first == "duplex" and len(parts) >= 2:
            d = parts[1].lower()
            if d in ("auto", "full", "half"):
                intf.duplex = d
                return self._ok()
            return self._invalid_input()

        elif first == "speed" and len(parts) >= 2:
            sp = parts[1].lower()
            if sp in ("auto", "10", "100", "1000", "10000"):
                intf.speed = sp
                return self._ok()
            return self._invalid_input()

        elif first in ("bw", "bandwidth") and len(parts) >= 2:
            try:
                bw = int(parts[1])
                if bw <= 0:
                    raise ValueError()
                intf.bandwidth = bw
                return self._ok()
            except ValueError:
                return self._invalid_input()

        elif first == "encapsulation" and len(parts) >= 3 and parts[1].lower() == "dot1q":
            try:
                vlan_id = int(parts[2])
                if not (1 <= vlan_id <= 4094):
                    return self._invalid_input()
                intf.dot1q_vlan = vlan_id
                if len(parts) >= 4 and parts[3].lower() == "native":
                    intf.native_vlan = vlan_id
                return self._ok()
            except ValueError:
                return self._invalid_input()

        return self._invalid_input()

    def _handle_spanning_tree_global(self, args: List[str], negate: bool = False) -> Dict[str, Any]:
        if not args:
            return self._incomplete()
        sub = args[0].lower()
        if sub == "mode":
            if negate:
                self.stp_mode = "pvst"
                return self._ok()
            if len(args) < 2:
                return self._incomplete()
            m = args[1].lower()
            if m in ("pvst", "rapid-pvst", "mst"):
                self.stp_mode = m
                return self._ok()
            return self._invalid_input()

        if sub == "vlan":
            if len(args) < 3:
                return self._incomplete()
            vids = self._parse_vlan_list(args[1])
            if not vids:
                return self._invalid_input()
            attr = args[2].lower()
            if attr == "priority":
                if negate:
                    for v in vids:
                        self.stp_vlan_priorities.pop(v, None)
                    return self._ok()
                if len(args) < 4:
                    return self._incomplete()
                try:
                    pri = int(args[3])
                except ValueError:
                    return self._invalid_input()
                if pri < 0 or pri > 61440 or pri % 4096 != 0:
                    return self._invalid_input()
                for v in vids:
                    self.stp_vlan_priorities[v] = pri
                return self._ok()
            if attr == "root":
                if negate:
                    for v in vids:
                        self.stp_vlan_root.pop(v, None)
                    return self._ok()
                if len(args) < 4:
                    return self._incomplete()
                role = args[3].lower()
                if role not in ("primary", "secondary"):
                    return self._invalid_input()
                for v in vids:
                    self.stp_vlan_root[v] = role
                return self._ok()
            return self._invalid_input()

        if sub == "portfast":
            if len(args) >= 2 and args[1].lower() == "default":
                self.stp_portfast_default = not negate
                return self._ok()
            if len(args) >= 3 and args[1].lower() == "bpduguard" and args[2].lower() == "default":
                self.stp_bpduguard_default = not negate
                return self._ok()
            if len(args) == 1 and not negate:
                return self._incomplete()
            return self._invalid_input()

        return self._invalid_input()

    def _handle_spanning_tree_interface(self, intf: InterfaceConfig, args: List[str], negate: bool = False) -> Dict[str, Any]:
        if not args:
            return self._incomplete()
        sub = args[0].lower()
        if sub == "portfast":
            if negate:
                intf.stp_portfast = None
                return self._ok()
            if len(args) >= 2 and args[1].lower() == "disable":
                intf.stp_portfast = False
                return self._ok()
            intf.stp_portfast = True
            return self._ok()
        if sub == "bpduguard":
            if negate:
                intf.stp_bpduguard = None
                return self._ok()
            if len(args) < 2:
                return self._incomplete()
            val = args[1].lower()
            if val == "enable":
                intf.stp_bpduguard = True
                return self._ok()
            if val == "disable":
                intf.stp_bpduguard = False
                return self._ok()
            return self._invalid_input()
        if sub == "cost":
            if negate:
                intf.stp_cost = None
                return self._ok()
            if len(args) < 2:
                return self._incomplete()
            try:
                cost = int(args[1])
                if not (1 <= cost <= 200000000):
                    return self._invalid_input()
                intf.stp_cost = cost
                return self._ok()
            except ValueError:
                return self._invalid_input()
        if sub == "port-priority":
            if negate:
                intf.stp_port_priority = None
                return self._ok()
            if len(args) < 2:
                return self._incomplete()
            try:
                prio = int(args[1])
                if prio < 0 or prio > 240 or prio % 16 != 0:
                    return self._invalid_input()
                intf.stp_port_priority = prio
                return self._ok()
            except ValueError:
                return self._invalid_input()
        return self._invalid_input()

    def _handle_eigrp_mode(self, first: str, parts: List[str]) -> Dict[str, Any]:
        if first == "network":
            if len(parts) < 2:
                return self._incomplete()
            net = parts[1]
            wildcard = parts[2] if len(parts) >= 3 else ""
            try:
                ipaddress.IPv4Address(net)
                if wildcard:
                    ipaddress.IPv4Address(wildcard)
            except ValueError:
                return self._invalid_input()
            entry = {"network": net, "wildcard": wildcard}
            if entry not in self.eigrp_networks:
                self.eigrp_networks.append(entry)
            return self._ok()
        elif first in ("router-id", "eigrp") and len(parts) >= 2:
            if first == "eigrp" and (len(parts) < 3 or parts[1].lower() != "router-id"):
                return self._invalid_input()
            rid = parts[-1]
            try:
                ipaddress.IPv4Address(rid)
            except ValueError:
                return self._invalid_input()
            self.eigrp_router_id = rid
            return self._ok()
        elif first == "passive-interface":
            if len(parts) < 2:
                return self._incomplete()
            target = "default" if parts[1].lower() == "default" else (self._resolve_intf_name(" ".join(parts[1:])) or parts[1])
            if target not in self.eigrp_passive_interfaces:
                self.eigrp_passive_interfaces.append(target)
            return self._ok()
        elif first == "auto-summary":
            self.eigrp_auto_summary = True
            return self._ok()
        elif first == "no":
            if len(parts) < 2:
                return self._incomplete()
            sub = parts[1].lower()
            if sub == "network" and len(parts) >= 3:
                net = parts[2]
                self.eigrp_networks = [n for n in self.eigrp_networks if n.get("network") != net]
                return self._ok()
            elif sub == "passive-interface" and len(parts) >= 3:
                target = "default" if parts[2].lower() == "default" else (self._resolve_intf_name(" ".join(parts[2:])) or parts[2])
                self.eigrp_passive_interfaces = [p for p in self.eigrp_passive_interfaces if p != target]
                return self._ok()
            elif sub == "auto-summary":
                self.eigrp_auto_summary = False
                return self._ok()
            elif sub in ("router-id", "eigrp"):
                self.eigrp_router_id = "1.1.1.1"
                return self._ok()
        return self._invalid_input()

    def _handle_nacl_mode(self, cmd: str, first: str, parts: List[str]) -> Dict[str, Any]:
        acl = self.named_access_lists.get(self.current_acl or "")
        if acl is None:
            self.mode = PromptMode.CONFIG
            return self._invalid_input()
        entries: List[Dict[str, Any]] = acl["entries"]

        if first == "no":
            if len(parts) < 2:
                return self._incomplete()
            if parts[1].isdigit():
                seq = int(parts[1])
                acl["entries"] = [e for e in entries if e["seq"] != seq]
                return self._ok()
            rule_str = " ".join(parts[1:])
            acl["entries"] = [e for e in entries if e["rule"].lower() != rule_str.lower()]
            return self._ok()

        seq: Optional[int] = None
        rule_parts = parts
        if first.isdigit():
            seq = int(first)
            if seq < 1:
                return self._invalid_input()
            if len(parts) < 2:
                return self._incomplete()
            rule_parts = parts[1:]

        action = rule_parts[0].lower()
        if action not in ("permit", "deny", "remark"):
            return self._invalid_input()
        if len(rule_parts) < 2:
            return self._incomplete()

        rule_text = " ".join(rule_parts)
        if seq is None:
            max_seq = max((e["seq"] for e in entries), default=0)
            seq = ((max_seq // 10) + 1) * 10
        acl["entries"] = [e for e in entries if e["seq"] != seq]
        acl["entries"].append({"seq": seq, "rule": rule_text})
        acl["entries"].sort(key=lambda e: e["seq"])
        return self._ok()

    def _handle_terminal(self, args: List[str]) -> Dict[str, Any]:
        if not args:
            return self._incomplete()
        sub = args[0].lower()
        if sub.startswith("len") and len(args) >= 2:
            try:
                val = int(args[1])
                if 0 <= val <= 512:
                    self.terminal_length = val
                    return self._ok()
            except ValueError:
                pass
            return self._invalid_input()
        if sub.startswith("wid") and len(args) >= 2:
            try:
                val = int(args[1])
                if 0 <= val <= 512:
                    self.terminal_width = val
                    return self._ok()
            except ValueError:
                pass
            return self._invalid_input()
        return self._invalid_input()

    def _handle_clear(self, args: List[str]) -> Dict[str, Any]:
        if not args:
            return self._incomplete()
        sub = " ".join(a.lower() for a in args)
        if (
            sub.startswith("ip route")
            or sub.startswith("ip ospf")
            or sub.startswith("ip bgp")
            or sub.startswith("ip eigrp")
            or sub.startswith("arp")
            or sub.startswith("mac")
        ):
            return self._ok()
        return self._invalid_input()

    def _handle_exit(self) -> Dict[str, Any]:
        if self.mode in (
            PromptMode.CONFIG_IF,
            PromptMode.CONFIG_IF_RANGE,
            PromptMode.CONFIG_VLAN,
            PromptMode.CONFIG_LINE,
            PromptMode.CONFIG_ROUTER_OSPF,
            PromptMode.CONFIG_ROUTER_BGP,
            PromptMode.CONFIG_ROUTER_EIGRP,
            PromptMode.CONFIG_STD_NACL,
            PromptMode.CONFIG_EXT_NACL,
        ):
            self.mode = PromptMode.CONFIG
            self.current_intf = None
            self.current_intf_range = []
            self.current_vlan = None
            self.current_line = None
            self.current_acl = None
        elif self.mode == PromptMode.CONFIG:
            self.mode = PromptMode.PRIV_EXEC
        elif self.mode == PromptMode.PRIV_EXEC:
            self.mode = PromptMode.USER_EXEC
        return self._ok()

    @staticmethod
    def _apply_pipe_filter(output: str, pipe_args: List[str]) -> Optional[str]:
        if not pipe_args:
            return None
        op = pipe_args[0].lower()
        pattern = " ".join(pipe_args[1:])
        if not pattern:
            return None
        lines = output.splitlines()
        if op in ("i", "in", "inc", "incl", "include"):
            try:
                rx = re.compile(pattern)
                return "\n".join(line for line in lines if rx.search(line))
            except re.error:
                return "\n".join(line for line in lines if pattern in line)
        elif op in ("e", "ex", "exc", "excl", "exclude"):
            try:
                rx = re.compile(pattern)
                return "\n".join(line for line in lines if not rx.search(line))
            except re.error:
                return "\n".join(line for line in lines if pattern not in line)
        elif op in ("b", "be", "beg", "begi", "begin"):
            for idx, line in enumerate(lines):
                try:
                    matched = bool(re.search(pattern, line))
                except re.error:
                    matched = pattern in line
                if matched:
                    return "\n".join(lines[idx:])
            return ""
        elif op in ("s", "se", "sec", "sect", "secti", "section"):
            sections: List[str] = []
            cur_block: List[str] = []
            for line in lines:
                if line and not line.startswith(" ") and line != "!":
                    if cur_block:
                        block_text = "\n".join(cur_block)
                        if pattern in block_text:
                            sections.append(block_text)
                        cur_block = []
                    cur_block = [line]
                elif line == "!":
                    if cur_block:
                        block_text = "\n".join(cur_block)
                        if pattern in block_text:
                            sections.append(block_text)
                        cur_block = []
                elif cur_block:
                    cur_block.append(line)
            if cur_block:
                block_text = "\n".join(cur_block)
                if pattern in block_text:
                    sections.append(block_text)
            return "\n!\n".join(sections)
        return None

    def _handle_show(self, args: List[str]) -> Dict[str, Any]:
        if not args:
            return self._ok(
                "% Incomplete command. Masalan: show ip interface brief, show running-config, show ip route, show version, show interfaces"
            )

        # Split optional pipe filter: show ... | include/exclude/begin/section <pattern>
        pipe_args: Optional[List[str]] = None
        if "|" in args:
            pipe_idx = args.index("|")
            pipe_args = args[pipe_idx + 1:]
            args = args[:pipe_idx]
            if not args or not pipe_args or len(pipe_args) < 2:
                return self._ok("% Incomplete command.")

        sub = " ".join(args).strip().lower()
        parts = [a.lower() for a in args]

        def _finish(text: str) -> Dict[str, Any]:
            if text.startswith("% Invalid input") or text.startswith("% Incomplete"):
                return self._ok(text)
            if pipe_args is not None:
                filtered = self._apply_pipe_filter(text, pipe_args)
                if filtered is None:
                    return self._ok("% Invalid input detected at '^' marker.")
                return self._ok(filtered)
            return self._ok(text)

        # Incomplete commands check
        if sub in ("ip", "cdp", "lldp", "tcp", "ipv6"):
            return self._ok("% Incomplete command.")

        # 1. show ip interface brief & show ip interface [name]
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
            return _finish(self._show_ip_interface_brief())

        if parts[0] == "ip" and len(parts) >= 2 and parts[1] in ("int", "interface", "interfaces"):
            if len(parts) == 2:
                return _finish(self._show_ip_interface())
            return _finish(self._show_ip_interface(" ".join(args[2:])))

        # 2. show ip route
        if parts[0] == "ip" and len(parts) >= 2 and parts[1] in ("ro", "route", "r"):
            if len(parts) == 2:
                return _finish(self._show_ip_route())
            elif len(parts) == 3:
                proto_filter = parts[2]
                if proto_filter in ("ospf", "o"):
                    return _finish(self._show_ip_route("ospf"))
                elif proto_filter in ("bgp", "b"):
                    return _finish(self._show_ip_route("bgp"))
                elif proto_filter in ("eigrp", "d"):
                    return _finish(self._show_ip_route("eigrp"))
                elif proto_filter in ("connected", "conn", "c"):
                    return _finish(self._show_ip_route("connected"))
                elif proto_filter in ("static", "s"):
                    return _finish(self._show_ip_route("static"))
                elif proto_filter in ("local", "l"):
                    return _finish(self._show_ip_route("local"))
                else:
                    try:
                        ipaddress.IPv4Address(args[2])
                        return _finish(self._show_ip_route_lookup(args[2]))
                    except ValueError:
                        return self._invalid_input()
            else:
                return self._invalid_input()

        # 3. show running-config: sh run, sh running, sh run int <name>
        if parts[0] in ("run", "running", "running-config", "run-config"):
            if self.mode == PromptMode.USER_EXEC:
                return self._invalid_input()
            if len(parts) == 1:
                return _finish(self.get_running_config())
            elif len(parts) >= 3 and parts[1] in ("int", "interface"):
                return _finish(self.get_running_config_interface(" ".join(args[2:])))
            elif len(parts) == 2 and parts[1] not in ("int", "interface"):
                return _finish(self.get_running_config_interface(args[1]))
            elif len(parts) == 2 and parts[1] in ("int", "interface"):
                return self._incomplete()
            else:
                return self._invalid_input()

        # 4. show startup-config: sh start
        if sub in ("start", "startup", "startup-config"):
            if self.mode == PromptMode.USER_EXEC:
                return self._invalid_input()
            return _finish(self.get_startup_config())

        # 5. show version: sh ver
        if sub in ("version", "ver"):
            return _finish(
                f"Cisco IOS Software, NetLab Virtual Router Software (NETLAB-K9), Version 15.7(3)M\n"
                f"Technical Support: http://netlab.local/support\n"
                f"Compiled 2026 by NetLab System\n"
                f"{self.hostname} uptime is 14 hours, 28 minutes\n"
                f"System image file is 'flash:c7200-adventerprisek9-mz.157-3.M.bin'"
            )

        # 6. show ip ospf ...
        if sub in (
            "ip ospf nei",
            "ip ospf neighbor",
            "ip ospf neighbor detail",
            "ip ospf neighbours",
            "ospf nei",
            "ospf neighbor",
        ):
            return _finish(self._show_ip_ospf_neighbor())
        if sub in ("ip ospf", "ip ospf interface", "ip ospf int", "ip ospf database", "ip ospf data", "ip ospf db"):
            return _finish(self._show_ip_ospf_info(sub))

        # 7. show ip bgp ...
        if sub in (
            "ip bgp sum",
            "ip bgp summary",
            "ip bgp",
            "bgp sum",
            "bgp summary",
            "bgp",
        ):
            return _finish(self._show_ip_bgp_summary())
        if sub in ("ip bgp neighbors", "ip bgp nei"):
            return _finish(self._show_ip_bgp_neighbors())

        # 7b. show ip eigrp ...
        if parts[0] == "ip" and len(parts) >= 2 and parts[1] == "eigrp":
            if len(parts) == 2:
                return self._incomplete()
            if parts[2] in ("nei", "neighbor", "neighbors"):
                return _finish(self._show_ip_eigrp_neighbors())
            if parts[2] in ("topo", "topology"):
                return _finish(self._show_ip_eigrp_topology())
            if parts[2] in ("int", "interface", "interfaces"):
                return _finish(self._show_ip_eigrp_interfaces())
            return self._invalid_input()

        # 8. show vlan
        if parts[0] in ("vlan", "vlans"):
            if sub in ("vlan", "vlans", "vlan br", "vlan brief", "vlans brief"):
                return _finish(self._show_vlan())
            if len(parts) == 3 and parts[1] == "id":
                try:
                    return _finish(self._show_vlan(filter_id=int(parts[2])))
                except ValueError:
                    return self._invalid_input()
            if len(parts) == 3 and parts[1] == "name":
                return _finish(self._show_vlan(filter_name=args[2]))
            return self._invalid_input()

        # 9. show mac address-table
        if sub in (
            "mac",
            "mac addr",
            "mac address",
            "mac address-table",
            "mac-address-table",
            "mac-addr-table",
            "mac-address",
        ):
            return _finish(self._show_mac_address_table())
        if parts[0] in ("mac", "mac-address-table") and len(parts) >= 2:
            if parts[0] == "mac" and parts[1] in ("address-table", "addr-table", "address", "addr"):
                rest = parts[2:]
            elif parts[0] == "mac-address-table":
                rest = parts[1:]
            else:
                rest = None
            if rest is not None:
                if not rest:
                    return _finish(self._show_mac_address_table())
                if rest == ["static"]:
                    return _finish(self._show_mac_address_table(entry_type="STATIC"))
                if rest == ["dynamic"]:
                    return _finish(self._show_mac_address_table(entry_type="DYNAMIC"))
                if len(rest) == 2 and rest[0] == "vlan" and rest[1].isdigit():
                    return _finish(self._show_mac_address_table(vlan_filter=int(rest[1])))
            return self._invalid_input()

        # 10. show arp
        if sub in ("arp", "ip arp"):
            return _finish(self._show_arp())

        # 11. show cdp neighbors / show lldp neighbors
        if sub in ("cdp nei", "cdp neighbor", "cdp neighbors", "cdp neighbours", "cdp neighbors detail"):
            return _finish(self._show_cdp_neighbors())

        if sub in ("lldp nei", "lldp neighbor", "lldp neighbors", "lldp neighbours", "lldp neighbors detail"):
            return _finish(self._show_lldp_neighbors())

        # 12. show ip protocols
        if sub in ("ip protocols", "ip proto", "ip protocol"):
            return _finish(self._show_ip_protocols())

        # 13. show access-lists / show spanning-tree / show history / show clock / show users
        if parts[0] in ("access-lists", "access-list") or (parts[0] == "ip" and len(parts) >= 2 and parts[1] in ("access-lists", "access-list")):
            acl_offset = 2 if parts[0] == "ip" else 1
            if len(args) == acl_offset:
                return _finish(self._show_access_lists())
            if len(args) == acl_offset + 1:
                return _finish(self._show_access_lists(filter_acl=args[acl_offset]))
            return self._invalid_input()
        if parts[0] in ("span", "spanning-tree"):
            if len(parts) == 1:
                return _finish(self._show_spanning_tree())
            if len(parts) == 2 and parts[1] in ("sum", "summary"):
                return _finish(self._show_spanning_tree_summary())
            if len(parts) == 3 and parts[1] == "vlan" and parts[2].isdigit():
                return _finish(self._show_spanning_tree(vlan_filter=int(parts[2])))
            return self._invalid_input()
        if sub in ("hist", "history"):
            return _finish("\n".join(f"  {c}" for c in self.command_history[-20:]))
        if sub == "clock":
            return _finish("*00:00:00.000 UTC Fri Nov 27 2026")
        if sub == "users":
            return _finish(
                "    Line       User       Host(s)              Idle       Location\n"
                "*  0 con 0                idle                 00:00:00"
            )

        # 14. show interfaces [status|description|trunk|switchport|brief|<name>]
        if parts[0] in ("int", "interface", "interfaces"):
            if len(parts) == 1:
                return _finish(self._show_interface_detail())
            if len(parts) == 2:
                if parts[1] in ("br", "brief"):
                    return _finish(self._show_ip_interface_brief())
                if parts[1] in ("stat", "status"):
                    return _finish(self._show_interfaces_status())
                if parts[1] in ("desc", "description"):
                    return _finish(self._show_interfaces_description())
                if parts[1] in ("tr", "trunk"):
                    return _finish(self._show_interfaces_trunk())
                if parts[1] in ("sw", "switchport"):
                    return _finish(self._show_interfaces_switchport())
            return _finish(self._show_interface_detail(" ".join(args[1:])))

        # Noto'g'ri show parametrida Cisco standarti
        return self._invalid_input()

    def _show_ip_interface_brief(self) -> str:
        lines = [
            f"{'Interface':<24} {'IP-Address':<16} {'OK?':<5} {'Method':<8} {'Status':<25} {'Protocol'}",
        ]
        for name, intf in self.interfaces.items():
            method = "unset" if intf.ip_address == "unassigned" else "manual"
            lines.append(
                f"{name:<24} {intf.ip_address:<16} {'YES':<5} {method:<8} {intf.status:<25} {intf.protocol}"
            )
        return "\n".join(lines)

    def _show_ip_interface(self, intf_name: Optional[str] = None) -> str:
        targets: List[InterfaceConfig] = []
        if intf_name:
            resolved = self._resolve_intf_name(intf_name)
            if not resolved or resolved not in self.interfaces:
                return "% Invalid input detected at '^' marker."
            targets.append(self.interfaces[resolved])
        else:
            targets = list(self.interfaces.values())

        blocks = []
        for intf in targets:
            proto_state = "up" if intf.is_up else "down"
            if intf.ip_address != "unassigned":
                plen = self._mask_to_prefixlen(intf.subnet_mask)
                addr_line = f"  Internet address is {intf.ip_address}/{plen}"
                bcast_line = "  Broadcast address is 255.255.255.255\n"
            else:
                addr_line = "  Internet protocol processing disabled"
                bcast_line = ""
            blocks.append(
                f"{intf.name} is {intf.status}, line protocol is {proto_state}\n"
                f"{addr_line}\n"
                f"{bcast_line}"
                f"  MTU is 1500 bytes\n"
                f"  Helper address is not set"
            )
        return "\n".join(blocks)

    def _show_ip_route(self, filter_proto: Optional[str] = None) -> str:
        if not self.ip_routing:
            gw = self.default_gateway or "not set"
            return f"Default gateway is {gw}\n\nHost               Gateway           Last Use    Total Uses  Interface"

        default_nh = next(
            (s["next_hop"] for s in self.static_routes if s["prefix"] == "0.0.0.0" and self._mask_to_prefixlen(s["mask"], 0) == 0),
            None,
        )
        gw_line = (
            f"Gateway of last resort is {default_nh} to network 0.0.0.0"
            if default_nh
            else "Gateway of last resort is not set"
        )
        codes = [
            "Codes: L - local, C - connected, S - static, R - RIP, M - mobile, B - BGP",
            "       D - EIGRP, EX - EIGRP external, O - OSPF, IA - OSPF inter area",
            "       N1 - OSPF NSSA external type 1, N2 - OSPF NSSA external type 2",
            "       E1 - OSPF external type 1, E2 - OSPF external type 2",
            "       i - IS-IS, su - IS-IS summary, L1 - IS-IS level-1, L2 - IS-IS level-2",
            "       ia - IS-IS inter area, * - candidate default, U - per-user static route",
            "       o - ODR, P - periodic downloaded static route, H - NHRP, l - LISP",
            "       a - application route",
            "       + - replicated route, % - next hop override, p - overrides from PfR",
            gw_line,
            "",
        ]
        routes: List[str] = []

        # Connected & Local routes — real IOS uses 8-space indent after code letter
        for name, intf in self.interfaces.items():
            if intf.ip_address != "unassigned" and intf.is_up:
                mask = intf.subnet_mask or "255.255.255.0"
                try:
                    iface_obj = ipaddress.IPv4Interface(f"{intf.ip_address}/{mask}")
                    net_cidr = str(iface_obj.network)
                    plen = iface_obj.network.prefixlen
                except Exception:
                    net_cidr = f"{intf.ip_address}/24"
                    plen = 24

                if not filter_proto or filter_proto in ("connected", "conn", "c"):
                    routes.append(f"C        {net_cidr} is directly connected, {name}")
                if (not filter_proto or filter_proto in ("local", "l")) and plen < 32:
                    routes.append(f"L        {intf.ip_address}/32 is directly connected, {name}")

        # Static routes
        if not filter_proto or filter_proto in ("static", "s"):
            for s in self.static_routes:
                plen = self._mask_to_prefixlen(s["mask"], 0 if s["prefix"] == "0.0.0.0" else 24)
                if s["prefix"] == "0.0.0.0" and plen == 0:
                    routes.append(f"S*       0.0.0.0/0 [1/0] via {s['next_hop']}")
                else:
                    routes.append(f"S        {s['prefix']}/{plen} [1/0] via {s['next_hop']}")

        # OSPF routes simulation — dynamic via first up interface
        if not filter_proto or filter_proto in ("ospf", "o"):
            if self.ospf_networks:
                ospf_via_intf = "GigabitEthernet0/0"
                ospf_via_ip = "192.168.1.2"
                for n, i in self.interfaces.items():
                    if i.is_up and i.ip_address != "unassigned" and not n.lower().startswith("lo"):
                        ospf_via_intf = n
                        try:
                            iobj = ipaddress.IPv4Interface(f"{i.ip_address}/{i.subnet_mask or '255.255.255.0'}")
                            other = next((str(h) for h in iobj.network.hosts() if str(h) != i.ip_address), "192.168.1.2")
                            ospf_via_ip = other
                        except Exception:
                            pass
                        break
                routes.append(f"O        10.200.1.0/24 [110/2] via {ospf_via_ip}, 00:04:12, {ospf_via_intf}")

        # EIGRP routes simulation
        if not filter_proto or filter_proto in ("eigrp", "d"):
            if self.eigrp_asn and self.eigrp_networks:
                eigrp_via_intf = "GigabitEthernet0/0"
                eigrp_via_ip = "192.168.1.2"
                for n, i in self.interfaces.items():
                    if i.is_up and i.ip_address != "unassigned" and not n.lower().startswith("lo"):
                        eigrp_via_intf = n
                        try:
                            iobj = ipaddress.IPv4Interface(f"{i.ip_address}/{i.subnet_mask or '255.255.255.0'}")
                            other = next((str(h) for h in iobj.network.hosts() if str(h) != i.ip_address), "192.168.1.2")
                            eigrp_via_ip = other
                        except Exception:
                            pass
                        break
                routes.append(f"D        10.210.1.0/24 [90/28416] via {eigrp_via_ip}, 00:03:45, {eigrp_via_intf}")

        # BGP routes simulation
        if not filter_proto or filter_proto in ("bgp", "b"):
            if self.bgp_neighbors:
                bgp_peer = self.bgp_neighbors[0]["peer_ip"]
                routes.append(f"B        192.168.100.0/24 [20/0] via {bgp_peer}, 00:02:15")

        if filter_proto and not routes:
            return "\n".join(codes + [f"% No matching routes found for protocol '{filter_proto}'"])

        return "\n".join(codes + routes)

    def _show_ip_route_lookup(self, ip_str: str) -> str:
        target = ipaddress.IPv4Address(ip_str)
        candidates: List[Tuple[int, str, str, str]] = []
        for name, intf in self.interfaces.items():
            if intf.ip_address != "unassigned" and intf.is_up:
                try:
                    iface_obj = ipaddress.IPv4Interface(f"{intf.ip_address}/{intf.subnet_mask or '255.255.255.0'}")
                    if target in iface_obj.network:
                        candidates.append((iface_obj.network.prefixlen, str(iface_obj.network), "connected", f"directly connected, via {name}"))
                except Exception:
                    pass
        for s in self.static_routes:
            try:
                plen = self._mask_to_prefixlen(s["mask"], 0 if s["prefix"] == "0.0.0.0" else 24)
                net = ipaddress.IPv4Network(f"{s['prefix']}/{plen}", strict=False)
                if target in net:
                    candidates.append((net.prefixlen, str(net), "static", f"Known via \"static\", distance 1, metric 0\n  * {s['next_hop']}"))
            except Exception:
                pass
        if not candidates:
            return "% Network not in table"
        candidates.sort(key=lambda c: c[0], reverse=True)
        _, cidr, proto, detail = candidates[0]
        if proto == "connected":
            return f"Routing entry for {cidr}\n  Known via \"connected\", distance 0, metric 0 (connected, via interface)\n  Routing Descriptor Blocks:\n  * {detail}"
        return f"Routing entry for {cidr}\n  {detail}"

    def _show_ip_ospf_neighbor(self) -> str:
        if not self.ospf_networks and not self.ospf_process_id:
            return "% OSPF not enabled"
        lines = [
            f"{'Neighbor ID':<16} {'Pri':<5} {'State':<18} {'Dead Time':<12} {'Address':<16} {'Interface'}",
            f"{'2.2.2.2':<16} {'1':<5} {'FULL/BDR':<18} {'00:00:36':<12} {'192.168.1.2':<16} {'GigabitEthernet0/0'}",
        ]
        return "\n".join(lines)

    def _show_ip_ospf_info(self, sub: str) -> str:
        if not self.ospf_process_id:
            return "% OSPF not enabled"
        if "database" in sub or "data" in sub or "db" in sub:
            lines = [
                f"            OSPF Router with ID ({self.ospf_router_id}) (Process ID {self.ospf_process_id})",
                "",
                "                Router Link States (Area 0)",
                "",
                "Link ID         ADV Router      Age         Seq#       Checksum Link count",
                f"{self.ospf_router_id:<15} {self.ospf_router_id:<15} 120         0x80000001 0x004a1b  {max(1, len(self.ospf_networks))}",
            ]
            if self.ospf_networks:
                lines.append(f"{'2.2.2.2':<15} {'2.2.2.2':<15} 118         0x80000002 0x007c24  2")
                lines.extend([
                    "",
                    "                Net Link States (Area 0)",
                    "",
                    "Link ID         ADV Router      Age         Seq#       Checksum",
                    f"{self.ospf_networks[0]['network']:<15} {self.ospf_router_id:<15} 115         0x80000001 0x003e12",
                ])
            return "\n".join(lines)
        if "interface" in sub or "int" in sub:
            lines = []
            for name, intf in self.interfaces.items():
                if intf.ip_address != "unassigned" and intf.is_up:
                    plen = self._mask_to_prefixlen(intf.subnet_mask)
                    lines.append(
                        f"{name} is {intf.status}, line protocol is {intf.protocol}\n"
                        f"  Internet Address {intf.ip_address}/{plen}, Area 0\n"
                        f"  Process ID {self.ospf_process_id}, Router ID {self.ospf_router_id}, Network Type BROADCAST, Cost: 1"
                    )
            return "\n".join(lines) if lines else "% No OSPF active interfaces"
        return (
            f" Routing Process \"ospf {self.ospf_process_id}\" with ID {self.ospf_router_id}\n"
            f" Number of areas in this router is 1. 1 normal 0 stub 0 nssa\n"
            f" Reference bandwidth unit is 100 mbps"
        )

    def _show_ip_bgp_summary(self) -> str:
        if not self.bgp_asn:
            return "% BGP not active"
        lines = [
            f"BGP router identifier {self.bgp_router_id}, local AS number {self.bgp_asn}",
            "BGP table version is 1, main routing table version 1",
            "",
            f"{'Neighbor':<16} {'V':<4} {'AS':<8} {'MsgRcvd':<8} {'MsgSent':<8} {'TblVer':<8} {'InQ':<5} {'OutQ':<5} {'Up/Down':<10} {'State/PfxRcd'}",
        ]
        for nbr in self.bgp_neighbors:
            state = "Idle (Admin)" if nbr.get("shutdown") else "1"
            lines.append(
                f"{nbr['peer_ip']:<16} {'4':<4} {nbr['remote_as']:<8} {'12':<8} {'12':<8} {'1':<8} {'0':<5} {'0':<5} {'00:05:22':<10} {state}"
            )
        return "\n".join(lines)

    def _show_ip_bgp_neighbors(self) -> str:
        if not self.bgp_asn:
            return "% BGP not active"
        if not self.bgp_neighbors:
            return "% No BGP neighbors configured"
        blocks = []
        for nbr in self.bgp_neighbors:
            state = "Idle (admin)" if nbr.get("shutdown") else "Established, up for 00:05:22"
            desc = f" Description: {nbr['description']}\n" if nbr.get("description") else ""
            blocks.append(
                f"BGP neighbor is {nbr['peer_ip']},  remote AS {nbr['remote_as']}, external link\n"
                f"{desc}"
                f"  BGP version 4, remote router ID {nbr['peer_ip']}\n"
                f"  BGP state = {state}"
            )
        return "\n".join(blocks)

    def _show_ip_eigrp_neighbors(self) -> str:
        if not self.eigrp_asn:
            return "% EIGRP not active"
        lines = [
            f"EIGRP-IPv4 Neighbors for AS({self.eigrp_asn})",
            f"{'H':<4} {'Address':<16} {'Interface':<20} {'Hold':<6} {'Uptime':<10} {'SRTT':<6} {'RTO':<6} {'Q':<4} {'Seq'}",
            f"{'0':<4} {'192.168.1.2':<16} {'Gi0/0':<20} {'12':<6} {'00:03:45':<10} {'12':<6} {'200':<6} {'0':<4} {'14'}",
        ]
        return "\n".join(lines)

    def _show_ip_eigrp_topology(self) -> str:
        if not self.eigrp_asn:
            return "% EIGRP not active"
        lines = [
            f"EIGRP-IPv4 Topology Table for AS({self.eigrp_asn})/ID({self.eigrp_router_id})",
            "Codes: P - Passive, A - Active, U - Update, Q - Query, R - Reply,",
            "       r - reply Status, s - sia Status",
            "",
        ]
        for net in self.eigrp_networks:
            lines.append(f"P {net['network']}/24, 1 successors, FD is 28160")
            lines.append("        via Connected, GigabitEthernet0/0")
        lines.append("P 10.210.1.0/24, 1 successors, FD is 28416")
        lines.append("        via 192.168.1.2 (28416/28160), GigabitEthernet0/0")
        return "\n".join(lines)

    def _show_ip_eigrp_interfaces(self) -> str:
        if not self.eigrp_asn:
            return "% EIGRP not active"
        lines = [
            f"EIGRP-IPv4 Interfaces for AS({self.eigrp_asn})",
            f"{'Interface':<22} {'Peers':<7} {'Xmit Queue':<12} {'Mean SRTT':<11} {'Pacing Time'}",
        ]
        for name, intf in self.interfaces.items():
            if intf.is_up and intf.ip_address != "unassigned" and not name.lower().startswith("lo"):
                lines.append(f"{self._short_intf_name(name):<22} {'1':<7} {'0/0':<12} {'12':<11} {'0/1'}")
        return "\n".join(lines)

    def _show_ip_protocols(self) -> str:
        if not (self.ospf_process_id or self.bgp_asn or self.eigrp_asn):
            return ""
        blocks: List[str] = []
        if self.ospf_process_id:
            lines = [
                "*** IP Routing is NSF aware ***",
                "",
                f"Routing Protocol is \"ospf {self.ospf_process_id}\"",
                "  Outgoing update filter list for all interfaces is not set",
                "  Incoming update filter list for all interfaces is not set",
                f"  Router ID {self.ospf_router_id}",
                "  Number of areas in this router is 1. 1 normal 0 stub 0 nssa",
                "  Maximum path: 4",
                "  Routing for Networks:",
            ]
            for net in self.ospf_networks:
                lines.append(f"    {net['network']} {net['wildcard']} area {net['area']}")
            if self.ospf_passive_interfaces:
                lines.append("  Passive Interface(s):")
                for p in self.ospf_passive_interfaces:
                    lines.append(f"    {p}")
            lines.extend([
                "  Routing Information Sources:",
                "    Gateway         Distance      Last Update",
                f"    {self.ospf_router_id:<16}     110      00:04:12",
                "  Distance: (default is 110)",
            ])
            blocks.append("\n".join(lines))

        if self.eigrp_asn:
            lines = [
                f"Routing Protocol is \"eigrp {self.eigrp_asn}\"",
                "  Outgoing update filter list for all interfaces is not set",
                "  Incoming update filter list for all interfaces is not set",
                "  Default networks flagged in outgoing updates",
                "  Default networks accepted from incoming updates",
                "  EIGRP-IPv4 Protocol for AS({0})".format(self.eigrp_asn),
                f"    Metric weight K1=1, K2=0, K3=1, K4=0, K5=0",
                f"    Router-ID: {self.eigrp_router_id}",
                f"  Automatic Summarization: {'enabled' if self.eigrp_auto_summary else 'disabled'}",
                "  Maximum path: 4",
                "  Routing for Networks:",
            ]
            for net in self.eigrp_networks:
                wc = f" {net['wildcard']}" if net.get("wildcard") else ""
                lines.append(f"    {net['network']}{wc}")
            if self.eigrp_passive_interfaces:
                lines.append("  Passive Interface(s):")
                for p in self.eigrp_passive_interfaces:
                    lines.append(f"    {p}")
            lines.append("  Distance: internal 90 external 170")
            blocks.append("\n".join(lines))

        if self.bgp_asn:
            lines = [
                f"Routing Protocol is \"bgp {self.bgp_asn}\"",
                "  Outgoing update filter list for all interfaces is not set",
                "  Incoming update filter list for all interfaces is not set",
                f"  IGP synchronization is disabled",
                "  Automatic route summarization is disabled",
                f"  Neighbor(s):",
                f"    {'Address':<16} {'FiltIn':<8} {'FiltOut':<8} {'DistIn':<8} {'DistOut':<8} {'Weight'}",
            ]
            for nbr in self.bgp_neighbors:
                lines.append(f"    {nbr['peer_ip']:<16} {'':<8} {'':<8} {'':<8} {'':<8} {'0'}")
            lines.append("  Maximum path: 1")
            lines.append("  Distance: external 20 internal 200 local 200")
            blocks.append("\n".join(lines))

        return "\n\n".join(blocks)

    def _show_vlan(self, filter_id: Optional[int] = None, filter_name: Optional[str] = None) -> str:
        lines = [
            f"{'VLAN':<5} {'Name':<32} {'Status':<9} {'Ports'}",
            f"{'----':<5} {'--------------------------------':<32} {'---------':<9} {'-------------------------------'}",
        ]
        vlan_ports: Dict[int, List[str]] = {vid: [] for vid in self.vlans}
        vlan_ports.setdefault(1, [])
        for name, intf in self.interfaces.items():
            if name.lower().startswith(("lo", "vlan")):
                continue
            if intf.switchport_mode == "trunk":
                continue
            v = intf.access_vlan or intf.dot1q_vlan or 1
            vlan_ports.setdefault(v, [])
            vlan_ports[v].append(self._short_intf_name(name))

        matched = False
        for v in sorted(vlan_ports.keys()):
            vlan_name = self.vlans.get(v, "default" if v == 1 else f"VLAN{v:04d}")
            if filter_id is not None and v != filter_id:
                continue
            if filter_name is not None and vlan_name.lower() != filter_name.lower():
                continue
            matched = True
            ports_str = ", ".join(vlan_ports[v]) if vlan_ports[v] else ""
            st = self.vlan_states.get(v, "active")
            lines.append(f"{v:<5} {vlan_name:<32} {st:<9} {ports_str}")

        if (filter_id is not None or filter_name is not None) and not matched:
            return f"VLAN {filter_id or filter_name} not found in current VLAN database"
        return "\n".join(lines)

    def _show_mac_address_table(
        self,
        vlan_filter: Optional[int] = None,
        entry_type: Optional[str] = None,
    ) -> str:
        lines = [
            "          Mac Address Table",
            "-------------------------------------------",
            "",
            f"{'Vlan':<7} {'Mac Address':<17} {'Type':<11} {'Ports'}",
            f"{'----':<7} {'-----------':<17} {'--------':<11} {'-----'}",
        ]
        count = 0
        if entry_type in (None, "STATIC"):
            for entry in self.static_mac_entries:
                vid = int(entry["vlan"])
                if vlan_filter is not None and vid != vlan_filter:
                    continue
                short = self._short_intf_name(str(entry["interface"]))
                lines.append(f"{vid:<7} {entry['mac']:<17} {'STATIC':<11} {short}")
                count += 1
        if entry_type in (None, "DYNAMIC"):
            idx = 1
            for name, intf in self.interfaces.items():
                if intf.status == "up" and not name.lower().startswith("lo"):
                    vlan_id = intf.access_vlan or intf.dot1q_vlan or 1
                    if vlan_filter is None or vlan_id == vlan_filter:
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
        up_intfs: List[Tuple[str, InterfaceConfig]] = []
        for name, intf in self.interfaces.items():
            if intf.ip_address != "unassigned" and intf.status == "up":
                up_intfs.append((name, intf))
                mac = f"5254.0012.{idx:02d}01"
                lines.append(
                    f"{'Internet':<10} {intf.ip_address:<16} {'-':<11} {mac:<17} {'ARPA':<7} {name}"
                )
                idx += 1

        for s in self.static_routes:
            nh = s.get("next_hop")
            if nh:
                out_if = "GigabitEthernet0/0"
                try:
                    nh_ip = ipaddress.IPv4Address(nh)
                    for name, intf in up_intfs:
                        net = ipaddress.IPv4Interface(f"{intf.ip_address}/{intf.subnet_mask or '255.255.255.0'}").network
                        if nh_ip in net:
                            out_if = name
                            break
                except Exception:
                    pass
                mac = f"5254.0012.{idx:02d}fe"
                lines.append(
                    f"{'Internet':<10} {nh:<16} {'5':<11} {mac:<17} {'ARPA':<7} {out_if}"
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
            if intf.ip_address != "unassigned":
                plen = self._mask_to_prefixlen(intf.subnet_mask)
                ip_str = f"  Internet address is {intf.ip_address}/{plen}"
            else:
                ip_str = "  Internet protocol processing disabled"
            desc_line = f"  Description: {intf.description}\n" if intf.description else ""
            lname = intf.name.lower()
            rate_bps = 1000 if intf.is_up else 0
            rate_pps = 2 if intf.is_up else 0

            if lname.startswith("loopback"):
                hw_line = "  Hardware is Loopback"
                mtu_bw = f"  MTU 1514 bytes, BW {intf.bandwidth or 8000000} Kbit/sec, DLY 5000 usec,"
                encap_line = "  Encapsulation LOOPBACK, loopback not set"
                media_lines = "  Keepalive set (10 sec)\n"
            elif lname.startswith("vlan"):
                hw_line = f"  Hardware is EtherSVI, address is {mac} (bia {mac})"
                mtu_bw = f"  MTU 1500 bytes, BW {intf.bandwidth or 1000000} Kbit/sec, DLY 10 usec,"
                encap_line = "  Encapsulation ARPA, loopback not set"
                media_lines = ""
            elif lname.startswith("serial"):
                hw_line = "  Hardware is PowerQUICC Serial"
                mtu_bw = f"  MTU 1500 bytes, BW {intf.bandwidth or 1544} Kbit/sec, DLY 20000 usec,"
                encap_line = "  Encapsulation HDLC, loopback not set"
                media_lines = "  Keepalive set (10 sec)\n"
            else:
                is_fe = lname.startswith("fastethernet")
                hw_name = "Fast Ethernet" if is_fe else "GigabitEthernet"
                default_bw = 100000 if is_fe else 1000000
                default_dly = 100 if is_fe else 10
                default_spd = "100Mb/s" if is_fe else "1000Mb/s"
                media = "100BaseTX" if is_fe else "RJ45"
                duplex_str = {
                    "full": "Full-duplex",
                    "half": "Half-duplex",
                    "auto": "Full-duplex" if intf.is_up else "Auto-duplex",
                }.get(intf.duplex, "Full-duplex")
                speed_str = default_spd if intf.speed == "auto" else f"{intf.speed}Mb/s"
                hw_line = f"  Hardware is {hw_name}, address is {mac} (bia {mac})"
                mtu_bw = f"  MTU 1500 bytes, BW {intf.bandwidth or default_bw} Kbit/sec, DLY {default_dly} usec,"
                if intf.dot1q_vlan and not intf.is_switchport:
                    encap_line = f"  Encapsulation 802.1Q Virtual LAN, Vlan ID  {intf.dot1q_vlan}."
                else:
                    encap_line = "  Encapsulation ARPA, loopback not set"
                media_lines = (
                    f"  Keepalive set (10 sec)\n"
                    f"  {duplex_str}, {speed_str}, media type is {media}\n"
                )

            block = (
                f"{intf.name} is {line_status}, line protocol is {proto_state}\n"
                f"{hw_line}\n"
                f"{desc_line}"
                f"{ip_str}\n"
                f"{mtu_bw}\n"
                f"     reliability 255/255, txload 1/255, rxload 1/255\n"
                f"{encap_line}\n"
                f"{media_lines}"
                f"  5 minute input rate {rate_bps} bits/sec, {rate_pps} packets/sec\n"
                f"  5 minute output rate {rate_bps} bits/sec, {rate_pps} packets/sec\n"
                f"     152 packets input, 12160 bytes, 0 no buffer\n"
                f"     Received 0 broadcasts (0 IP multicasts)\n"
                f"     0 runts, 0 giants, 0 throttles\n"
                f"     150 packets output, 12000 bytes, 0 underruns\n"
                f"     0 output errors, 0 collisions, 1 interface resets"
            )
            blocks.append(block)
        return "\n".join(blocks)

    def _show_interfaces_status(self) -> str:
        lines = [f"{'Port':<12} {'Name':<20} {'Status':<13} {'Vlan':<11} {'Duplex':<8} {'Speed':<8} {'Type'}"]
        for name, intf in self.interfaces.items():
            if name.lower().startswith("lo"):
                continue
            short = self._short_intf_name(name)
            st = "connected" if intf.is_up else ("disabled" if "admin" in intf.status else "notconnect")
            vlan = "trunk" if intf.switchport_mode == "trunk" else ("routed" if not intf.is_switchport and intf.ip_address != "unassigned" else str(intf.access_vlan or intf.dot1q_vlan or 1))
            dup = "a-full" if intf.duplex == "auto" else intf.duplex
            spd = "a-1000" if intf.speed == "auto" else intf.speed
            lines.append(f"{short:<12} {intf.description[:19]:<20} {st:<13} {vlan:<11} {dup:<8} {spd:<8} {'10/100/1000BaseTX'}")
        return "\n".join(lines)

    def _show_interfaces_description(self) -> str:
        lines = [f"{'Interface':<26} {'Status':<16} {'Protocol':<11} {'Description'}"]
        for name, intf in self.interfaces.items():
            st = "admin down" if "admin" in intf.status else intf.status
            lines.append(f"{name:<26} {st:<16} {intf.protocol:<11} {intf.description}")
        return "\n".join(lines)

    def _show_interfaces_trunk(self) -> str:
        trunks = [(n, i) for n, i in self.interfaces.items() if i.switchport_mode == "trunk"]
        if not trunks:
            return ""
        lines = [
            f"{'Port':<14} {'Mode':<14} {'Encapsulation':<16} {'Status':<14} {'Native vlan'}",
        ]
        for name, intf in trunks:
            short = self._short_intf_name(name)
            lines.append(f"{short:<14} {'on':<14} {'802.1q':<16} {'trunking':<14} {intf.native_vlan or 1}")
        lines.append("")
        lines.append(f"{'Port':<14} {'Vlans allowed on trunk'}")
        for name, intf in trunks:
            short = self._short_intf_name(name)
            lines.append(f"{short:<14} {intf.trunk_vlans or '1-4094'}")
        return "\n".join(lines)

    def _show_interfaces_switchport(self) -> str:
        blocks = []
        for name, intf in self.interfaces.items():
            if not (intf.is_switchport or intf.switchport_mode):
                continue
            mode = intf.switchport_mode or "dynamic auto"
            blocks.append(
                f"Name: {self._short_intf_name(name)}\n"
                f"Switchport: Enabled\n"
                f"Administrative Mode: {mode}\n"
                f"Operational Mode: {mode}\n"
                f"Access Mode VLAN: {intf.access_vlan or 1} ({self.vlans.get(intf.access_vlan or 1, 'default')})\n"
                f"Trunking Native Mode VLAN: {intf.native_vlan or 1}\n"
                f"Trunking VLANs Enabled: {intf.trunk_vlans or 'ALL'}"
            )
        return "\n\n".join(blocks) if blocks else "% No switchport interfaces configured"

    def _show_access_lists(self, filter_acl: Optional[str] = None) -> str:
        if not self.access_lists and not self.named_access_lists:
            return ""
        lines = []
        for num in sorted(self.access_lists.keys()):
            if filter_acl is not None and str(num) != filter_acl:
                continue
            kind = "Standard" if num < 100 else "Extended"
            lines.append(f"{kind} IP access list {num}")
            for idx, rule in enumerate(self.access_lists[num], start=1):
                lines.append(f"    {idx * 10} {rule}")
        for name, acl in self.named_access_lists.items():
            if filter_acl is not None and name != filter_acl:
                continue
            kind = "Standard" if acl.get("type") == "standard" else "Extended"
            lines.append(f"{kind} IP access list {name}")
            for entry in acl.get("entries", []):
                lines.append(f"    {entry['seq']} {entry['rule']}")
        return "\n".join(lines)

    def _show_spanning_tree(self, vlan_filter: Optional[int] = None) -> str:
        proto_map = {"pvst": "ieee", "rapid-pvst": "rstp", "mst": "mstp"}
        proto_name = proto_map.get(self.stp_mode, "ieee")
        vids = [vlan_filter] if vlan_filter is not None else sorted(self.vlans.keys())
        if vlan_filter is not None and vlan_filter not in self.vlans:
            return f"Spanning tree instance(s) for vlan {vlan_filter} does not exist."
        blocks = []
        for vid in vids:
            if vid in self.stp_vlan_priorities:
                base_pri = self.stp_vlan_priorities[vid]
            elif self.stp_vlan_root.get(vid) == "primary":
                base_pri = 24576
            elif self.stp_vlan_root.get(vid) == "secondary":
                base_pri = 28672
            else:
                base_pri = 32768
            eff_pri = base_pri + vid
            lines = [
                f"VLAN{vid:04d}",
                f"  Spanning tree enabled protocol {proto_name}",
                f"  Root ID    Priority    {eff_pri}",
                "             Address     5254.0012.0001",
                "             This bridge is the root",
                "",
                f"{'Interface':<18} {'Role':<6} {'Sts':<5} {'Cost':<10} {'Prio.Nbr':<9} {'Type'}",
                f"{'-------------------':<18} {'----':<6} {'---':<5} {'---------':<10} {'--------':<9} {'--------------------------------'}",
            ]
            for idx, (name, intf) in enumerate(self.interfaces.items(), start=1):
                if intf.is_up and not name.lower().startswith(("lo", "vlan")):
                    short = self._short_intf_name(name)
                    cost = str(intf.stp_cost or 4)
                    prio_nbr = f"{intf.stp_port_priority if intf.stp_port_priority is not None else 128}.{idx}"
                    is_edge = intf.stp_portfast is True or (
                        intf.stp_portfast is None and self.stp_portfast_default and intf.switchport_mode != "trunk"
                    )
                    ptype = "P2p Edge" if is_edge else "P2p"
                    lines.append(f"{short:<18} {'Desg':<6} {'FWD':<5} {cost:<10} {prio_nbr:<9} {ptype}")
            blocks.append("\n".join(lines))
        return "\n\n".join(blocks)

    def _show_spanning_tree_summary(self) -> str:
        mode_str = self.stp_mode
        return (
            f"Switch is in {mode_str} mode\n"
            f"Root bridge for: {', '.join(f'VLAN{v:04d}' for v in sorted(self.vlans.keys()))}\n"
            f"PortFast Default               is {'enabled' if self.stp_portfast_default else 'disabled'}\n"
            f"PortFast BPDU Guard Default    is {'enabled' if self.stp_bpduguard_default else 'disabled'}"
        )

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
        body_start = 2 if len(lines) > 2 and lines[1] == "" and lines[2].startswith("Current configuration") else 1
        return "\n".join(["Using 1420 out of 262136 bytes"] + lines[body_start:])

    def _format_interface_config_lines(self, name: str, intf: InterfaceConfig) -> List[str]:
        lines = [f"interface {name}"]
        if intf.description:
            lines.append(f" description {intf.description}")
        if intf.dot1q_vlan and not intf.is_switchport:
            native_suffix = " native" if intf.native_vlan == intf.dot1q_vlan else ""
            lines.append(f" encapsulation dot1Q {intf.dot1q_vlan}{native_suffix}")
        if intf.is_switchport or intf.switchport_mode:
            if intf.switchport_mode:
                lines.append(f" switchport mode {intf.switchport_mode}")
            else:
                lines.append(" switchport")
            if intf.access_vlan:
                lines.append(f" switchport access vlan {intf.access_vlan}")
            if intf.native_vlan and intf.switchport_mode == "trunk":
                lines.append(f" switchport trunk native vlan {intf.native_vlan}")
            if intf.trunk_vlans:
                lines.append(f" switchport trunk allowed vlan {intf.trunk_vlans}")
        if intf.ip_address != "unassigned":
            lines.append(f" ip address {intf.ip_address} {intf.subnet_mask or '255.255.255.0'}")
        elif not (intf.is_switchport or intf.switchport_mode):
            lines.append(" no ip address")
        if intf.access_group_in:
            lines.append(f" ip access-group {intf.access_group_in} in")
        if intf.access_group_out:
            lines.append(f" ip access-group {intf.access_group_out} out")
        if intf.stp_portfast is True:
            lines.append(" spanning-tree portfast")
        elif intf.stp_portfast is False:
            lines.append(" spanning-tree portfast disable")
        if intf.stp_bpduguard is True:
            lines.append(" spanning-tree bpduguard enable")
        elif intf.stp_bpduguard is False:
            lines.append(" spanning-tree bpduguard disable")
        if intf.stp_cost is not None:
            lines.append(f" spanning-tree cost {intf.stp_cost}")
        if intf.stp_port_priority is not None:
            lines.append(f" spanning-tree port-priority {intf.stp_port_priority}")
        if intf.duplex != "auto":
            lines.append(f" duplex {intf.duplex}")
        if intf.speed != "auto":
            lines.append(f" speed {intf.speed}")
        if intf.bandwidth is not None:
            lines.append(f" bandwidth {intf.bandwidth}")
        if intf.status == "up":
            if not name.lower().startswith("loopback"):
                lines.append(" no shutdown")
        else:
            lines.append(" shutdown")
        return lines

    def get_running_config_interface(self, intf_name: str) -> str:
        """Cisco IOS running-config interface qismini qaytaradi."""
        resolved = self._resolve_intf_name(intf_name)
        if not resolved or resolved not in self.interfaces:
            return "% Invalid input detected at '^' marker."
        intf = self.interfaces[resolved]
        body_lines = ["!"] + self._format_interface_config_lines(intf.name, intf) + ["!", "end"]
        body_text = "\n".join(body_lines)
        return "\n".join([
            "Building configuration...",
            "",
            f"Current configuration : {len(body_text)} bytes",
            body_text,
        ])

    def _handle_ping(self, args: List[str]) -> Dict[str, Any]:
        if not args:
            return self._incomplete()
        target = args[0]
        repeat = 5
        size = 100
        i = 1
        while i < len(args):
            opt = args[i].lower()
            if opt == "repeat" and i + 1 < len(args):
                try:
                    repeat = int(args[i + 1])
                    if not (1 <= repeat <= 100):
                        return self._invalid_input()
                except ValueError:
                    return self._invalid_input()
                i += 2
            elif opt == "size" and i + 1 < len(args):
                try:
                    size = int(args[i + 1])
                    if not (36 <= size <= 18024):
                        return self._invalid_input()
                except ValueError:
                    return self._invalid_input()
                i += 2
            elif opt == "source" and i + 1 < len(args):
                i += 2
            else:
                return self._invalid_input()

        # If target explicitly matches a local interface that is administratively down, fail ping
        down_match = any(
            intf.ip_address == target and not intf.is_up
            for intf in self.interfaces.values()
        )
        if down_match:
            dots = "." * repeat
            out = (
                f"Type escape sequence to abort.\n"
                f"Sending {repeat}, {size}-byte ICMP Echos to {target}, timeout is 2 seconds:\n"
                f"{dots}\n"
                f"Success rate is 0 percent (0/{repeat})"
            )
            return self._ok(out)

        bangs = "!" * repeat
        out = (
            f"Type escape sequence to abort.\n"
            f"Sending {repeat}, {size}-byte ICMP Echos to {target}, timeout is 2 seconds:\n"
            f"{bangs}\n"
            f"Success rate is 100 percent ({repeat}/{repeat}), round-trip min/avg/max = 1/2/4 ms"
        )
        return self._ok(out)

    def _handle_traceroute(self, args: List[str]) -> Dict[str, Any]:
        if not args:
            return self._incomplete()
        target = args[0]
        hops: List[str] = []
        next_hop: Optional[str] = None
        try:
            target_ip = ipaddress.IPv4Address(target)
            is_local = any(
                intf.is_up and intf.ip_address != "unassigned"
                and target_ip in ipaddress.IPv4Interface(f"{intf.ip_address}/{intf.subnet_mask or '255.255.255.0'}").network
                for intf in self.interfaces.values()
            )
            if not is_local:
                for s in self.static_routes:
                    plen = self._mask_to_prefixlen(s["mask"], 0 if s["prefix"] == "0.0.0.0" else 24)
                    net = ipaddress.IPv4Network(f"{s['prefix']}/{plen}", strict=False)
                    if target_ip in net and s.get("next_hop") != target:
                        next_hop = s["next_hop"]
                        break
                if not next_hop and self.default_gateway and self.default_gateway != target:
                    next_hop = self.default_gateway
        except ValueError:
            pass

        if next_hop:
            hops.append(f"  1 {next_hop} 1 msec 1 msec 1 msec")
            hops.append(f"  2 {target} 2 msec 2 msec 1 msec")
        else:
            hops.append(f"  1 {target} 1 msec 2 msec 1 msec")

        out = (
            f"Type escape sequence to abort.\n"
            f"Tracing the route to {target}\n\n"
            + "\n".join(hops)
        )
        return self._ok(out)

    def _handle_switchport(self, intf: InterfaceConfig, parts: List[str]) -> Dict[str, Any]:
        """Cisco IOS switchport konfiguratsiyasini qayta ishlaydi."""
        if not parts:
            intf.is_switchport = True
            return self._ok()

        sub = parts[0].lower()
        if sub.startswith("mo"):  # mode
            if len(parts) < 2:
                return self._incomplete()
            target_mode = parts[1].lower()
            if target_mode.startswith("acc"):
                intf.switchport_mode = "access"
                intf.is_switchport = True
                return self._ok()
            elif target_mode.startswith("tr"):
                intf.switchport_mode = "trunk"
                intf.is_switchport = True
                return self._ok()
            else:
                return self._invalid_input()

        elif sub.startswith("acc"):  # access
            # switchport access vlan X
            if len(parts) >= 3 and parts[1].lower().startswith("vl"):
                try:
                    vlan_id = int(parts[2])
                    if not (1 <= vlan_id <= 4094):
                        return self._invalid_input()
                    intf.access_vlan = vlan_id
                    intf.dot1q_vlan = vlan_id
                    intf.is_switchport = True
                    self.vlans.setdefault(vlan_id, "default" if vlan_id == 1 else f"VLAN{vlan_id:04d}")
                    if not intf.switchport_mode:
                        intf.switchport_mode = "access"
                    return self._ok()
                except ValueError:
                    return self._invalid_input()
            elif len(parts) == 2 and parts[1].isdigit():
                vlan_id = int(parts[1])
                if not (1 <= vlan_id <= 4094):
                    return self._invalid_input()
                intf.access_vlan = vlan_id
                intf.dot1q_vlan = vlan_id
                intf.is_switchport = True
                self.vlans.setdefault(vlan_id, "default" if vlan_id == 1 else f"VLAN{vlan_id:04d}")
                if not intf.switchport_mode:
                    intf.switchport_mode = "access"
                return self._ok()
            else:
                return self._incomplete()

        elif sub.startswith("tr"):  # trunk
            # switchport trunk allowed vlan 10,20 | switchport trunk native vlan 99
            if len(parts) >= 4 and parts[1].lower().startswith("all") and parts[2].lower().startswith("vl"):
                intf.trunk_vlans = parts[3]
            elif len(parts) >= 4 and parts[1].lower().startswith("nat") and parts[2].lower().startswith("vl"):
                try:
                    nvid = int(parts[3])
                    if not (1 <= nvid <= 4094):
                        return self._invalid_input()
                    intf.native_vlan = nvid
                except ValueError:
                    return self._invalid_input()
            elif len(parts) >= 2:
                return self._incomplete()
            intf.switchport_mode = "trunk"
            intf.is_switchport = True
            return self._ok()

        return self._invalid_input()

    def get_running_config(self) -> str:
        """Cisco IOS running-config tekstini qaytaradi."""
        body_lines = [
            "!",
            "version 15.7",
            "service timestamps debug datetime msec",
            "service timestamps log datetime msec",
            "service password-encryption" if self.service_password_encryption else "no service password-encryption",
            "!",
            f"hostname {self.hostname}",
            "!",
        ]
        if self.enable_secret:
            body_lines.append(f"enable secret 5 {self.enable_secret}")
        if self.enable_password:
            body_lines.append(f"enable password {self.enable_password}")
        if self.enable_secret or self.enable_password:
            body_lines.append("!")

        if self.ip_routing:
            body_lines.append("ip cef")
        else:
            body_lines.append("no ip routing")
        body_lines.append("ip domain lookup" if self.ip_domain_lookup else "no ip domain lookup")
        body_lines.append("!")

        if self.stp_mode != "pvst" or self.stp_portfast_default or self.stp_bpduguard_default or self.stp_vlan_priorities or self.stp_vlan_root:
            if self.stp_mode != "pvst":
                body_lines.append(f"spanning-tree mode {self.stp_mode}")
            if self.stp_portfast_default:
                body_lines.append("spanning-tree portfast default")
            if self.stp_bpduguard_default:
                body_lines.append("spanning-tree portfast bpduguard default")
            for vid in sorted(self.stp_vlan_priorities.keys()):
                body_lines.append(f"spanning-tree vlan {vid} priority {self.stp_vlan_priorities[vid]}")
            for vid in sorted(self.stp_vlan_root.keys()):
                body_lines.append(f"spanning-tree vlan {vid} root {self.stp_vlan_root[vid]}")
            body_lines.append("!")

        for vid in sorted(self.vlans.keys()):
            if vid == 1:
                continue
            body_lines.append(f"vlan {vid}")
            body_lines.append(f" name {self.vlans[vid]}")
            if self.vlan_states.get(vid) == "suspend":
                body_lines.append(" state suspend")
            elif self.vlan_states.get(vid) == "act/lshut":
                body_lines.append(" shutdown")
            body_lines.append("!")

        for name, intf in self.interfaces.items():
            body_lines.extend(self._format_interface_config_lines(name, intf))
            body_lines.append("!")

        if self.ospf_process_id:
            body_lines.append(f"router ospf {self.ospf_process_id}")
            body_lines.append(f" router-id {self.ospf_router_id}")
            for p_intf in self.ospf_passive_interfaces:
                body_lines.append(f" passive-interface {p_intf}")
            for net in self.ospf_networks:
                body_lines.append(f" network {net['network']} {net['wildcard']} area {net['area']}")
            if self.ospf_default_originate:
                body_lines.append(" default-information originate")
            body_lines.append("!")

        if self.eigrp_asn:
            body_lines.append(f"router eigrp {self.eigrp_asn}")
            body_lines.append(f" eigrp router-id {self.eigrp_router_id}")
            for p_intf in self.eigrp_passive_interfaces:
                body_lines.append(f" passive-interface {p_intf}")
            for net in self.eigrp_networks:
                wc = f" {net['wildcard']}" if net.get("wildcard") else ""
                body_lines.append(f" network {net['network']}{wc}")
            if not self.eigrp_auto_summary:
                body_lines.append(" no auto-summary")
            body_lines.append("!")

        if self.bgp_asn:
            body_lines.append(f"router bgp {self.bgp_asn}")
            body_lines.append(f" bgp router-id {self.bgp_router_id}")
            for net in self.bgp_networks:
                if isinstance(net, dict):
                    mask_part = f" mask {net['mask']}" if net.get("mask") else ""
                    body_lines.append(f" network {net['prefix']}{mask_part}")
                else:
                    body_lines.append(f" network {net}")
            for nbr in self.bgp_neighbors:
                body_lines.append(f" neighbor {nbr['peer_ip']} remote-as {nbr['remote_as']}")
                if nbr.get("description"):
                    body_lines.append(f" neighbor {nbr['peer_ip']} description {nbr['description']}")
                if nbr.get("shutdown"):
                    body_lines.append(f" neighbor {nbr['peer_ip']} shutdown")
            body_lines.append("!")

        if self.default_gateway:
            body_lines.append(f"ip default-gateway {self.default_gateway}")
        for s in self.static_routes:
            body_lines.append(f"ip route {s['prefix']} {s['mask']} {s['next_hop']}")
        if self.default_gateway or self.static_routes:
            body_lines.append("!")

        for acl_num in sorted(self.access_lists.keys()):
            for rule in self.access_lists[acl_num]:
                body_lines.append(f"access-list {acl_num} {rule}")
        for acl_name, acl_data in self.named_access_lists.items():
            acl_type = acl_data.get("type", "standard")
            body_lines.append(f"ip access-list {acl_type} {acl_name}")
            for entry in acl_data.get("entries", []):
                body_lines.append(f" {entry['seq']} {entry['rule']}")
        if self.access_lists or self.named_access_lists:
            body_lines.append("!")

        if self.banner_motd is not None:
            body_lines.append(f"banner motd ^C{self.banner_motd}^C")
            body_lines.append("!")

        for lkey, lcfg in self.lines_cfg.items():
            body_lines.append(f"line {lkey}")
            if lcfg.get("exec_timeout"):
                body_lines.append(f" exec-timeout {lcfg['exec_timeout']}")
            if lcfg.get("password"):
                body_lines.append(f" password {lcfg['password']}")
            if lcfg.get("logging_synchronous"):
                body_lines.append(" logging synchronous")
            if lcfg.get("login") == "local":
                body_lines.append(" login local")
            elif lcfg.get("login"):
                body_lines.append(" login")
            if lcfg.get("transport_input"):
                body_lines.append(f" transport input {lcfg['transport_input']}")
            body_lines.append("!")

        body_lines.append("end")
        body_text = "\n".join(body_lines)
        return "\n".join([
            "Building configuration...",
            "",
            f"Current configuration : {len(body_text)} bytes",
            body_text,
        ])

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

        # Delegate 'do ...' in config modes to PRIV_EXEC completion
        if context_tokens and context_tokens[0].lower() == "do" and self.mode not in (PromptMode.USER_EXEC, PromptMode.PRIV_EXEC):
            sub_partial = partial_line.lstrip()[2:].lstrip()
            saved_mode = self.mode
            self.mode = PromptMode.PRIV_EXEC
            try:
                sub_completed, matches = self.complete(sub_partial)
            finally:
                self.mode = saved_mode
            if not matches:
                return (partial_line, [])
            return ("do " + sub_completed, matches)

        available: List[str] = []
        if len(context_tokens) == 0:
            if self.mode == PromptMode.USER_EXEC:
                available = ["enable", "exit", "ping", "traceroute", "show", "terminal"]
            elif self.mode == PromptMode.PRIV_EXEC:
                available = ["configure", "clear", "copy", "disable", "erase", "exit", "ping", "show", "terminal", "traceroute", "write"]
            elif self.mode == PromptMode.CONFIG:
                available = ["access-list", "banner", "do", "enable", "end", "exit", "hostname", "interface", "ip", "line", "no", "router", "service", "show", "spanning-tree", "vlan"]
            elif self.mode in (PromptMode.CONFIG_IF, PromptMode.CONFIG_IF_RANGE):
                available = ["bandwidth", "description", "do", "duplex", "encapsulation", "end", "exit", "ip", "no", "show", "shutdown", "spanning-tree", "speed", "switchport"]
            elif self.mode == PromptMode.CONFIG_VLAN:
                available = ["do", "end", "exit", "name", "no", "show", "shutdown", "state"]
            elif self.mode == PromptMode.CONFIG_LINE:
                available = ["do", "end", "exec-timeout", "exit", "logging", "login", "no", "password", "show", "transport"]
            elif self.mode == PromptMode.CONFIG_ROUTER_OSPF:
                available = ["default-information", "do", "end", "exit", "network", "no", "passive-interface", "router-id", "show"]
            elif self.mode == PromptMode.CONFIG_ROUTER_BGP:
                available = ["bgp", "do", "end", "exit", "neighbor", "network", "no", "router-id", "show"]
            elif self.mode == PromptMode.CONFIG_ROUTER_EIGRP:
                available = ["auto-summary", "do", "eigrp", "end", "exit", "network", "no", "passive-interface", "router-id", "show"]
            elif self.mode in (PromptMode.CONFIG_STD_NACL, PromptMode.CONFIG_EXT_NACL):
                available = ["deny", "do", "end", "exit", "no", "permit", "remark", "show"]
            else:
                available = ["exit", "end"]

        elif len(context_tokens) == 1:
            cmd0 = context_tokens[0].lower()
            if cmd0 in ("sh", "show"):
                available = ["access-lists", "arp", "cdp", "clock", "history", "interfaces", "ip", "lldp", "mac", "spanning-tree", "users", "version", "vlan"]
                if self.mode != PromptMode.USER_EXEC:
                    available.extend(["running-config", "startup-config"])
            elif cmd0 in ("conf", "config", "configure"):
                available = ["terminal"]
            elif cmd0 in ("int", "interface"):
                available = ["range"] + list(self.interfaces.keys())
            elif cmd0 == "router":
                available = ["bgp", "eigrp", "ospf"]
            elif cmd0 == "line":
                available = ["console", "vty"]
            elif cmd0 in ("term", "terminal"):
                available = ["length", "width"]
            elif cmd0 == "clear":
                available = ["arp-cache", "ip", "mac"]
            elif cmd0 == "copy":
                available = ["running-config"]
            elif cmd0 == "erase":
                available = ["startup-config"]
            elif cmd0 == "banner":
                available = ["motd"]
            elif cmd0 == "service":
                available = ["password-encryption"]
            elif cmd0 in ("span", "spanning-tree"):
                if self.mode == PromptMode.CONFIG:
                    available = ["mode", "portfast", "vlan"]
                elif self.mode in (PromptMode.CONFIG_IF, PromptMode.CONFIG_IF_RANGE):
                    available = ["bpduguard", "cost", "port-priority", "portfast"]
            elif cmd0 == "enable" and self.mode == PromptMode.CONFIG:
                available = ["secret", "password"]
            elif cmd0 == "ip":
                if self.mode == PromptMode.CONFIG:
                    available = ["access-list", "default-gateway", "domain-lookup", "route", "routing"]
                elif self.mode in (PromptMode.CONFIG_IF, PromptMode.CONFIG_IF_RANGE):
                    available = ["access-group", "address"]
            elif cmd0 == "no":
                if self.mode in (PromptMode.CONFIG_IF, PromptMode.CONFIG_IF_RANGE):
                    available = ["bandwidth", "description", "duplex", "ip", "shutdown", "spanning-tree", "speed", "switchport"]
                elif self.mode == PromptMode.CONFIG:
                    available = ["access-list", "banner", "enable", "hostname", "interface", "ip", "router", "service", "spanning-tree", "vlan"]
                elif self.mode == PromptMode.CONFIG_VLAN:
                    available = ["name", "shutdown", "state"]
                elif self.mode == PromptMode.CONFIG_LINE:
                    available = ["exec-timeout", "logging", "login", "password", "transport"]
                elif self.mode in (PromptMode.CONFIG_ROUTER_OSPF, PromptMode.CONFIG_ROUTER_BGP, PromptMode.CONFIG_ROUTER_EIGRP):
                    available = ["auto-summary", "default-information", "neighbor", "network", "passive-interface", "router-id"]
            elif cmd0 in ("sw", "switchport"):
                available = ["mode", "access", "trunk"]
            elif cmd0 == "encapsulation":
                available = ["dot1q"]
            elif cmd0 == "duplex":
                available = ["auto", "full", "half"]
            elif cmd0 == "speed":
                available = ["auto", "10", "100", "1000", "10000"]
            elif cmd0 == "do":
                available = ["clear", "ping", "show", "terminal", "traceroute", "write"]

        elif len(context_tokens) == 2:
            cmd0 = context_tokens[0].lower()
            cmd1 = context_tokens[1].lower()
            if cmd0 in ("sh", "show"):
                if cmd1 == "ip":
                    available = ["access-lists", "arp", "bgp", "eigrp", "interface", "ospf", "protocols", "route"]
                elif cmd1 in ("int", "interface", "interfaces"):
                    available = ["brief", "description", "status", "switchport", "trunk"] + list(self.interfaces.keys())
                elif cmd1 in ("run", "running", "running-config"):
                    available = ["interface"]
                elif cmd1 in ("cdp", "lldp"):
                    available = ["neighbors"]
                elif cmd1 in ("vlan", "vlans"):
                    available = ["brief", "id", "name"]
                elif cmd1 in ("span", "spanning-tree"):
                    available = ["summary", "vlan"]
            elif cmd0 in ("sw", "switchport") and cmd1 in ("mo", "mode"):
                available = ["access", "trunk"]
            elif cmd0 in ("sw", "switchport") and cmd1 in ("acc", "access"):
                available = ["vlan"]
            elif cmd0 in ("sw", "switchport") and cmd1 in ("tr", "trunk"):
                available = ["allowed", "native"]
            elif cmd0 == "ip" and cmd1 in ("access-list", "access-lists") and self.mode == PromptMode.CONFIG:
                available = ["extended", "standard"]
            elif cmd0 in ("span", "spanning-tree") and cmd1 == "mode":
                available = ["mst", "pvst", "rapid-pvst"]
            elif cmd0 == "no" and cmd1 == "ip":
                if self.mode == PromptMode.CONFIG:
                    available = ["access-list", "default-gateway", "domain-lookup", "route", "routing"]
                elif self.mode in (PromptMode.CONFIG_IF, PromptMode.CONFIG_IF_RANGE):
                    available = ["access-group", "address"]
            elif cmd0 == "no" and cmd1 in ("sw", "switchport"):
                available = ["mode", "access", "trunk"]
            elif cmd0 == "no" and cmd1 == "router":
                available = ["bgp", "eigrp", "ospf"]
            elif cmd0 == "copy" and cmd1.startswith("run"):
                available = ["startup-config"]

        elif len(context_tokens) == 3:
            cmd0 = context_tokens[0].lower()
            cmd1 = context_tokens[1].lower()
            cmd2 = context_tokens[2].lower()
            if cmd0 in ("sh", "show") and cmd1 == "ip":
                if cmd2 in ("int", "interface"):
                    available = ["brief"] + list(self.interfaces.keys())
                elif cmd2 in ("ro", "route"):
                    available = ["bgp", "connected", "eigrp", "local", "ospf", "static"]
                elif cmd2 == "ospf":
                    available = ["database", "interface", "neighbor"]
                elif cmd2 == "bgp":
                    available = ["summary", "neighbors"]
                elif cmd2 == "eigrp":
                    available = ["interfaces", "neighbors", "topology"]
            elif cmd0 in ("sh", "show") and cmd1 in ("run", "running", "running-config") and cmd2 in ("int", "interface"):
                available = list(self.interfaces.keys())
            elif cmd0 in ("sw", "switchport") and cmd1 in ("tr", "trunk") and cmd2 in ("all", "allowed", "nat", "native"):
                available = ["vlan"]
            elif cmd0 == "neighbor":
                available = ["description", "remote-as", "shutdown"]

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
        stripped_q = partial_line.rstrip("?")
        has_space_before_q = stripped_q.endswith(" ")
        raw = stripped_q.strip()
        tokens = raw.split()

        if has_space_before_q:
            current_prefix = ""
            ctx = tokens
        else:
            current_prefix = tokens[-1].lower() if tokens else ""
            ctx = tokens[:-1] if tokens else []

        def _filter(items: List[Dict[str, str]]) -> List[Dict[str, str]]:
            if not current_prefix:
                return items
            return [c for c in items if c["command"].lower().startswith(current_prefix)]

        # Delegate 'do ...' in config modes to PRIV_EXEC context help
        if ctx and ctx[0].lower() == "do" and self.mode not in (PromptMode.USER_EXEC, PromptMode.PRIV_EXEC):
            sub_line = partial_line.lstrip()[2:].lstrip()
            saved_mode = self.mode
            self.mode = PromptMode.PRIV_EXEC
            try:
                return self.context_help(sub_line)
            finally:
                self.mode = saved_mode

        # Subcommand context help at any depth
        if ctx:
            cmd0 = ctx[0].lower()
            if cmd0 in ("sh", "show"):
                if len(ctx) == 1:
                    items = [
                        {"command": "access-lists", "description": "List access lists"},
                        {"command": "arp", "description": "ARP table entries"},
                        {"command": "cdp", "description": "CDP neighbor information"},
                        {"command": "clock", "description": "Display the system clock"},
                        {"command": "history", "description": "Display the session command history"},
                        {"command": "interfaces", "description": "Interface status and configuration"},
                        {"command": "ip", "description": "IP information"},
                        {"command": "lldp", "description": "LLDP neighbor information"},
                        {"command": "mac", "description": "MAC address table"},
                        {"command": "spanning-tree", "description": "Spanning tree topology"},
                        {"command": "users", "description": "Display information about terminal lines"},
                        {"command": "version", "description": "System hardware and software status"},
                        {"command": "vlan", "description": "VLAN status and configuration"},
                    ]
                    if self.mode != PromptMode.USER_EXEC:
                        items[9:9] = [
                            {"command": "running-config", "description": "Current operating configuration"},
                            {"command": "startup-config", "description": "Saved operating configuration"},
                        ]
                    return _filter(items)
                cmd1 = ctx[1].lower()
                if len(ctx) == 2:
                    if cmd1 == "ip":
                        return _filter([
                            {"command": "access-lists", "description": "List IP access lists"},
                            {"command": "arp", "description": "IP ARP table"},
                            {"command": "bgp", "description": "BGP information"},
                            {"command": "eigrp", "description": "EIGRP information"},
                            {"command": "interface", "description": "IP interface status and configuration"},
                            {"command": "ospf", "description": "OSPF information"},
                            {"command": "protocols", "description": "IP routing protocol process parameters"},
                            {"command": "route", "description": "IP routing table"},
                        ])
                    if cmd1 in ("int", "interface", "interfaces"):
                        items = [
                            {"command": "brief", "description": "Brief summary of IP interfaces"},
                            {"command": "description", "description": "Interface description"},
                            {"command": "status", "description": "Show interface line status"},
                            {"command": "switchport", "description": "Show interface switchport information"},
                            {"command": "trunk", "description": "Show interface trunk information"},
                        ] + [{"command": k, "description": f"Interface {k}"} for k in self.interfaces]
                        return _filter(items)
                    if cmd1 in ("run", "running", "running-config"):
                        return _filter([
                            {"command": "interface", "description": "Show interface configuration"},
                            {"command": "|", "description": "Output modifiers"},
                            {"command": "<cr>", "description": ""},
                        ])
                    if cmd1 in ("cdp", "lldp"):
                        return _filter([{"command": "neighbors", "description": "Neighbor entries"}])
                    if cmd1 in ("vlan", "vlans"):
                        return _filter([
                            {"command": "brief", "description": "VTP all VLAN status in brief"},
                            {"command": "id", "description": "VTP VLAN status by VLAN id"},
                            {"command": "name", "description": "VTP VLAN status by VLAN name"},
                        ])
                    if cmd1 in ("span", "spanning-tree"):
                        return _filter([
                            {"command": "summary", "description": "Summary of port states"},
                            {"command": "vlan", "description": "VLAN Switch Spanning Trees"},
                        ])
                if len(ctx) == 3 and cmd1 == "ip":
                    cmd2 = ctx[2].lower()
                    if cmd2 in ("int", "interface"):
                        return _filter(
                            [{"command": "brief", "description": "Brief summary of IP status and configuration"}]
                            + [{"command": k, "description": f"Interface {k}"} for k in self.interfaces]
                        )
                    if cmd2 in ("ro", "route"):
                        return _filter([
                            {"command": "bgp", "description": "Border Gateway Protocol (BGP)"},
                            {"command": "connected", "description": "Connected"},
                            {"command": "eigrp", "description": "Enhanced Interior Gateway Routing Protocol (EIGRP)"},
                            {"command": "local", "description": "Local"},
                            {"command": "ospf", "description": "Open Shortest Path First (OSPF)"},
                            {"command": "static", "description": "Static routes"},
                            {"command": "<A.B.C.D>", "description": "Destination prefix"},
                        ])
                    if cmd2 == "ospf":
                        return _filter([
                            {"command": "database", "description": "Database summary"},
                            {"command": "interface", "description": "Interface information"},
                            {"command": "neighbor", "description": "Neighbor list"},
                        ])
                    if cmd2 == "bgp":
                        return _filter([
                            {"command": "neighbors", "description": "Detailed information on TCP and BGP neighbor connections"},
                            {"command": "summary", "description": "Summary of BGP neighbor status"},
                        ])
                    if cmd2 == "eigrp":
                        return _filter([
                            {"command": "interfaces", "description": "EIGRP interfaces"},
                            {"command": "neighbors", "description": "EIGRP neighbors"},
                            {"command": "topology", "description": "EIGRP topology table"},
                        ])
                if len(ctx) == 3 and cmd1 in ("run", "running", "running-config") and ctx[2].lower() in ("int", "interface"):
                    return _filter([{"command": k, "description": f"Interface {k}"} for k in self.interfaces])
                return []

            if cmd0 in ("conf", "config", "configure") and len(ctx) == 1:
                return _filter([{"command": "terminal", "description": "Configure from the terminal"}])
            if cmd0 in ("int", "interface") and len(ctx) == 1:
                return _filter(
                    [{"command": "range", "description": "interface range command"}]
                    + [{"command": k, "description": f"Interface {k}"} for k in self.interfaces]
                )
            if cmd0 == "router" and len(ctx) == 1:
                return _filter([
                    {"command": "bgp", "description": "Border Gateway Protocol (BGP)"},
                    {"command": "eigrp", "description": "Enhanced Interior Gateway Routing Protocol (EIGRP)"},
                    {"command": "ospf", "description": "Open Shortest Path First (OSPF)"},
                ])
            if cmd0 == "line" and len(ctx) == 1:
                return _filter([
                    {"command": "console", "description": "Primary terminal line"},
                    {"command": "vty", "description": "Virtual terminal"},
                ])
            if cmd0 in ("term", "terminal") and len(ctx) == 1:
                return _filter([
                    {"command": "length", "description": "Set number of lines on a screen"},
                    {"command": "width", "description": "Set width of the display terminal"},
                ])
            if cmd0 == "clear" and len(ctx) == 1:
                return _filter([
                    {"command": "arp-cache", "description": "Clear the entire ARP cache"},
                    {"command": "ip", "description": "Reset IP functions"},
                    {"command": "mac", "description": "Clear MAC address table"},
                ])
            if cmd0 in ("span", "spanning-tree") and len(ctx) == 1:
                if self.mode == PromptMode.CONFIG:
                    return _filter([
                        {"command": "mode", "description": "Spanning tree operating mode"},
                        {"command": "portfast", "description": "Spanning tree portfast options"},
                        {"command": "vlan", "description": "VLAN Switch Spanning Tree"},
                    ])
                if self.mode in (PromptMode.CONFIG_IF, PromptMode.CONFIG_IF_RANGE):
                    return _filter([
                        {"command": "bpduguard", "description": "Don't accept BPDUs on this interface"},
                        {"command": "cost", "description": "Change an interface's spanning tree path cost"},
                        {"command": "port-priority", "description": "Change an interface's spanning tree priority"},
                        {"command": "portfast", "description": "Enable an interface to move directly to forwarding on link up"},
                    ])
            if cmd0 == "ip" and len(ctx) == 1:
                if self.mode == PromptMode.CONFIG:
                    return _filter([
                        {"command": "access-list", "description": "Named access-list"},
                        {"command": "default-gateway", "description": "Specify default gateway (if not routing IP)"},
                        {"command": "domain-lookup", "description": "Enable IP Domain Name System hostname translation"},
                        {"command": "route", "description": "Establish static routes"},
                        {"command": "routing", "description": "Enable IP routing"},
                    ])
                if self.mode in (PromptMode.CONFIG_IF, PromptMode.CONFIG_IF_RANGE):
                    return _filter([
                        {"command": "access-group", "description": "Specify access control for packets"},
                        {"command": "address", "description": "Set the IP address of an interface"},
                    ])
            if cmd0 in ("sw", "switchport"):
                if len(ctx) == 1:
                    return _filter([
                        {"command": "access", "description": "Set access mode characteristics of the interface"},
                        {"command": "mode", "description": "Set trunking mode of the interface"},
                        {"command": "trunk", "description": "Set trunking characteristics of the interface"},
                    ])
                if len(ctx) == 2 and ctx[1].lower().startswith("mo"):
                    return _filter([
                        {"command": "access", "description": "Set trunking mode to ACCESS unconditionally"},
                        {"command": "trunk", "description": "Set trunking mode to TRUNK unconditionally"},
                    ])
                if len(ctx) == 2 and ctx[1].lower().startswith("tr"):
                    return _filter([
                        {"command": "allowed", "description": "Set allowed VLAN characteristics when interface is in trunking mode"},
                        {"command": "native", "description": "Set trunking native characteristics when interface is in trunking mode"},
                    ])
            if cmd0 == "no" and len(ctx) == 1:
                if self.mode == PromptMode.CONFIG:
                    return _filter([
                        {"command": "access-list", "description": "Remove an access list"},
                        {"command": "banner", "description": "Remove login banner"},
                        {"command": "enable", "description": "Modify enable password parameters"},
                        {"command": "hostname", "description": "Reset system's network name"},
                        {"command": "interface", "description": "Remove an interface"},
                        {"command": "ip", "description": "Global IP configuration subcommands"},
                        {"command": "router", "description": "Disable a routing process"},
                        {"command": "service", "description": "Disable network service"},
                        {"command": "spanning-tree", "description": "Disable spanning-tree configuration"},
                        {"command": "vlan", "description": "Delete a VLAN"},
                    ])
                if self.mode in (PromptMode.CONFIG_IF, PromptMode.CONFIG_IF_RANGE):
                    return _filter([
                        {"command": "bandwidth", "description": "Reset bandwidth to default"},
                        {"command": "description", "description": "Remove interface description"},
                        {"command": "duplex", "description": "Reset duplex to auto"},
                        {"command": "ip", "description": "Interface IP config subcommands"},
                        {"command": "shutdown", "description": "Enable the selected interface"},
                        {"command": "spanning-tree", "description": "Negate spanning-tree interface commands"},
                        {"command": "speed", "description": "Reset speed to auto"},
                        {"command": "switchport", "description": "Disable switchport parameters"},
                    ])
                if self.mode in (PromptMode.CONFIG_ROUTER_OSPF, PromptMode.CONFIG_ROUTER_BGP, PromptMode.CONFIG_ROUTER_EIGRP):
                    return _filter([
                        {"command": "auto-summary", "description": "Disable automatic summarization"},
                        {"command": "default-information", "description": "Suppress default route distribution"},
                        {"command": "neighbor", "description": "Remove a neighbor router"},
                        {"command": "network", "description": "Remove a network statement"},
                        {"command": "passive-interface", "description": "Enable routing updates on an interface"},
                    ])

        # Top-level commands for the active prompt mode
        if self.mode == PromptMode.USER_EXEC:
            all_cmds = [
                {"command": "enable", "description": "Turn on privileged commands"},
                {"command": "exit", "description": "Exit from the EXEC"},
                {"command": "ping", "description": "Send echo messages"},
                {"command": "show", "description": "Show running system information"},
                {"command": "terminal", "description": "Set terminal line parameters"},
                {"command": "traceroute", "description": "Trace route to destination"},
            ]
        elif self.mode == PromptMode.PRIV_EXEC:
            all_cmds = [
                {"command": "clear", "description": "Reset functions"},
                {"command": "configure terminal", "description": "Enter configuration mode"},
                {"command": "copy", "description": "Copy from one file to another"},
                {"command": "disable", "description": "Turn off privileged commands"},
                {"command": "erase", "description": "Erase a filesystem"},
                {"command": "exit", "description": "Exit from the EXEC"},
                {"command": "ping", "description": "Send echo messages"},
                {"command": "show ip interface brief", "description": "IP interface status and configuration"},
                {"command": "show ip route", "description": "IP routing table"},
                {"command": "show ip ospf neighbor", "description": "OSPF neighbor list"},
                {"command": "show ip bgp summary", "description": "BGP status and summary"},
                {"command": "show running-config", "description": "Current operating configuration"},
                {"command": "terminal", "description": "Set terminal line parameters"},
                {"command": "traceroute", "description": "Trace route to destination"},
                {"command": "write", "description": "Save running configuration to NVRAM"},
            ]
        elif self.mode == PromptMode.CONFIG:
            all_cmds = [
                {"command": "access-list", "description": "Add an access list entry"},
                {"command": "banner", "description": "Define a login banner"},
                {"command": "do", "description": "To run an EXEC command in config mode"},
                {"command": "enable", "description": "Modify enable password parameters"},
                {"command": "end", "description": "Exit to privileged EXEC mode"},
                {"command": "exit", "description": "Exit from configure mode"},
                {"command": "hostname", "description": "Set system's network name"},
                {"command": "interface", "description": "Select an interface to configure"},
                {"command": "ip access-list", "description": "Named access-list configuration"},
                {"command": "ip route", "description": "Establish static routes"},
                {"command": "line", "description": "Configure a terminal line"},
                {"command": "no", "description": "Negate a command or set its defaults"},
                {"command": "router bgp", "description": "Enable BGP routing process"},
                {"command": "router eigrp", "description": "Enable EIGRP routing process"},
                {"command": "router ospf", "description": "Enable OSPF routing process"},
                {"command": "service", "description": "Modify use of network based services"},
                {"command": "spanning-tree", "description": "Spanning Tree Subsystem"},
                {"command": "vlan", "description": "Vlan commands"},
            ]
        elif self.mode in (PromptMode.CONFIG_IF, PromptMode.CONFIG_IF_RANGE):
            all_cmds = [
                {"command": "bandwidth", "description": "Set bandwidth informational parameter"},
                {"command": "description", "description": "Interface specific description"},
                {"command": "do", "description": "To run an EXEC command in config mode"},
                {"command": "duplex", "description": "Configure duplex operation"},
                {"command": "encapsulation dot1q", "description": "Set 802.1Q VLAN encapsulation"},
                {"command": "end", "description": "Exit to privileged EXEC mode"},
                {"command": "exit", "description": "Exit from interface configuration mode"},
                {"command": "ip address", "description": "Set the IP address of an interface"},
                {"command": "no", "description": "Negate a command or set its defaults"},
                {"command": "no shutdown", "description": "Restart an interface"},
                {"command": "shutdown", "description": "Shut down the selected interface"},
                {"command": "spanning-tree", "description": "Spanning Tree Subsystem"},
                {"command": "speed", "description": "Configure speed operation"},
                {"command": "switchport access vlan", "description": "Set VLAN when interface is in access mode"},
                {"command": "switchport mode access", "description": "Set trunking mode to ACCESS"},
                {"command": "switchport mode trunk", "description": "Set trunking mode to TRUNK"},
            ]
        elif self.mode == PromptMode.CONFIG_VLAN:
            all_cmds = [
                {"command": "do", "description": "To run an EXEC command in config mode"},
                {"command": "end", "description": "Exit to privileged EXEC mode"},
                {"command": "exit", "description": "Exit from VLAN configuration mode"},
                {"command": "name", "description": "Ascii name of the VLAN"},
                {"command": "no", "description": "Negate a command or set its defaults"},
                {"command": "shutdown", "description": "Shutdown VLAN switching"},
                {"command": "state", "description": "Operational state of the VLAN"},
            ]
        elif self.mode == PromptMode.CONFIG_LINE:
            all_cmds = [
                {"command": "do", "description": "To run an EXEC command in config mode"},
                {"command": "end", "description": "Exit to privileged EXEC mode"},
                {"command": "exec-timeout", "description": "Set the EXEC timeout"},
                {"command": "exit", "description": "Exit from line configuration mode"},
                {"command": "logging", "description": "Modify message logging facilities"},
                {"command": "login", "description": "Enable password checking"},
                {"command": "no", "description": "Negate a command or set its defaults"},
                {"command": "password", "description": "Set a password"},
                {"command": "transport", "description": "Define transport protocols for line"},
            ]
        elif self.mode == PromptMode.CONFIG_ROUTER_OSPF:
            all_cmds = [
                {"command": "default-information", "description": "Control distribution of default information"},
                {"command": "do", "description": "To run an EXEC command in config mode"},
                {"command": "end", "description": "Exit to privileged EXEC mode"},
                {"command": "exit", "description": "Exit from routing protocol configuration mode"},
                {"command": "network", "description": "Enable routing on an IP network"},
                {"command": "no", "description": "Negate a command or set its defaults"},
                {"command": "passive-interface", "description": "Suppress routing updates on an interface"},
                {"command": "router-id", "description": "OSPF router-id in IPv4 address format"},
            ]
        elif self.mode == PromptMode.CONFIG_ROUTER_BGP:
            all_cmds = [
                {"command": "bgp", "description": "BGP specific commands"},
                {"command": "do", "description": "To run an EXEC command in config mode"},
                {"command": "end", "description": "Exit to privileged EXEC mode"},
                {"command": "exit", "description": "Exit from routing protocol configuration mode"},
                {"command": "neighbor", "description": "Specify a neighbor router"},
                {"command": "network", "description": "Specify a network to announce via BGP"},
                {"command": "no", "description": "Negate a command or set its defaults"},
                {"command": "router-id", "description": "BGP router-id"},
            ]
        elif self.mode == PromptMode.CONFIG_ROUTER_EIGRP:
            all_cmds = [
                {"command": "auto-summary", "description": "Enable automatic network number summarization"},
                {"command": "do", "description": "To run an EXEC command in config mode"},
                {"command": "eigrp", "description": "EIGRP specific commands"},
                {"command": "end", "description": "Exit to privileged EXEC mode"},
                {"command": "exit", "description": "Exit from routing protocol configuration mode"},
                {"command": "network", "description": "Enable routing on an IP network"},
                {"command": "no", "description": "Negate a command or set its defaults"},
                {"command": "passive-interface", "description": "Suppress routing updates on an interface"},
                {"command": "router-id", "description": "EIGRP router-id in IPv4 address format"},
            ]
        elif self.mode in (PromptMode.CONFIG_STD_NACL, PromptMode.CONFIG_EXT_NACL):
            all_cmds = [
                {"command": "deny", "description": "Specify packets to reject"},
                {"command": "do", "description": "To run an EXEC command in config mode"},
                {"command": "end", "description": "Exit to privileged EXEC mode"},
                {"command": "exit", "description": "Exit from access-list configuration mode"},
                {"command": "no", "description": "Negate a command or set its defaults"},
                {"command": "permit", "description": "Specify packets to forward"},
                {"command": "remark", "description": "Access list entry comment"},
            ]
        else:
            all_cmds = [{"command": "exit", "description": "Exit current mode"}]

        return _filter(all_cmds)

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
                    nat_vlan = if_cfg.get("native_vlan")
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
                        native_vlan=int(nat_vlan) if nat_vlan is not None and str(nat_vlan).isdigit() else None,
                        is_switchport=is_sw,
                        duplex=str(if_cfg.get("duplex") or "auto"),
                        speed=str(if_cfg.get("speed") or "auto"),
                        bandwidth=int(if_cfg["bandwidth"]) if str(if_cfg.get("bandwidth", "")).isdigit() else None,
                    )

        # VLAN database & L3 settings
        vlans_cfg = cfg.get("vlans")
        if isinstance(vlans_cfg, dict):
            for k, v in vlans_cfg.items():
                if str(k).isdigit():
                    self.vlans[int(k)] = str(v)
        if "ip_routing" in cfg:
            self.ip_routing = bool(cfg["ip_routing"])
        if cfg.get("default_gateway"):
            self.default_gateway = str(cfg["default_gateway"])

        # OSPF configuration
        ospf_cfg = cfg.get("ospf")
        if isinstance(ospf_cfg, dict) and ospf_cfg:
            self.ospf_process_id = int(ospf_cfg.get("process_id", 1))
            if "router_id" in ospf_cfg:
                self.ospf_router_id = str(ospf_cfg["router_id"])
            if isinstance(ospf_cfg.get("passive_interfaces"), list):
                self.ospf_passive_interfaces = [str(p) for p in ospf_cfg["passive_interfaces"]]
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

        # EIGRP configuration
        eigrp_cfg = cfg.get("eigrp")
        if isinstance(eigrp_cfg, dict) and eigrp_cfg:
            if eigrp_cfg.get("asn"):
                self.eigrp_asn = int(eigrp_cfg["asn"])
            if eigrp_cfg.get("router_id"):
                self.eigrp_router_id = str(eigrp_cfg["router_id"])
            self.eigrp_networks = [dict(n) for n in eigrp_cfg.get("networks", []) if isinstance(n, dict)]
            if isinstance(eigrp_cfg.get("passive_interfaces"), list):
                self.eigrp_passive_interfaces = [str(p) for p in eigrp_cfg["passive_interfaces"]]

        # Named ACLs & Spanning-Tree
        if isinstance(cfg.get("named_access_lists"), dict):
            self.named_access_lists = {
                str(k): {"type": v.get("type", "standard"), "entries": [dict(e) for e in v.get("entries", [])]}
                for k, v in cfg["named_access_lists"].items()
                if isinstance(v, dict)
            }
        stp_cfg = cfg.get("spanning_tree")
        if isinstance(stp_cfg, dict):
            if stp_cfg.get("mode"):
                self.stp_mode = str(stp_cfg["mode"])
            if isinstance(stp_cfg.get("vlan_priorities"), dict):
                self.stp_vlan_priorities = {int(k): int(v) for k, v in stp_cfg["vlan_priorities"].items() if str(k).isdigit()}
            if isinstance(stp_cfg.get("vlan_root"), dict):
                self.stp_vlan_root = {int(k): str(v) for k, v in stp_cfg["vlan_root"].items() if str(k).isdigit()}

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
                elif line.startswith("router eigrp ") and self.eigrp_asn is None:
                    try:
                        self.eigrp_asn = int(line.split()[2])
                    except (IndexError, ValueError):
                        self.eigrp_asn = 100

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
            if intf.native_vlan is not None:
                intf_dict["native_vlan"] = intf.native_vlan
            if intf.duplex != "auto":
                intf_dict["duplex"] = intf.duplex
            if intf.speed != "auto":
                intf_dict["speed"] = intf.speed
            if intf.bandwidth is not None:
                intf_dict["bandwidth"] = intf.bandwidth
            if intf.is_switchport:
                intf_dict["is_switchport"] = True

        if len(self.vlans) > 1:
            cfg["vlans"] = {str(k): v for k, v in self.vlans.items()}
        if not self.ip_routing:
            cfg["ip_routing"] = False
        if self.default_gateway:
            cfg["default_gateway"] = self.default_gateway

        # OSPF
        if self.ospf_process_id is not None or self.ospf_networks:
            cfg["ospf"] = {
                "process_id": self.ospf_process_id or 1,
                "router_id": self.ospf_router_id,
                "networks": [dict(n) for n in self.ospf_networks],
            }
            if self.ospf_passive_interfaces:
                cfg["ospf"]["passive_interfaces"] = list(self.ospf_passive_interfaces)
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

        # EIGRP
        if self.eigrp_asn is not None:
            cfg["eigrp"] = {
                "asn": self.eigrp_asn,
                "router_id": self.eigrp_router_id,
                "networks": [dict(n) for n in self.eigrp_networks],
                "passive_interfaces": list(self.eigrp_passive_interfaces),
            }

        if self.named_access_lists:
            cfg["named_access_lists"] = {
                k: {"type": v.get("type", "standard"), "entries": [dict(e) for e in v.get("entries", [])]}
                for k, v in self.named_access_lists.items()
            }

        if self.stp_mode != "pvst" or self.stp_vlan_priorities or self.stp_vlan_root:
            cfg["spanning_tree"] = {
                "mode": self.stp_mode,
                "vlan_priorities": {str(k): v for k, v in self.stp_vlan_priorities.items()},
                "vlan_root": {str(k): v for k, v in self.stp_vlan_root.items()},
            }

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
