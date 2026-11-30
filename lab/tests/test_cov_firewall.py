"""Coverage tests for lab.firewall — iptables/ACL model.

Covers: _safe_field, chain_policy, validate_firewall, _match, eval_chain,
        iptables_cmds, iptables_argv, parse_counters.
"""

import pytest
import lab.firewall as fw


# ─── _safe_field ─────────────────────────────────────────────────────────────

class TestSafeField:
    def test_valid_value_returned(self):
        assert fw._safe_field("r1-eth0", "in") == "r1-eth0"

    def test_empty_raises(self):
        with pytest.raises(ValueError, match="bo'sh"):
            fw._safe_field("", "field")

    def test_shell_meta_semicolon(self):
        with pytest.raises(ValueError, match="taqiqlangan"):
            fw._safe_field("val;rm", "field")

    def test_shell_meta_pipe(self):
        with pytest.raises(ValueError, match="taqiqlangan"):
            fw._safe_field("val|cmd", "field")

    def test_space_raises(self):
        with pytest.raises(ValueError, match="bo'shliq"):
            fw._safe_field("val ue", "field")

    def test_dash_prefix_raises(self):
        with pytest.raises(ValueError, match="injection"):
            fw._safe_field("-option", "field")

    def test_backtick_raises(self):
        with pytest.raises(ValueError, match="taqiqlangan"):
            fw._safe_field("`cmd`", "field")

    def test_dollar_raises(self):
        with pytest.raises(ValueError, match="taqiqlangan"):
            fw._safe_field("$VAR", "field")


# ─── chain_policy ────────────────────────────────────────────────────────────

class TestChainPolicy:
    def test_no_fw_returns_accept(self):
        dev = {"type": "host"}
        assert fw.chain_policy(dev, "input") == "accept"

    def test_explicit_policy_per_chain(self):
        dev = {"type": "router",
               "config": {"firewall": {"policy": {"input": "drop"}, "default": "accept"}}}
        assert fw.chain_policy(dev, "input") == "drop"

    def test_default_drop_router_forward(self):
        dev = {"type": "router",
               "config": {"firewall": {"default": "drop"}}}
        assert fw.chain_policy(dev, "forward") == "drop"

    def test_default_drop_router_input_is_accept(self):
        """Router's main chain is forward; input falls back to accept."""
        dev = {"type": "router",
               "config": {"firewall": {"default": "drop"}}}
        assert fw.chain_policy(dev, "input") == "accept"

    def test_default_drop_host_input(self):
        dev = {"type": "host",
               "config": {"firewall": {"default": "drop"}}}
        assert fw.chain_policy(dev, "input") == "drop"

    def test_default_drop_host_forward_is_accept(self):
        dev = {"type": "host",
               "config": {"firewall": {"default": "drop"}}}
        assert fw.chain_policy(dev, "forward") == "accept"


# ─── validate_firewall ───────────────────────────────────────────────────────

