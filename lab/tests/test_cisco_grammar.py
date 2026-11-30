"""Tests for Cisco IOS CLI grammar, mode transitions, abbreviations, and switchport."""

import unittest
from lab.cli.cisco_ios import CiscoIOSEmulator, PromptMode


class TestCiscoGrammar(unittest.TestCase):
    def test_command_quote_stripping(self):
        """1. Buyruqni tozalash: Tasodifiy bittalik/ikkitalik qo'shtirnoqlarni tozalash."""
        ios = CiscoIOSEmulator(hostname="R1")
        # Single quotes
        ios.execute("'en'")
        assert ios.mode == PromptMode.PRIV_EXEC
        assert ios.get_prompt() == "R1#"

        # Double quotes
        ios.execute('"conf t"')
        assert ios.mode == PromptMode.CONFIG
        assert ios.get_prompt() == "R1(config)#"

        # Quotes with leading/trailing spaces
        ios.execute("  'hostname Edge'  ")
        assert ios.hostname == "Edge"

        # Empty command or comment with quotes
        res4 = ios.execute("  '!'  ")
        assert res4["output"] == ""


    def test_user_exec_modes_and_abbreviations(self):
        """2. USER_EXEC (Router>):
        - en, enable -> PRIV_EXEC ga o'tish.
        - sh, show -> barcha show buyruqlari ishlashi.
        - ping, traceroute.
        """
        ios = CiscoIOSEmulator(hostname="Router")
        assert ios.mode == PromptMode.USER_EXEC
        assert ios.get_prompt() == "Router>"

        # sh and show in USER_EXEC
        res_sh = ios.execute("sh ip int br")
        assert "Interface" in res_sh["output"]
        assert ios.mode == PromptMode.USER_EXEC
        assert ios.get_prompt() == "Router>"

        res_show = ios.execute("show version")
        assert "Cisco IOS Software" in res_show["output"]
        assert ios.mode == PromptMode.USER_EXEC

        # ping and traceroute in USER_EXEC
        res_ping = ios.execute("ping 10.0.0.1")
        assert "Sending 5, 100-byte ICMP Echos" in res_ping["output"]
        assert ios.mode == PromptMode.USER_EXEC

        res_trace = ios.execute("traceroute 10.0.0.1")
        assert "Tracing the route to 10.0.0.1" in res_trace["output"]
        assert ios.mode == PromptMode.USER_EXEC

        res_trace_abbrev = ios.execute("trace 1.1.1.1")
        assert "Tracing the route to 1.1.1.1" in res_trace_abbrev["output"]

        # en -> PRIV_EXEC
        ios.execute("en")
        assert ios.mode == PromptMode.PRIV_EXEC
        assert ios.get_prompt() == "Router#"


    def test_priv_exec_modes_and_abbreviations(self):
        """3. PRIV_EXEC (Router#):
        - enable / en qilinganda (allaqachon Router# bo'lsa) HECH QANDAY XATO BERMASLIGI kerak!
        - conf t, con t, config t, configure terminal -> CONFIG rejimiga o'tish.
        - disable, dis -> USER_EXEC ga qaytish.
        - sh, show -> show buyruqlari.
        - wr, wr m, write, write memory, copy run start -> 'Building configuration... [OK]'.
        """
        ios = CiscoIOSEmulator(hostname="Core")
        ios.execute("enable")
        assert ios.mode == PromptMode.PRIV_EXEC

        # enable when already in Router# -> NO-OP and NO ERROR
        res_en1 = ios.execute("enable")
        assert res_en1["output"] == ""
        assert ios.mode == PromptMode.PRIV_EXEC
        assert ios.get_prompt() == "Core#"

        res_en2 = ios.execute("en")
        assert res_en2["output"] == ""
        assert ios.mode == PromptMode.PRIV_EXEC
        assert ios.get_prompt() == "Core#"

        # disable / dis
        ios.execute("disable")
        assert ios.mode == PromptMode.USER_EXEC
        ios.execute("en")
        assert ios.mode == PromptMode.PRIV_EXEC
        ios.execute("dis")
        assert ios.mode == PromptMode.USER_EXEC
        ios.execute("enable")

        # show / sh
        res_sh = ios.execute("sh ip route")
        assert "Codes:" in res_sh["output"]
        assert ios.mode == PromptMode.PRIV_EXEC

        # Save commands: wr, wr m, write, write memory, copy run start
        save_cmds = [
            "wr",
            "wr m",
            "write",
            "write memory",
            "copy run start",
            "copy running-config startup-config",
        ]
        for sc in save_cmds:
            res = ios.execute(sc)
            assert "Building configuration" in res["output"]
            assert "[OK]" in res["output"]
            assert ios.mode == PromptMode.PRIV_EXEC

        # conf t variations
        config_variants = ["conf t", "con t", "config t", "configure terminal", "configure term", "conf term"]
        for cv in config_variants:
            ios.mode = PromptMode.PRIV_EXEC
            res = ios.execute(cv)
            assert ios.mode == PromptMode.CONFIG
            assert ios.get_prompt() == "Core(config)#"
            assert "Enter configuration commands" in res["output"]


    def test_global_and_subconfig_modes(self):
        """4. GLOBAL CONFIG (Router(config)#) va SUB-CONFIG (config-if, config-router):
        - CONFIG rejimida to'g'ridan-to'g'ri show ... yoki sh ... kiritilganda XATO BERMASIN!
        - do show ..., do sh ..., do ping ... ham to'liq ishlashi.
        - enable kiritilsa no-op bo'lishi.
        - exit / ex -> 1 pog'ona orqaga.
        - end -> to'g'ridan-to'g'ri PRIV_EXEC ga qaytish.
        """
        ios = CiscoIOSEmulator(hostname="inet")
        ios.execute("enable")
        ios.execute("conf t")
        assert ios.mode == PromptMode.CONFIG
        assert ios.get_prompt() == "inet(config)#"

        # Direct show / sh in CONFIG mode WITHOUT error!
        res_sh_cfg = ios.execute("show ip interface brief")
        assert "%" not in res_sh_cfg["output"]
        assert "Interface" in res_sh_cfg["output"]
        assert res_sh_cfg["prompt"] == "inet(config)#"
        assert res_sh_cfg["mode"] == "config"

        res_sh_abbr = ios.execute("sh ip int br")
        assert "Interface" in res_sh_abbr["output"]
        assert res_sh_abbr["prompt"] == "inet(config)#"

        # enable in CONFIG mode is a NO-OP
        res_en_cfg = ios.execute("enable")
        assert res_en_cfg["output"] == ""
        assert ios.mode == PromptMode.CONFIG
        assert ios.get_prompt() == "inet(config)#"

        res_en2_cfg = ios.execute("en")
        assert res_en2_cfg["output"] == ""
        assert ios.mode == PromptMode.CONFIG

        # do commands in CONFIG mode
        res_do_sh = ios.execute("do sh run")
        assert "hostname inet" in res_do_sh["output"]
        assert res_do_sh["prompt"] == "inet(config)#"

        res_do_ping = ios.execute("do ping 8.8.8.8")
        assert "Success rate is 100 percent" in res_do_ping["output"]
        assert res_do_ping["prompt"] == "inet(config)#"

        # Enter sub-config: interface
        ios.execute("interface GigabitEthernet0/0")
        assert ios.mode == PromptMode.CONFIG_IF
        assert "config-if" in ios.get_prompt()

        # Direct show / sh in CONFIG-IF mode
        res_sh_if = ios.execute("sh ip int br")
        assert "Interface" in res_sh_if["output"]
        assert "config-if" in res_sh_if["prompt"]
        assert res_sh_if["mode"] == "config_if"

        # enable in CONFIG-IF mode is a NO-OP
        res_en_if = ios.execute("en")
        assert res_en_if["output"] == ""
        assert ios.mode == PromptMode.CONFIG_IF

        # do ping in CONFIG-IF mode
        res_do_ping_if = ios.execute("do ping 1.1.1.1")
        assert "Success rate is 100 percent" in res_do_ping_if["output"]
        assert "config-if" in res_do_ping_if["prompt"]

        # exit / ex -> 1 step back to CONFIG
        ios.execute("ex")
        assert ios.mode == PromptMode.CONFIG
        assert ios.get_prompt() == "inet(config)#"

        # Enter router sub-config
        ios.execute("router ospf 10")
        assert ios.mode == PromptMode.CONFIG_ROUTER_OSPF
        assert ios.get_prompt() == "inet(config-router)#"

        # Direct show in CONFIG-ROUTER mode
        res_sh_rtr = ios.execute("sh ip route")
        assert "Codes:" in res_sh_rtr["output"]
        assert ios.mode == PromptMode.CONFIG_ROUTER_OSPF

        # enable in CONFIG-ROUTER mode is a NO-OP
        res_en_rtr = ios.execute("enable")
        assert res_en_rtr["output"] == ""
        assert ios.mode == PromptMode.CONFIG_ROUTER_OSPF

        # exit / ex from router -> 1 step back to CONFIG
        ios.execute("exit")
        assert ios.mode == PromptMode.CONFIG

        # Re-enter sub-config and test 'end' -> jumps directly to PRIV_EXEC
        ios.execute("int g0/1")
        assert ios.mode == PromptMode.CONFIG_IF
        ios.execute("end")
        assert ios.mode == PromptMode.PRIV_EXEC
        assert ios.get_prompt() == "inet#"


    def test_interface_config_and_switchport(self):
        """5. INTERFACE CONFIG (Router(config-if)#):
        - no sh, no shut, no shutdown -> interfeys UP.
        - shut, shutdown -> interfeys administratively down.
        - ip add, ip address.
        - switchport mode access/trunk, switchport access vlan X.
        """
        ios = CiscoIOSEmulator(hostname="SW1")
        ios.execute("en")
        ios.execute("conf t")
        ios.execute("int GigabitEthernet0/0")
        assert ios.mode == PromptMode.CONFIG_IF

        intf0 = ios.interfaces["GigabitEthernet0/0"]

        # no shut, no sh, no shutdown
        ios.execute("no sh")
        assert intf0.status == "up"
        assert intf0.protocol == "up"
        assert intf0.is_up is True

        # shut, shutdown
        ios.execute("shut")
        assert intf0.status == "administratively down"
        assert intf0.is_up is False

        ios.execute("no shut")
        assert intf0.is_up is True

        ios.execute("shutdown")
        assert intf0.status == "administratively down"

        ios.execute("no shutdown")
        assert intf0.is_up is True

        # ip add, ip address
        ios.execute("ip add 192.168.1.1 255.255.255.0")
        assert intf0.ip_address == "192.168.1.1"
        assert intf0.subnet_mask == "255.255.255.0"

        ios.execute("ip address 10.0.0.1 255.255.0.0")
        assert intf0.ip_address == "10.0.0.1"
        assert intf0.subnet_mask == "255.255.0.0"

        # Switch to another interface directly without exit
        ios.execute("int g0/1")
        assert ios.current_intf == "GigabitEthernet0/1"
        intf1 = ios.interfaces["GigabitEthernet0/1"]

        # Switchport mode access and trunk
        ios.execute("switchport mode access")
        assert intf1.switchport_mode == "access"
        assert intf1.is_switchport is True

        # switchport access vlan X
        ios.execute("switchport access vlan 10")
        assert intf1.access_vlan == 10
        assert intf1.dot1q_vlan == 10

        # Shorthand abbreviations: sw mode trunk, sw acc vl 20
        ios.execute("sw mo trunk")
        assert intf1.switchport_mode == "trunk"

        ios.execute("sw mode access")
        ios.execute("sw acc vlan 20")
        assert intf1.access_vlan == 20
        assert intf1.dot1q_vlan == 20

        # Trunk allowed vlans
        ios.execute("sw mo tr")
        ios.execute("switchport trunk allowed vlan 10,20,30")
        assert intf1.trunk_vlans == "10,20,30"

        # Verify running-config includes switchport settings
        ios.execute("end")
        run_cfg = ios.get_running_config()
        assert "switchport mode trunk" in run_cfg
        assert "switchport trunk allowed vlan 10,20,30" in run_cfg

        # Verify device dict sync round-trip
        dev_dict = ios.sync_to_device_dict()
        g1_cfg = dev_dict["config"]["interfaces"]["GigabitEthernet0/1"]
        assert g1_cfg["switchport_mode"] == "trunk"
        assert g1_cfg["trunk_vlans"] == "10,20,30"

        # Reload into fresh emulator
        ios2 = CiscoIOSEmulator.from_device_dict(dev_dict)
        assert ios2.interfaces["GigabitEthernet0/1"].switchport_mode == "trunk"
        assert ios2.interfaces["GigabitEthernet0/1"].trunk_vlans == "10,20,30"

    def test_user_exec_disable_noop(self):
        """USER_EXEC (>) rejimida 'disable' yoki 'dis' no-op bo'lishi kerak."""
        ios = CiscoIOSEmulator(hostname="R1")
        assert ios.mode == PromptMode.USER_EXEC
        assert ios.get_prompt() == "R1>"

        res_dis1 = ios.execute("disable")
        assert res_dis1["output"] == ""
        assert ios.mode == PromptMode.USER_EXEC
        assert ios.get_prompt() == "R1>"

        res_dis2 = ios.execute("dis")
        assert res_dis2["output"] == ""
        assert ios.mode == PromptMode.USER_EXEC
        assert ios.get_prompt() == "R1>"

    def test_priv_exec_enable_noop(self):
        """PRIV_EXEC (#) rejimida 'enable' yoki 'en' no-op bo'lishi kerak."""
        ios = CiscoIOSEmulator(hostname="R1")
        ios.execute("enable")
        assert ios.mode == PromptMode.PRIV_EXEC
        assert ios.get_prompt() == "R1#"

        res_en1 = ios.execute("enable")
        assert res_en1["output"] == ""
        assert ios.mode == PromptMode.PRIV_EXEC
        assert ios.get_prompt() == "R1#"

        res_en2 = ios.execute("en")
        assert res_en2["output"] == ""
        assert ios.mode == PromptMode.PRIV_EXEC
        assert ios.get_prompt() == "R1#"

    def test_all_config_modes_direct_show_and_do_show(self):
        """Barcha config rejimlarida ((config)#, (config-if)#, router ospf, router bgp)
        to'g'ridan-to'g'ri 'show ...' va 'do show ...' ishlashi."""
        ios = CiscoIOSEmulator(hostname="R-Config")
        ios.execute("enable")
        ios.execute("conf t")
        assert ios.mode == PromptMode.CONFIG

        # 1. Global config mode (config)#
        res1 = ios.execute("show ip interface brief")
        assert "GigabitEthernet0/0" in res1["output"]
        assert ios.mode == PromptMode.CONFIG
        assert ios.get_prompt() == "R-Config(config)#"

        res2 = ios.execute("do show ip interface brief")
        assert "GigabitEthernet0/0" in res2["output"]
        assert ios.mode == PromptMode.CONFIG
        assert ios.get_prompt() == "R-Config(config)#"

        # 2. Interface config mode (config-if)#
        ios.execute("interface GigabitEthernet0/0")
        assert ios.mode == PromptMode.CONFIG_IF
        res3 = ios.execute("show ip route")
        assert "Codes:" in res3["output"]
        assert ios.mode == PromptMode.CONFIG_IF
        assert "config-if" in ios.get_prompt()

        res4 = ios.execute("do show ip route")
        assert "Codes:" in res4["output"]
        assert ios.mode == PromptMode.CONFIG_IF
        assert "config-if" in ios.get_prompt()

        # 3. Router OSPF mode (config-router)#
        ios.execute("exit")
        ios.execute("router ospf 1")
        assert ios.mode == PromptMode.CONFIG_ROUTER_OSPF
        res5 = ios.execute("show running-config")
        assert "hostname R-Config" in res5["output"]
        assert ios.mode == PromptMode.CONFIG_ROUTER_OSPF
        assert "config-router" in ios.get_prompt()

        res6 = ios.execute("do show running-config")
        assert "hostname R-Config" in res6["output"]
        assert ios.mode == PromptMode.CONFIG_ROUTER_OSPF
        assert "config-router" in ios.get_prompt()

        # 4. Router BGP mode (config-router)#
        ios.execute("exit")
        ios.execute("router bgp 65001")
        assert ios.mode == PromptMode.CONFIG_ROUTER_BGP
        res7 = ios.execute("show version")
        assert "Cisco IOS Software" in res7["output"]
        assert ios.mode == PromptMode.CONFIG_ROUTER_BGP
        assert "config-router" in ios.get_prompt()

        res8 = ios.execute("do show version")
        assert "Cisco IOS Software" in res8["output"]
        assert ios.mode == PromptMode.CONFIG_ROUTER_BGP
        assert "config-router" in ios.get_prompt()

    def test_quote_cleaning_advanced(self):
        """Buyruqlarni tozalashda yopilmagan yoki ortiqcha tirnoqlar (' va \") to'liq tozalanadi."""
        ios = CiscoIOSEmulator(hostname="R1")
        # Trailing single quote
        res1 = ios.execute("show ip interface brief'")
        assert "Interface" in res1["output"]
        assert "GigabitEthernet0/0" in res1["output"]

        # Trailing double quote
        res2 = ios.execute('show ip route"')
        assert "Codes:" in res2["output"]

        # Leading quote without closing
        res3 = ios.execute("'show version")
        assert "Cisco IOS Software" in res3["output"]

        # Inner stray quotes
        res4 = ios.execute("show 'ip' interface 'brief'")
        assert "Interface" in res4["output"]

        # In config mode with quotes
        ios.execute("enable")
        ios.execute("conf t")
        res5 = ios.execute("do show 'ip int br'")
        assert "Interface" in res5["output"]

        # Typographic quotes
        res6 = ios.execute("‘show version’")
        assert "Cisco IOS Software" in res6["output"]

    def test_show_alone_incomplete_command(self):
        """Agar 'show' yolg'iz kiritilsa:
        '% Incomplete command. Masalan: show ip interface brief, show running-config, show ip route, show version, show interfaces'
        """
        ios = CiscoIOSEmulator(hostname="R1")
        expected = "% Incomplete command. Masalan: show ip interface brief, show running-config, show ip route, show version, show interfaces"

        res1 = ios.execute("show")
        assert res1["output"] == expected

        res2 = ios.execute("sh")
        assert res2["output"] == expected

        # In config mode
        ios.execute("en")
        ios.execute("conf t")
        res3 = ios.execute("show")
        assert res3["output"] == expected

        res4 = ios.execute("do show")
        assert res4["output"] == expected

    def test_linux_commands_guidance(self):
        """Agar Cisco CLI ichida Linux buyruqlari ('ls', 'cat', 'pwd', 'cd', 'grep', 'mkdir', 'ifconfig', 'ip a')
        kiritilsa, yo'naltiruvchi xabar berishi."""
        ios = CiscoIOSEmulator(hostname="R1")
        linux_cmds = ["ls", "cat /etc/hosts", "pwd", "cd /tmp", "grep foo bar", "mkdir test", "ifconfig", "ip a"]

        for cmd in linux_cmds:
            res = ios.execute(cmd)
            expected = f"% Noma'lum Cisco buyrug'i: '{cmd}'. Bu Cisco IOS qobig'i. Linux buyruqlari uchun terminal qobig'ini 'bash' ga o'tkazing."
            assert res["output"] == expected, f"Failed for cmd: {cmd}, got: {res['output']}"
            assert ios.mode == PromptMode.USER_EXEC
            assert ios.get_prompt() == "R1>"

        # In PRIV_EXEC mode
        ios.execute("enable")
        for cmd in ["ls -la", "pwd", "ifconfig eth0", "ip a"]:
            res = ios.execute(cmd)
            expected = f"% Noma'lum Cisco buyrug'i: '{cmd}'. Bu Cisco IOS qobig'i. Linux buyruqlari uchun terminal qobig'ini 'bash' ga o'tkazing."
            assert res["output"] == expected
            assert ios.get_prompt() == "R1#"

        # In CONFIG mode
        ios.execute("conf t")
        for cmd in ["ls", "ip a", "mkdir net"]:
            res = ios.execute(cmd)
            expected = f"% Noma'lum Cisco buyrug'i: '{cmd}'. Bu Cisco IOS qobig'i. Linux buyruqlari uchun terminal qobig'ini 'bash' ga o'tkazing."
            assert res["output"] == expected
            assert ios.get_prompt() == "R1(config)#"

    def test_exact_prompts_and_new_config_modes(self):
        """Prompt rejimlari (config-if bo'shliqsiz, config-subif, config-vlan, config-line) va EXEC cheklovlari."""
        ios = CiscoIOSEmulator(hostname="SW1")

        # USER_EXEC rejects 'show running-config' and 'do'
        assert "% Invalid input detected" in ios.execute("show running-config")["output"]
        assert "% Invalid input detected" in ios.execute("do show version")["output"]

        ios.execute("enable")
        assert "% Invalid input detected" in ios.execute("do show version")["output"]
        ios.execute("terminal length 0")
        assert ios.terminal_length == 0
        ios.execute("clear ip route *")
        assert "Erase of nvram: complete" in ios.execute("write erase")["output"]

        ios.execute("conf t")
        assert ios.get_prompt() == "SW1(config)#"

        # CONFIG_IF prompt has NO trailing space
        ios.execute("int g0/0")
        assert ios.mode == PromptMode.CONFIG_IF
        assert ios.get_prompt() == "SW1(config-if)#"
        ios.execute("duplex full")
        ios.execute("speed 1000")
        ios.execute("bandwidth 500000")
        ios.execute("exit")
        assert ios.mode == PromptMode.CONFIG

        # Subinterface prompt is (config-subif)#
        ios.execute("int g0/0.10")
        assert ios.mode == PromptMode.CONFIG_IF
        assert ios.get_prompt() == "SW1(config-subif)#"
        ios.execute("encapsulation dot1q 10")
        ios.execute("ip address 10.10.10.1 255.255.255.0")
        ios.execute("exit")

        # CONFIG_VLAN mode
        ios.execute("vlan 30")
        assert ios.mode == PromptMode.CONFIG_VLAN
        assert ios.get_prompt() == "SW1(config-vlan)#"
        ios.execute("name SERVERS")
        ios.execute("exit")
        assert ios.mode == PromptMode.CONFIG
        assert ios.vlans[30] == "SERVERS"

        # Interface Vlan 30 (with space)
        ios.execute("interface vlan 30")
        assert ios.mode == PromptMode.CONFIG_IF
        assert ios.current_intf == "Vlan30"
        ios.execute("ip address 10.30.0.1 255.255.255.0")
        ios.execute("no shutdown")
        ios.execute("exit")

        # CONFIG_LINE mode
        ios.execute("line vty 0 4")
        assert ios.mode == PromptMode.CONFIG_LINE
        assert ios.get_prompt() == "SW1(config-line)#"
        ios.execute("password cisco")
        ios.execute("login local")
        ios.execute("transport input ssh")
        ios.execute("exec-timeout 10 0")
        ios.execute("end")
        assert ios.mode == PromptMode.PRIV_EXEC
        assert ios.get_prompt() == "SW1#"

        # Global config extras in running-config
        ios.execute("conf t")
        ios.execute("enable secret mysecret")
        ios.execute("service password-encryption")
        ios.execute("banner motd #Authorized Only#")
        ios.execute("no ip routing")
        ios.execute("ip default-gateway 10.30.0.254")
        ios.execute("router ospf 1")
        ios.execute("passive-interface g0/0")
        ios.execute("default-information originate")
        ios.execute("exit")
        ios.execute("router bgp 65001")
        ios.execute("network 10.30.0.0 mask 255.255.255.0")
        ios.execute("neighbor 10.0.0.2 remote-as 65002")
        ios.execute("neighbor 10.0.0.2 description Upstream")
        ios.execute("end")

        run_cfg = ios.execute("show running-config")["output"]
        assert "enable secret 5 mysecret" in run_cfg
        assert "service password-encryption" in run_cfg
        assert "banner motd ^CAuthorized Only^C" in run_cfg
        assert "no ip routing" in run_cfg
        assert "ip default-gateway 10.30.0.254" in run_cfg
        assert "vlan 30\n name SERVERS" in run_cfg
        assert "duplex full" in run_cfg
        assert "speed 1000" in run_cfg
        assert "bandwidth 500000" in run_cfg
        assert "passive-interface GigabitEthernet0/0" in run_cfg
        assert "default-information originate" in run_cfg
        assert "network 10.30.0.0 mask 255.255.255.0" in run_cfg
        assert "neighbor 10.0.0.2 description Upstream" in run_cfg
        assert "transport input ssh" in run_cfg

        # show ip route with 'no ip routing' shows default gateway
        route_out = ios.execute("show ip route")["output"]
        assert "Default gateway is 10.30.0.254" in route_out

if __name__ == "__main__":
    unittest.main()
