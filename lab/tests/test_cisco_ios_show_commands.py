"""Comprehensive tests for Cisco IOS show commands and verification engine.

Tests all required show commands, standard abbreviations, filter options,
incomplete command handling, and invalid command error markers.
"""

import unittest
from lab.cli.cisco_ios import CiscoIOSEmulator


def get_configured_router():
    """Helper that returns an emulator instance with rich state (interfaces, OSPF, BGP, routes)."""
    emu = CiscoIOSEmulator(hostname="Edge-R1")
    emu.execute("enable")
    emu.execute("configure terminal")
    # Interface configuration
    emu.execute("interface GigabitEthernet0/0")
    emu.execute("ip address 192.168.1.1 255.255.255.0")
    emu.execute("description Uplink-ISP")
    emu.execute("no shutdown")
    emu.execute("exit")

    emu.execute("interface GigabitEthernet0/1")
    emu.execute("ip address 10.10.1.1 255.255.255.0")
    emu.execute("encapsulation dot1q 100")
    emu.execute("no shutdown")
    emu.execute("exit")

    # Routing configuration
    emu.execute("router ospf 1")
    emu.execute("network 10.10.1.0 0.0.0.255 area 0")
    emu.execute("exit")

    emu.execute("router bgp 65001")
    emu.execute("neighbor 192.168.1.2 remote-as 65002")
    emu.execute("exit")

    emu.execute("ip route 172.16.0.0 255.255.0.0 192.168.1.254")
    emu.execute("end")
    return emu


# ==============================================================================
# 1. show ip interface brief & abbreviations
# ==============================================================================