class TestValidateFirewall:
    def _proj(self, dev):
        return {"devices": {"r1": dev}}

    def test_valid_router_no_errors(self):
        dev = {"type": "router",
               "config": {"firewall": {"default": "drop",
                                        "rules": [{"chain": "forward", "action": "accept",
                                                   "proto": "tcp", "dport": 80}]}}}
        errs = fw.validate_firewall(self._proj(dev))
        assert errs == []

    def test_invalid_device_type(self):
        dev = {"type": "switch",
               "config": {"firewall": {"default": "drop"}}}
        errs = fw.validate_firewall(self._proj(dev))
        assert any("router" in e or "host" in e or "server" in e for e in errs)

    def test_invalid_default_policy(self):
        dev = {"type": "host",
               "config": {"firewall": {"default": "reject"}}}
        errs = fw.validate_firewall(self._proj(dev))
        assert any("default" in e for e in errs)

    def test_invalid_chain_in_rule(self):
        dev = {"type": "router",
               "config": {"firewall": {"rules": [{"chain": "badchain", "action": "accept"}]}}}
        errs = fw.validate_firewall(self._proj(dev))
        assert any("chain" in e for e in errs)

    def test_invalid_action_in_rule(self):
        dev = {"type": "router",
               "config": {"firewall": {"rules": [{"chain": "forward", "action": "block"}]}}}
        errs = fw.validate_firewall(self._proj(dev))
        assert any("action" in e for e in errs)

    def test_invalid_proto(self):
        dev = {"type": "router",
               "config": {"firewall": {"rules": [{"chain": "forward", "action": "accept",
                                                   "proto": "sctp"}]}}}
        errs = fw.validate_firewall(self._proj(dev))
        assert any("proto" in e for e in errs)

    def test_invalid_state(self):
        dev = {"type": "router",
               "config": {"firewall": {"rules": [{"chain": "forward", "action": "accept",
                                                   "state": "half-open"}]}}}
        errs = fw.validate_firewall(self._proj(dev))
        assert any("state" in e for e in errs)

    def test_invalid_src_network(self):
        dev = {"type": "host",
               "config": {"firewall": {"rules": [{"chain": "input", "action": "drop",
                                                   "src": "not_an_ip"}]}}}
        errs = fw.validate_firewall(self._proj(dev))
        assert any("src" in e for e in errs)

    def test_invalid_dport_too_high(self):
        dev = {"type": "host",
               "config": {"firewall": {"rules": [{"chain": "input", "action": "drop",
                                                   "proto": "tcp", "dport": 70000}]}}}
        errs = fw.validate_firewall(self._proj(dev))
        assert any("dport" in e for e in errs)

    def test_dport_with_non_tcp_udp(self):
        dev = {"type": "router",
               "config": {"firewall": {"rules": [{"chain": "forward", "action": "accept",
                                                   "proto": "icmp", "dport": 80}]}}}
        errs = fw.validate_firewall(self._proj(dev))
        assert any("tcp/udp" in e or "dport" in e for e in errs)

    def test_input_chain_with_out_iface(self):
        dev = {"type": "host",
               "config": {"firewall": {"rules": [{"chain": "input", "action": "accept",
                                                   "out": "eth1"}]}}}
        errs = fw.validate_firewall(self._proj(dev))
        assert any("input" in e and "out" in e for e in errs)

    def test_output_chain_with_in_iface(self):
        dev = {"type": "host",
               "config": {"firewall": {"rules": [{"chain": "output", "action": "accept",
                                                   "in": "eth0"}]}}}
        errs = fw.validate_firewall(self._proj(dev))
        assert any("output" in e and "in" in e for e in errs)

    def test_policy_bad_chain(self):
        dev = {"type": "host",
               "config": {"firewall": {"policy": {"badchain": "drop"}}}}
        errs = fw.validate_firewall(self._proj(dev))
        assert any("policy" in e for e in errs)

    def test_policy_bad_value(self):
        dev = {"type": "host",
               "config": {"firewall": {"policy": {"input": "reject"}}}}
        errs = fw.validate_firewall(self._proj(dev))
        assert any("policy" in e for e in errs)

    def test_no_fw_config_no_errors(self):
        dev = {"type": "host", "config": {}}
        errs = fw.validate_firewall(self._proj(dev))
        assert errs == []


# ─── eval_chain ──────────────────────────────────────────────────────────────

