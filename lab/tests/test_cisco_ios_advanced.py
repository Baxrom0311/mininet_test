"""Advanced Cisco IOS CLI emulator tests — real IOS format fidelity.

Covers:
- show ip route: C/L/S/O/B codes with proper IOS indentation (8 spaces after code)
- show ip ospf neighbor: header columns, FULL/BDR state, Dead Time, interface
- show ip bgp summary: BGP router-id, AS number, neighbor table columns
- show vlan brief: VLAN/Name/Status/Ports table
- show spanning-tree: protocol ieee, Root ID, interface roles/states
- show running-config: interface / router ospf / router bgp / ip route / access-list sections
- '?' context-sensitive help at all levels
- Tab-completion in all modes
- 'do show ...' in all config sub-modes
- 'no' variants: ip route, router ospf/bgp, interface, vlan, access-list, hostname
"""

import unittest
from lab.cli.cisco_ios import CiscoIOSEmulator, PromptMode


# ---------------------------------------------------------------------------
# Shared helper
# ---------------------------------------------------------------------------

def _rich_router(hostname: str = "R1") -> CiscoIOSEmulator:
    """Return a fully-configured emulator with OSPF, BGP, static routes, VLANs, ACL."""
    emu = CiscoIOSEmulator(hostname=hostname)
    emu.execute("enable")
    emu.execute("configure terminal")

    # Interfaces
    emu.execute("interface GigabitEthernet0/0")
    emu.execute("ip address 192.168.1.1 255.255.255.0")
    emu.execute("description WAN-Uplink")
    emu.execute("no shutdown")
    emu.execute("exit")

    emu.execute("interface GigabitEthernet0/1")
    emu.execute("ip address 10.10.10.1 255.255.255.0")
    emu.execute("description LAN-Core")
    emu.execute("no shutdown")
    emu.execute("exit")

    emu.execute("interface GigabitEthernet0/2")
    emu.execute("switchport mode trunk")
    emu.execute("switchport trunk allowed vlan 10,20,30")
    emu.execute("switchport trunk native vlan 1")
    emu.execute("no shutdown")
    emu.execute("exit")

    # VLANs
    emu.execute("vlan 10")
    emu.execute("name MGMT")
    emu.execute("exit")
    emu.execute("vlan 20")
    emu.execute("name USERS")
    emu.execute("exit")
    emu.execute("vlan 30")
    emu.execute("name SERVERS")
    emu.execute("exit")

    # OSPF
    emu.execute("router ospf 1")
    emu.execute("router-id 1.1.1.1")
    emu.execute("network 192.168.1.0 0.0.0.255 area 0")
    emu.execute("network 10.10.10.0 0.0.0.255 area 0")
    emu.execute("exit")

    # BGP
    emu.execute("router bgp 65001")
    emu.execute("router-id 1.1.1.1")
    emu.execute("neighbor 192.168.1.2 remote-as 65002")
    emu.execute("neighbor 10.10.10.2 remote-as 65003")
    emu.execute("exit")

    # Static routes
    emu.execute("ip route 172.16.0.0 255.255.0.0 192.168.1.254")
    emu.execute("ip route 10.20.0.0 255.255.0.0 10.10.10.254")
    emu.execute("ip route 0.0.0.0 0.0.0.0 192.168.1.1")

    # Access lists
    emu.execute("access-list 10 permit 10.10.10.0 0.0.0.255")
    emu.execute("access-list 10 permit 192.168.1.0 0.0.0.255")
    emu.execute("access-list 101 permit ip 10.0.0.0 0.255.255.255 any")
    emu.execute("access-list 101 deny ip any any")

    emu.execute("end")
    return emu


# ===========================================================================
# 1. show ip route — C/L/S/O/B codes, IOS format (8 spaces after code letter)
# ===========================================================================

class TestShowIpRoute(unittest.TestCase):

    def test_route_codes_header_present(self):
        """Codes header must include C, L, S, O, B descriptions."""
        emu = _rich_router()
        out = emu.execute("show ip route")["output"]
        assert "Codes: L - local, C - connected, S - static" in out
        assert "B - BGP" in out
        assert "O - OSPF" in out

    def test_connected_routes_code_C(self):
        """C code with 8-space indent after letter — real IOS format."""
        emu = _rich_router()
        out = emu.execute("show ip route")["output"]
        # Must have "C        " (C + 8 spaces) for connected routes
        assert "C        192.168.1.0/24 is directly connected, GigabitEthernet0/0" in out
        assert "C        10.10.10.0/24 is directly connected, GigabitEthernet0/1" in out

    def test_local_routes_code_L(self):
        """L code for host /32 of interface IP."""
        emu = _rich_router()
        out = emu.execute("show ip route")["output"]
        assert "L        192.168.1.1/32 is directly connected, GigabitEthernet0/0" in out
        assert "L        10.10.10.1/32 is directly connected, GigabitEthernet0/1" in out

    def test_static_routes_code_S(self):
        """S code for static routes with [1/0] via format."""
        emu = _rich_router()
        out = emu.execute("show ip route")["output"]
        assert "S        172.16.0.0/16 [1/0] via 192.168.1.254" in out
        assert "S        10.20.0.0/16 [1/0] via 10.10.10.254" in out

    def test_default_route_S_star(self):
        """S* for default route (0.0.0.0/0) and Gateway of last resort line."""
        emu = _rich_router()
        out = emu.execute("show ip route")["output"]
        assert "Gateway of last resort is 192.168.1.1 to network 0.0.0.0" in out
        assert "S*       0.0.0.0/0 [1/0] via 192.168.1.1" in out

    def test_ospf_routes_code_O(self):
        """O code for OSPF routes with [110/metric] format."""
        emu = _rich_router()
        out = emu.execute("show ip route")["output"]
        assert "O        10.200.1.0/24 [110/2] via" in out

    def test_bgp_routes_code_B(self):
        """B code for BGP routes with [20/0] via format."""
        emu = _rich_router()
        out = emu.execute("show ip route")["output"]
        assert "B        192.168.100.0/24 [20/0] via" in out

    def test_ospf_filter(self):
        """show ip route ospf — only O routes, no S/B/C."""
        emu = _rich_router()
        out = emu.execute("show ip route ospf")["output"]
        assert "O        10.200.1.0/24 [110/2]" in out
        assert "S        172.16.0.0" not in out
        assert "B        192.168.100.0" not in out
        assert "C        " not in out

    def test_bgp_filter(self):
        """show ip route bgp — only B routes."""
        emu = _rich_router()
        out = emu.execute("show ip route bgp")["output"]
        assert "B        192.168.100.0/24 [20/0]" in out
        assert "O        10.200.1.0" not in out
        assert "S        " not in out

    def test_static_filter(self):
        """show ip route static — only S routes."""
        emu = _rich_router()
        out = emu.execute("show ip route static")["output"]
        assert "S        172.16.0.0/16" in out
        assert "C        " not in out
        assert "O        " not in out

    def test_connected_filter(self):
        """show ip route connected — only C routes."""
        emu = _rich_router()
        out = emu.execute("show ip route connected")["output"]
        assert "C        192.168.1.0/24 is directly connected" in out
        assert "S        " not in out

    def test_local_filter(self):
        """show ip route local — only L routes."""
        emu = _rich_router()
        out = emu.execute("show ip route local")["output"]
        assert "L        192.168.1.1/32 is directly connected" in out
        assert "C        " not in out
        assert "S        " not in out

    def test_route_abbreviations(self):
        """Short form 'sh ip ro' also works."""
        emu = _rich_router()
        for cmd in ("sh ip ro", "sh ip route", "show ip ro", "show ip route"):
            out = emu.execute(cmd)["output"]
            assert "Codes: L - local, C - connected" in out, f"Failed: {cmd}"
            assert "C        192.168.1.0/24 is directly connected" in out

    def test_no_routing_shows_default_gateway(self):
        """When ip routing is disabled, show default gateway instead of table."""
        emu = CiscoIOSEmulator(hostname="SW1")
        emu.execute("enable")
        emu.execute("conf t")
        emu.execute("no ip routing")
        emu.execute("ip default-gateway 10.0.0.1")
        emu.execute("end")
        out = emu.execute("show ip route")["output"]
        assert "Default gateway is 10.0.0.1" in out

    def test_route_lookup_by_ip(self):
        """show ip route <ip> — longest-prefix lookup."""
        emu = _rich_router()
        out = emu.execute("show ip route 172.16.5.10")["output"]
        assert "Routing entry for 172.16.0.0/16" in out
        assert "192.168.1.254" in out

        out2 = emu.execute("show ip route 192.168.1.50")["output"]
        assert "Routing entry for 192.168.1.0/24" in out2
        assert "connected" in out2


