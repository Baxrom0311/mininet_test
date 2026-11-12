"""Cisco Modular QoS CLI (MQC) Engine.

Provides enterprise-grade QoS simulation including:
- ClassMap definitions with match-all / match-any rules (DSCP, IP precedence, protocol, access-group, CoS)
- PolicyMap definitions with LLQ (Priority), CBWFQ (Bandwidth percent), Policer (Token Bucket), WRED, and Remarking
- QoSEngine: packet processing, queue delay modeling, conform/exceed/violate policing, and interface QoS telemetry.
"""

from __future__ import annotations

import math
import random
import time
from typing import Any, Dict, List, Optional, Tuple, Union

# Standard Cisco DSCP definitions (RFC 2474, RFC 2597, RFC 3246)
DSCP_MAP: Dict[str, int] = {
    "default": 0,
    "be": 0,
    "cs1": 8,
    "af11": 10,
    "af12": 12,
    "af13": 14,
    "cs2": 16,
    "af21": 18,
    "af22": 20,
    "af23": 22,
    "cs3": 24,
    "af31": 26,
    "af32": 28,
    "af33": 30,
    "cs4": 32,
    "af41": 34,
    "af42": 36,
    "af43": 38,
    "cs5": 40,
    "voice-admit": 44,
    "ef": 46,
    "cs6": 48,
    "cs7": 56,
}

DSCP_INV_MAP: Dict[int, str] = {v: k for k, v in DSCP_MAP.items() if k != "be"}
DSCP_INV_MAP[0] = "default"

# IP Precedence names (RFC 791)
PRECEDENCE_MAP: Dict[str, int] = {
    "routine": 0,
    "priority": 1,
    "immediate": 2,
    "flash": 3,
    "flash-override": 4,
    "critical": 5,
    "internet": 6,
    "network": 7,
}

PRECEDENCE_INV_MAP: Dict[int, str] = {v: k for k, v in PRECEDENCE_MAP.items()}


def parse_dscp(val: Union[str, int]) -> int:
    """Parse DSCP value from integer or standard Cisco string name (e.g. 'ef', 'af41')."""
    if isinstance(val, int):
        return max(0, min(63, val))
    val_str = str(val).strip().lower()
    if val_str.isdigit():
        return max(0, min(63, int(val_str)))
    if val_str in DSCP_MAP:
        return DSCP_MAP[val_str]
    raise ValueError(f"Unknown DSCP value or name: {val}")


def parse_precedence(val: Union[str, int]) -> int:
    """Parse IP Precedence value (0-7) from int or name."""
    if isinstance(val, int):
        return max(0, min(7, val))
    val_str = str(val).strip().lower()
    if val_str.isdigit():
        return max(0, min(7, int(val_str)))
    if val_str in PRECEDENCE_MAP:
        return PRECEDENCE_MAP[val_str]
    raise ValueError(f"Unknown IP Precedence value or name: {val}")


# ─────────────────────────────────────────────────────────────────────────────
# ClassMap & Match Rules
# ─────────────────────────────────────────────────────────────────────────────