class TestEvalChain:
    def _dev(self, rules, default="accept", chain=None):
        fw_cfg = {"rules": rules, "default": default}
        if chain:
            fw_cfg["policy"] = chain
        return {"type": "host", "config": {"firewall": fw_cfg}}

    def test_no_fw_accept(self):
        dev = {"type": "host"}
        v, ri = fw.eval_chain(dev, "input", {"proto": "tcp"})
        assert v == "accept" and ri is None

    def test_matching_rule_accept(self):
        dev = self._dev([{"chain": "input", "action": "accept", "proto": "tcp", "dport": 22}])
        v, ri = fw.eval_chain(dev, "input", {"proto": "tcp", "dport": 22})
        assert v == "accept" and ri == 0

    def test_matching_rule_drop(self):
        dev = self._dev([{"chain": "input", "action": "drop", "proto": "udp"}])
        v, ri = fw.eval_chain(dev, "input", {"proto": "udp"})
        assert v == "drop" and ri == 0

    def test_no_match_uses_policy(self):
        dev = self._dev([], default="drop")
        v, ri = fw.eval_chain(dev, "input", {"proto": "tcp"})
        assert v == "drop" and ri is None

    def test_rule_state_new_blocks_established(self):
        dev = self._dev([{"chain": "input", "action": "accept", "proto": "tcp",
                          "state": "new"}])
        # established packet should not match "new" rule → falls to policy
        v, ri = fw.eval_chain(dev, "input", {"proto": "tcp"}, established=True)
        assert ri is None  # no rule matched

    def test_rule_established_matches_established(self):
        dev = self._dev([{"chain": "input", "action": "accept", "proto": "tcp",
                          "state": "established"}])
        v, ri = fw.eval_chain(dev, "input", {"proto": "tcp"}, established=True)
        assert v == "accept" and ri == 0

    def test_src_filter_match(self):
        dev = self._dev([{"chain": "input", "action": "drop", "src": "10.0.1.0/24"}])
        v, ri = fw.eval_chain(dev, "input", {"proto": "tcp", "src": "10.0.1.5"})
        assert v == "drop"

    def test_src_filter_no_match(self):
        dev = self._dev([{"chain": "input", "action": "drop", "src": "10.0.1.0/24"}])
        v, ri = fw.eval_chain(dev, "input", {"proto": "tcp", "src": "192.168.1.1"})
        assert ri is None  # rule didn't match

    def test_dport_filter(self):
        dev = self._dev([{"chain": "forward", "action": "accept", "proto": "tcp", "dport": 443}])
        v, ri = fw.eval_chain(dev, "forward", {"proto": "tcp", "dport": 443})
        assert v == "accept"
        v2, ri2 = fw.eval_chain(dev, "forward", {"proto": "tcp", "dport": 80})
        assert ri2 is None

    def test_in_iface_filter(self):
        dev = self._dev([{"chain": "forward", "action": "accept", "in": "eth0"}])
        v, ri = fw.eval_chain(dev, "forward", {}, in_if="eth0")
        assert v == "accept"
        v2, ri2 = fw.eval_chain(dev, "forward", {}, in_if="eth1")
        assert ri2 is None

    def test_reject_rule(self):
        dev = self._dev([{"chain": "input", "action": "reject", "proto": "tcp"}])
        v, ri = fw.eval_chain(dev, "input", {"proto": "tcp"})
        assert v == "reject"


# ─── iptables_cmds ───────────────────────────────────────────────────────────

class TestIptablesCmds:
    def test_no_fw_creates_base_chains(self):
        dev = {"type": "host"}
        cmds = fw.iptables_cmds(dev)
        full = "\n".join(cmds)
        assert "NETLAB-IN" in full
        assert "NETLAB-FWD" in full
        assert "NETLAB-OUT" in full

    def test_tcp_accept_rule(self):
        dev = {"type": "host", "config": {"firewall": {"rules": [
            {"chain": "input", "action": "accept", "proto": "tcp", "dport": 22}
        ]}}}
        cmds = fw.iptables_cmds(dev)
        rule = next((c for c in cmds if "NETLAB-IN" in c and "--dport" in c), None)
        assert rule is not None
        assert "-p tcp" in rule
        assert "--dport 22" in rule
        assert "-j ACCEPT" in rule

    def test_state_new_conntrack(self):
        dev = {"type": "host", "config": {"firewall": {"rules": [
            {"chain": "input", "action": "accept", "proto": "tcp", "state": "new"}
        ]}}}
        cmds = fw.iptables_cmds(dev)
        rule = next((c for c in cmds if "--ctstate" in c), None)
        assert rule is not None
        assert "NEW" in rule

    def test_state_established_conntrack(self):
        dev = {"type": "host", "config": {"firewall": {"rules": [
            {"chain": "input", "action": "accept", "proto": "tcp", "state": "established"}
        ]}}}
        cmds = fw.iptables_cmds(dev)
        rule = next((c for c in cmds if "--ctstate" in c), None)
        assert "ESTABLISHED,RELATED" in rule

    def test_no_conntrack_when_disabled(self):
        dev = {"type": "host", "config": {"firewall": {"rules": [
            {"chain": "input", "action": "accept", "proto": "tcp", "state": "new"}
        ]}}}
        cmds = fw.iptables_cmds(dev, conntrack=False)
        assert not any("--ctstate" in c for c in cmds)

    def test_reject_tcp_rst(self):
        dev = {"type": "host", "config": {"firewall": {"rules": [
            {"chain": "input", "action": "reject", "proto": "tcp"}
        ]}}}
        cmds = fw.iptables_cmds(dev)
        rule = next((c for c in cmds if "REJECT" in c), None)
        assert "tcp-reset" in rule

    def test_reject_udp_icmp_prohibited(self):
        dev = {"type": "host", "config": {"firewall": {"rules": [
            {"chain": "input", "action": "reject", "proto": "udp"}
        ]}}}
        cmds = fw.iptables_cmds(dev)
        rule = next((c for c in cmds if "REJECT" in c), None)
        assert "icmp-host-prohibited" in rule

    def test_drop_policy_appended(self):
        dev = {"type": "host", "config": {"firewall": {"default": "drop"}}}
        cmds = fw.iptables_cmds(dev)
        assert any("NETLAB-IN" in c and "-j DROP" in c for c in cmds)

    def test_sport_filter(self):
        dev = {"type": "host", "config": {"firewall": {"rules": [
            {"chain": "input", "action": "accept", "proto": "tcp", "sport": 1024}
        ]}}}
        cmds = fw.iptables_cmds(dev)
        rule = next((c for c in cmds if "--sport" in c), None)
        assert "--sport 1024" in rule

    def test_src_dst_filter(self):
        dev = {"type": "host", "config": {"firewall": {"rules": [
            {"chain": "input", "action": "drop", "src": "10.0.0.0/8", "dst": "192.168.1.1/32"}
        ]}}}
        cmds = fw.iptables_cmds(dev)
        rule = next((c for c in cmds if "-s 10.0.0.0/8" in c), None)
        assert rule is not None
        assert "-d 192.168.1.1/32" in rule

    def test_in_out_iface(self):
        dev = {"type": "router", "config": {"firewall": {"rules": [
            {"chain": "forward", "action": "accept", "in": "r1-eth0", "out": "r1-eth1"}
        ]}}}
        cmds = fw.iptables_cmds(dev)
        rule = next((c for c in cmds if "-i r1-eth0" in c), None)
        assert rule is not None
        assert "-o r1-eth1" in rule