# ===========================================================================
# 2. show ip ospf neighbor — real IOS column format
# ===========================================================================

class TestShowIpOspfNeighbor(unittest.TestCase):

    def test_ospf_neighbor_header_columns(self):
        """Header must have: Neighbor ID, Pri, State, Dead Time, Address, Interface."""
        emu = _rich_router()
        out = emu.execute("show ip ospf neighbor")["output"]
        assert "Neighbor ID" in out
        assert "Pri" in out
        assert "State" in out
        assert "Dead Time" in out
        assert "Address" in out
        assert "Interface" in out

    def test_ospf_neighbor_state_full_bdr(self):
        """OSPF neighbor state must show FULL/BDR (real IOS format)."""
        emu = _rich_router()
        out = emu.execute("show ip ospf neighbor")["output"]
        assert "FULL/BDR" in out

    def test_ospf_neighbor_dead_time_format(self):
        """Dead Time must be in HH:MM:SS format."""
        emu = _rich_router()
        out = emu.execute("show ip ospf neighbor")["output"]
        import re
        assert re.search(r'\d{2}:\d{2}:\d{2}', out), "Dead Time not in HH:MM:SS format"

    def test_ospf_neighbor_interface_shown(self):
        """Interface column must show actual interface name."""
        emu = _rich_router()
        out = emu.execute("show ip ospf neighbor")["output"]
        assert "GigabitEthernet0/0" in out

    def test_ospf_neighbor_abbreviations(self):
        """sh ip ospf nei, show ip ospf neighbor all work."""
        emu = _rich_router()
        for cmd in ("sh ip ospf nei", "sh ip ospf neighbor", "show ip ospf nei", "show ip ospf neighbor"):
            out = emu.execute(cmd)["output"]
            assert "Neighbor ID" in out, f"Failed: {cmd}"
            assert "FULL/BDR" in out, f"Failed: {cmd}"

    def test_ospf_neighbor_no_ospf_error(self):
        """Without OSPF configured, appropriate message shown."""
        emu = CiscoIOSEmulator(hostname="R-NoOspf")
        emu.execute("enable")
        out = emu.execute("show ip ospf neighbor")["output"]
        assert "%" in out or "OSPF" in out or "sozlanmagan" in out

    def test_ospf_neighbor_address_in_output(self):
        """Neighbor IP address appears in output."""
        emu = _rich_router()
        out = emu.execute("show ip ospf neighbor")["output"]
        # Should show some IP as neighbor address
        import re
        assert re.search(r'\d+\.\d+\.\d+\.\d+', out)


# ===========================================================================
# 3. show ip bgp summary — real IOS column format
# ===========================================================================

