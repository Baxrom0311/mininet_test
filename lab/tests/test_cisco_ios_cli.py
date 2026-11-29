import unittest
"""Tests for Cisco IOS CLI emulator, state synchronization, and REST/WebSocket APIs."""

from fastapi.testclient import TestClient

from lab.cli.cisco_ios import CiscoIOSEmulator, PromptMode
from lab.cli.api import cli_manager
from lab.server import create_app


# ═══════════════════════════════════════════════════════════════════
class TestCiscoIOSCLI(unittest.TestCase):

    # 1. Basic Mode Transitions and EXEC Prompts
    # ═══════════════════════════════════════════════════════════════════

    def test_initial_mode_and_prompt(self):
        ios = CiscoIOSEmulator(hostname="R1")
        assert ios.hostname == "R1"
        assert ios.mode == PromptMode.USER_EXEC
        assert ios.get_prompt() == "R1>"


    def test_enable_and_disable(self):
        ios = CiscoIOSEmulator(hostname="R1")
        ios.execute("enable")
        assert ios.mode == PromptMode.PRIV_EXEC
        assert ios.get_prompt() == "R1#"

        # disable back to user exec
        ios.execute("disable")
        assert ios.mode == PromptMode.USER_EXEC
        assert ios.get_prompt() == "R1>"


    def test_configuration_mode_navigation(self):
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
        ios.execute("ip address 10.0.0.1 255.255.255.252")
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


    def test_hostname_change(self):
        ios = CiscoIOSEmulator(hostname="Router")
        ios.execute("en")
        ios.execute("conf t")
        ios.execute("hostname Edge-Gateway")
        assert ios.hostname == "Edge-Gateway"
        assert ios.get_prompt() == "Edge-Gateway(config)#"

        ios.execute("no hostname")
        assert ios.hostname == "Router"


    # ═══════════════════════════════════════════════════════════════════
    # 2. Interface IP Configuration, VLAN, and Status Verification
    # ═══════════════════════════════════════════════════════════════════

    def test_interface_ip_and_show_brief(self):
        ios = CiscoIOSEmulator(hostname="R1")
        ios.execute("en")
        ios.execute("conf t")
        ios.execute("int g0/1")
        ios.execute("ip addr 192.168.10.1 255.255.255.0")
        ios.execute("no shut")
        ios.execute("description Uplink to ISP")
        ios.execute("encapsulation dot1q 100")
        ios.execute("end")

        intf = ios.interfaces["GigabitEthernet0/1"]
        assert intf.ip_address == "192.168.10.1"
        assert intf.subnet_mask == "255.255.255.0"
        assert intf.status == "up"
        assert intf.protocol == "up"
        assert intf.description == "Uplink to ISP"
        assert intf.dot1q_vlan == 100

        res = ios.execute("show ip int brief")
        output = res["output"]
        assert "Interface" in output
        assert "GigabitEthernet0/1" in output
        assert "192.168.10.1" in output
        assert "up" in output


    def test_interface_cidr_and_shutdown(self):
        ios = CiscoIOSEmulator(hostname="R1")
        ios.execute("en")
        ios.execute("conf t")
        ios.execute("interface GigabitEthernet0/2")
        ios.execute("ip address 172.16.5.1/24")
        assert ios.interfaces["GigabitEthernet0/2"].ip_address == "172.16.5.1"
        assert ios.interfaces["GigabitEthernet0/2"].subnet_mask == "255.255.255.0"

        ios.execute("shutdown")
        assert ios.interfaces["GigabitEthernet0/2"].status == "administratively down"
        assert ios.interfaces["GigabitEthernet0/2"].is_up is False

        ios.execute("no ip address")
        assert ios.interfaces["GigabitEthernet0/2"].ip_address == "unassigned"


    # ═══════════════════════════════════════════════════════════════════
    # 3. Dynamic (OSPF, BGP) and Static Routing
    # ═══════════════════════════════════════════════════════════════════

    def test_ospf_configuration_and_show(self):
        ios = CiscoIOSEmulator(hostname="R1")
        ios.execute("enable")
        ios.execute("configure terminal")
        ios.execute("router ospf 1")
        assert ios.mode == PromptMode.CONFIG_ROUTER_OSPF

        ios.execute("router-id 1.1.1.1")
        assert ios.ospf_router_id == "1.1.1.1"

        ios.execute("network 192.168.1.0 0.0.0.255 area 0")
        assert len(ios.ospf_networks) == 1
        assert ios.ospf_networks[0]["network"] == "192.168.1.0"
        assert ios.ospf_networks[0]["area"] == "0"

        ios.execute("end")
        res = ios.execute("show running-config")
        assert "router ospf 1" in res["output"]
        assert "network 192.168.1.0 0.0.0.255 area 0" in res["output"]

        res_nei = ios.execute("show ip ospf neighbor")
        assert "Neighbor ID" in res_nei["output"]
        assert "FULL/BDR" in res_nei["output"]

        res_proto = ios.execute("show ip protocols")
        assert "ospf 1" in res_proto["output"]


    def test_bgp_configuration_and_show(self):
        ios = CiscoIOSEmulator(hostname="R1")
        ios.execute("en")
        ios.execute("conf t")
        ios.execute("router bgp 65001")
        assert ios.mode == PromptMode.CONFIG_ROUTER_BGP
        assert ios.bgp_asn == 65001

        ios.execute("router-id 10.0.0.1")
        assert ios.bgp_router_id == "10.0.0.1"

        ios.execute("neighbor 192.168.1.2 remote-as 65002")
        assert len(ios.bgp_neighbors) == 1
        assert ios.bgp_neighbors[0]["peer_ip"] == "192.168.1.2"
        assert ios.bgp_neighbors[0]["remote_as"] == 65002

        ios.execute("end")
        res_bgp = ios.execute("show ip bgp summary")
        assert "65001" in res_bgp["output"]
        assert "192.168.1.2" in res_bgp["output"]

        res_run = ios.execute("show running-config")
        assert "router bgp 65001" in res_run["output"]
        assert "neighbor 192.168.1.2 remote-as 65002" in res_run["output"]


    def test_static_routes_and_show_ip_route(self):
        ios = CiscoIOSEmulator(hostname="R1")
        ios.execute("en")
        ios.execute("conf t")
        ios.execute("int g0/0")
        ios.execute("ip address 192.168.1.1 255.255.255.0")
        ios.execute("no shut")
        ios.execute("exit")

        ios.execute("ip route 10.0.0.0 255.0.0.0 192.168.1.254")
        ios.execute("ip route 172.16.0.0/16 192.168.1.253")
        assert len(ios.static_routes) == 2

        ios.execute("end")
        res = ios.execute("show ip route")
        out = res["output"]
        assert "192.168.1.0/24 is directly connected" in out
        assert "10.0.0.0/8 [1/0] via 192.168.1.254" in out
        assert "172.16.0.0/16 [1/0] via 192.168.1.253" in out


    # ═══════════════════════════════════════════════════════════════════
    # 4. Context-Sensitive Help ('?') and Tab Auto-Completion
    # ═══════════════════════════════════════════════════════════════════

    def test_context_help(self):
        ios = CiscoIOSEmulator()
        help_user = ios.context_help("?")
        cmds_user = [h["command"] for h in help_user]
        assert "enable" in cmds_user
        assert "show" in cmds_user

        ios.execute("enable")
        help_priv = ios.context_help("?")
        cmds_priv = [h["command"] for h in help_priv]
        assert "configure terminal" in cmds_priv
        assert "show ip route" in cmds_priv

        # Subcommand help
        help_show = ios.context_help("show ?")
        show_cmds = [h["command"] for h in help_show]
        assert "ip" in show_cmds
        assert "running-config" in show_cmds

        # Prefix filter help
        help_sh = ios.context_help("sh?")
        assert any(h["command"].startswith("show") for h in help_sh)

        # Subcommand prefix filter help: 'show r?' must only match running-config
        help_show_r = ios.context_help("show r?")
        cmds_show_r = [h["command"] for h in help_show_r]
        assert cmds_show_r == ["running-config"]

        # Multi-level subcommand help: 'show ip ?' and 'show ip route ?'
        help_ip = [h["command"] for h in ios.context_help("show ip ?")]
        assert "route" in help_ip
        assert "interface" in help_ip
        help_ip_route = [h["command"] for h in ios.context_help("show ip route ?")]
        assert "ospf" in help_ip_route
        assert "static" in help_ip_route

        # Unrecognized prefix returns empty list, not all commands
        assert ios.context_help("nonexistentcmd?") == []

        # Config mode 'do ?' and 'int g?'
        ios.execute("conf t")
        help_do_sh = [h["command"] for h in ios.context_help("do show ?")]
        assert "running-config" in help_do_sh
        help_int = [h["command"] for h in ios.context_help("int g?")]
        assert "GigabitEthernet0/0" in help_int


    def test_tab_auto_completion(self):
        ios = CiscoIOSEmulator()
        # User EXEC: sh -> show
        comp, cands = ios.complete("sh")
        assert comp == "show "
        assert "show" in cands

        ios.execute("enable")
        # Priv EXEC: conf -> configure
        comp, cands = ios.complete("conf")
        assert comp == "configure "

        # configure t -> configure terminal
        comp, cands = ios.complete("configure t")
        assert comp == "configure terminal "

        # show ip int -> show ip interface
        comp, cands = ios.complete("show ip int")
        assert comp == "show ip interface "

        # Config mode: router o -> router ospf
        ios.execute("configure terminal")
        comp, cands = ios.complete("router o")
        assert comp == "router ospf "


    # ═══════════════════════════════════════════════════════════════════
    # 5. Full NetLab Device Dict State Synchronization
    # ═══════════════════════════════════════════════════════════════════

    def test_state_sync_from_device_dict(self):
        device_data = {
            "id": 10,
            "name": "R10",
            "type": "router",
            "config": {
                "hostname": "R10",
                "interfaces": {
                    "r10-eth1": {
                        "ip": "10.10.1.1/24",
                        "status": "up",
                        "protocol": "up",
                        "description": "LAN subnet",
                        "vlan": 20,
                    },
                    "r10-eth2": {
                        "ip": "192.168.100.1/30",
                        "status": "up",
                        "protocol": "up",
                    },
                },
                "ospf": {
                    "process_id": 10,
                    "router_id": "10.10.10.10",
                    "networks": [
                        {"network": "10.10.1.0/24", "area": 0},
                    ],
                },
                "bgp": {
                    "asn": 65010,
                    "router_id": "10.10.10.10",
                    "neighbors": [
                        {"peer_ip": "192.168.100.2", "remote_as": 65020},
                    ],
                },
                "routes": [
                    {"prefix": "172.16.0.0/16", "via": "192.168.100.2"},
                ],
            },
        }

        # Test classmethod factory
        emu = CiscoIOSEmulator.from_device_dict(device_data)
        assert emu.hostname == "R10"
        assert emu.device_type == "router"
        assert "r10-eth1" in emu.interfaces
        assert emu.interfaces["r10-eth1"].ip_address == "10.10.1.1"
        assert emu.interfaces["r10-eth1"].subnet_mask == "255.255.255.0"
        assert emu.interfaces["r10-eth1"].dot1q_vlan == 20
        assert emu.interfaces["r10-eth1"].description == "LAN subnet"

        assert emu.ospf_process_id == 10
        assert emu.ospf_router_id == "10.10.10.10"
        assert len(emu.ospf_networks) == 1
        assert emu.ospf_networks[0]["network"] == "10.10.1.0"
        assert emu.ospf_networks[0]["wildcard"] == "0.0.0.255"

        assert emu.bgp_asn == 65010
        assert emu.bgp_router_id == "10.10.10.10"
        assert len(emu.bgp_neighbors) == 1
        assert emu.bgp_neighbors[0]["peer_ip"] == "192.168.100.2"

        assert len(emu.static_routes) == 1
        assert emu.static_routes[0]["prefix"] == "172.16.0.0"
        assert emu.static_routes[0]["next_hop"] == "192.168.100.2"


    def test_state_sync_round_trip(self):
        emu = CiscoIOSEmulator(hostname="R-Custom")
        emu.execute("enable")
        emu.execute("configure terminal")
        emu.execute("interface GigabitEthernet0/0")
        emu.execute("ip address 10.0.12.1 255.255.255.252")
        emu.execute("no shutdown")
        emu.execute("description P2P Link")
        emu.execute("exit")

        emu.execute("router ospf 2")
        emu.execute("router-id 2.2.2.2")
        emu.execute("network 10.0.12.0 0.0.0.3 area 0")
        emu.execute("exit")

        emu.execute("router bgp 65100")
        emu.execute("neighbor 10.0.12.2 remote-as 65200")
        emu.execute("exit")

        emu.execute("ip route 192.168.0.0 255.255.0.0 10.0.12.2")
        emu.execute("end")

        # Synchronize to NetLab device dict
        synced_dict = emu.sync_to_device_dict()
        assert synced_dict["name"] == "R-Custom"
        cfg = synced_dict["config"]
        assert cfg["hostname"] == "R-Custom"
        assert "ospfd" in cfg["daemons"]
        assert "bgpd" in cfg["daemons"]
        assert cfg["interfaces"]["GigabitEthernet0/0"]["ip"] == "10.0.12.1/30"
        assert cfg["interfaces"]["GigabitEthernet0/0"]["description"] == "P2P Link"
        assert cfg["ospf"]["process_id"] == 2
        assert cfg["ospf"]["router_id"] == "2.2.2.2"
        assert cfg["bgp"]["asn"] == 65100
        assert cfg["bgp"]["neighbors"][0]["peer_ip"] == "10.0.12.2"
        assert any("192.168.0.0" in r["prefix"] for r in cfg["routes"])

        # Reload into a fresh emulator instance
        emu2 = CiscoIOSEmulator.from_device_dict(synced_dict)
        assert emu2.hostname == "R-Custom"
        assert emu2.interfaces["GigabitEthernet0/0"].ip_address == "10.0.12.1"
        assert emu2.ospf_process_id == 2
        assert emu2.bgp_asn == 65100
        assert len(emu2.static_routes) == 1


    # ═══════════════════════════════════════════════════════════════════
    # 6. REST API Endpoints (/api/device/{dev_id}/cli/exec)
    # ═══════════════════════════════════════════════════════════════════

    def test_rest_api_exec_single_command(self):
        app = create_app()
        client = TestClient(app)
        cli_manager.reset("R1")

        resp = client.post("/api/device/R1/cli/exec", json={"command": "show version"})
        assert resp.status_code == 200
        data = resp.json()
        assert data["device"] == "R1"
        assert "Cisco IOS Software" in data["output"]
        assert data["prompt"] == "R1>"
        assert data["mode"] == "user_exec"


    def test_rest_api_exec_multiple_commands(self):
        app = create_app()
        client = TestClient(app)
        cli_manager.reset("R2")

        payload = {
            "commands": [
                "enable",
                "configure terminal",
                "hostname Agg-Router",
                "interface GigabitEthernet0/0",
                "ip address 10.20.30.1 255.255.255.0",
                "no shutdown",
                "end",
            ]
        }
        resp = client.post("/api/device/R2/cli/exec", json=payload)
        assert resp.status_code == 200
        data = resp.json()
        assert data["prompt"] == "Agg-Router#"
        assert data["mode"] == "priv_exec"
        assert len(data["results"]) == 7

        # Check state endpoint
        st_resp = client.get("/api/device/R2/cli/state")
        assert st_resp.status_code == 200
        st_data = st_resp.json()
        assert st_data["prompt"] == "Agg-Router#"
        assert "interface GigabitEthernet0/0" in st_data["running_config"]
        assert st_data["device_data"]["config"]["interfaces"]["GigabitEthernet0/0"]["ip"] == "10.20.30.1/24"


    def test_rest_api_prompt_and_reset(self):
        app = create_app()
        client = TestClient(app)
        cli_manager.reset("R3")

        p_resp = client.get("/api/device/R3/cli/prompt")
        assert p_resp.status_code == 200
        assert p_resp.json()["prompt"] == "R3>"

        # Execute enable
        client.post("/api/device/R3/cli/exec", json={"command": "enable"})
        assert client.get("/api/device/R3/cli/prompt").json()["prompt"] == "R3#"

        # Reset
        r_resp = client.post("/api/device/R3/cli/reset")
        assert r_resp.status_code == 200
        # Next get_prompt creates fresh emulator in user_exec
        assert client.get("/api/device/R3/cli/prompt").json()["prompt"] == "R3>"


    # ═══════════════════════════════════════════════════════════════════
    # 7. WebSocket Interactive CLI Sessions (/ws/device/{dev_id}/cli)
    # ═══════════════════════════════════════════════════════════════════

    def test_websocket_json_protocol(self):
        app = create_app()
        client = TestClient(app)
        cli_manager.reset("R-WS1")

        with client.websocket_connect("/ws/device/R-WS1/cli", headers={"origin": "http://testserver"}) as ws:
            # Command execution
            ws.send_json({"command": "enable"})
            msg = ws.receive_json()
            assert msg["type"] == "exec"
            assert msg["prompt"] == "R-WS1#"
            assert msg["mode"] == "priv_exec"

            # Context help
            ws.send_json({"type": "help", "line": "show "})
            help_msg = ws.receive_json()
            assert help_msg["type"] == "help"
            cmds = [h["command"] for h in help_msg["help"]]
            assert "ip" in cmds
            assert "running-config" in cmds

            # Tab completion
            ws.send_json({"type": "tab", "line": "conf"})
            tab_msg = ws.receive_json()
            assert tab_msg["type"] == "completion"
            assert tab_msg["completed"] == "configure "

            # Get prompt
            ws.send_json({"type": "prompt"})
            p_msg = ws.receive_json()
            assert p_msg["prompt"] == "R-WS1#"


    def test_websocket_interactive_keystrokes_and_help(self):
        app = create_app()
        client = TestClient(app)
        cli_manager.reset("R-WS2")

        with client.websocket_connect("/ws/device/R-WS2/cli", headers={"origin": "http://testserver"}) as ws:
            # Send enable with newline
            ws.send_text("enable\r\n")
            reply = ws.receive_text()
            assert "R-WS2#" in reply

            # Press '?' for help
            ws.send_text("?")
            help_text = ws.receive_text()
            assert "configure terminal" in help_text
            assert "R-WS2#" in help_text

            # Type keystrokes 's', 'h'
            ws.send_text("s")
            assert ws.receive_text() == "s"
            ws.send_text("h")
            assert ws.receive_text() == "h"

            # Press tab for completion
            ws.send_text("\t")
            completion_diff = ws.receive_text()
            assert completion_diff == "ow "

            # Send 'ip int brief\r'
            ws.send_text("ip int brief\r")
            exec_out = ws.receive_text()
            assert "GigabitEthernet0/0" in exec_out
            assert "R-WS2#" in exec_out


    def test_unprivileged_command_rejection(self):
        ios = CiscoIOSEmulator(hostname="R-Safe")
        res = ios.execute("configure terminal")
        assert "kirish taqiqlangan" in res["output"] or "Noma'lum" in res["output"]
        assert ios.mode == PromptMode.USER_EXEC


    def test_do_command_in_config_modes(self):
        ios = CiscoIOSEmulator(hostname="R-Do")
        ios.execute("enable")
        ios.execute("configure terminal")
        res_do = ios.execute("do show version")
        assert "Cisco IOS Software" in res_do["output"]
        assert ios.mode == PromptMode.CONFIG

        ios.execute("interface GigabitEthernet0/0")
        res_do_if = ios.execute("do ping 8.8.8.8")
        assert "Success rate is 100 percent" in res_do_if["output"]
        assert ios.mode == PromptMode.CONFIG_IF


    def test_no_routing_and_routes(self):
        ios = CiscoIOSEmulator(hostname="R-No")
        ios.execute("enable")
        ios.execute("configure terminal")
        ios.execute("ip route 10.1.1.0 255.255.255.0 192.168.1.1")
        assert len(ios.static_routes) == 1
        ios.execute("no ip route 10.1.1.0 255.255.255.0 192.168.1.1")
        assert len(ios.static_routes) == 0

        ios.execute("router ospf 1")
        ios.execute("network 10.0.0.0 0.255.255.255 area 0")
        assert ios.ospf_process_id == 1
        ios.execute("exit")
        ios.execute("no router ospf")
        assert ios.ospf_process_id is None
        assert len(ios.ospf_networks) == 0

        ios.execute("router bgp 65000")
        ios.execute("neighbor 10.0.0.2 remote-as 65001")
        assert ios.bgp_asn == 65000
        ios.execute("exit")
        ios.execute("no router bgp")
        assert ios.bgp_asn is None
        assert len(ios.bgp_neighbors) == 0


    def test_rest_api_multiline_string(self):
        app = create_app()
        client = TestClient(app)
        cli_manager.reset("R-Multi")

        script = """enable
    configure terminal
    hostname EdgeRouter
    interface GigabitEthernet0/1
    ip address 192.168.50.1 255.255.255.0
    no shutdown
    end
    write"""
        resp = client.post("/api/device/R-Multi/cli/exec", json={"command": script})
        assert resp.status_code == 200
        data = resp.json()
        assert data["prompt"] == "EdgeRouter#"
        assert len(data["results"]) == 8
        assert "Building configuration" in data["output"]


    def test_api_auth_token_protection(self):
        app = create_app(token="netlab_secret_pass")
        from starlette.websockets import WebSocketDisconnect

        # 1. Unauthenticated client
        client_unauth = TestClient(app)
        resp = client_unauth.post("/api/device/R-Sec/cli/exec", json={"command": "show version"})
        assert resp.status_code == 401

        with self.assertRaises(WebSocketDisconnect) as exc_info:
            with client_unauth.websocket_connect("/ws/device/R-Sec/cli", headers={"origin": "http://testserver"}):
                pass
        self.assertEqual(exc_info.exception.code, 4401)

        # 2. Authenticated client via token query param
        client_auth = TestClient(app)
        resp_ok = client_auth.post("/api/device/R-Sec/cli/exec?token=netlab_secret_pass", json={"command": "show version"})
        assert resp_ok.status_code == 200
        assert resp_ok.json()["prompt"] == "R-Sec>"

        # 3. Authenticated WebSocket with token -> succeeds
        with client_auth.websocket_connect("/ws/device/R-Sec/cli?token=netlab_secret_pass", headers={"origin": "http://testserver"}) as ws:
            ws.send_json({"command": "enable"})
            msg = ws.receive_json()
            assert msg["prompt"] == "R-Sec#"


    def test_tab_completion_multiple_candidates(self):
        ios = CiscoIOSEmulator(hostname="R-Tab")
        ios.execute("enable")
        ios.execute("configure terminal")
        # 'int g' has candidates: GigabitEthernet0/0, GigabitEthernet0/1, GigabitEthernet0/2
        comp, cands = ios.complete("int g")
        assert "GigabitEthernet0/" in comp
        assert len(cands) == 3


    # ═══════════════════════════════════════════════════════════════════
    # 8. Cisco CLI & Terminal Enhancements Verification Tests
    # ═══════════════════════════════════════════════════════════════════

    def test_api_quote_cleaning_and_execution(self):
        """REST API orqali buyruqlardagi ortiqcha va yopilmagan tirnoqlarni tozalash."""
        app = create_app()
        client = TestClient(app)

        payload = {
            "commands": [
                "show ip interface brief'",
                "show ip route\"",
                "'show version'",
            ]
        }
        resp = client.post("/api/device/R-Quote/cli/exec", json=payload)
        assert resp.status_code == 200
        data = resp.json()
        assert len(data["results"]) == 3
        assert "GigabitEthernet0/0" in data["results"][0]["output"]
        assert "Codes:" in data["results"][1]["output"]
        assert "Cisco IOS Software" in data["results"][2]["output"]

    def test_api_enable_disable_noop(self):
        """USER_EXEC da disable no-op, PRIV_EXEC da enable no-op bo'lishi."""
        app = create_app()
        client = TestClient(app)

        # 1. USER_EXEC rejimida disable -> no-op
        resp1 = client.post("/api/device/R-Noop/cli/exec", json={"command": "disable"})
        assert resp1.status_code == 200
        assert resp1.json()["prompt"] == "R-Noop>"
        assert resp1.json()["mode"] == "user_exec"
        assert resp1.json()["output"] == ""

        # 2. PRIV_EXEC ga o'tish
        client.post("/api/device/R-Noop/cli/exec", json={"command": "enable"})

        # 3. PRIV_EXEC rejimida enable -> no-op
        resp2 = client.post("/api/device/R-Noop/cli/exec", json={"command": "enable"})
        assert resp2.status_code == 200
        assert resp2.json()["prompt"] == "R-Noop#"
        assert resp2.json()["mode"] == "priv_exec"
        assert resp2.json()["output"] == ""

        resp3 = client.post("/api/device/R-Noop/cli/exec", json={"command": "en"})
        assert resp3.status_code == 200
        assert resp3.json()["prompt"] == "R-Noop#"
        assert resp3.json()["output"] == ""

    def test_api_show_alone_incomplete(self):
        """Yolg'iz 'show' kiritilganda yo'naltiruvchi incomplete command xabari."""
        app = create_app()
        client = TestClient(app)

        resp = client.post("/api/device/R-Sh/cli/exec", json={"command": "show"})
        assert resp.status_code == 200
        expected = "% Incomplete command. Masalan: show ip interface brief, show running-config, show ip route, show version, show interfaces"
        assert resp.json()["output"] == expected

    def test_api_linux_commands_guidance(self):
        """Cisco CLI ichida Linux buyruqlari kiritilganda tushunarli yo'naltiruvchi xabar berish."""
        app = create_app()
        client = TestClient(app)

        linux_cmds = ["ls", "cat /etc/passwd", "pwd", "cd /var", "grep foo test", "mkdir mylab", "ifconfig", "ip a"]
        for cmd in linux_cmds:
            resp = client.post("/api/device/R-Linux/cli/exec", json={"command": cmd})
            assert resp.status_code == 200
            expected = f"% Noma'lum Cisco buyrug'i: '{cmd}'. Bu Cisco IOS qobig'i. Linux buyruqlari uchun terminal qobig'ini 'bash' ga o'tkazing."
            assert resp.json()["output"] == expected

    def test_all_config_modes_direct_show_api(self):
        """Barcha config rejimlarida to'g'ridan-to'g'ri 'show' va 'do show' ishlashi."""
        app = create_app()
        client = TestClient(app)

        # CONFIG rejimida
        setup = client.post("/api/device/R-CfgShow/cli/exec", json={"commands": ["en", "conf t"]})
        assert setup.json()["prompt"] == "R-CfgShow(config)#"

        r_show = client.post("/api/device/R-CfgShow/cli/exec", json={"command": "show ip interface brief"})
        assert "GigabitEthernet0/0" in r_show.json()["output"]
        assert r_show.json()["prompt"] == "R-CfgShow(config)#"

        r_doshow = client.post("/api/device/R-CfgShow/cli/exec", json={"command": "do show ip route"})
        assert "Codes:" in r_doshow.json()["output"]
        assert r_doshow.json()["prompt"] == "R-CfgShow(config)#"

        # CONFIG_IF rejimida
        client.post("/api/device/R-CfgShow/cli/exec", json={"command": "interface GigabitEthernet0/0"})
        r_if_show = client.post("/api/device/R-CfgShow/cli/exec", json={"command": "show running-config"})
        assert "hostname R-CfgShow" in r_if_show.json()["output"]
        assert "config-if" in r_if_show.json()["prompt"]

        r_if_doshow = client.post("/api/device/R-CfgShow/cli/exec", json={"command": "do show version"})
        assert "Cisco IOS Software" in r_if_doshow.json()["output"]
        assert "config-if" in r_if_doshow.json()["prompt"]


if __name__ == "__main__":
    unittest.main()