class MatchRule:
    """A single match criterion in a ClassMap."""

    def __init__(self, rule_type: str, value: Any, raw_rule: Optional[str] = None):
        self.rule_type = rule_type.lower()
        self.value = value
        self.raw_rule = raw_rule or f"match {rule_type} {value}"

    def matches(self, packet: Dict[str, Any]) -> bool:
        """Check if packet matches this specific rule."""
        if self.rule_type == "any":
            return True

        if self.rule_type == "dscp":
            pkt_dscp = packet.get("dscp")
            if pkt_dscp is None and "tos" in packet:
                pkt_dscp = (packet["tos"] >> 2) & 0x3F
            if pkt_dscp is None:
                pkt_dscp = 0
            try:
                pkt_dscp_val = parse_dscp(pkt_dscp)
                target_dscp_val = parse_dscp(self.value)
                return pkt_dscp_val == target_dscp_val
            except ValueError:
                return False

        if self.rule_type in ("ip_precedence", "precedence", "ip precedence"):
            pkt_prec = packet.get("precedence")
            if pkt_prec is None:
                pkt_prec = packet.get("ip_precedence")
            if pkt_prec is None and "dscp" in packet:
                try:
                    pkt_prec = parse_dscp(packet["dscp"]) >> 3
                except ValueError:
                    pkt_prec = 0
            elif pkt_prec is None and "tos" in packet:
                pkt_prec = (packet["tos"] >> 5) & 0x07
            if pkt_prec is None:
                pkt_prec = 0
            try:
                pkt_prec_val = parse_precedence(pkt_prec)
                target_prec_val = parse_precedence(self.value)
                return pkt_prec_val == target_prec_val
            except ValueError:
                return False

        if self.rule_type == "protocol":
            pkt_proto = str(packet.get("protocol", "")).strip().lower()
            target_proto = str(self.value).strip().lower()

            if pkt_proto:
                if target_proto in ("voip", "rtp"):
                    return pkt_proto in ("voip", "rtp", "sip")
                if target_proto in ("video", "streaming"):
                    return pkt_proto in ("video", "rtsp", "streaming")
                return pkt_proto == target_proto

            # Infer protocol from port or DSCP when protocol is not explicitly provided
            dport = packet.get("dst_port") or packet.get("dport")
            if dport in (5060, 5061) or (isinstance(dport, int) and 16384 <= dport <= 32767):
                pkt_proto = "voip"
            elif dport in (554, 1935):
                pkt_proto = "video"
            elif dport in (80, 8080):
                pkt_proto = "http"
            elif dport == 443:
                pkt_proto = "https"
            elif packet.get("dscp") in (46, "ef", "EF"):
                pkt_proto = "voip"

            if target_proto in ("voip", "rtp"):
                return pkt_proto in ("voip", "rtp", "sip")
            if target_proto in ("video", "streaming"):
                return pkt_proto in ("video", "rtsp", "streaming")
            return pkt_proto == target_proto

        if self.rule_type in ("access_group", "access-group", "acl"):
            pkt_acl = str(packet.get("access_group", packet.get("acl", ""))).strip().lower()
            target_acl = str(self.value).strip().lower()
            if pkt_acl and pkt_acl == target_acl:
                return True
            # Also match if packet has matched_acl tag
            matched_acls = packet.get("matched_acls", [])
            if isinstance(matched_acls, list) and target_acl in [str(a).lower() for a in matched_acls]:
                return True
            return False

        if self.rule_type in ("cos", "vlan_cos"):
            pkt_cos = packet.get("cos", packet.get("vlan_cos", 0))
            return int(pkt_cos) == int(self.value)

        # Default fallback string comparison on packet fields
        if self.rule_type in packet:
            return str(packet[self.rule_type]).lower() == str(self.value).lower()

        return False

    def to_dict(self) -> Dict[str, Any]:
        return {
            "rule_type": self.rule_type,
            "value": self.value,
            "raw_rule": self.raw_rule,
        }

    @classmethod
    def parse(cls, rule_input: Union[str, Dict[str, Any], MatchRule]) -> MatchRule:
        """Parse raw rule string or dict into MatchRule."""
        if isinstance(rule_input, MatchRule):
            return rule_input

        if isinstance(rule_input, dict):
            rule_type = rule_input.get("rule_type", rule_input.get("type", "any"))
            value = rule_input.get("value", "")
            raw_rule = rule_input.get("raw_rule")
            return cls(rule_type=rule_type, value=value, raw_rule=raw_rule)

        text = str(rule_input).strip()
        lower = text.lower()

        if lower.startswith("match "):
            remainder = text[6:].strip()
        else:
            remainder = text

        tokens = remainder.split(None, 2)
        if not tokens:
            return cls("any", "", text)

        first = tokens[0].lower()

        if first == "any":
            return cls("any", "", text)

        if first == "dscp" and len(tokens) > 1:
            return cls("dscp", tokens[1], text)

        if first == "protocol" and len(tokens) > 1:
            return cls("protocol", tokens[1], text)

        if first in ("access-group", "access_group") and len(tokens) > 1:
            return cls("access-group", tokens[1], text)

        if first == "ip" and len(tokens) > 2 and tokens[1].lower() == "precedence":
            return cls("ip_precedence", tokens[2], text)

        if first == "precedence" and len(tokens) > 1:
            return cls("ip_precedence", tokens[1], text)

        if first == "cos" and len(tokens) > 1:
            return cls("cos", tokens[1], text)

        if len(tokens) == 2:
            return cls(tokens[0], tokens[1], text)

        return cls(first, remainder, text)


class ClassMap:
    """Cisco MQC ClassMap grouping packet match rules."""

    def __init__(
        self,
        name: str,
        match_type: str = "match-all",
        rules: Optional[List[Union[str, Dict[str, Any], MatchRule]]] = None,
        description: str = "",
    ):
        self.name = name.strip()
        self.match_type = match_type.lower()
        if self.match_type not in ("match-all", "match-any"):
            self.match_type = "match-all"
        self.description = description
        self.rules: List[MatchRule] = []
        if rules:
            for r in rules:
                self.add_rule(r)

    def add_rule(self, rule: Union[str, Dict[str, Any], MatchRule]) -> MatchRule:
        """Add a match rule to this ClassMap."""
        parsed = MatchRule.parse(rule)
        self.rules.append(parsed)
        return parsed

    def matches(self, packet: Dict[str, Any]) -> bool:
        """Evaluate packet against all match rules based on match_type."""
        # 'class-default' matches any packet
        if self.name.lower() in ("class-default", "default"):
            return True

        if not self.rules:
            return False

        if self.match_type == "match-any":
            return any(r.matches(packet) for r in self.rules)
        else:  # match-all
            return all(r.matches(packet) for r in self.rules)

    def to_dict(self) -> Dict[str, Any]:
        return {
            "name": self.name,
            "match_type": self.match_type,
            "description": self.description,
            "rules": [r.to_dict() for r in self.rules],
        }

    @classmethod
    def from_dict(cls, data: Dict[str, Any]) -> ClassMap:
        return cls(
            name=data["name"],
            match_type=data.get("match_type", "match-all"),
            rules=data.get("rules", []),
            description=data.get("description", ""),
        )