class TestShowIpBgpSummary(unittest.TestCase):

    def test_bgp_summary_header_line(self):
        """BGP router identifier and local AS number line."""
        emu = _rich_router()
        out = emu.execute("show ip bgp summary")["output"]
        assert "BGP router identifier 1.1.1.1" in out
        assert "local AS number 65001" in out

    def test_bgp_summary_table_version(self):
        """BGP table version line present."""
        emu = _rich_router()
        out = emu.execute("show ip bgp summary")["output"]
        assert "BGP table version is" in out

    def test_bgp_summary_neighbor_column_headers(self):
        """Column headers: Neighbor, V, AS, MsgRcvd, MsgSent, TblVer, InQ, OutQ, Up/Down, State/PfxRcd."""
        emu = _rich_router()
        out = emu.execute("show ip bgp summary")["output"]
        assert "Neighbor" in out
        assert "AS" in out
        assert "MsgRcvd" in out
        assert "MsgSent" in out
        assert "Up/Down" in out
        assert "State/PfxRcd" in out

    def test_bgp_summary_neighbor_entries(self):
        """Both BGP neighbors appear with correct AS numbers."""
        emu = _rich_router()
        out = emu.execute("show ip bgp summary")["output"]
        assert "192.168.1.2" in out
        assert "65002" in out
        assert "10.10.10.2" in out
        assert "65003" in out

    def test_bgp_summary_abbreviations(self):
        """sh ip bgp sum, show ip bgp summary, show ip bgp all work."""
        emu = _rich_router()
        for cmd in ("sh ip bgp sum", "sh ip bgp summary", "show ip bgp sum", "show ip bgp summary", "show ip bgp"):
            out = emu.execute(cmd)["output"]
            assert "BGP router identifier" in out, f"Failed: {cmd}"
            assert "192.168.1.2" in out, f"Failed: {cmd}"

    def test_bgp_summary_no_bgp_error(self):
        """Without BGP configured, appropriate error shown."""
        emu = CiscoIOSEmulator(hostname="R-NoBgp")
        emu.execute("enable")
        out = emu.execute("show ip bgp summary")["output"]
        assert "%" in out or "BGP" in out

    def test_bgp_neighbor_shutdown_state(self):
        """Shut-down neighbor shows Idle (Admin) state."""
        emu = _rich_router()
        emu.execute("enable")
        emu.execute("conf t")
        emu.execute("router bgp 65001")
        emu.execute("neighbor 192.168.1.2 shutdown")
        emu.execute("end")
        out = emu.execute("show ip bgp summary")["output"]
        assert "Idle (Admin)" in out


# ===========================================================================
# 4. show vlan brief — VLAN/Name/Status/Ports table
# ===========================================================================

class TestShowVlanBrief(unittest.TestCase):

    def test_vlan_brief_header_columns(self):
        """Header: VLAN, Name, Status, Ports."""
        emu = _rich_router()
        out = emu.execute("show vlan brief")["output"]
        assert "VLAN" in out
        assert "Name" in out
        assert "Status" in out
        assert "Ports" in out

    def test_vlan_brief_separator_line(self):
        """Separator line of dashes after header."""
        emu = _rich_router()
        out = emu.execute("show vlan brief")["output"]
        lines = out.splitlines()
        # Second line should be separator dashes
        assert "----" in lines[1]

    def test_vlan_brief_default_vlan1(self):
        """VLAN 1 (default) always present."""
        emu = _rich_router()
        out = emu.execute("show vlan brief")["output"]
        assert "1" in out
        assert "default" in out

    def test_vlan_brief_configured_vlans(self):
        """Configured VLANs 10/20/30 appear with names."""
        emu = _rich_router()
        out = emu.execute("show vlan brief")["output"]
        assert "10" in out
        assert "MGMT" in out
        assert "20" in out
        assert "USERS" in out
        assert "30" in out
        assert "SERVERS" in out

    def test_vlan_brief_status_active(self):
        """All VLANs show 'active' status."""
        emu = _rich_router()
        out = emu.execute("show vlan brief")["output"]
        assert "active" in out

    def test_vlan_brief_abbreviations(self):
        """sh vlan, sh vlan br, show vlan brief all work."""
        emu = _rich_router()
        for cmd in ("sh vlan", "sh vlan br", "sh vlan brief", "show vlan", "show vlan brief"):
            out = emu.execute(cmd)["output"]
            assert "VLAN" in out and "Name" in out, f"Failed: {cmd}"
            assert "default" in out, f"Failed: {cmd}"

    def test_vlan_id_filter(self):
        """show vlan id 20 — filter by VLAN ID."""
        emu = _rich_router()
        out = emu.execute("show vlan id 20")["output"]
        assert "20" in out
        assert "USERS" in out

    def test_vlan_name_filter(self):
        """show vlan name SERVERS — filter by VLAN name."""
        emu = _rich_router()
        out = emu.execute("show vlan name SERVERS")["output"]
        assert "30" in out
        assert "SERVERS" in out

    def test_vlan_not_found_error(self):
        """Non-existent VLAN ID shows appropriate message."""
        emu = _rich_router()
        out = emu.execute("show vlan id 999")["output"]
        assert "not found" in out or "999" in out


# ===========================================================================
# 5. show spanning-tree — real IOS format
# ===========================================================================

class TestShowSpanningTree(unittest.TestCase):

    def test_spanning_tree_protocol_ieee(self):
        """'Spanning tree enabled protocol ieee' must appear."""
        emu = _rich_router()
        out = emu.execute("show spanning-tree")["output"]
        assert "Spanning tree enabled protocol ieee" in out

    def test_spanning_tree_vlan_header(self):
        """VLAN header (VLANxxxx) for each VLAN."""
        emu = _rich_router()
        out = emu.execute("show spanning-tree")["output"]
        assert "VLAN0001" in out

    def test_spanning_tree_root_id_section(self):
        """Root ID section with Priority and Address."""
        emu = _rich_router()
        out = emu.execute("show spanning-tree")["output"]
        assert "Root ID" in out
        assert "Priority" in out
        assert "Address" in out

    def test_spanning_tree_this_bridge_root(self):
        """'This bridge is the root' message present."""
        emu = _rich_router()
        out = emu.execute("show spanning-tree")["output"]
        assert "This bridge is the root" in out

    def test_spanning_tree_interface_table_headers(self):
        """Interface table: Role, Sts, Cost, Prio.Nbr, Type."""
        emu = _rich_router()
        out = emu.execute("show spanning-tree")["output"]
        assert "Role" in out
        assert "Sts" in out
        assert "Cost" in out
        assert "Prio.Nbr" in out

    def test_spanning_tree_interface_entries(self):
        """Up interfaces appear with Desg/FWD role/state."""
        emu = _rich_router()
        out = emu.execute("show spanning-tree")["output"]
        assert "Desg" in out
        assert "FWD" in out

    def test_spanning_tree_abbreviation(self):
        """'sh span' also works."""
        emu = _rich_router()
        for cmd in ("sh span", "sh spanning-tree", "show span", "show spanning-tree"):
            out = emu.execute(cmd)["output"]
            assert "Spanning tree enabled protocol ieee" in out, f"Failed: {cmd}"

    def test_spanning_tree_per_vlan(self):
        """Each configured VLAN gets its own STP block."""
        emu = _rich_router()
        out = emu.execute("show spanning-tree")["output"]
        assert "VLAN0001" in out
        assert "VLAN0010" in out
        assert "VLAN0020" in out
        assert "VLAN0030" in out