# ─── iptables_argv ───────────────────────────────────────────────────────────

class TestIptablesArgv:
    def test_returns_list_of_lists(self):
        dev = {"type": "host"}
        argv = fw.iptables_argv(dev)
        assert isinstance(argv, list)
        assert all(isinstance(a, list) for a in argv)

    def test_base_chain_setup_present(self):
        dev = {"type": "host"}
        argv = fw.iptables_argv(dev)
        cmds_flat = [" ".join(a) for a in argv]
        assert any("NETLAB-IN" in c for c in cmds_flat)

    def test_rule_converted_to_argv(self):
        dev = {"type": "host", "config": {"firewall": {"rules": [
            {"chain": "input", "action": "accept", "proto": "tcp", "dport": 443}
        ]}}}
        argv = fw.iptables_argv(dev)
        rule_argv = next((a for a in argv if "-A" in a and "NETLAB-IN" in a and "--dport" in a), None)
        assert rule_argv is not None
        assert "443" in rule_argv

    def test_reject_in_argv(self):
        dev = {"type": "host", "config": {"firewall": {"rules": [
            {"chain": "input", "action": "reject", "proto": "tcp"}
        ]}}}
        argv = fw.iptables_argv(dev)
        rule_argv = next((a for a in argv if "REJECT" in a), None)
        assert rule_argv is not None
        assert "tcp-reset" in rule_argv


# ─── parse_counters ──────────────────────────────────────────────────────────

class TestParseCounters:
    _SAMPLE = """\
Chain NETLAB-IN (1 references)
num   pkts bytes target     prot opt in     out     source               destination
1     1234  56789 ACCEPT     tcp  --  eth0   *       10.0.1.0/24          0.0.0.0/0    tcp dpt:22
2        0      0 DROP       all  --  *      *       0.0.0.0/0            0.0.0.0/0
"""

    def test_parses_two_rows(self):
        rows = fw.parse_counters(self._SAMPLE)
        assert len(rows) == 2

    def test_first_row_values(self):
        rows = fw.parse_counters(self._SAMPLE)
        r = rows[0]
        assert r[0] == 1          # num
        assert r[1] == 1234       # pkts
        assert r[2] == 56789      # bytes
        assert r[3] == "ACCEPT"   # target
        assert r[4] == "tcp"      # prot

    def test_second_row_drop(self):
        rows = fw.parse_counters(self._SAMPLE)
        assert rows[1][3] == "DROP"

    def test_empty_string_returns_empty(self):
        assert fw.parse_counters("") == []

    def test_none_returns_empty(self):
        assert fw.parse_counters(None) == []

    def test_header_lines_skipped(self):
        # Lines where first token is not a digit should be skipped
        rows = fw.parse_counters("Chain NETLAB-IN\nnum pkts bytes\n1 10 200 ACCEPT all -- eth0 * 0.0.0.0/0 0.0.0.0/0\n")
        assert len(rows) == 1