# ─────────────────────────────────────────────────────────────────────────────
# Policer & WRED Implementations
# ─────────────────────────────────────────────────────────────────────────────

class TokenBucket:
    """Two-Rate Three-Color or Single-Rate Token Bucket Policer (RFC 2697 / RFC 2698)."""

    def __init__(
        self,
        rate_bps: int,
        burst_bytes: int,
        excess_burst_bytes: Optional[int] = None,
        conform_action: str = "transmit",
        exceed_action: str = "drop",
        violate_action: str = "drop",
    ):
        self.rate_bps = max(1, int(rate_bps))
        self.burst_bytes = max(1, int(burst_bytes))
        self.excess_burst_bytes = int(excess_burst_bytes) if excess_burst_bytes is not None else self.burst_bytes
        self.conform_action = conform_action.lower()
        self.exceed_action = exceed_action.lower()
        self.violate_action = violate_action.lower()

        # Initial bucket tokens
        self.tokens = float(self.burst_bytes)
        self.excess_tokens = float(self.excess_burst_bytes)
        self.last_update_time = time.monotonic()

    def update(self, current_time: float) -> None:
        """Replenish tokens based on elapsed time."""
        delta = max(0.0, current_time - self.last_update_time)
        if delta > 0:
            added_bytes = (self.rate_bps / 8.0) * delta
            self.tokens = min(float(self.burst_bytes), self.tokens + added_bytes)
            self.excess_tokens = min(float(self.excess_burst_bytes), self.excess_tokens + added_bytes)
            self.last_update_time = current_time

    def process(self, packet_bytes: int, current_time: Optional[float] = None) -> Tuple[str, str]:
        """Process packet through token bucket.

        Returns: (conform_status, action)
          conform_status: 'conform' | 'exceed' | 'violate'
          action: 'transmit' | 'drop' | 'set-dscp-transmit' | etc.
        """
        now = current_time if current_time is not None else time.monotonic()
        self.update(now)

        if packet_bytes <= self.tokens:
            self.tokens -= packet_bytes
            return "conform", self.conform_action

        # Committed burst exceeded, check excess burst
        if packet_bytes <= self.excess_tokens:
            self.excess_tokens -= packet_bytes
            return "exceed", self.exceed_action

        # Both exceeded -> violate
        return "violate", self.violate_action


class WREDQueue:
    """Weighted Random Early Detection (WRED) queue manager."""

    def __init__(
        self,
        min_threshold: int = 20,
        max_threshold: int = 40,
        mark_probability: float = 0.10,
        weight: float = 0.002,
    ):
        self.min_threshold = int(min_threshold)
        self.max_threshold = int(max_threshold)
        self.mark_probability = float(mark_probability)
        self.weight = float(weight)

        self.average_queue_size = 0.0
        self.current_queue_packets = 0
        self.current_queue_bytes = 0

    def update_queue_state(self, current_depth: int) -> float:
        """Update Exponential Weighted Moving Average (EWMA) of queue depth."""
        self.average_queue_size = (1.0 - self.weight) * self.average_queue_size + self.weight * current_depth
        return self.average_queue_size

    def should_drop(
        self,
        current_depth: int,
        precedence: int = 0,
        random_val: Optional[float] = None,
    ) -> Tuple[bool, float]:
        """Determine whether WRED drops the packet.

        Returns: (should_drop, drop_prob)
        """
        avg = self.update_queue_state(current_depth)

        # Scale thresholds by IP precedence (higher precedence = higher threshold / lower drop prob)
        prec_factor = 1.0 + (precedence * 0.15)
        effective_min = self.min_threshold * prec_factor
        effective_max = self.max_threshold * prec_factor

        if avg < effective_min:
            return False, 0.0

        if avg >= effective_max:
            return True, 1.0

        # Linear ramp between min and max threshold
        range_span = effective_max - effective_min
        if range_span <= 0:
            return True, 1.0

        drop_prob = self.mark_probability * ((avg - effective_min) / range_span)
        drop_prob = max(0.0, min(1.0, drop_prob))

        r = random_val if random_val is not None else random.random()
        return (r < drop_prob), drop_prob


# ─────────────────────────────────────────────────────────────────────────────
# PolicyClass & PolicyMap
# ─────────────────────────────────────────────────────────────────────────────