# ===========================================================================
# 6. show running-config sections
# ===========================================================================

class TestShowRunningConfigSections(unittest.TestCase):

    def test_running_config_full_format(self):
        """Full running-config: Building config header, Current config line."""
        emu = _rich_router()
        out = emu.execute("show running-config")["output"]
        lines = out.splitlines()
        assert lines[0] == "Building configuration..."
        assert lines[1] == ""
        assert lines[2].startswith("Current configuration : ")

    def test_running_config_hostname_section(self):
        """hostname line present."""
        emu = _rich_router()
        out = emu.execute("show running-config")["output"]
        assert "hostname R1" in out

    def test_running_config_interface_section(self):
        """Interface blocks in running-config."""
        emu = _rich_router()
        out = emu.execute("show running-config")["output"]
        assert "interface GigabitEthernet0/0" in out
        assert " description WAN-Uplink" in out
        assert " ip address 192.168.1.1 255.255.255.0" in out
        assert " no shutdown" in out

    def test_running_config_router_ospf_section(self):
        """router ospf block in running-config."""
        emu = _rich_router()
        out = emu.execute("show running-config")["output"]
        assert "router ospf 1" in out
        assert " router-id 1.1.1.1" in out
        assert " network 192.168.1.0 0.0.0.255 area 0" in out

    def test_running_config_router_bgp_section(self):
        """router bgp block in running-config."""
        emu = _rich_router()
        out = emu.execute("show running-config")["output"]
        assert "router bgp 65001" in out
        assert " bgp router-id 1.1.1.1" in out
        assert " neighbor 192.168.1.2 remote-as 65002" in out

    def test_running_config_ip_route_section(self):
        """ip route static entries in running-config."""
        emu = _rich_router()
        out = emu.execute("show running-config")["output"]
        assert "ip route 172.16.0.0 255.255.0.0 192.168.1.254" in out
        assert "ip route 10.20.0.0 255.255.0.0 10.10.10.254" in out
        assert "ip route 0.0.0.0 0.0.0.0 192.168.1.1" in out

    def test_running_config_access_list_section(self):
        """access-list entries in running-config."""
        emu = _rich_router()
        out = emu.execute("show running-config")["output"]
        assert "access-list 10 permit 10.10.10.0 0.0.0.255" in out
        assert "access-list 101 permit ip 10.0.0.0 0.255.255.255 any" in out
        assert "access-list 101 deny ip any any" in out

    def test_running_config_vlan_section(self):
        """vlan blocks with names in running-config."""
        emu = _rich_router()
        out = emu.execute("show running-config")["output"]
        assert "vlan 10" in out
        assert " name MGMT" in out
        assert "vlan 20" in out
        assert " name USERS" in out

    def test_running_config_interface_filter(self):
        """show running-config interface g0/0 — only that interface."""
        emu = _rich_router()
        out = emu.execute("show running-config interface GigabitEthernet0/0")["output"]
        assert "interface GigabitEthernet0/0" in out
        assert "description WAN-Uplink" in out
        assert "ip address 192.168.1.1 255.255.255.0" in out
        assert "interface GigabitEthernet0/1" not in out
        assert "router ospf" not in out

    def test_running_config_interface_filter_abbreviation(self):
        """sh run int g0/0 short form works."""
        emu = _rich_router()
        for cmd in ("sh run int g0/0", "sh run int GigabitEthernet0/0", "show run int g0/0"):
            out = emu.execute(cmd)["output"]
            assert "interface GigabitEthernet0/0" in out, f"Failed: {cmd}"
            assert "interface GigabitEthernet0/1" not in out, f"Failed: {cmd}"

    def test_running_config_pipe_include(self):
        """show running-config | include hostname."""
        emu = _rich_router()
        out = emu.execute("show running-config | include hostname")["output"]
        assert out.strip() == "hostname R1"

    def test_running_config_pipe_section_ospf(self):
        """show running-config | section router ospf — only OSPF block."""
        emu = _rich_router()
        out = emu.execute("show running-config | section router ospf")["output"]
        assert "router ospf 1" in out
        assert "network 192.168.1.0 0.0.0.255 area 0" in out
        assert "router bgp" not in out

    def test_running_config_pipe_begin_bgp(self):
        """show running-config | begin router bgp — from BGP block onward."""
        emu = _rich_router()
        out = emu.execute("show running-config | begin router bgp")["output"]
        assert out.startswith("router bgp 65001")

    def test_running_config_abbreviations(self):
        """sh run, sh running, show run, show running-config all work."""
        emu = _rich_router()
        for cmd in ("sh run", "sh running", "show run", "show running-config"):
            out = emu.execute(cmd)["output"]
            assert "hostname R1" in out, f"Failed: {cmd}"
            assert "Building configuration..." in out, f"Failed: {cmd}"


# ===========================================================================
# 7. Context-sensitive help ('?') — all modes
# ===========================================================================