class TestCiscoIOSShowCommands(unittest.TestCase):
    def test_show_ip_interface_brief_abbreviations(self):
        r = get_configured_router()
        abbreviations = [
            "sh ip int br",
            "sh ip int brief",
            "sh ip brief",
            "sh int br",
            "show ip int br",
            "show ip int brief",
            "show ip brief",
            "show int br",
            "show int brief",
            "show ip interface brief",
        ]

        for cmd in abbreviations:
            res = r.execute(cmd)
            out = res["output"]
            assert "Interface" in out, f"Failed for cmd: {cmd}"
            assert "IP-Address" in out, f"Failed for cmd: {cmd}"
            assert "Status" in out, f"Failed for cmd: {cmd}"
            assert "Protocol" in out, f"Failed for cmd: {cmd}"
            assert "GigabitEthernet0/0" in out, f"Failed for cmd: {cmd}"
            assert "192.168.1.1" in out, f"Failed for cmd: {cmd}"
            assert "up" in out, f"Failed for cmd: {cmd}"


    # ==============================================================================
    # 2. show ip route & protocol filters
    # ==============================================================================

    def test_show_ip_route_unfiltered(self):
        r = get_configured_router()
        for cmd in ("sh ip ro", "sh ip route", "show ip ro", "show ip route"):
            res = r.execute(cmd)
            out = res["output"]
            assert "Codes: L - local, C - connected, S - static" in out
            assert "192.168.1.0/24 is directly connected" in out
            assert "L        192.168.1.1/32 is directly connected" in out
            assert "172.16.0.0/16 [1/0] via 192.168.1.254" in out
            assert "10.200.1.0/24" in out
            assert "192.168.100.0/24" in out


    def test_show_ip_route_ospf_filter(self):
        r = get_configured_router()
        for cmd in ("sh ip route ospf", "sh ip ro ospf", "show ip route ospf", "sh ip ro o"):
            res = r.execute(cmd)
            out = res["output"]
            assert "O        10.200.1.0/24" in out
            assert "S        172.16.0.0" not in out
            assert "B        192.168.100.0" not in out


    def test_show_ip_route_bgp_filter(self):
        r = get_configured_router()
        for cmd in ("sh ip route bgp", "sh ip ro bgp", "show ip route bgp", "sh ip ro b"):
            res = r.execute(cmd)
            out = res["output"]
            assert "B        192.168.100.0/24" in out
            assert "O        10.200.1.0" not in out
            assert "S        172.16.0.0" not in out


    def test_show_ip_route_connected_filter(self):
        r = get_configured_router()
        for cmd in ("sh ip route connected", "sh ip ro connected", "sh ip ro conn", "sh ip ro c"):
            res = r.execute(cmd)
            out = res["output"]
            assert "C        192.168.1.0/24 is directly connected" in out
            assert "C        1.1.1.1/32 is directly connected, Loopback0" in out
            assert "O        10.200.1.0" not in out
            assert "B        192.168.100.0" not in out


    def test_show_ip_route_static_filter(self):
        r = get_configured_router()
        for cmd in ("sh ip route static", "sh ip ro static", "sh ip ro s"):
            res = r.execute(cmd)
            out = res["output"]
            assert "S        172.16.0.0/16" in out
            assert "O        10.200.1.0" not in out
            assert "B        192.168.100.0" not in out


    # ==============================================================================
    # 3. show running-config & interface filter
    # ==============================================================================

    def test_show_running_config_full(self):
        r = get_configured_router()
        for cmd in ("sh run", "sh running", "show run", "show running-config"):
            res = r.execute(cmd)
            out = res["output"]
            assert "Building configuration..." in out
            assert "hostname Edge-R1" in out
            assert "interface GigabitEthernet0/0" in out
            assert "router ospf 1" in out
            assert "router bgp 65001" in out


    def test_show_running_config_interface(self):
        r = get_configured_router()
        # Test abbreviations: sh run int g0/0, sh run int GigabitEthernet0/0, sh run interface g0/1
        for cmd in (
            "sh run int g0/0",
            "sh run int GigabitEthernet0/0",
            "show run int g0/0",
            "show running-config interface GigabitEthernet0/0",
        ):
            res = r.execute(cmd)
            out = res["output"]
            assert "interface GigabitEthernet0/0" in out
            assert "description Uplink-ISP" in out
            assert "ip address 192.168.1.1 255.255.255.0" in out
            assert "interface GigabitEthernet0/1" not in out
            assert "router ospf" not in out

        # Test VLAN interface
        res_vlan = r.execute("sh run int g0/1")
        assert "encapsulation dot1Q 100" in res_vlan["output"]

        # Incomplete int specification
        res_inc = r.execute("sh run int")
        assert "% Incomplete command." in res_inc["output"]

        # Non-existent interface
        res_err = r.execute("sh run int eth99")
        assert "% Invalid input detected at '^' marker." in res_err["output"]


    # ==============================================================================
    # 4. show startup-config
    # ==============================================================================

    def test_show_startup_config(self):
        r = get_configured_router()
        for cmd in ("sh start", "sh startup", "show start", "show startup-config"):
            res = r.execute(cmd)
            out = res["output"]
            assert "Using 1420 out of 262136 bytes" in out
            assert "hostname Edge-R1" in out
            assert "interface GigabitEthernet0/0" in out


    # ==============================================================================
    # 5. show version
    # ==============================================================================

    def test_show_version(self):
        r = get_configured_router()
        for cmd in ("sh ver", "show ver", "sh version", "show version"):
            res = r.execute(cmd)
            out = res["output"]
            assert "Cisco IOS Software" in out
            assert "Version 15.7(3)M" in out
            assert "Edge-R1 uptime is" in out
            assert "c7200-adventerprisek9-mz" in out


    # ==============================================================================
    # 6. show ip ospf neighbor
    # ==============================================================================

    def test_show_ip_ospf_neighbor(self):
        r = get_configured_router()
        for cmd in ("sh ip ospf nei", "sh ip ospf neighbor", "show ip ospf nei", "show ip ospf neighbor"):
            res = r.execute(cmd)
            out = res["output"]
            assert "Neighbor ID" in out
            assert "FULL/BDR" in out
            assert "192.168.1.2" in out
            assert "GigabitEthernet0/0" in out


    # ==============================================================================
    # 7. show ip bgp summary
    # ==============================================================================

    def test_show_ip_bgp_summary(self):
        r = get_configured_router()
        for cmd in ("sh ip bgp sum", "sh ip bgp", "show ip bgp sum", "show ip bgp summary", "show ip bgp"):
            res = r.execute(cmd)
            out = res["output"]
            assert "BGP router identifier" in out
            assert "local AS number 65001" in out
            assert "192.168.1.2" in out
            assert "65002" in out


    # ==============================================================================
    # 8. show vlan
    # ==============================================================================

    def test_show_vlan(self):
        r = get_configured_router()
        for cmd in ("sh vlan", "sh vlan br", "sh vlan brief", "show vlan", "show vlan brief"):
            res = r.execute(cmd)
            out = res["output"]
            assert "VLAN" in out
            assert "Name" in out
            assert "Status" in out
            assert "Ports" in out
            assert "1" in out
            assert "default" in out
            assert "100" in out
            assert "VLAN0100" in out


    # ==============================================================================
    # 9. show mac address-table
    # ==============================================================================

    def test_show_mac_address_table(self):
        r = get_configured_router()
        for cmd in ("sh mac", "sh mac addr", "sh mac-address-table", "show mac", "show mac address-table"):
            res = r.execute(cmd)
            out = res["output"]
            assert "Mac Address Table" in out
            assert "Mac Address" in out
            assert "DYNAMIC" in out
            assert "Total Mac Addresses" in out


    # ==============================================================================
    # 10. show arp
    # ==============================================================================

    def test_show_arp(self):
        r = get_configured_router()
        for cmd in ("sh arp", "sh ip arp", "show arp", "show ip arp"):
            res = r.execute(cmd)
            out = res["output"]
            assert "Protocol" in out
            assert "Address" in out
            assert "Hardware Addr" in out
            assert "Type" in out
            assert "Interface" in out
            assert "192.168.1.1" in out
            assert "ARPA" in out


    # ==============================================================================
    # 11. show interfaces [name]
    # ==============================================================================

    def test_show_interfaces_all(self):
        r = get_configured_router()
        for cmd in ("sh int", "show int", "show interfaces"):
            res = r.execute(cmd)
            out = res["output"]
            assert "GigabitEthernet0/0 is up, line protocol is up" in out
            assert "MTU 1500 bytes" in out
            assert "Full-duplex" in out
            assert "Loopback0 is up" in out


    def test_show_interfaces_specific(self):
        r = get_configured_router()
        for cmd in ("sh int g0/0", "show int GigabitEthernet0/0", "show interfaces GigabitEthernet0/0"):
            res = r.execute(cmd)
            out = res["output"]
            assert "GigabitEthernet0/0 is up, line protocol is up" in out
            assert "Description: Uplink-ISP" in out
            assert "Internet address is 192.168.1.1/24" in out
            assert "GigabitEthernet0/1 is" not in out

        # Loopback interface uses Loopback hardware/encapsulation, not GigabitEthernet
        res_lo = r.execute("show interfaces Loopback0")
        lo_out = res_lo["output"]
        assert "Hardware is Loopback" in lo_out
        assert "Encapsulation LOOPBACK" in lo_out
        assert "Internet address is 1.1.1.1/32" in lo_out
        assert "media type is RJ45" not in lo_out

        # Shutdown interface reports 0 input/output rate
        res_g2 = r.execute("show interfaces GigabitEthernet0/2")
        assert "5 minute input rate 0 bits/sec, 0 packets/sec" in res_g2["output"]

        # Non-existent interface returns invalid marker error
        res_err = r.execute("sh int NonExistent123")
        assert "% Invalid input detected at '^' marker." in res_err["output"]


    # ==============================================================================
    # 12. show cdp neighbors & show lldp neighbors
    # ==============================================================================

    def test_show_cdp_and_lldp_neighbors(self):
        r = get_configured_router()
        for cmd in ("sh cdp nei", "sh cdp neighbors", "show cdp nei", "show cdp neighbors"):
            res = r.execute(cmd)
            out = res["output"]
            assert "Capability Codes:" in out
            assert "Device ID" in out
            assert "Local Intrfce" in out
            assert "Holdtme" in out

        for cmd in ("sh lldp nei", "sh lldp neighbors", "show lldp nei", "show lldp neighbors"):
            res = r.execute(cmd)
            out = res["output"]
            assert "Capability codes:" in out
            assert "Device ID" in out
            assert "Total entries displayed:" in out


    # ==============================================================================
    # 13. Cisco Standard Incomplete Command Handling (% Incomplete command.)
    # ==============================================================================

    def test_incomplete_command_handling(self):
        r = get_configured_router()
        incomplete_commands = [
            "show",
            "sh",
            "show ip",
            "sh ip",
            "show cdp",
            "sh cdp",
            "show lldp",
            "sh lldp",
        ]
        for cmd in incomplete_commands:
            res = r.execute(cmd)
            assert res["output"].startswith("% Incomplete command."), f"Expected '% Incomplete command.' for '{cmd}', got: '{res['output']}'"
            if cmd in ("show", "sh"):
                assert "Masalan: show ip interface brief, show running-config, show ip route, show version, show interfaces" in res["output"]


    # ==============================================================================
    # 14. Cisco Standard Invalid Input Marker (% Invalid input detected at '^' marker.)
    # ==============================================================================

    def test_invalid_input_detected_handling(self):
        r = get_configured_router()
        invalid_commands = [
            "show foobar",
            "sh xyz",
            "show ip badsubcmd",
            "sh ip route nonexistentproto",
            "show interfaces UnknownIf0/0",
            "sh run badarg",
            "sh mac invalid_filter",
        ]
        for cmd in invalid_commands:
            res = r.execute(cmd)
            assert res["output"] == "% Invalid input detected at '^' marker.", f"Expected invalid input marker for '{cmd}', got: '{res['output']}'"

    # ==============================================================================
    # 15. Real IOS Fidelity & Additional Common Show Commands
    # ==============================================================================

    def test_show_ip_route_default_and_lookup(self):
        r = get_configured_router()
        r.execute("conf t")
        r.execute("ip route 0.0.0.0 0.0.0.0 192.168.1.254")
        r.execute("end")

        out = r.execute("show ip route")["output"]
        assert "Gateway of last resort is 192.168.1.254 to network 0.0.0.0" in out
        assert "S*       0.0.0.0/0 [1/0] via 192.168.1.254" in out

        lookup = r.execute("show ip route 172.16.5.10")["output"]
        assert "Routing entry for 172.16.0.0/16" in lookup
        assert "192.168.1.254" in lookup

    def test_show_running_config_format_and_pipe_filters(self):
        r = get_configured_router()
        out = r.execute("show running-config")["output"]
        lines = out.splitlines()
        assert lines[0] == "Building configuration..."
        assert lines[1] == ""
        assert lines[2].startswith("Current configuration : ")

        inc = r.execute("show running-config | include hostname")["output"]
        assert inc.strip() == "hostname Edge-R1"

        exc = r.execute("show ip interface brief | exclude unassigned")["output"]
        assert "192.168.1.1" in exc
        assert "GigabitEthernet0/2" not in exc

        sec = r.execute("show running-config | section router ospf")["output"]
        assert "router ospf 1" in sec
        assert "network 10.10.1.0 0.0.0.255 area 0" in sec
        assert "router bgp" not in sec

        beg = r.execute("show running-config | begin router bgp")["output"]
        assert beg.startswith("router bgp 65001")

    def test_additional_common_show_commands(self):
        r = get_configured_router()
        r.execute("conf t")
        r.execute("vlan 20")
        r.execute("name USERS")
        r.execute("exit")
        r.execute("interface g0/2")
        r.execute("switchport mode trunk")
        r.execute("switchport trunk native vlan 99")
        r.execute("switchport trunk allowed vlan 10,20")
        r.execute("no shutdown")
        r.execute("exit")
        r.execute("access-list 10 permit 10.10.1.0 0.0.0.255")
        r.execute("end")

        assert "Internet address is 192.168.1.1/24" in r.execute("show ip interface g0/0")["output"]
        assert "connected" in r.execute("sh int status")["output"]
        assert "Uplink-ISP" in r.execute("sh int desc")["output"]
        trunk_out = r.execute("sh int trunk")["output"]
        assert "802.1q" in trunk_out
        assert "99" in trunk_out
        assert "10,20" in trunk_out
        sw_out = r.execute("sh int switchport")["output"]
        assert "Operational Mode: trunk" in sw_out
        assert "20" in r.execute("show vlan id 20")["output"]
        assert "USERS" in r.execute("show vlan name USERS")["output"]
        assert "Standard IP access list 10" in r.execute("show access-lists")["output"]
        assert "Spanning tree enabled protocol ieee" in r.execute("show spanning-tree")["output"]
        assert "0 con 0" in r.execute("show users")["output"]
        assert "2026" in r.execute("show clock")["output"]
        assert "show clock" in r.execute("show history")["output"]
        assert "Routing Process \"ospf 1\"" in r.execute("show ip ospf")["output"]
        assert "BGP neighbor is 192.168.1.2" in r.execute("show ip bgp neighbors")["output"]

if __name__ == "__main__":
    unittest.main()