class PolicyClass:
    """Actions associated with a single class in a PolicyMap."""

    def __init__(
        self,
        class_name: str,
        priority: Optional[Union[bool, int, float]] = None,
        bandwidth_percent: Optional[float] = None,
        police: Optional[Dict[str, Any]] = None,
        random_detect: Optional[Union[bool, Dict[str, Any]]] = None,
        set_dscp: Optional[Union[int, str]] = None,
        set_precedence: Optional[Union[int, str]] = None,
        queue_limit: Optional[int] = None,
    ):
        self.class_name = class_name.strip()
        self.priority = priority
        self.bandwidth_percent = float(bandwidth_percent) if bandwidth_percent is not None else None
        self.police = police
        self.random_detect = random_detect
        self.set_dscp = set_dscp
        self.set_precedence = set_precedence
        self.queue_limit = queue_limit

    def is_priority(self) -> bool:
        """True if configured for Low Latency Queuing (LLQ)."""
        return bool(self.priority)

    def to_dict(self) -> Dict[str, Any]:
        data: Dict[str, Any] = {"class_name": self.class_name}
        if self.priority is not None:
            data["priority"] = self.priority
        if self.bandwidth_percent is not None:
            data["bandwidth_percent"] = self.bandwidth_percent
        if self.police is not None:
            data["police"] = self.police
        if self.random_detect is not None:
            data["random_detect"] = self.random_detect
        if self.set_dscp is not None:
            data["set_dscp"] = self.set_dscp
        if self.set_precedence is not None:
            data["set_precedence"] = self.set_precedence
        if self.queue_limit is not None:
            data["queue_limit"] = self.queue_limit
        return data

    @classmethod
    def from_dict(cls, data: Dict[str, Any]) -> PolicyClass:
        return cls(
            class_name=data["class_name"],
            priority=data.get("priority"),
            bandwidth_percent=data.get("bandwidth_percent"),
            police=data.get("police"),
            random_detect=data.get("random_detect"),
            set_dscp=data.get("set_dscp"),
            set_precedence=data.get("set_precedence"),
            queue_limit=data.get("queue_limit"),
        )


class PolicyMap:
    """Cisco MQC PolicyMap attaching actions to classes."""

    def __init__(
        self,
        name: str,
        classes: Optional[List[Union[PolicyClass, Dict[str, Any]]]] = None,
        description: str = "",
    ):
        self.name = name.strip()
        self.description = description
        self.classes: List[PolicyClass] = []
        if classes:
            for c in classes:
                if isinstance(c, PolicyClass):
                    self.classes.append(c)
                elif isinstance(c, dict):
                    self.classes.append(PolicyClass.from_dict(c))

    def add_class(
        self,
        class_name: str,
        priority: Optional[Union[bool, int, float]] = None,
        bandwidth_percent: Optional[float] = None,
        police: Optional[Dict[str, Any]] = None,
        random_detect: Optional[Union[bool, Dict[str, Any]]] = None,
        set_dscp: Optional[Union[int, str]] = None,
        set_precedence: Optional[Union[int, str]] = None,
        queue_limit: Optional[int] = None,
    ) -> PolicyClass:
        """Add class action configuration to policy."""
        p_class = PolicyClass(
            class_name=class_name,
            priority=priority,
            bandwidth_percent=bandwidth_percent,
            police=police,
            random_detect=random_detect,
            set_dscp=set_dscp,
            set_precedence=set_precedence,
            queue_limit=queue_limit,
        )
        self.classes.append(p_class)
        return p_class

    def get_class(self, class_name: str) -> Optional[PolicyClass]:
        for c in self.classes:
            if c.class_name == class_name:
                return c
        return None

    def to_dict(self) -> Dict[str, Any]:
        return {
            "name": self.name,
            "description": self.description,
            "classes": [c.to_dict() for c in self.classes],
        }

    @classmethod
    def from_dict(cls, data: Dict[str, Any]) -> PolicyMap:
        return cls(
            name=data["name"],
            description=data.get("description", ""),
            classes=data.get("classes", []),
        )


# ─────────────────────────────────────────────────────────────────────────────
# QoS Engine
# ─────────────────────────────────────────────────────────────────────────────