class TestContextHelp(unittest.TestCase):

    def test_help_user_exec_toplevel(self):
        """In USER_EXEC, '?' shows enable, show, ping, etc."""
        emu = CiscoIOSEmulator()
        cmds = [h["command"] for h in emu.context_help("?")]
        assert "enable" in cmds
        assert "show" in cmds
        assert "ping" in cmds
        assert "traceroute" in cmds

    def test_help_priv_exec_toplevel(self):
        """In PRIV_EXEC, '?' shows configure terminal, show ip route, etc."""
        emu = CiscoIOSEmulator()
        emu.execute("enable")
        cmds = [h["command"] for h in emu.context_help("?")]
        assert "configure terminal" in cmds
        assert "show ip route" in cmds
        assert "show ip ospf neighbor" in cmds
        assert "show ip bgp summary" in cmds
        assert "show running-config" in cmds
        assert "write" in cmds

    def test_help_show_subcommands(self):
        """'show ?' shows available show subcommands including ip, running-config."""
        emu = CiscoIOSEmulator()
        emu.execute("enable")
        cmds = [h["command"] for h in emu.context_help("show ?")]
        assert "ip" in cmds
        assert "running-config" in cmds
        assert "version" in cmds
        assert "vlan" in cmds
        assert "spanning-tree" in cmds

    def test_help_show_ip_subcommands(self):
        """'show ip ?' shows route, interface, ospf, bgp, protocols."""
        emu = CiscoIOSEmulator()
        emu.execute("enable")
        cmds = [h["command"] for h in emu.context_help("show ip ?")]
        assert "route" in cmds
        assert "interface" in cmds
        assert "ospf" in cmds
        assert "bgp" in cmds
        assert "protocols" in cmds

    def test_help_show_ip_route_subcommands(self):
        """'show ip route ?' shows ospf, bgp, static, connected, local."""
        emu = CiscoIOSEmulator()
        emu.execute("enable")
        cmds = [h["command"] for h in emu.context_help("show ip route ?")]
        assert "ospf" in cmds
        assert "bgp" in cmds
        assert "static" in cmds
        assert "connected" in cmds
        assert "local" in cmds

    def test_help_prefix_filter(self):
        """'sh?' only returns commands starting with 'show'."""
        emu = CiscoIOSEmulator()
        emu.execute("enable")
        results = emu.context_help("sh?")
        assert all(h["command"].startswith("show") or h["command"].startswith("sh") for h in results)
        assert any(h["command"].startswith("show") for h in results)

    def test_help_show_r_prefix(self):
        """'show r?' only matches running-config (not route etc which are under show ip)."""
        emu = CiscoIOSEmulator()
        emu.execute("enable")
        results = emu.context_help("show r?")
        # Should only have running-config at this level
        cmds = [h["command"] for h in results]
        assert "running-config" in cmds

    def test_help_config_mode_do_show(self):
        """In CONFIG mode, 'do show ?' shows same as priv_exec show."""
        emu = CiscoIOSEmulator()
        emu.execute("enable")
        emu.execute("conf t")
        cmds = [h["command"] for h in emu.context_help("do show ?")]
        assert "running-config" in cmds
        assert "ip" in cmds

    def test_help_config_mode_no_command(self):
        """In CONFIG mode, 'no ?' shows available no commands."""
        emu = CiscoIOSEmulator()
        emu.execute("enable")
        emu.execute("conf t")
        cmds = [h["command"] for h in emu.context_help("no ?")]
        assert "hostname" in cmds
        assert "ip" in cmds
        assert "router" in cmds

    def test_help_config_if_no_command(self):
        """In CONFIG_IF mode, 'no ?' shows interface-level no commands."""
        emu = CiscoIOSEmulator()
        emu.execute("enable")
        emu.execute("conf t")
        emu.execute("interface GigabitEthernet0/0")
        cmds = [h["command"] for h in emu.context_help("no ?")]
        assert "shutdown" in cmds
        assert "ip" in cmds
        assert "description" in cmds

    def test_help_int_prefix_shows_interfaces(self):
        """'int g?' in config mode shows GigabitEthernet interfaces."""
        emu = CiscoIOSEmulator()
        emu.execute("enable")
        emu.execute("conf t")
        cmds = [h["command"] for h in emu.context_help("int g?")]
        assert any("GigabitEthernet0/" in c for c in cmds)

    def test_help_unrecognized_prefix_empty(self):
        """'nonexistent?' returns empty list."""
        emu = CiscoIOSEmulator()
        assert emu.context_help("nonexistentcmd?") == []

    def test_help_ospf_router_subcommands(self):
        """'show ip ospf ?' shows database, interface, neighbor."""
        emu = CiscoIOSEmulator()
        emu.execute("enable")
        cmds = [h["command"] for h in emu.context_help("show ip ospf ?")]
        assert "neighbor" in cmds
        assert "database" in cmds
        assert "interface" in cmds

    def test_help_bgp_subcommands(self):
        """'show ip bgp ?' shows summary, neighbors."""
        emu = CiscoIOSEmulator()
        emu.execute("enable")
        cmds = [h["command"] for h in emu.context_help("show ip bgp ?")]
        assert "summary" in cmds
        assert "neighbors" in cmds

    def test_help_vlan_subcommands(self):
        """'show vlan ?' shows brief, id, name."""
        emu = CiscoIOSEmulator()
        emu.execute("enable")
        cmds = [h["command"] for h in emu.context_help("show vlan ?")]
        assert "brief" in cmds
        assert "id" in cmds
        assert "name" in cmds


# ===========================================================================
# 8. Tab-completion in all modes
# ===========================================================================

class TestTabCompletion(unittest.TestCase):

    def test_tab_sh_to_show(self):
        """'sh' tab-completes to 'show '."""
        emu = CiscoIOSEmulator()
        completed, candidates = emu.complete("sh")
        assert completed == "show "
        assert "show" in candidates

    def test_tab_conf_to_configure(self):
        """'conf' tab-completes to 'configure '."""
        emu = CiscoIOSEmulator()
        emu.execute("enable")
        completed, candidates = emu.complete("conf")
        assert completed == "configure "

    def test_tab_configure_t_to_terminal(self):
        """'configure t' tab-completes to 'configure terminal '."""
        emu = CiscoIOSEmulator()
        emu.execute("enable")
        completed, candidates = emu.complete("configure t")
        assert completed == "configure terminal "

    def test_tab_show_ip_int_to_interface(self):
        """'show ip int' tab-completes to 'show ip interface '."""
        emu = CiscoIOSEmulator()
        emu.execute("enable")
        completed, candidates = emu.complete("show ip int")
        assert completed == "show ip interface "

    def test_tab_router_o_to_ospf(self):
        """In config mode, 'router o' tab-completes to 'router ospf '."""
        emu = CiscoIOSEmulator()
        emu.execute("enable")
        emu.execute("configure terminal")
        completed, candidates = emu.complete("router o")
        assert completed == "router ospf "

    def test_tab_no_sh_to_shutdown(self):
        """In config-if, 'no sh' tab-completes to 'no shutdown '."""
        emu = CiscoIOSEmulator()
        emu.execute("enable")
        emu.execute("configure terminal")
        emu.execute("interface GigabitEthernet0/0")
        completed, candidates = emu.complete("no sh")
        assert completed == "no shutdown "

    def test_tab_int_g_multiple_candidates(self):
        """'int g' in config mode: multiple GigabitEthernet candidates."""
        emu = CiscoIOSEmulator()
        emu.execute("enable")
        emu.execute("configure terminal")
        completed, candidates = emu.complete("int g")
        assert len(candidates) >= 3
        assert all("GigabitEthernet" in c for c in candidates)

    def test_tab_do_show_in_config(self):
        """In config mode, 'do show r' tab-completes to 'do show running-config '."""
        emu = CiscoIOSEmulator()
        emu.execute("enable")
        emu.execute("configure terminal")
        completed, candidates = emu.complete("do show r")
        assert "running-config" in candidates

    def test_tab_no_match_returns_empty(self):
        """Non-matching prefix returns empty candidates."""
        emu = CiscoIOSEmulator()
        emu.execute("enable")
        _, candidates = emu.complete("zzzznonexistent")
        assert candidates == []

    def test_tab_show_ip_route_subcommands(self):
        """'show ip route ' completes with ospf, bgp, static, connected, local."""
        emu = CiscoIOSEmulator()
        emu.execute("enable")
        completed, candidates = emu.complete("show ip route ")
        assert "ospf" in candidates
        assert "bgp" in candidates
        assert "static" in candidates
        assert "connected" in candidates

    def test_tab_show_vlan(self):
        """'show v' completes to 'show vlan ' or 'show version '."""
        emu = CiscoIOSEmulator()
        emu.execute("enable")
        _, candidates = emu.complete("show v")
        assert any(c.startswith("v") for c in candidates)


