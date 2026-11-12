"""Tests for Cisco IOS CLI emulator."""

import pytest
from lab.cli.cisco_ios import CiscoIOSEmulator, PromptMode


def test_initial_mode_and_prompt():
    ios = CiscoIOSEmulator(hostname="R1")
    assert ios.hostname == "R1"
    assert ios.mode == PromptMode.USER_EXEC
    assert ios.get_prompt() == "R1>"


def test_enable_and_disable():
    ios = CiscoIOSEmulator(hostname="R1")
    res = ios.execute("enable")
    assert ios.mode == PromptMode.PRIV_EXEC
    assert ios.get_prompt() == "R1#"

    # disable back to user exec
    res2 = ios.execute("disable")
    assert ios.mode == PromptMode.USER_EXEC
    assert ios.get_prompt() == "R1>"


def test_configuration_mode_navigation():
    ios = CiscoIOSEmulator(hostname="Core-Router")
    ios.execute("en")
    assert ios.mode == PromptMode.PRIV_EXEC

    ios.execute("conf t")
    assert ios.mode == PromptMode.CONFIG
    assert ios.get_prompt() == "Core-Router(config)#"

    # Enter interface config
    ios.execute("interface GigabitEthernet0/0")
    assert ios.mode == PromptMode.CONFIG_IF
    assert "config-if" in ios.get_prompt()

    # Configure IP
    res_ip = ios.execute("ip address 10.0.0.1 255.255.255.252")
    assert "10.0.0.1" in ios.interfaces["GigabitEthernet0/0"].ip_address

    # No shutdown
    ios.execute("no shutdown")
    assert ios.interfaces["GigabitEthernet0/0"].is_up is True

    # Exit back to config
    ios.execute("exit")
    assert ios.mode == PromptMode.CONFIG

    # End to privileged EXEC
    ios.execute("end")
    assert ios.mode == PromptMode.PRIV_EXEC
    assert ios.get_prompt() == "Core-Router#"


def test_show_ip_interface_brief():
    ios = CiscoIOSEmulator(hostname="R1")
    ios.execute("en")
    ios.execute("conf t")
    ios.execute("int g0/1")
    ios.execute("ip addr 192.168.10.1 255.255.255.0")
    ios.execute("no shut")
    ios.execute("end")

    res = ios.execute("show ip int brief")
    output = res["output"]
    assert "Interface" in output
    assert "GigabitEthernet0/1" in output
    assert "192.168.10.1" in output
    assert "up" in output


def test_ospf_configuration_and_show():
    ios = CiscoIOSEmulator(hostname="R1")
    ios.execute("enable")
    ios.execute("configure terminal")
    ios.execute("router ospf 1")
    assert ios.mode == PromptMode.CONFIG_ROUTER_OSPF

    ios.execute("network 192.168.1.0 0.0.0.255 area 0")
    assert len(ios.ospf_networks) == 1
    assert ios.ospf_networks[0]["network"] == "192.168.1.0"
    assert ios.ospf_networks[0]["area"] == "0"

    ios.execute("end")
    res = ios.execute("show running-config")
    assert "router ospf 1" in res["output"]
    assert "network 192.168.1.0 0.0.0.255 area 0" in res["output"]


def test_hostname_change():
    ios = CiscoIOSEmulator(hostname="Router")
    ios.execute("en")
    ios.execute("conf t")
    ios.execute("hostname Edge-Gateway")
    assert ios.hostname == "Edge-Gateway"
    assert ios.get_prompt() == "Edge-Gateway(config)#"


def test_context_help():
    ios = CiscoIOSEmulator()
    help_user = ios.context_help("?")
    cmds_user = [h["command"] for h in help_user]
    assert "enable" in cmds_user

    ios.execute("enable")
    help_priv = ios.context_help("?")
    cmds_priv = [h["command"] for h in help_priv]
    assert "configure terminal" in cmds_priv
    assert "show ip route" in cmds_priv