class QoSEngine:
    """Core enterprise Cisco MQC QoS processing and telemetry engine."""

    def __init__(self, interface_speed_bps: int = 1_000_000_000):
        # 1 Gbps default interface speed
        self.interface_speed_bps = interface_speed_bps

        # Registered ClassMaps & PolicyMaps
        self.class_maps: Dict[str, ClassMap] = {}
        self.policy_maps: Dict[str, PolicyMap] = {}

        # Attached policies: (device, interface, direction) -> PolicyMap
        self.attached_policies: Dict[Tuple[str, str, str], PolicyMap] = {}

        # Interface telemetry stats: (device, interface) -> dict
        self.interface_stats: Dict[Tuple[str, str], Dict[str, Any]] = {}

        # State engines per interface & class
        self._policers: Dict[Tuple[str, str, str, str], TokenBucket] = {}
        self._wred_queues: Dict[Tuple[str, str, str, str], WREDQueue] = {}
        self._queue_depths: Dict[Tuple[str, str, str, str], int] = {}
        self._llq_latency_samples: Dict[Tuple[str, str], List[float]] = {}

        # Bootstrap standard default class
        self.register_class_map(ClassMap("class-default", "match-any", [MatchRule("any", "")]))

    def register_class_map(self, class_map: ClassMap) -> None:
        """Register or update a ClassMap."""
        self.class_maps[class_map.name] = class_map

    def get_class_map(self, name: str) -> Optional[ClassMap]:
        """Retrieve ClassMap by name."""
        return self.class_maps.get(name)

    def register_policy_map(self, policy_map: PolicyMap) -> None:
        """Register or update a PolicyMap."""
        self.policy_maps[policy_map.name] = policy_map

    def get_policy_map(self, name: str) -> Optional[PolicyMap]:
        """Retrieve PolicyMap by name."""
        return self.policy_maps.get(name)

    def attach_policy(
        self,
        device: str,
        interface: str,
        direction: str,
        policy: Union[str, PolicyMap],
    ) -> PolicyMap:
        """Attach a policy-map to a device interface in input or output direction."""
        dir_norm = direction.strip().lower()
        if dir_norm not in ("input", "output", "in", "out"):
            raise ValueError(f"Direction must be 'input' or 'output', got: {direction}")
        if dir_norm in ("in", "input"):
            dir_norm = "input"
        else:
            dir_norm = "output"

        if isinstance(policy, str):
            pm = self.get_policy_map(policy)
            if not pm:
                raise ValueError(f"PolicyMap '{policy}' not found.")
        elif isinstance(policy, PolicyMap):
            pm = policy
            self.register_policy_map(pm)
        else:
            raise TypeError("policy must be a PolicyMap or policy name string")

        key = (device, interface, dir_norm)
        self.attached_policies[key] = pm

        # Ensure interface stats initialized and policy recorded
        stats = self._ensure_interface_stats(device, interface)
        stats["policies"][dir_norm] = pm.name
        return pm

    def get_attached_policy(
        self,
        device: str,
        interface: str,
        direction: str = "output",
    ) -> Optional[PolicyMap]:
        """Get policy attached to device/interface/direction."""
        dir_norm = "input" if direction.lower() in ("in", "input") else "output"
        return self.attached_policies.get((device, interface, dir_norm))

    def _ensure_interface_stats(self, device: str, interface: str) -> Dict[str, Any]:
        key = (device, interface)
        if key not in self.interface_stats:
            self.interface_stats[key] = {
                "device": device,
                "interface": interface,
                "conform_bytes": 0,
                "exceed_bytes": 0,
                "violate_bytes": 0,
                "matched_packets": 0,
                "drop_counts": 0,
                "llq_latency": 0.0,
                "llq_latency_ms": 0.0,
                "classes": {},
                "policies": {"input": None, "output": None},
            }
        return self.interface_stats[key]

    def _ensure_class_stats(self, device: str, interface: str, class_name: str) -> Dict[str, Any]:
        stats = self._ensure_interface_stats(device, interface)
        if class_name not in stats["classes"]:
            stats["classes"][class_name] = {
                "class_name": class_name,
                "matched_packets": 0,
                "matched_bytes": 0,
                "conform_bytes": 0,
                "exceed_bytes": 0,
                "violate_bytes": 0,
                "drop_counts": 0,
                "wred_drops": 0,
                "queue_depth_packets": 0,
                "queue_depth_bytes": 0,
            }
        return stats["classes"][class_name]

    def _get_policer(
        self,
        device: str,
        interface: str,
        direction: str,
        class_name: str,
        police_cfg: Dict[str, Any],
    ) -> TokenBucket:
        key = (device, interface, direction, class_name)
        if key not in self._policers:
            rate = police_cfg.get("rate_bps") or police_cfg.get("rate") or police_cfg.get("cir") or 1_000_000
            burst = police_cfg.get("burst_bytes") or police_cfg.get("burst") or police_cfg.get("bc") or 8_000
            excess = police_cfg.get("excess_burst_bytes") or police_cfg.get("be")
            conform_act = police_cfg.get("conform_action", "transmit")
            exceed_act = police_cfg.get("exceed_action", "drop")
            violate_act = police_cfg.get("violate_action", "drop")

            self._policers[key] = TokenBucket(
                rate_bps=int(rate),
                burst_bytes=int(burst),
                excess_burst_bytes=excess,
                conform_action=conform_act,
                exceed_action=exceed_act,
                violate_action=violate_act,
            )
        return self._policers[key]

    def _get_wred_queue(
        self,
        device: str,
        interface: str,
        direction: str,
        class_name: str,
        wred_cfg: Union[bool, Dict[str, Any]],
    ) -> WREDQueue:
        key = (device, interface, direction, class_name)
        if key not in self._wred_queues:
            if isinstance(wred_cfg, dict):
                min_th = wred_cfg.get("min_threshold", 20)
                max_th = wred_cfg.get("max_threshold", 40)
                prob = wred_cfg.get("mark_probability", 0.10)
                weight = wred_cfg.get("weight", 0.002)
            else:
                min_th, max_th, prob, weight = 20, 40, 0.10, 0.002

            self._wred_queues[key] = WREDQueue(
                min_threshold=min_th,
                max_threshold=max_th,
                mark_probability=prob,
                weight=weight,
            )
        return self._wred_queues[key]

    def process_packet(
        self,
        device: str,
        interface: str,
        direction: str,
        packet: Dict[str, Any],
    ) -> Dict[str, Any]:
        """Process packet through QoS engine.

        Matches packet against class-maps, applies priority/bandwidth queuing,
        policing (token bucket algorithm), remarking, or drop, and returns
        QoS decision with queue delay and conform status.
        """
        dir_norm = "input" if direction.lower() in ("in", "input") else "output"
        packet_size = int(packet.get("size", packet.get("length", packet.get("bytes", 1000))))
        packet_time = packet.get("timestamp", time.monotonic())

        # Original DSCP / IP Precedence
        orig_dscp_raw = packet.get("dscp")
        if orig_dscp_raw is None and "tos" in packet:
            orig_dscp_raw = (packet["tos"] >> 2) & 0x3F
        try:
            original_dscp = parse_dscp(orig_dscp_raw if orig_dscp_raw is not None else 0)
        except ValueError:
            original_dscp = 0

        orig_prec_raw = packet.get("ip_precedence", packet.get("precedence"))
        if orig_prec_raw is None:
            original_prec = original_dscp >> 3
        else:
            try:
                original_prec = parse_precedence(orig_prec_raw)
            except ValueError:
                original_prec = 0

        stats = self._ensure_interface_stats(device, interface)

        # Retrieve attached policy
        policy = self.attached_policies.get((device, interface, dir_norm))
        if policy:
            stats["policies"][dir_norm] = policy.name
        else:
            # No policy attached: transparent FIFO pass-through
            stats["matched_packets"] += 1
            stats["conform_bytes"] += packet_size
            tx_delay = (packet_size * 8.0) / (self.interface_speed_bps / 1000.0)
            return {
                "device": device,
                "interface": interface,
                "direction": dir_norm,
                "matched_class": "default",
                "action": "transmit",
                "conform_status": "conform",
                "queue_type": "fifo",
                "queue_delay_ms": round(tx_delay, 3),
                "original_dscp": original_dscp,
                "remarked_dscp": original_dscp,
                "original_precedence": original_prec,
                "remarked_precedence": original_prec,
                "packet_size": packet_size,
                "dropped": False,
                "drop_reason": None,
                "timestamp": packet_time,
            }

        # Match against policy classes in sequence
        matched_policy_class: Optional[PolicyClass] = None
        matched_class_name = "class-default"

        for p_class in policy.classes:
            c_name = p_class.class_name
            cmap = self.get_class_map(c_name)
            if cmap and cmap.matches(packet):
                matched_policy_class = p_class
                matched_class_name = c_name
                break
            elif c_name.lower() in ("class-default", "default"):
                # fallback candidate
                matched_policy_class = p_class
                matched_class_name = c_name

        if not matched_policy_class:
            # Fallback to default class
            matched_policy_class = PolicyClass(class_name="class-default")
            matched_class_name = "class-default"

        c_stats = self._ensure_class_stats(device, interface, matched_class_name)
        c_stats["matched_packets"] += 1
        c_stats["matched_bytes"] += packet_size
        stats["matched_packets"] += 1

        conform_status = "conform"
        action = "transmit"
        dropped = False
        drop_reason = None
        remarked_dscp = original_dscp
        remarked_prec = original_prec

        # 1. Policing (Token Bucket)
        if matched_policy_class.police:
            policer = self._get_policer(
                device, interface, dir_norm, matched_class_name, matched_policy_class.police
            )
            conform_status, act = policer.process(packet_size, packet_time)

            if conform_status == "conform":
                stats["conform_bytes"] += packet_size
                c_stats["conform_bytes"] += packet_size
            elif conform_status == "exceed":
                stats["exceed_bytes"] += packet_size
                c_stats["exceed_bytes"] += packet_size
            else:  # violate
                stats["violate_bytes"] += packet_size
                c_stats["violate_bytes"] += packet_size

            if act == "drop":
                dropped = True
                drop_reason = f"police_{conform_status}"
                action = "drop"
            elif act.startswith("set-dscp-transmit"):
                action = "remark"
                parts = act.split()
                if len(parts) > 1:
                    try:
                        remarked_dscp = parse_dscp(parts[1])
                        remarked_prec = remarked_dscp >> 3
                    except ValueError:
                        pass
            else:
                action = act

        else:
            # Without policer, all matched packets conform
            stats["conform_bytes"] += packet_size
            c_stats["conform_bytes"] += packet_size

        # 2. WRED (Random Detect)
        if not dropped and matched_policy_class.random_detect:
            wred = self._get_wred_queue(
                device, interface, dir_norm, matched_class_name, matched_policy_class.random_detect
            )
            q_depth = self._queue_depths.get((device, interface, dir_norm, matched_class_name), 0)
            should_wred_drop, drop_prob = wred.should_drop(
                current_depth=q_depth,
                precedence=original_prec,
                random_val=packet.get("wred_random"),
            )
            if should_wred_drop:
                dropped = True
                drop_reason = "wred_drop"
                action = "drop"
                c_stats["wred_drops"] += 1

        # 3. Remarking (set dscp / set precedence)
        if not dropped:
            if matched_policy_class.set_dscp is not None:
                try:
                    remarked_dscp = parse_dscp(matched_policy_class.set_dscp)
                    remarked_prec = remarked_dscp >> 3
                    if action != "drop":
                        action = "remark"
                except ValueError:
                    pass

            if matched_policy_class.set_precedence is not None:
                try:
                    remarked_prec = parse_precedence(matched_policy_class.set_precedence)
                    # When IP Precedence is remarked, Cisco sets DSCP = prec << 3 if not explicitly set
                    if matched_policy_class.set_dscp is None:
                        remarked_dscp = remarked_prec << 3
                    if action != "drop":
                        action = "remark"
                except ValueError:
                    pass

        # 4. Queuing Delay Calculation
        queue_depth_key = (device, interface, dir_norm, matched_class_name)
        curr_depth = self._queue_depths.get(queue_depth_key, 0)

        if dropped:
            stats["drop_counts"] += 1
            c_stats["drop_counts"] += 1
            queue_delay_ms = 0.0
            queue_type = "dropped"
        else:
            # Base wire transmission delay: L * 8 / BW (ms)
            base_tx_delay_ms = (packet_size * 8.0) / (self.interface_speed_bps / 1000.0)

            if matched_policy_class.is_priority():
                # Low Latency Queuing (LLQ)
                # LLQ packets bypass CBWFQ queues, minimal guaranteed latency (0.2ms - 1.2ms)
                queue_type = "priority"
                queue_delay_ms = max(0.15, base_tx_delay_ms + 0.10 + (curr_depth * 0.01))
                # Record LLQ latency sample
                llq_key = (device, interface)
                if llq_key not in self._llq_latency_samples:
                    self._llq_latency_samples[llq_key] = []
                self._llq_latency_samples[llq_key].append(queue_delay_ms)
                # Keep rolling window of 100 samples
                if len(self._llq_latency_samples[llq_key]) > 100:
                    self._llq_latency_samples[llq_key].pop(0)
                stats["llq_latency"] = sum(self._llq_latency_samples[llq_key]) / len(self._llq_latency_samples[llq_key])
                stats["llq_latency_ms"] = stats["llq_latency"]

            elif matched_policy_class.bandwidth_percent is not None:
                # Class-Based Weighted Fair Queuing (CBWFQ)
                queue_type = "cbwfq"
                bw_pct = max(1.0, min(100.0, matched_policy_class.bandwidth_percent))
                class_rate_bps = self.interface_speed_bps * (bw_pct / 100.0)
                # Queuing delay based on class share and backlog
                backlog_bytes = curr_depth * packet_size
                queue_delay_ms = base_tx_delay_ms + ((backlog_bytes * 8.0) / (class_rate_bps / 1000.0)) + 1.5
            else:
                # Best-effort FIFO queue
                queue_type = "fifo"
                backlog_bytes = curr_depth * packet_size
                queue_delay_ms = base_tx_delay_ms + ((backlog_bytes * 8.0) / (self.interface_speed_bps / 2000.0)) + 3.0

            # Increment queue depth for simulated congestion
            self._queue_depths[queue_depth_key] = min(100, curr_depth + 1)
            c_stats["queue_depth_packets"] = self._queue_depths[queue_depth_key]
            c_stats["queue_depth_bytes"] = self._queue_depths[queue_depth_key] * packet_size

        return {
            "device": device,
            "interface": interface,
            "direction": dir_norm,
            "matched_class": matched_class_name,
            "action": action,
            "conform_status": conform_status,
            "queue_type": queue_type,
            "queue_delay_ms": round(queue_delay_ms, 3),
            "original_dscp": original_dscp,
            "remarked_dscp": remarked_dscp,
            "original_precedence": original_prec,
            "remarked_precedence": remarked_prec,
            "packet_size": packet_size,
            "dropped": dropped,
            "drop_reason": drop_reason,
            "timestamp": packet_time,
        }

    def get_interface_stats(self, device: str, interface: str) -> Dict[str, Any]:
        """Returns conform/exceed/violate byte counts, matched packets, drop counts, and LLQ latency."""
        stats = self._ensure_interface_stats(device, interface)
        in_policy = self.attached_policies.get((device, interface, "input"))
        out_policy = self.attached_policies.get((device, interface, "output"))
        stats["policies"]["input"] = in_policy.name if in_policy else None
        stats["policies"]["output"] = out_policy.name if out_policy else None
        return {
            "device": device,
            "interface": interface,
            "conform_bytes": stats["conform_bytes"],
            "exceed_bytes": stats["exceed_bytes"],
            "violate_bytes": stats["violate_bytes"],
            "matched_packets": stats["matched_packets"],
            "drop_counts": stats["drop_counts"],
            "llq_latency": round(stats["llq_latency"], 3),
            "llq_latency_ms": round(stats["llq_latency_ms"], 3),
            "classes": stats["classes"],
            "policies": stats["policies"],
        }

    def reset_stats(self, device: Optional[str] = None, interface: Optional[str] = None) -> None:
        """Reset interface counters and queue state."""
        if device and interface:
            key = (device, interface)
            self.interface_stats.pop(key, None)
            self._llq_latency_samples.pop(key, None)
            keys_to_del = [k for k in self._queue_depths if k[0] == device and k[1] == interface]
            for k in keys_to_del:
                self._queue_depths.pop(k, None)
                self._policers.pop(k, None)
                self._wred_queues.pop(k, None)
        else:
            self.interface_stats.clear()
            self._llq_latency_samples.clear()
            self._queue_depths.clear()
            self._policers.clear()
            self._wred_queues.clear()

    def simulate_traffic(
        self,
        device: str = "R1",
        interface: str = "GigabitEthernet0/1",
        voip_count: int = 50,
        video_count: int = 50,
        be_count: int = 50,
    ) -> Dict[str, Any]:
        """Simulate a burst of VoIP (EF), Video (AF41), and Best-Effort packets through the QoS engine."""
        # Ensure default enterprise QoS policy is attached if none present
        if not self.get_attached_policy(device, interface, "output"):
            self._setup_default_enterprise_policy(device, interface)

        results: List[Dict[str, Any]] = []
        now = time.monotonic()

        # Interleave packets in realistic traffic bursts
        all_packets: List[Dict[str, Any]] = []

        # VoIP packets (G.711 / RTP, EF DSCP, 200 bytes, ~20ms interval)
        for i in range(voip_count):
            all_packets.append({
                "type": "voip",
                "protocol": "voip",
                "dscp": "ef",
                "size": 200,
                "timestamp": now + (i * 0.02),
            })

        # Video packets (H.264 / streaming, AF41 DSCP, 1400 bytes, bursty)
        for i in range(video_count):
            all_packets.append({
                "type": "video",
                "protocol": "video",
                "dscp": "af41",
                "size": 1400,
                "timestamp": now + (i * 0.015),
            })

        # Best-Effort packets (Bulk data / web, default DSCP, 1500 bytes)
        for i in range(be_count):
            all_packets.append({
                "type": "best_effort",
                "protocol": "tcp",
                "dscp": "default",
                "size": 1500,
                "timestamp": now + (i * 0.01),
            })

        # Sort by simulated timestamp to simulate arrival order
        all_packets.sort(key=lambda p: p["timestamp"])

        for pkt in all_packets:
            decision = self.process_packet(device, interface, "output", pkt)
            decision["traffic_type"] = pkt["type"]
            results.append(decision)

        # Compute per-category summaries
        summary: Dict[str, Any] = {}
        for cat in ("voip", "video", "best_effort"):
            cat_decisions = [d for d in results if d.get("traffic_type") == cat]
            if cat_decisions:
                delays = [d["queue_delay_ms"] for d in cat_decisions if not d["dropped"]]
                dropped_cnt = sum(1 for d in cat_decisions if d["dropped"])
                conform_cnt = sum(1 for d in cat_decisions if d["conform_status"] == "conform")
                exceed_cnt = sum(1 for d in cat_decisions if d["conform_status"] == "exceed")
                violate_cnt = sum(1 for d in cat_decisions if d["conform_status"] == "violate")

                summary[cat] = {
                    "matched_packets": len(cat_decisions),
                    "delivered_packets": len(delays),
                    "dropped_packets": dropped_cnt,
                    "loss_rate_percent": round((dropped_cnt / len(cat_decisions)) * 100.0, 2),
                    "avg_delay_ms": round(sum(delays) / len(delays), 3) if delays else 0.0,
                    "min_delay_ms": round(min(delays), 3) if delays else 0.0,
                    "max_delay_ms": round(max(delays), 3) if delays else 0.0,
                    "conform_count": conform_cnt,
                    "exceed_count": exceed_cnt,
                    "violate_count": violate_cnt,
                }

        stats = self.get_interface_stats(device, interface)

        return {
            "device": device,
            "interface": interface,
            "total_packets": len(results),
            "summary": summary,
            "interface_stats": stats,
            "sample_decisions": results[:15],
        }

    def _setup_default_enterprise_policy(self, device: str, interface: str) -> PolicyMap:
        """Helper to create and attach standard Cisco Enterprise MQC QoS Policy."""
        # Class maps
        cm_voip = ClassMap("CM-VOICE", "match-all")
        cm_voip.add_rule("match dscp ef")
        self.register_class_map(cm_voip)

        cm_video = ClassMap("CM-VIDEO", "match-all")
        cm_video.add_rule("match dscp af41")
        self.register_class_map(cm_video)

        cm_be = ClassMap("class-default", "match-any")
        self.register_class_map(cm_be)

        # Policy map: Enterprise-QoS
        # 1. Voice in LLQ Priority (guaranteed latency and bandwidth, with strict policing)
        # 2. Video in CBWFQ with 40% bandwidth
        # 3. Class-default with WRED
        pm = PolicyMap("PM-ENTERPRISE-QOS", description="Standard Cisco 3-Tier Enterprise QoS Policy")
        pm.add_class(
            class_name="CM-VOICE",
            priority=True,
            police={
                "rate_bps": 2_000_000,  # 2 Mbps committed rate
                "burst_bytes": 16_000,
                "conform_action": "transmit",
                "exceed_action": "drop",
            },
        )
        pm.add_class(
            class_name="CM-VIDEO",
            bandwidth_percent=40.0,
            police={
                "rate_bps": 10_000_000,  # 10 Mbps
                "burst_bytes": 32_000,
                "conform_action": "transmit",
                "exceed_action": "set-dscp-transmit af42",
            },
        )
        pm.add_class(
            class_name="class-default",
            bandwidth_percent=25.0,
            random_detect=True,
        )

        self.register_policy_map(pm)
        self.attach_policy(device, interface, "output", pm)
        return pm


# Global singleton instance
default_qos_engine = QoSEngine()


def get_qos_engine() -> QoSEngine:
    """Return global QoSEngine instance."""
    return default_qos_engine