# ===========================================================================
# 9. 'do show' in config sub-modes
# ===========================================================================

class TestDoShowInConfigModes(unittest.TestCase):

    def test_do_show_ip_route_in_config(self):
        """'do show ip route' in CONFIG returns route table, stays in config."""
        emu = _rich_router()
        emu.execute("enable")
        emu.execute("conf t")
        assert emu.mode == PromptMode.CONFIG
        res = emu.execute("do show ip route")
        assert "Codes: L - local" in res["output"]
        assert emu.mode == PromptMode.CONFIG

    def test_do_show_running_config_in_config_if(self):
        """'do show running-config' in CONFIG_IF returns config, stays in config-if."""
        emu = _rich_router()
        emu.execute("enable")
        emu.execute("conf t")
        emu.execute("interface GigabitEthernet0/0")
        assert emu.mode == PromptMode.CONFIG_IF
        res = emu.execute("do show running-config")
        assert "hostname R1" in res["output"]
        assert emu.mode == PromptMode.CONFIG_IF

    def test_do_show_ip_ospf_neighbor_in_ospf_mode(self):
        """'do show ip ospf neighbor' in CONFIG_ROUTER_OSPF."""
        emu = _rich_router()
        emu.execute("enable")
        emu.execute("conf t")
        emu.execute("router ospf 1")
        assert emu.mode == PromptMode.CONFIG_ROUTER_OSPF
        res = emu.execute("do show ip ospf neighbor")
        assert "Neighbor ID" in res["output"]
        assert emu.mode == PromptMode.CONFIG_ROUTER_OSPF

    def test_do_show_ip_bgp_summary_in_bgp_mode(self):
        """'do show ip bgp summary' in CONFIG_ROUTER_BGP."""
        emu = _rich_router()
        emu.execute("enable")
        emu.execute("conf t")
        emu.execute("router bgp 65001")
        assert emu.mode == PromptMode.CONFIG_ROUTER_BGP
        res = emu.execute("do show ip bgp summary")
        assert "BGP router identifier" in res["output"]
        assert emu.mode == PromptMode.CONFIG_ROUTER_BGP

    def test_do_show_vlan_in_vlan_mode(self):
        """'do show vlan brief' in CONFIG_VLAN mode."""
        emu = _rich_router()
        emu.execute("enable")
        emu.execute("conf t")
        emu.execute("vlan 99")
        assert emu.mode == PromptMode.CONFIG_VLAN
        res = emu.execute("do show vlan brief")
        assert "VLAN" in res["output"]
        assert emu.mode == PromptMode.CONFIG_VLAN

    def test_do_show_spanning_tree_in_config(self):
        """'do show spanning-tree' in CONFIG mode."""
        emu = _rich_router()
        emu.execute("enable")
        emu.execute("conf t")
        res = emu.execute("do show spanning-tree")
        assert "Spanning tree enabled protocol ieee" in res["output"]
        assert emu.mode == PromptMode.CONFIG

    def test_do_show_version_in_line_mode(self):
        """'do show version' in CONFIG_LINE mode."""
        emu = _rich_router()
        emu.execute("enable")
        emu.execute("conf t")
        emu.execute("line vty 0 4")
        assert emu.mode == PromptMode.CONFIG_LINE
        res = emu.execute("do show version")
        assert "Cisco IOS Software" in res["output"]
        assert emu.mode == PromptMode.CONFIG_LINE

    def test_do_cannot_be_used_in_user_exec(self):
        """'do show' in USER_EXEC is invalid."""
        emu = CiscoIOSEmulator()
        assert emu.mode == PromptMode.USER_EXEC
        res = emu.execute("do show version")
        assert "Invalid input" in res["output"] or "%" in res["output"]
        assert emu.mode == PromptMode.USER_EXEC

    def test_do_cannot_be_used_in_priv_exec(self):
        """'do show' in PRIV_EXEC is invalid (do is config-mode only)."""
        emu = CiscoIOSEmulator()
        emu.execute("enable")
        assert emu.mode == PromptMode.PRIV_EXEC
        res = emu.execute("do show version")
        assert "Invalid input" in res["output"] or "%" in res["output"]
        assert emu.mode == PromptMode.PRIV_EXEC


# ===========================================================================
# 10. 'no' variants — comprehensive
# ===========================================================================

class TestNoVariants(unittest.TestCase):

    def test_no_hostname_resets_to_router(self):
        """'no hostname' resets hostname to 'Router'."""
        emu = CiscoIOSEmulator(hostname="R1")
        emu.execute("enable")
        emu.execute("conf t")
        emu.execute("hostname Edge")
        assert emu.hostname == "Edge"
        emu.execute("no hostname")
        assert emu.hostname == "Router"

    def test_no_ip_route_removes_specific_route(self):
        """'no ip route' removes the matching static route."""
        emu = CiscoIOSEmulator()
        emu.execute("enable")
        emu.execute("conf t")
        emu.execute("ip route 10.0.0.0 255.0.0.0 192.168.1.1")
        emu.execute("ip route 172.16.0.0 255.255.0.0 192.168.1.2")
        assert len(emu.static_routes) == 2
        emu.execute("no ip route 10.0.0.0 255.0.0.0 192.168.1.1")
        assert len(emu.static_routes) == 1
        assert emu.static_routes[0]["prefix"] == "172.16.0.0"

    def test_no_router_ospf_removes_ospf(self):
        """'no router ospf' removes all OSPF configuration."""
        emu = CiscoIOSEmulator()
        emu.execute("enable")
        emu.execute("conf t")
        emu.execute("router ospf 1")
        emu.execute("network 10.0.0.0 0.255.255.255 area 0")
        emu.execute("exit")
        assert emu.ospf_process_id == 1
        assert len(emu.ospf_networks) == 1
        emu.execute("no router ospf")
        assert emu.ospf_process_id is None
        assert len(emu.ospf_networks) == 0

    def test_no_router_bgp_removes_bgp(self):
        """'no router bgp' removes all BGP configuration."""
        emu = CiscoIOSEmulator()
        emu.execute("enable")
        emu.execute("conf t")
        emu.execute("router bgp 65001")
        emu.execute("neighbor 10.0.0.2 remote-as 65002")
        emu.execute("exit")
        assert emu.bgp_asn == 65001
        emu.execute("no router bgp")
        assert emu.bgp_asn is None
        assert len(emu.bgp_neighbors) == 0

    def test_no_access_list_removes_acl(self):
        """'no access-list N' removes that ACL."""
        emu = CiscoIOSEmulator()
        emu.execute("enable")
        emu.execute("conf t")
        emu.execute("access-list 10 permit 10.0.0.0 0.255.255.255")
        assert 10 in emu.access_lists
        emu.execute("no access-list 10")
        assert 10 not in emu.access_lists

    def test_no_vlan_removes_vlan(self):
        """'no vlan N' removes VLAN from database (except VLAN 1)."""
        emu = CiscoIOSEmulator()
        emu.execute("enable")
        emu.execute("conf t")
        emu.execute("vlan 50")
        emu.execute("name TEST")
        emu.execute("exit")
        assert 50 in emu.vlans
        emu.execute("no vlan 50")
        assert 50 not in emu.vlans

    def test_no_vlan_1_not_removable(self):
        """'no vlan 1' keeps VLAN 1 (cannot be removed)."""
        emu = CiscoIOSEmulator()
        emu.execute("enable")
        emu.execute("conf t")
        emu.execute("no vlan 1")
        assert 1 in emu.vlans

    def test_no_shutdown_brings_interface_up(self):
        """'no shutdown' in interface config brings interface up."""
        emu = CiscoIOSEmulator()
        emu.execute("enable")
        emu.execute("conf t")
        emu.execute("interface GigabitEthernet0/0")
        emu.execute("shutdown")
        assert emu.interfaces["GigabitEthernet0/0"].status == "administratively down"
        emu.execute("no shutdown")
        assert emu.interfaces["GigabitEthernet0/0"].status == "up"
        assert emu.interfaces["GigabitEthernet0/0"].is_up is True

    def test_no_ip_address_clears_interface_ip(self):
        """'no ip address' clears the interface IP."""
        emu = CiscoIOSEmulator()
        emu.execute("enable")
        emu.execute("conf t")
        emu.execute("interface GigabitEthernet0/0")
        emu.execute("ip address 10.0.0.1 255.255.255.0")
        assert emu.interfaces["GigabitEthernet0/0"].ip_address == "10.0.0.1"
        emu.execute("no ip address")
        assert emu.interfaces["GigabitEthernet0/0"].ip_address == "unassigned"

    def test_no_description_clears_description(self):
        """'no description' clears interface description."""
        emu = CiscoIOSEmulator()
        emu.execute("enable")
        emu.execute("conf t")
        emu.execute("interface GigabitEthernet0/0")
        emu.execute("description My Link")
        assert emu.interfaces["GigabitEthernet0/0"].description == "My Link"
        emu.execute("no description")
        assert emu.interfaces["GigabitEthernet0/0"].description == ""

    def test_no_ospf_network_removes_one_network(self):
        """'no network' in OSPF config removes that specific network."""
        emu = CiscoIOSEmulator()
        emu.execute("enable")
        emu.execute("conf t")
        emu.execute("router ospf 1")
        emu.execute("network 10.0.0.0 0.255.255.255 area 0")
        emu.execute("network 192.168.0.0 0.0.0.255 area 1")
        assert len(emu.ospf_networks) == 2
        emu.execute("no network 10.0.0.0 0.255.255.255 area 0")
        assert len(emu.ospf_networks) == 1
        assert emu.ospf_networks[0]["network"] == "192.168.0.0"

    def test_no_bgp_neighbor(self):
        """'no neighbor X.X.X.X' removes that BGP neighbor."""
        emu = CiscoIOSEmulator()
        emu.execute("enable")
        emu.execute("conf t")
        emu.execute("router bgp 65001")
        emu.execute("neighbor 10.0.0.2 remote-as 65002")
        emu.execute("neighbor 10.0.0.3 remote-as 65003")
        assert len(emu.bgp_neighbors) == 2
        emu.execute("no neighbor 10.0.0.2")
        assert len(emu.bgp_neighbors) == 1
        assert emu.bgp_neighbors[0]["peer_ip"] == "10.0.0.3"

    def test_no_service_password_encryption(self):
        """'no service password-encryption' disables encryption."""
        emu = CiscoIOSEmulator()
        emu.execute("enable")
        emu.execute("conf t")
        emu.execute("service password-encryption")
        assert emu.service_password_encryption is True
        emu.execute("no service password-encryption")
        assert emu.service_password_encryption is False

    def test_no_ip_routing(self):
        """'no ip routing' disables routing."""
        emu = CiscoIOSEmulator()
        emu.execute("enable")
        emu.execute("conf t")
        assert emu.ip_routing is True
        emu.execute("no ip routing")
        assert emu.ip_routing is False
        # ip routing re-enable
        emu.execute("ip routing")
        assert emu.ip_routing is True

    def test_no_banner_motd(self):
        """'no banner motd' removes the banner."""
        emu = CiscoIOSEmulator()
        emu.execute("enable")
        emu.execute("conf t")
        emu.execute("banner motd #Authorized only#")
        assert emu.banner_motd is not None
        emu.execute("no banner motd")
        assert emu.banner_motd is None

    def test_no_enable_secret(self):
        """'no enable secret' removes the secret."""
        emu = CiscoIOSEmulator()
        emu.execute("enable")
        emu.execute("conf t")
        emu.execute("enable secret cisco123")
        assert emu.enable_secret == "cisco123"
        emu.execute("no enable secret")
        assert emu.enable_secret is None


# ===========================================================================
# 11. show access-lists
# ===========================================================================

class TestShowAccessLists(unittest.TestCase):

    def test_show_access_lists_standard(self):
        """Standard IP access list (1-99) labeled 'Standard IP access list'."""
        emu = _rich_router()
        out = emu.execute("show access-lists")["output"]
        assert "Standard IP access list 10" in out
        assert "10 permit 10.10.10.0 0.0.0.255" in out

    def test_show_access_lists_extended(self):
        """Extended IP access list (100-199) labeled 'Extended IP access list'."""
        emu = _rich_router()
        out = emu.execute("show access-lists")["output"]
        assert "Extended IP access list 101" in out
        assert "10 permit ip 10.0.0.0 0.255.255.255 any" in out
        assert "20 deny ip any any" in out

    def test_show_access_lists_multiple_rules_numbered(self):
        """Rules numbered by 10, 20, 30..."""
        emu = CiscoIOSEmulator()
        emu.execute("enable")
        emu.execute("conf t")
        emu.execute("access-list 10 permit host 10.0.0.1")
        emu.execute("access-list 10 permit host 10.0.0.2")
        emu.execute("access-list 10 deny any")
        emu.execute("end")
        out = emu.execute("show access-lists")["output"]
        assert "    10 " in out  # rule 10
        assert "    20 " in out  # rule 20
        assert "    30 " in out  # rule 30

    def test_show_access_lists_empty(self):
        """No ACLs configured — empty output."""
        emu = CiscoIOSEmulator()
        emu.execute("enable")
        out = emu.execute("show access-lists")["output"]
        assert out == ""

    def test_show_access_lists_running_config_includes_acl(self):
        """ACL entries appear in running-config."""
        emu = _rich_router()
        out = emu.execute("show running-config")["output"]
        assert "access-list 10 permit 10.10.10.0 0.0.0.255" in out
        assert "access-list 101 deny ip any any" in out


# ===========================================================================
# 12. Full integration: config → show → no → verify
# ===========================================================================

class TestIntegrationFlows(unittest.TestCase):

    def test_configure_ospf_then_show_route_has_O_code(self):
        """After OSPF config, show ip route includes O routes."""
        emu = CiscoIOSEmulator(hostname="R-Int")
        emu.execute("enable")
        emu.execute("conf t")
        emu.execute("interface GigabitEthernet0/0")
        emu.execute("ip address 10.1.1.1 255.255.255.0")
        emu.execute("no shutdown")
        emu.execute("exit")
        emu.execute("router ospf 1")
        emu.execute("network 10.1.1.0 0.0.0.255 area 0")
        emu.execute("end")
        out = emu.execute("show ip route")["output"]
        assert "O        10.200.1.0/24 [110/2]" in out

    def test_configure_bgp_then_show_bgp_summary(self):
        """After BGP config, show ip bgp summary shows neighbor."""
        emu = CiscoIOSEmulator(hostname="R-BGP")
        emu.execute("enable")
        emu.execute("conf t")
        emu.execute("router bgp 65100")
        emu.execute("neighbor 172.16.0.2 remote-as 65200")
        emu.execute("end")
        out = emu.execute("show ip bgp summary")["output"]
        assert "local AS number 65100" in out
        assert "172.16.0.2" in out
        assert "65200" in out

    def test_configure_vlan_then_show_vlan_brief(self):
        """After VLAN config, show vlan brief includes new VLAN."""
        emu = CiscoIOSEmulator(hostname="SW-Int")
        emu.execute("enable")
        emu.execute("conf t")
        emu.execute("vlan 100")
        emu.execute("name FINANCE")
        emu.execute("exit")
        emu.execute("end")
        out = emu.execute("show vlan brief")["output"]
        assert "100" in out
        assert "FINANCE" in out

    def test_no_ospf_removes_O_routes(self):
        """After 'no router ospf', O routes disappear from show ip route."""
        emu = CiscoIOSEmulator(hostname="R-NoOSPF")
        emu.execute("enable")
        emu.execute("conf t")
        emu.execute("interface GigabitEthernet0/0")
        emu.execute("ip address 10.0.0.1 255.255.255.0")
        emu.execute("no shutdown")
        emu.execute("exit")
        emu.execute("router ospf 1")
        emu.execute("network 10.0.0.0 0.0.0.255 area 0")
        emu.execute("exit")
        # Verify O route present
        out1 = emu.execute("show ip route")["output"]
        assert "O        10.200.1.0/24" in out1
        # Remove OSPF
        emu.execute("no router ospf")
        emu.execute("end")
        out2 = emu.execute("show ip route")["output"]
        assert "O        " not in out2

    def test_full_running_config_round_trip(self):
        """Full config → sync_to_device_dict → from_device_dict round trip."""
        emu = _rich_router()
        dev = emu.sync_to_device_dict()
        emu2 = CiscoIOSEmulator.from_device_dict(dev)
        assert emu2.hostname == "R1"
        assert emu2.ospf_process_id == 1
        assert emu2.bgp_asn == 65001
        assert len(emu2.static_routes) == 3
        # Verify running config of emu2 (must be in priv_exec to run show running-config)
        emu2.execute("enable")
        out = emu2.execute("show running-config")["output"]
        assert "hostname R1" in out
        assert "router ospf 1" in out
        assert "router bgp 65001" in out

    def test_show_spanning_tree_after_vlan_removal(self):
        """After removing a VLAN, it no longer appears in spanning-tree."""
        emu = CiscoIOSEmulator(hostname="SW-STP")
        emu.execute("enable")
        emu.execute("conf t")
        emu.execute("vlan 50")
        emu.execute("name TEST50")
        emu.execute("exit")
        out1 = emu.execute("show spanning-tree")["output"]
        assert "VLAN0050" in out1
        emu.execute("no vlan 50")
        emu.execute("end")
        out2 = emu.execute("show spanning-tree")["output"]
        assert "VLAN0050" not in out2


if __name__ == "__main__":
    unittest.main()
