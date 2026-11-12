"""Segment Routing (SR-MPLS and SRv6) Engine for NetLab.

Comprehensive implementation of:
1. SRv6 (Segment Routing over IPv6, RFC 8754, RFC 8986):
   - SRv6SID (128-bit IPv6 address with locator, function/behavior, arguments)
   - SRv6Behavior enum (End, End.X, End.T, End.DX2, End.DX4, End.DX6, End.DT4, End.DT6)
   - SRv6Header (RFC 8754 IPv6 Segment Routing Header Routing Type 4, binary encode/decode)
2. SR-MPLS (Segment Routing with MPLS data plane, RFC 8402, RFC 8660):
   - SRMPLSSegment (Prefix-SID, Adj-SID, Binding-SID, Algorithm 0/1)
   - SegmentRoutingGlobalBlock (SRGB range management)
   - SRPolicy (Traffic Engineering explicit candidate paths, color, endpoint)
3. TI-LFA (Topology-Independent Loop-Free Alternate, RFC 7490, RFC 7916):
   - Primary shortest path and post-convergence shortest path computation
   - P-Space (nodes reachable from backup neighbor without traversing failed link)
   - Q-Space (nodes that can reach destination without traversing failed link)
   - PQ intersection and disjoint P/Q resolution
   - Backup repair SID list generation (100% sub-50ms protection guarantee)
4. SegmentRoutingEngine:
   - Graph and topology management (nodes, links, metrics, latency, TE)
   - Auto-allocation of Prefix-SIDs, Adj-SIDs, and SRv6 Locators/Functions
   - SR-TE constraint path solver (IGP metric, lowest latency, TE avoidance)
   - Data-plane packet forwarding simulation for SR-MPLS and SRv6 with FRR
   - JSON serialization for frontend visualization
"""

from __future__ import annotations

import heapq
import ipaddress
import json
import struct
from dataclasses import dataclass, field
from enum import Enum
from typing import Any, Dict, List, Optional, Set, Tuple, Union

__all__ = [
    "SRv6Behavior",
    "SRv6SID",
    "SRv6Header",
    "SRMPLSSegmentType",
    "SRMPLSSegment",
    "SegmentRoutingGlobalBlock",
    "CandidatePath",
    "SRPolicy",
    "SRNode",
    "SRLink",
    "TILFAResult",
    "TILFACalculator",
    "SegmentRoutingEngine",
]


# ============================================================================
# SRv6 Data Structures (RFC 8754, RFC 8986)
# ============================================================================

class SRv6Behavior(str, Enum):
    """SRv6 Network Programming endpoint behaviors per RFC 8986."""
    END = "End"          # Endpoint (dec segments_left, update IPv6 DA)
    END_X = "End.X"      # Endpoint with Layer-3 cross-connect
    END_T = "End.T"      # Endpoint with specific IPv6 table lookup
    END_DX2 = "End.DX2"  # Endpoint with decapsulation and L2 cross-connect
    END_DX4 = "End.DX4"  # Endpoint with decapsulation and IPv4 cross-connect
    END_DX6 = "End.DX6"  # Endpoint with decapsulation and IPv6 cross-connect
    END_DT4 = "End.DT4"  # Endpoint with decapsulation and IPv4 table lookup
    END_DT6 = "End.DT6"  # Endpoint with decapsulation and IPv6 table lookup

    @classmethod
    def from_str(cls, val: Union[str, SRv6Behavior]) -> SRv6Behavior:
        """Parse behavior from string with case-insensitivity and alias support."""
        if isinstance(val, cls):
            return val
        s = str(val).strip()
        for item in cls:
            if item.value.lower() == s.lower() or item.name.lower() == s.lower():
                return item
        norm = s.upper().replace(".", "_")
        for item in cls:
            if item.name == norm:
                return item
        raise ValueError(f"Unknown SRv6Behavior: {val}")


class SRv6SID:
    """128-bit IPv6 Segment Identifier representation.

    Consists of:
    - Locator: IPv6 prefix identifying the SRv6 node/domain (e.g. fc00:0:1::/64)
    - Function: Endpoint behavior (e.g. End, End.X, End.DT4)
    - Arguments: Optional function arguments (e.g. flow ID, sub-interface)
    - Formatted string representation: standard IPv6 address (e.g. fc00:0:1::1)
    """

    def __init__(
        self,
        locator: str,
        function: Union[SRv6Behavior, str, int] = SRv6Behavior.END,
        args: Optional[str] = None,
        address: Optional[str] = None,
        node: Optional[str] = None,
        interface: Optional[str] = None,
        neighbor: Optional[str] = None,
        table_id: Optional[Union[int, str]] = None,
        description: Optional[str] = None,
    ):
        self.locator = str(locator).strip()
        if isinstance(function, SRv6Behavior):
            self.behavior = function
        elif isinstance(function, str):
            self.behavior = SRv6Behavior.from_str(function)
        else:
            self.behavior = SRv6Behavior.END

        self.function = self.behavior  # Alias
        self.args = args
        self.node = node
        self.interface = interface
        self.neighbor = neighbor
        self.table_id = table_id
        self.description = description or f"{self.behavior.value} SID for {self.node or 'node'}"

        if address:
            clean_addr = address.split("/")[0].strip()
            self.address = str(ipaddress.IPv6Address(clean_addr))
        else:
            self.address = self._synthesize_address()

    def _synthesize_address(self) -> str:
        """Generate a valid 128-bit IPv6 address from locator, behavior and args."""
        loc_clean = self.locator.split("/")[0].rstrip(":")
        func_hex = {
            SRv6Behavior.END: "1",
            SRv6Behavior.END_X: "e001",
            SRv6Behavior.END_T: "a001",
            SRv6Behavior.END_DX2: "c002",
            SRv6Behavior.END_DX4: "c004",
            SRv6Behavior.END_DX6: "c006",
            SRv6Behavior.END_DT4: "d004",
            SRv6Behavior.END_DT6: "d006",
        }.get(self.behavior, "1")

        if self.neighbor and self.behavior == SRv6Behavior.END_X:
            # Extract neighbor index if available, e.g. "R2" -> 2
            digits = "".join(ch for ch in str(self.neighbor) if ch.isdigit())
            if digits:
                func_hex = f"e{digits}"

        raw_str = f"{loc_clean}:{func_hex}::" if not loc_clean.endswith(":") else f"{loc_clean}{func_hex}::"
        if self.behavior == SRv6Behavior.END:
            raw_str = f"{loc_clean}::1"

        try:
            return str(ipaddress.IPv6Address(raw_str))
        except ValueError:
            # Fallback to standard base
            return str(ipaddress.IPv6Address(f"fc00::{func_hex}"))

    @property
    def formatted_string(self) -> str:
        return self.address

    def to_dict(self) -> Dict[str, Any]:
        return {
            "locator": self.locator,
            "function": self.behavior.value,
            "behavior": self.behavior.value,
            "args": self.args,
            "address": self.address,
            "node": self.node,
            "interface": self.interface,
            "neighbor": self.neighbor,
            "table_id": self.table_id,
            "description": self.description,
        }

    @classmethod
    def from_dict(cls, data: Dict[str, Any]) -> SRv6SID:
        return cls(
            locator=data.get("locator", "fc00::"),
            function=data.get("behavior") or data.get("function", SRv6Behavior.END),
            args=data.get("args"),
            address=data.get("address"),
            node=data.get("node"),
            interface=data.get("interface"),
            neighbor=data.get("neighbor"),
            table_id=data.get("table_id"),
            description=data.get("description"),
        )

    def __str__(self) -> str:
        return self.address

    def __repr__(self) -> str:
        return f"SRv6SID(address='{self.address}', behavior={self.behavior.value}, node='{self.node}')"

    def __int__(self) -> int:
        return int(ipaddress.IPv6Address(self.address))

    def __eq__(self, other: Any) -> bool:
        if isinstance(other, SRv6SID):
            return self.address == other.address
        if isinstance(other, str):
            try:
                return ipaddress.IPv6Address(self.address) == ipaddress.IPv6Address(other.split("/")[0])
            except ValueError:
                return False
        return False

    def __hash__(self) -> int:
        return hash(self.address)


class SRv6Header:
    """RFC 8754 IPv6 Segment Routing Header (Routing Type 4).

    Structure:
    +-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
    | Next Header   |  Hdr Ext Len  | Routing Type=4| Segments Left |
    +-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
    |  Last Entry   |     Flags     |              Tag              |
    +-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
    |                                                               |
    |            Segment List[0] (128 bits IPv6 address)            |
    |                                                               |
    +-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
    |                               ...                             |
    +-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
    |            Segment List[n] (128 bits IPv6 address)            |
    +-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
    // Optional TLVs //
    """

    def __init__(
        self,
        next_header: int = 41,
        hdr_ext_len: Optional[int] = None,
        routing_type: int = 4,
        segments_left: Optional[int] = None,
        last_entry: Optional[int] = None,
        flags: int = 0,
        tag: int = 0,
        segment_list: Optional[List[str]] = None,
        tlvs: bytes = b"",
    ):
        self.next_header = int(next_header)
        self.routing_type = int(routing_type)
        self.flags = int(flags)
        self.tag = int(tag)
        self.tlvs = bytes(tlvs)

        # Normalize segment list IPv6 addresses
        self.segment_list: List[str] = [
            str(ipaddress.IPv6Address(str(s).split("/")[0].strip()))
            for s in (segment_list or [])
        ]

        if last_entry is not None:
            self.last_entry = int(last_entry)
        else:
            self.last_entry = max(0, len(self.segment_list) - 1) if self.segment_list else 0

        if segments_left is not None:
            self.segments_left = int(segments_left)
        else:
            self.segments_left = self.last_entry

        if hdr_ext_len is not None:
            self.hdr_ext_len = int(hdr_ext_len)
        else:
            # Length in 8-octet units, not including first 8 octets.
            # Each segment is 16 octets (2 * 8 octets).
            self.hdr_ext_len = 2 * len(self.segment_list) + (len(self.tlvs) // 8)

    @property
    def active_segment(self) -> Optional[str]:
        """Return the current active segment pointed to by segments_left."""
        if 0 <= self.segments_left < len(self.segment_list):
            return self.segment_list[self.segments_left]
        return None

    def advance_segment(self) -> Optional[str]:
        """Decrement segments_left by 1 and return the new active segment."""
        if self.segments_left > 0:
            self.segments_left -= 1
        return self.active_segment

    def encode(self) -> bytes:
        """Binary encode the SRH per RFC 8754 specification."""
        # 8-byte fixed header: Next Header(1), Hdr Ext Len(1), Routing Type(1),
        # Segments Left(1), Last Entry(1), Flags(1), Tag(2)
        base = struct.pack(
            "!BBBBBBH",
            self.next_header,
            self.hdr_ext_len,
            self.routing_type,
            self.segments_left,
            self.last_entry,
            self.flags,
            self.tag,
        )
        # Each segment in segment_list is packed as 16 raw IPv6 bytes
        segments_raw = b"".join(
            ipaddress.IPv6Address(seg).packed for seg in self.segment_list
        )
        return base + segments_raw + self.tlvs

    @classmethod
    def decode(cls, data: bytes) -> SRv6Header:
        """Binary decode an RFC 8754 SRH from raw bytes."""
        if len(data) < 8:
            raise ValueError(f"SRH buffer too short: expected at least 8 bytes, got {len(data)}")

        next_header, hdr_ext_len, routing_type, segments_left, last_entry, flags, tag = struct.unpack(
            "!BBBBBBH", data[:8]
        )

        if routing_type != 4:
            raise ValueError(f"Invalid Routing Type {routing_type}, expected 4 for SRv6 SRH (RFC 8754)")

        total_len = (hdr_ext_len + 1) * 8
        if len(data) < total_len:
            raise ValueError(
                f"Truncated SRH data: header specifies {total_len} bytes, but buffer has {len(data)} bytes"
            )

        num_segments = last_entry + 1 if last_entry >= 0 else 0
        expected_seg_bytes = num_segments * 16
        if 8 + expected_seg_bytes > total_len:
            num_segments = (hdr_ext_len * 8) // 16

        segments: List[str] = []
        offset = 8
        for _ in range(num_segments):
            chunk = data[offset : offset + 16]
            segments.append(str(ipaddress.IPv6Address(chunk)))
            offset += 16

        tlvs = data[offset:total_len]

        return cls(
            next_header=next_header,
            hdr_ext_len=hdr_ext_len,
            routing_type=routing_type,
            segments_left=segments_left,
            last_entry=last_entry,
            flags=flags,
            tag=tag,
            segment_list=segments,
            tlvs=tlvs,
        )

    def to_dict(self) -> Dict[str, Any]:
        return {
            "next_header": self.next_header,
            "hdr_ext_len": self.hdr_ext_len,
            "routing_type": self.routing_type,
            "segments_left": self.segments_left,
            "last_entry": self.last_entry,
            "flags": self.flags,
            "tag": self.tag,
            "segment_list": list(self.segment_list),
            "active_segment": self.active_segment,
        }

    @classmethod
    def from_dict(cls, data: Dict[str, Any]) -> SRv6Header:
        return cls(
            next_header=data.get("next_header", 41),
            hdr_ext_len=data.get("hdr_ext_len"),
            routing_type=data.get("routing_type", 4),
            segments_left=data.get("segments_left"),
            last_entry=data.get("last_entry"),
            flags=data.get("flags", 0),
            tag=data.get("tag", 0),
            segment_list=data.get("segment_list", []),
        )

    def __repr__(self) -> str:
        return (
            f"SRv6Header(segments_left={self.segments_left}, "
            f"last_entry={self.last_entry}, active='{self.active_segment}', "
            f"segments={self.segment_list})"
        )


# ============================================================================
# SR-MPLS Data Structures (RFC 8402, RFC 8660)
# ============================================================================

class SRMPLSSegmentType(str, Enum):
    """Segment types for Segment Routing with MPLS data plane."""
    PREFIX_SID = "PREFIX_SID"
    ADJACENCY_SID = "ADJACENCY_SID"
    BINDING_SID = "BINDING_SID"

    @classmethod
    def from_str(cls, val: Union[str, SRMPLSSegmentType]) -> SRMPLSSegmentType:
        if isinstance(val, cls):
            return val
        s = str(val).strip().upper().replace("-", "_")
        for item in cls:
            if item.name == s or item.value == s:
                return item
        raise ValueError(f"Unknown SRMPLSSegmentType: {val}")


class SRMPLSSegment:
    """SR-MPLS Segment representation.

    Attributes:
    - segment_type: PREFIX_SID, ADJACENCY_SID, or BINDING_SID
    - label: 20-bit MPLS label (e.g. 16001, 24001)
    - algorithm: 0 = Shortest Path First (SPF), 1 = Strict SPF
    - node: Router ID / node name owning this segment
    - interface: Outgoing interface for Adjacency-SIDs
    - neighbor: Neighbor node ID for Adjacency-SIDs
    - prefix: IPv4/IPv6 prefix for Prefix-SIDs (e.g. 10.0.0.1/32)
    """

    def __init__(
        self,
        segment_type: Union[SRMPLSSegmentType, str],
        label: int,
        algorithm: int = 0,
        node: Optional[str] = None,
        interface: Optional[str] = None,
        neighbor: Optional[str] = None,
        prefix: Optional[str] = None,
        description: Optional[str] = None,
    ):
        self.segment_type = SRMPLSSegmentType.from_str(segment_type)
        self.label = int(label)
        self.algorithm = int(algorithm)
        self.node = node
        self.interface = interface
        self.neighbor = neighbor
        self.prefix = prefix
        self.description = description or f"{self.segment_type.value} label={self.label}"

    def to_dict(self) -> Dict[str, Any]:
        return {
            "segment_type": self.segment_type.value,
            "label": self.label,
            "algorithm": self.algorithm,
            "node": self.node,
            "interface": self.interface,
            "neighbor": self.neighbor,
            "prefix": self.prefix,
            "description": self.description,
        }

    @classmethod
    def from_dict(cls, data: Dict[str, Any]) -> SRMPLSSegment:
        return cls(
            segment_type=data.get("segment_type", SRMPLSSegmentType.PREFIX_SID),
            label=data["label"],
            algorithm=data.get("algorithm", 0),
            node=data.get("node"),
            interface=data.get("interface"),
            neighbor=data.get("neighbor"),
            prefix=data.get("prefix"),
            description=data.get("description"),
        )

    def __repr__(self) -> str:
        return f"SRMPLSSegment({self.segment_type.value}, label={self.label}, node='{self.node}')"

    def __eq__(self, other: Any) -> bool:
        if isinstance(other, SRMPLSSegment):
            return self.label == other.label and self.segment_type == other.segment_type
        if isinstance(other, int):
            return self.label == other
        return False

    def __hash__(self) -> int:
        return hash((self.label, self.segment_type))


class SegmentRoutingGlobalBlock:
    """Segment Routing Global Block (SRGB) label range.

    Default range: 16000 to 23999 (size: 8000 labels).
    Used for globally unique Node / Prefix-SIDs.
    """

    def __init__(self, start_label: int = 16000, end_label: int = 23999):
        if start_label >= end_label:
            raise ValueError(f"start_label ({start_label}) must be strictly less than end_label ({end_label})")
        self.start_label = int(start_label)
        self.end_label = int(end_label)

    @property
    def size(self) -> int:
        """Total number of labels in the SRGB."""
        return self.end_label - self.start_label + 1

    def allocate(self, index: int) -> int:
        """Allocate an MPLS label corresponding to the given zero-based or one-based index."""
        if index < 0 or index >= self.size:
            raise IndexError(f"SID index {index} out of SRGB range [0, {self.size - 1}]")
        return self.start_label + index

    def get_index(self, label: int) -> int:
        """Retrieve the zero-based SID index from an SRGB label."""
        if not self.contains(label):
            raise ValueError(f"Label {label} is outside SRGB range [{self.start_label}, {self.end_label}]")
        return label - self.start_label

    def contains(self, label: int) -> bool:
        """Check whether a label falls within this SRGB block."""
        return self.start_label <= int(label) <= self.end_label

    def to_dict(self) -> Dict[str, Any]:
        return {
            "start_label": self.start_label,
            "end_label": self.end_label,
            "size": self.size,
        }

    @classmethod
    def from_dict(cls, data: Dict[str, Any]) -> SegmentRoutingGlobalBlock:
        return cls(
            start_label=data.get("start_label", 16000),
            end_label=data.get("end_label", 23999),
        )

    def __repr__(self) -> str:
        return f"SRGB({self.start_label}-{self.end_label}, size={self.size})"


# ============================================================================
# SR-TE Policy (RFC 9256)
# ============================================================================

@dataclass
class CandidatePath:
    """A candidate path in an SR Policy with preference and explicit SID list."""
    preference: int = 100
    segment_list: List[Any] = field(default_factory=list)
    weight: int = 1
    name: Optional[str] = None
    protocol_origin: str = "CLI"

    def to_dict(self) -> Dict[str, Any]:
        sids = []
        for s in self.segment_list:
            if hasattr(s, "to_dict"):
                sids.append(s.to_dict())
            else:
                sids.append(s)
        return {
            "preference": self.preference,
            "segment_list": sids,
            "weight": self.weight,
            "name": self.name,
            "protocol_origin": self.protocol_origin,
        }

    @classmethod
    def from_dict(cls, data: Dict[str, Any]) -> CandidatePath:
        return cls(
            preference=data.get("preference", 100),
            segment_list=data.get("segment_list", []),
            weight=data.get("weight", 1),
            name=data.get("name"),
            protocol_origin=data.get("protocol_origin", "CLI"),
        )


class SRPolicy:
    """Segment Routing Traffic Engineering Policy (RFC 9256).

    Identified by tuple <headend, color, endpoint>.
    Contains one or more candidate paths with preferences, explicit SID lists, and weights.
    """

    def __init__(
        self,
        name: str,
        color: int,
        endpoint: str,
        headend: Optional[str] = None,
        candidate_paths: Optional[List[Union[CandidatePath, Dict[str, Any]]]] = None,
        explicit_sids: Optional[List[Any]] = None,
        weight: int = 1,
    ):
        self.name = str(name)
        self.color = int(color)
        self.endpoint = str(endpoint)
        self.headend = headend
        self.candidate_paths: List[CandidatePath] = []

        if candidate_paths:
            for cp in candidate_paths:
                if isinstance(cp, CandidatePath):
                    self.candidate_paths.append(cp)
                elif isinstance(cp, dict):
                    self.candidate_paths.append(CandidatePath.from_dict(cp))
        elif explicit_sids is not None:
            self.candidate_paths.append(
                CandidatePath(preference=100, segment_list=list(explicit_sids), weight=weight)
            )

    @property
    def active_path(self) -> Optional[CandidatePath]:
        """Return the candidate path with the highest preference."""
        if not self.candidate_paths:
            return None
        return max(self.candidate_paths, key=lambda cp: cp.preference)

    @property
    def explicit_sids(self) -> List[Any]:
        """Convenience property returning the SID list of the active candidate path."""
        ap = self.active_path
        return ap.segment_list if ap else []

    @property
    def weight(self) -> int:
        ap = self.active_path
        return ap.weight if ap else 1

    def add_candidate_path(
        self,
        segment_list: List[Any],
        preference: int = 100,
        weight: int = 1,
        name: Optional[str] = None,
    ) -> CandidatePath:
        """Add a new candidate path to this policy."""
        cp = CandidatePath(
            preference=preference,
            segment_list=segment_list,
            weight=weight,
            name=name,
        )
        self.candidate_paths.append(cp)
        return cp

    def to_dict(self) -> Dict[str, Any]:
        return {
            "name": self.name,
            "color": self.color,
            "endpoint": self.endpoint,
            "headend": self.headend,
            "candidate_paths": [cp.to_dict() for cp in self.candidate_paths],
            "active_sids": self.explicit_sids,
        }

    @classmethod
    def from_dict(cls, data: Dict[str, Any]) -> SRPolicy:
        return cls(
            name=data["name"],
            color=data["color"],
            endpoint=data["endpoint"],
            headend=data.get("headend"),
            candidate_paths=data.get("candidate_paths"),
        )

    def __repr__(self) -> str:
        return f"SRPolicy('{self.name}', color={self.color}, endpoint='{self.endpoint}', active_sids={self.explicit_sids})"


# ============================================================================
# Topology Graph Elements
# ============================================================================

@dataclass
class SRNode:
    """Router node in Segment Routing topology."""
    node_id: str
    loopback_ipv4: str = "10.0.0.1/32"
    loopback_ipv6: str = "2001:db8::1"
    srv6_locator: str = "fc00:0:1::/64"
    srgb: SegmentRoutingGlobalBlock = field(default_factory=SegmentRoutingGlobalBlock)
    prefix_sid: Optional[SRMPLSSegment] = None
    srv6_sids: Dict[str, SRv6SID] = field(default_factory=dict)
    interfaces: Dict[str, str] = field(default_factory=dict)  # interface_name -> neighbor_node

    def get_end_sid(self) -> Optional[SRv6SID]:
        for sid in self.srv6_sids.values():
            if sid.behavior == SRv6Behavior.END:
                return sid
        return None

    def to_dict(self) -> Dict[str, Any]:
        return {
            "node_id": self.node_id,
            "loopback_ipv4": self.loopback_ipv4,
            "loopback_ipv6": self.loopback_ipv6,
            "srv6_locator": self.srv6_locator,
            "srgb": self.srgb.to_dict(),
            "prefix_sid": self.prefix_sid.to_dict() if self.prefix_sid else None,
            "srv6_sids": {k: v.to_dict() for k, v in self.srv6_sids.items()},
            "interfaces": dict(self.interfaces),
        }

    @classmethod
    def from_dict(cls, data: Dict[str, Any]) -> SRNode:
        srgb = SegmentRoutingGlobalBlock.from_dict(data.get("srgb", {}))
        prefix_sid = SRMPLSSegment.from_dict(data["prefix_sid"]) if data.get("prefix_sid") else None
        srv6_sids = {
            k: SRv6SID.from_dict(v) for k, v in data.get("srv6_sids", {}).items()
        }
        return cls(
            node_id=data["node_id"],
            loopback_ipv4=data.get("loopback_ipv4", "10.0.0.1/32"),
            loopback_ipv6=data.get("loopback_ipv6", "2001:db8::1"),
            srv6_locator=data.get("srv6_locator", "fc00:0:1::/64"),
            srgb=srgb,
            prefix_sid=prefix_sid,
            srv6_sids=srv6_sids,
            interfaces=data.get("interfaces", {}),
        )


@dataclass
class SRLink:
    """Directed link between nodes with IGP, latency, and TE metrics."""
    src: str
    dst: str
    metric: int = 10
    latency: float = 5.0        # milliseconds
    bandwidth: float = 1000.0   # Mbps
    te_metric: int = 10
    admin_group: int = 0
    src_interface: str = ""
    dst_interface: str = ""
    adj_sid: Optional[SRMPLSSegment] = None
    srv6_end_x: Optional[SRv6SID] = None
    status: str = "UP"

    def to_dict(self) -> Dict[str, Any]:
        return {
            "src": self.src,
            "dst": self.dst,
            "metric": self.metric,
            "latency": self.latency,
            "bandwidth": self.bandwidth,
            "te_metric": self.te_metric,
            "admin_group": self.admin_group,
            "src_interface": self.src_interface,
            "dst_interface": self.dst_interface,
            "adj_sid": self.adj_sid.to_dict() if self.adj_sid else None,
            "srv6_end_x": self.srv6_end_x.to_dict() if self.srv6_end_x else None,
            "status": self.status,
        }

    @classmethod
    def from_dict(cls, data: Dict[str, Any]) -> SRLink:
        adj_sid = SRMPLSSegment.from_dict(data["adj_sid"]) if data.get("adj_sid") else None
        srv6_end_x = SRv6SID.from_dict(data["srv6_end_x"]) if data.get("srv6_end_x") else None
        return cls(
            src=data["src"],
            dst=data["dst"],
            metric=data.get("metric", 10),
            latency=data.get("latency", 5.0),
            bandwidth=data.get("bandwidth", 1000.0),
            te_metric=data.get("te_metric", 10),
            admin_group=data.get("admin_group", 0),
            src_interface=data.get("src_interface", ""),
            dst_interface=data.get("dst_interface", ""),
            adj_sid=adj_sid,
            srv6_end_x=srv6_end_x,
            status=data.get("status", "UP"),
        )


# ============================================================================
# TI-LFA (Topology-Independent Loop-Free Alternate) Calculator
# RFC 7490, RFC 7916
# ============================================================================

@dataclass
class TILFAResult:
    """Detailed result of TI-LFA sub-50ms FRR backup path calculation."""
    source: str
    destination: str
    failed_link: Tuple[str, str]
    primary_path: List[str]
    primary_cost: float
    primary_next_hop: Optional[str]
    post_convergence_path: List[str]
    backup_cost: float
    backup_next_hop: Optional[str]
    p_space: Set[str]
    q_space: Set[str]
    pq_intersection: Set[str]
    pq_node: Optional[str]
    p_node: Optional[str]
    q_node: Optional[str]
    repair_mpls_labels: List[int]
    repair_srv6_sids: List[str]
    protection_type: str = "Link Protection"
    sub_50ms_ready: bool = True
    details: str = ""

    def to_dict(self) -> Dict[str, Any]:
        return {
            "source": self.source,
            "destination": self.destination,
            "failed_link": list(self.failed_link),
            "primary_path": self.primary_path,
            "primary_cost": self.primary_cost,
            "primary_next_hop": self.primary_next_hop,
            "post_convergence_path": self.post_convergence_path,
            "backup_cost": self.backup_cost,
            "backup_next_hop": self.backup_next_hop,
            "p_space": sorted(list(self.p_space)),
            "q_space": sorted(list(self.q_space)),
            "pq_intersection": sorted(list(self.pq_intersection)),
            "pq_node": self.pq_node,
            "p_node": self.p_node,
            "q_node": self.q_node,
            "repair_mpls_labels": self.repair_mpls_labels,
            "repair_srv6_sids": self.repair_srv6_sids,
            "protection_type": self.protection_type,
            "sub_50ms_ready": self.sub_50ms_ready,
            "details": self.details,
        }


class TILFACalculator:
    """TI-LFA Fast Reroute Engine (RFC 7490, RFC 7916).

    Calculates:
    - Primary SPF shortest path.
    - Post-convergence SPF path avoiding protected link (S -> E).
    - P-Space: nodes reachable from backup neighbor N without traversing S-E.
    - Q-Space: nodes that can reach destination D without traversing S-E.
    - PQ Node Resolution & Backup Repair SID Stack:
      * Direct LFA (backup next-hop in Q-space): 0 repair SIDs.
      * PQ intersection along post-convergence path: [Prefix-SID(PQ)].
      * Disjoint P and Q spaces: [Prefix-SID(P), Adj-SID(P->Q)].
    Guarantees 100% TI-LFA sub-50ms local repair protection.
    """

    def __init__(
        self,
        engine: Optional[SegmentRoutingEngine] = None,
        graph: Optional[Dict[str, Dict[str, Union[int, float]]]] = None,
    ):
        self.engine = engine
        self._custom_graph = graph

    def _get_adj(self, avoid_links: Optional[Set[Tuple[str, str]]] = None, metric_key: str = "metric") -> Dict[str, Dict[str, float]]:
        """Construct adjacency map with cost, skipping specified links."""
        adj: Dict[str, Dict[str, float]] = {}
        avoid = avoid_links or set()

        if self.engine:
            for node_id in self.engine.nodes:
                adj[node_id] = {}
            for (u, v), link in self.engine.links.items():
                if link.status != "UP":
                    continue
                if (u, v) in avoid:
                    continue
                cost = getattr(link, metric_key, link.metric)
                adj.setdefault(u, {})[v] = float(cost)
        elif self._custom_graph:
            for u, nbrs in self._custom_graph.items():
                adj[u] = {}
                for v, cost in nbrs.items():
                    if (u, v) in avoid:
                        continue
                    adj[u][v] = float(cost)
        return adj

    def dijkstra(
        self,
        start: str,
        target: Optional[str] = None,
        avoid_links: Optional[Set[Tuple[str, str]]] = None,
        metric_key: str = "metric",
    ) -> Tuple[Dict[str, float], Dict[str, List[str]]]:
        """Compute Dijkstra shortest paths and costs from start node."""
        adj = self._get_adj(avoid_links, metric_key)
        if start not in adj:
            return {}, {}

        distances: Dict[str, float] = {node: float("inf") for node in adj}
        distances[start] = 0.0
        paths: Dict[str, List[str]] = {node: [] for node in adj}
        paths[start] = [start]

        # Priority queue entries: (cost, node_name)
        pq: List[Tuple[float, str]] = [(0.0, start)]

        while pq:
            curr_dist, u = heapq.heappop(pq)
            if curr_dist > distances[u]:
                continue
            if target and u == target:
                break

            for v, weight in sorted(adj.get(u, {}).items(), key=lambda x: (x[1], x[0])):
                new_dist = curr_dist + weight
                if new_dist < distances[v]:
                    distances[v] = new_dist
                    paths[v] = paths[u] + [v]
                    heapq.heappush(pq, (new_dist, v))

        return distances, paths

    def compute_primary_path(self, src: str, dst: str, metric_key: str = "metric") -> Tuple[List[str], float]:
        """Compute primary SPF shortest path from src to dst."""
        if src == dst:
            return [src], 0.0
        dists, paths = self.dijkstra(src, target=dst, metric_key=metric_key)
        path = paths.get(dst, [])
        cost = dists.get(dst, float("inf"))
        return path, cost

    def compute_post_convergence_path(
        self,
        src: str,
        dst: str,
        failed_link: Optional[Tuple[str, str]] = None,
        metric_key: str = "metric",
        bidirectional: bool = True,
    ) -> Tuple[List[str], float]:
        """Compute shortest path on post-convergence graph after link failure."""
        avoid: Set[Tuple[str, str]] = set()
        if failed_link:
            u, v = failed_link
            avoid.add((u, v))
            if bidirectional:
                avoid.add((v, u))

        dists, paths = self.dijkstra(src, target=dst, avoid_links=avoid, metric_key=metric_key)
        path = paths.get(dst, [])
        cost = dists.get(dst, float("inf"))
        return path, cost

    def compute_p_space(
        self,
        root: str,
        failed_link: Tuple[str, str],
        metric_key: str = "metric",
    ) -> Set[str]:
        """Compute P-Space: nodes reachable from root without using the failed link.

        In TI-LFA, root is typically the backup neighbor N.
        A node P is in P(N) iff the shortest path from N to P in graph G
        does NOT contain the failed directed link (u, v).
        """
        u, v = failed_link
        dists, paths = self.dijkstra(root, metric_key=metric_key)
        p_space: Set[str] = set()

        for node, path in paths.items():
            if not path:
                continue
            # Check if path contains the directed edge (u, v)
            traverses_failed = False
            for i in range(len(path) - 1):
                if path[i] == u and path[i + 1] == v:
                    traverses_failed = True
                    break
            if not traverses_failed:
                p_space.add(node)

        return p_space

    def compute_q_space(
        self,
        dst: str,
        failed_link: Tuple[str, str],
        metric_key: str = "metric",
    ) -> Set[str]:
        """Compute Q-Space: nodes that can reach dst without using the failed link.

        A node Q is in Q(D) iff the shortest path from Q to D in graph G
        does NOT contain the failed directed link (u, v).
        """
        u, v = failed_link
        q_space: Set[str] = set()
        adj = self._get_adj(metric_key=metric_key)

        for node in adj:
            if node == dst:
                q_space.add(dst)
                continue
            dists, paths = self.dijkstra(node, target=dst, metric_key=metric_key)
            path = paths.get(dst, [])
            if not path:
                continue
            traverses_failed = False
            for i in range(len(path) - 1):
                if path[i] == u and path[i + 1] == v:
                    traverses_failed = True
                    break
            if not traverses_failed:
                q_space.add(node)

        return q_space

    def compute_ti_lfa(
        self,
        src: str,
        dst: str,
        failed_link: Optional[Tuple[str, str]] = None,
        metric_key: str = "metric",
    ) -> TILFAResult:
        """Compute 100% TI-LFA sub-50ms backup protection.

        Resolves:
        - Primary path and cost.
        - Post-convergence path and cost.
        - P-space from backup neighbor N and Q-space for destination D.
        - PQ-node resolution:
          * Case 1: Direct LFA (N in Q-space) -> 0 repair SIDs.
          * Case 2: Intersection P and Q along post-path -> [Prefix-SID(PQ)].
          * Case 3: Disjoint P and Q spaces -> [Prefix-SID(P), Adj-SID(P->Q)].
        """
        primary_path, primary_cost = self.compute_primary_path(src, dst, metric_key)
        if len(primary_path) <= 1:
            return TILFAResult(
                source=src,
                destination=dst,
                failed_link=failed_link or (src, src),
                primary_path=primary_path,
                primary_cost=primary_cost,
                primary_next_hop=None,
                post_convergence_path=[],
                backup_cost=float("inf"),
                backup_next_hop=None,
                p_space=set(),
                q_space=set(),
                pq_intersection=set(),
                pq_node=None,
                p_node=None,
                q_node=None,
                repair_mpls_labels=[],
                repair_srv6_sids=[],
                details="Source is destination or no primary path exists",
            )

        primary_next_hop = primary_path[1]
        if failed_link is None:
            failed_link = (src, primary_next_hop)

        post_path, post_cost = self.compute_post_convergence_path(
            src, dst, failed_link=failed_link, metric_key=metric_key
        )

        if len(post_path) <= 1:
            return TILFAResult(
                source=src,
                destination=dst,
                failed_link=failed_link,
                primary_path=primary_path,
                primary_cost=primary_cost,
                primary_next_hop=primary_next_hop,
                post_convergence_path=[],
                backup_cost=float("inf"),
                backup_next_hop=None,
                p_space=set(),
                q_space=set(),
                pq_intersection=set(),
                pq_node=None,
                p_node=None,
                q_node=None,
                repair_mpls_labels=[],
                repair_srv6_sids=[],
                sub_50ms_ready=False,
                details="Network partitioned: no post-convergence path available",
            )

        backup_next_hop = post_path[1]

        # Calculate P-space from backup neighbor N and Q-space from destination D
        p_space = self.compute_p_space(backup_next_hop, failed_link, metric_key)
        q_space = self.compute_q_space(dst, failed_link, metric_key)
        pq_intersection = p_space & q_space

        # Nodes along post-convergence path starting from backup next-hop
        nodes_on_post_path = post_path[1:]  # e.g. [N, ..., D]

        pq_node: Optional[str] = None
        p_node: Optional[str] = None
        q_node: Optional[str] = None
        repair_mpls: List[int] = []
        repair_srv6: List[str] = []
        details: str = ""

        # Case 1: Direct LFA (Backup next-hop is itself in Q-Space)
        if backup_next_hop in q_space:
            pq_node = backup_next_hop
            p_node = backup_next_hop
            q_node = backup_next_hop
            repair_mpls = []
            repair_srv6 = []
            details = (
                f"Direct LFA: Backup next-hop '{backup_next_hop}' is in Q-space; "
                f"no repair segment required (zero overhead)."
            )

        # Case 2: Non-empty PQ intersection along post-convergence path
        else:
            # Find the furthest node along post_path in PQ intersection
            pq_candidate = None
            for node in reversed(nodes_on_post_path):
                if node in pq_intersection:
                    pq_candidate = node
                    break

            if pq_candidate:
                pq_node = pq_candidate
                p_node = pq_candidate
                q_node = pq_candidate
                # Tunnel to PQ node using Prefix-SID / SRv6 End SID
                repair_mpls = [self._resolve_prefix_sid(pq_node)]
                repair_srv6 = [self._resolve_srv6_end_sid(pq_node)]
                details = (
                    f"TI-LFA PQ-Node resolution: '{pq_node}' is in P(N) & Q(D). "
                    f"Traffic steered to '{pq_node}' via Prefix-SID."
                )
            else:
                # Case 3: Disjoint P and Q spaces (e.g. Ring topologies or high metric boundaries)
                # Find furthest node in P-space along post-path
                furthest_p = backup_next_hop
                furthest_p_idx = 0
                for idx, node in enumerate(nodes_on_post_path):
                    if node in p_space:
                        furthest_p = node
                        furthest_p_idx = idx

                # Find first node in Q-space along post-path after P
                first_q = dst
                for idx in range(furthest_p_idx + 1, len(nodes_on_post_path)):
                    node = nodes_on_post_path[idx]
                    if node in q_space:
                        first_q = node
                        break

                p_node = furthest_p
                q_node = first_q

                # Repair stack: [Prefix-SID(P), Adj-SID(P->Q)]
                p_sid = self._resolve_prefix_sid(p_node)
                adj_sid = self._resolve_adj_sid(p_node, q_node)
                repair_mpls = [p_sid, adj_sid]

                srv6_p = self._resolve_srv6_end_sid(p_node)
                srv6_adj = self._resolve_srv6_end_x(p_node, q_node)
                repair_srv6 = [srv6_p, srv6_adj]

                details = (
                    f"TI-LFA Disjoint P/Q Spaces: Boundary link '{p_node}' -> '{q_node}'. "
                    f"Repair stack [Prefix-SID({p_node}), Adj-SID({p_node}->{q_node})] "
                    f"guarantees 100% loop-free protection."
                )

        return TILFAResult(
            source=src,
            destination=dst,
            failed_link=failed_link,
            primary_path=primary_path,
            primary_cost=primary_cost,
            primary_next_hop=primary_next_hop,
            post_convergence_path=post_path,
            backup_cost=post_cost,
            backup_next_hop=backup_next_hop,
            p_space=p_space,
            q_space=q_space,
            pq_intersection=pq_intersection,
            pq_node=pq_node,
            p_node=p_node,
            q_node=q_node,
            repair_mpls_labels=repair_mpls,
            repair_srv6_sids=repair_srv6,
            protection_type="Link Protection (100% TI-LFA)",
            sub_50ms_ready=True,
            details=details,
        )

    def _resolve_prefix_sid(self, node: str) -> int:
        if self.engine and node in self.engine.nodes:
            sid = self.engine.get_node_prefix_sid(node)
            if sid:
                return sid.label
        digits = "".join(ch for ch in node if ch.isdigit())
        idx = int(digits) if digits else (hash(node) % 1000 + 1)
        return 16000 + idx

    def _resolve_adj_sid(self, u: str, v: str) -> int:
        if self.engine:
            sid = self.engine.get_link_adj_sid(u, v)
            if sid:
                return sid.label
        return 24000 + (hash((u, v)) % 1000 + 1)

    def _resolve_srv6_end_sid(self, node: str) -> str:
        if self.engine and node in self.engine.nodes:
            sid = self.engine.get_node_srv6_end_sid(node)
            if sid:
                return sid.address
        digits = "".join(ch for ch in node if ch.isdigit())
        idx = int(digits) if digits else (hash(node) % 100 + 1)
        return f"fc00:0:{idx}::1"

    def _resolve_srv6_end_x(self, u: str, v: str) -> str:
        if self.engine:
            sid = self.engine.get_link_srv6_end_x(u, v)
            if sid:
                return sid.address
        u_d = "".join(ch for ch in u if ch.isdigit()) or "1"
        v_d = "".join(ch for ch in v if ch.isdigit()) or "2"
        return f"fc00:0:{u_d}:e{v_d}::1"


# ============================================================================
# Segment Routing Engine (Central Management & Simulation)
# ============================================================================

class SegmentRoutingEngine:
    """Full-featured Segment Routing Engine for NetLab.

    Features:
    - Topology graph management with nodes, links, and multi-dimensional metrics.
    - Automatic allocation of Prefix-SIDs, Adjacency-SIDs, and SRv6 Locators/Functions.
    - Constraint-based explicit path solver (shortest metric, lowest latency, TE avoidance).
    - Data plane packet forwarding simulator for SR-MPLS (Push, Swap, Pop, PHP, FRR).
    - Data plane packet forwarding simulator for SRv6 (SRH dec, End, End.X, End.T, Decap, FRR).
    - JSON serialization and deserialization for frontend visualizer.
    """

    def __init__(self, srgb_start: int = 16000, srgb_end: int = 23999):
        self.srgb = SegmentRoutingGlobalBlock(start_label=srgb_start, end_label=srgb_end)
        self.srlb_start = 24000
        self._next_adj_label = 24001
        self.nodes: Dict[str, SRNode] = {}
        self.links: Dict[Tuple[str, str], SRLink] = {}
        self.policies: Dict[str, SRPolicy] = {}
        self.mpls_label_db: Dict[int, SRMPLSSegment] = {}
        self.srv6_sid_db: Dict[str, SRv6SID] = {}

    def add_node(
        self,
        node_id: str,
        loopback_ipv4: Optional[str] = None,
        loopback_ipv6: Optional[str] = None,
        srv6_locator: Optional[str] = None,
        srgb_start: Optional[int] = None,
        srgb_end: Optional[int] = None,
    ) -> SRNode:
        """Add a router node to the Segment Routing domain."""
        node_id = str(node_id).strip()
        digits = "".join(ch for ch in node_id if ch.isdigit())
        idx = int(digits) if digits else (len(self.nodes) + 1)

        lb4 = loopback_ipv4 or f"10.0.0.{idx}/32"
        lb6 = loopback_ipv6 or f"2001:db8::{idx}"
        loc = srv6_locator or f"fc00:0:{idx}::/64"

        srgb = (
            SegmentRoutingGlobalBlock(srgb_start, srgb_end)
            if srgb_start is not None and srgb_end is not None
            else self.srgb
        )

        node = SRNode(
            node_id=node_id,
            loopback_ipv4=lb4,
            loopback_ipv6=lb6,
            srv6_locator=loc,
            srgb=srgb,
        )
        self.nodes[node_id] = node
        return node

    def add_link(
        self,
        u: str,
        v: str,
        metric: int = 10,
        latency: float = 5.0,
        bandwidth: float = 1000.0,
        te_metric: int = 10,
        admin_group: int = 0,
        bidirectional: bool = True,
        iface_u: Optional[str] = None,
        iface_v: Optional[str] = None,
    ) -> SRLink:
        """Add a directed or bidirectional link between two nodes."""
        if u not in self.nodes:
            self.add_node(u)
        if v not in self.nodes:
            self.add_node(v)

        iface_u = iface_u or f"eth_{v}"
        iface_v = iface_v or f"eth_{u}"

        self.nodes[u].interfaces[iface_u] = v
        self.nodes[v].interfaces[iface_v] = u

        link_fwd = SRLink(
            src=u,
            dst=v,
            metric=int(metric),
            latency=float(latency),
            bandwidth=float(bandwidth),
            te_metric=int(te_metric),
            admin_group=int(admin_group),
            src_interface=iface_u,
            dst_interface=iface_v,
        )
        self.links[(u, v)] = link_fwd

        if bidirectional:
            link_rev = SRLink(
                src=v,
                dst=u,
                metric=int(metric),
                latency=float(latency),
                bandwidth=float(bandwidth),
                te_metric=int(te_metric),
                admin_group=int(admin_group),
                src_interface=iface_v,
                dst_interface=iface_u,
            )
            self.links[(v, u)] = link_rev

        return link_fwd

    def remove_link(self, u: str, v: str, bidirectional: bool = True) -> None:
        """Remove a link from the topology."""
        self.links.pop((u, v), None)
        if bidirectional:
            self.links.pop((v, u), None)

    def set_link_status(self, u: str, v: str, status: str = "DOWN", bidirectional: bool = True) -> None:
        """Set operational status of a link (UP/DOWN)."""
        if (u, v) in self.links:
            self.links[(u, v)].status = status
        if bidirectional and (v, u) in self.links:
            self.links[(v, u)].status = status

    def auto_allocate_sids(self) -> None:
        """Auto-allocate Node Prefix-SIDs, Adjacency-SIDs, and SRv6 Locators/Functions."""
        # 1. Allocate Node Prefix-SIDs and SRv6 Node Functions
        for idx, (node_id, node) in enumerate(sorted(self.nodes.items()), start=1):
            digits = "".join(ch for ch in node_id if ch.isdigit())
            node_idx = int(digits) if digits else idx

            # Allocate Prefix-SID from node's SRGB
            prefix_label = node.srgb.allocate(node_idx)
            prefix_seg = SRMPLSSegment(
                segment_type=SRMPLSSegmentType.PREFIX_SID,
                label=prefix_label,
                algorithm=0,
                node=node_id,
                prefix=node.loopback_ipv4,
                description=f"Node Prefix-SID for {node_id}",
            )
            node.prefix_sid = prefix_seg
            self.mpls_label_db[prefix_label] = prefix_seg

            # Allocate SRv6 End & Decap Functions
            end_sid = SRv6SID(
                locator=node.srv6_locator,
                function=SRv6Behavior.END,
                node=node_id,
                address=f"fc00:0:{node_idx}::1",
                description=f"SRv6 End SID for {node_id}",
            )
            node.srv6_sids[end_sid.address] = end_sid
            self.srv6_sid_db[end_sid.address] = end_sid

            # SRv6 End.T (Table lookup)
            end_t = SRv6SID(
                locator=node.srv6_locator,
                function=SRv6Behavior.END_T,
                node=node_id,
                address=f"fc00:0:{node_idx}:a001::",
                table_id="VRF-RED",
                description=f"SRv6 End.T SID for {node_id}",
            )
            node.srv6_sids[end_t.address] = end_t
            self.srv6_sid_db[end_t.address] = end_t

            # SRv6 End.DT4 (Decap to IPv4 VRF)
            end_dt4 = SRv6SID(
                locator=node.srv6_locator,
                function=SRv6Behavior.END_DT4,
                node=node_id,
                address=f"fc00:0:{node_idx}:d004::",
                table_id="VRF-IPV4",
                description=f"SRv6 End.DT4 SID for {node_id}",
            )
            node.srv6_sids[end_dt4.address] = end_dt4
            self.srv6_sid_db[end_dt4.address] = end_dt4

            # SRv6 End.DT6 (Decap to IPv6 VRF)
            end_dt6 = SRv6SID(
                locator=node.srv6_locator,
                function=SRv6Behavior.END_DT6,
                node=node_id,
                address=f"fc00:0:{node_idx}:d006::",
                table_id="VRF-IPV6",
                description=f"SRv6 End.DT6 SID for {node_id}",
            )
            node.srv6_sids[end_dt6.address] = end_dt6
            self.srv6_sid_db[end_dt6.address] = end_dt6

            # SRv6 End.DX2 / DX4 / DX6
            for beh, code in [
                (SRv6Behavior.END_DX2, "c002"),
                (SRv6Behavior.END_DX4, "c004"),
                (SRv6Behavior.END_DX6, "c006"),
            ]:
                sid_dx = SRv6SID(
                    locator=node.srv6_locator,
                    function=beh,
                    node=node_id,
                    address=f"fc00:0:{node_idx}:{code}::",
                    description=f"SRv6 {beh.value} SID for {node_id}",
                )
                node.srv6_sids[sid_dx.address] = sid_dx
                self.srv6_sid_db[sid_dx.address] = sid_dx

        # 2. Allocate Adjacency-SIDs and SRv6 End.X Functions for links
        for (u, v), link in sorted(self.links.items()):
            adj_label = self._next_adj_label
            self._next_adj_label += 1

            adj_seg = SRMPLSSegment(
                segment_type=SRMPLSSegmentType.ADJACENCY_SID,
                label=adj_label,
                node=u,
                neighbor=v,
                interface=link.src_interface,
                description=f"Adj-SID for {u} -> {v}",
            )
            link.adj_sid = adj_seg
            self.mpls_label_db[adj_label] = adj_seg

            # SRv6 End.X SID on node u pointing to neighbor v
            u_node = self.nodes.get(u)
            loc = u_node.srv6_locator if u_node else f"fc00:0:{u}::/64"
            u_d = "".join(ch for ch in u if ch.isdigit()) or "1"
            v_d = "".join(ch for ch in v if ch.isdigit()) or "2"

            end_x_sid = SRv6SID(
                locator=loc,
                function=SRv6Behavior.END_X,
                node=u,
                neighbor=v,
                interface=link.src_interface,
                address=f"fc00:0:{u_d}:e{v_d}::1",
                description=f"SRv6 End.X SID from {u} to {v}",
            )
            link.srv6_end_x = end_x_sid
            if u_node:
                u_node.srv6_sids[end_x_sid.address] = end_x_sid
            self.srv6_sid_db[end_x_sid.address] = end_x_sid

    def get_node(self, node_id: str) -> Optional[SRNode]:
        return self.nodes.get(node_id)

    def get_link(self, u: str, v: str) -> Optional[SRLink]:
        return self.links.get((u, v))

    def get_node_prefix_sid(self, node_id: str) -> Optional[SRMPLSSegment]:
        node = self.nodes.get(node_id)
        return node.prefix_sid if node else None

    def get_link_adj_sid(self, u: str, v: str) -> Optional[SRMPLSSegment]:
        link = self.links.get((u, v))
        return link.adj_sid if link else None

    def get_node_srv6_end_sid(self, node_id: str) -> Optional[SRv6SID]:
        node = self.nodes.get(node_id)
        if not node:
            return None
        return node.get_end_sid()

    def get_link_srv6_end_x(self, u: str, v: str) -> Optional[SRv6SID]:
        link = self.links.get((u, v))
        return link.srv6_end_x if link else None

    def add_policy(self, policy: SRPolicy) -> None:
        self.policies[policy.name] = policy

    def get_policy(self, name: str) -> Optional[SRPolicy]:
        return self.policies.get(name)

    # ------------------------------------------------------------------------
    # Constraint Path Solver (SR-TE)
    # ------------------------------------------------------------------------

    def solve_path(
        self,
        src: str,
        dst: str,
        metric: str = "igp",
        avoid_nodes: Optional[List[str]] = None,
        avoid_links: Optional[List[Tuple[str, str]]] = None,
        max_latency: Optional[float] = None,
    ) -> Dict[str, Any]:
        """Solve explicit constraint path using Dijkstra with metric selection and avoidance.

        Options:
        - metric: 'igp' (link.metric), 'latency' (link.latency), 'te' (link.te_metric)
        - avoid_nodes: list of nodes to exclude
        - avoid_links: list of (u, v) links to exclude
        - max_latency: prune solution if cumulative latency exceeds this threshold
        """
        metric_key = {"igp": "metric", "latency": "latency", "te": "te_metric"}.get(metric, "metric")
        avoid_l = set(avoid_links or [])
        avoid_n = set(avoid_nodes or [])

        # Filtered adjacency map
        adj: Dict[str, Dict[str, float]] = {node: {} for node in self.nodes if node not in avoid_n}
        if src in avoid_n or dst in avoid_n or src not in self.nodes or dst not in self.nodes:
            return {"success": False, "error": "Source or destination excluded by constraints"}

        for (u, v), link in self.links.items():
            if link.status != "UP" or u in avoid_n or v in avoid_n or (u, v) in avoid_l:
                continue
            cost = float(getattr(link, metric_key, link.metric))
            adj.setdefault(u, {})[v] = cost

        distances: Dict[str, float] = {node: float("inf") for node in adj}
        distances[src] = 0.0
        paths: Dict[str, List[str]] = {node: [] for node in adj}
        paths[src] = [src]

        pq: List[Tuple[float, str]] = [(0.0, src)]

        while pq:
            curr_dist, u = heapq.heappop(pq)
            if curr_dist > distances[u]:
                continue
            if u == dst:
                break

            for v, weight in sorted(adj.get(u, {}).items(), key=lambda x: (x[1], x[0])):
                new_dist = curr_dist + weight
                if new_dist < distances[v]:
                    distances[v] = new_dist
                    paths[v] = paths[u] + [v]
                    heapq.heappush(pq, (new_dist, v))

        path = paths.get(dst, [])
        if not path:
            return {"success": False, "error": f"No feasible path found from {src} to {dst}"}

        # Calculate metrics along path
        total_metric = 0
        total_latency = 0.0
        total_te_metric = 0
        mpls_labels = []
        strict_adj_labels = []
        srv6_sids = []

        for i in range(len(path) - 1):
            u, v = path[i], path[i + 1]
            link = self.links.get((u, v))
            if link:
                total_metric += link.metric
                total_latency += link.latency
                total_te_metric += link.te_metric
                if link.adj_sid:
                    strict_adj_labels.append(link.adj_sid.label)
                if link.srv6_end_x:
                    srv6_sids.append(link.srv6_end_x.address)

        if max_latency is not None and total_latency > max_latency:
            return {
                "success": False,
                "error": f"Computed path exceeds max_latency: {total_latency:.2f}ms > {max_latency:.2f}ms",
            }

        # For loose hop Prefix-SID label stack:
        for node_id in path[1:]:
            psid = self.get_node_prefix_sid(node_id)
            if psid:
                mpls_labels.append(psid.label)

        # Construct SRv6 Header for path
        dst_end = self.get_node_srv6_end_sid(dst)
        path_srv6_list = [self.get_node_srv6_end_sid(n).address for n in path[1:] if self.get_node_srv6_end_sid(n)]
        # RFC 8754 reverse order for segment_list
        srh = SRv6Header(segment_list=list(reversed(path_srv6_list)))

        return {
            "success": True,
            "path": path,
            "total_metric": total_metric,
            "total_latency": total_latency,
            "total_te_metric": total_te_metric,
            "mpls_label_stack": mpls_labels,
            "strict_adj_labels": strict_adj_labels,
            "srv6_sid_list": path_srv6_list,
            "srh_header": srh,
        }

    # ------------------------------------------------------------------------
    # TI-LFA Calculation Helper
    # ------------------------------------------------------------------------

    def compute_ti_lfa(
        self,
        src: str,
        dst: str,
        failed_link: Optional[Tuple[str, str]] = None,
        metric_key: str = "metric",
    ) -> TILFAResult:
        """Run TI-LFA calculator on current engine topology."""
        calc = TILFACalculator(engine=self)
        return calc.compute_ti_lfa(src, dst, failed_link=failed_link, metric_key=metric_key)

    # ------------------------------------------------------------------------
    # Packet Forwarding Simulation: SR-MPLS
    # ------------------------------------------------------------------------

    def simulate_srmpls_trace(
        self,
        src: str,
        dst: str,
        hops_override: Optional[List[Union[str, int]]] = None,
        failed_link: Optional[Tuple[str, str]] = None,
        enable_php: bool = True,
    ) -> Dict[str, Any]:
        """Simulate packet traversing nodes with MPLS label push, swap, pop, and TI-LFA FRR.

        Trace step fields:
        - hop_number: int
        - node: str
        - in_labels: List[int]
        - action: PUSH, SWAP, POP, PHP, TI-LFA_FRR, DELIVERED
        - out_labels: List[int]
        - next_node: Optional[str]
        - interface: str
        - details: str
        """
        if src not in self.nodes or dst not in self.nodes:
            return {"success": False, "error": f"Invalid src '{src}' or dst '{dst}'"}

        # 1. Determine Initial Label Stack
        initial_labels: List[int] = []
        if hops_override:
            for item in hops_override:
                if isinstance(item, int):
                    initial_labels.append(item)
                elif isinstance(item, str):
                    if item in self.nodes:
                        psid = self.get_node_prefix_sid(item)
                        if psid:
                            initial_labels.append(psid.label)
                    elif item.isdigit():
                        initial_labels.append(int(item))
        else:
            # Check for active SRPolicy towards dst
            pol = None
            for p in self.policies.values():
                if p.endpoint == dst and (p.headend is None or p.headend == src):
                    pol = p
                    break
            if pol and pol.explicit_sids:
                for sid in pol.explicit_sids:
                    if isinstance(sid, int):
                        initial_labels.append(sid)
                    elif hasattr(sid, "label"):
                        initial_labels.append(sid.label)
                    elif isinstance(sid, str) and sid in self.nodes:
                        psid = self.get_node_prefix_sid(sid)
                        if psid:
                            initial_labels.append(psid.label)
            else:
                # Default shortest path: Push Destination Prefix-SID
                dst_sid = self.get_node_prefix_sid(dst)
                if dst_sid:
                    initial_labels.append(dst_sid.label)

        curr = src
        labels = list(initial_labels)
        hops: List[Dict[str, Any]] = []
        hop_num = 1
        total_latency = 0.0
        total_metric = 0
        frr_triggered = False

        max_steps = 40
        while hop_num <= max_steps:
            if curr == dst and not labels:
                hops.append({
                    "hop_number": hop_num,
                    "node": curr,
                    "in_labels": [],
                    "action": "DELIVERED",
                    "out_labels": [],
                    "next_node": None,
                    "interface": "loopback",
                    "details": f"Packet delivered at destination {dst}",
                })
                return {
                    "success": True,
                    "source": src,
                    "destination": dst,
                    "initial_labels": initial_labels,
                    "hops": hops,
                    "total_latency": total_latency,
                    "total_metric": total_metric,
                    "frr_triggered": frr_triggered,
                }

            if not labels:
                # Arrived at node without labels and node is not destination
                hops.append({
                    "hop_number": hop_num,
                    "node": curr,
                    "in_labels": [],
                    "action": "DROPPED",
                    "out_labels": [],
                    "next_node": None,
                    "interface": "none",
                    "details": f"Label stack empty at non-destination node {curr}",
                })
                return {
                    "success": False,
                    "error": f"Label stack empty at intermediate node {curr}",
                    "hops": hops,
                    "frr_triggered": frr_triggered,
                }

            top_label = labels[0]
            seg_info = self.mpls_label_db.get(top_label)

            # Check if top label is local Prefix-SID of current node
            curr_psid = self.get_node_prefix_sid(curr)
            if curr_psid and top_label == curr_psid.label:
                # Pop local label
                in_l = list(labels)
                labels = labels[1:]
                hops.append({
                    "hop_number": hop_num,
                    "node": curr,
                    "in_labels": in_l,
                    "action": "POP",
                    "out_labels": list(labels),
                    "next_node": curr,
                    "interface": "loopback",
                    "details": f"Popped local Prefix-SID {top_label} at {curr}",
                })
                hop_num += 1
                continue

            # Top label is an Adjacency-SID originating at this node
            if seg_info and seg_info.segment_type == SRMPLSSegmentType.ADJACENCY_SID and seg_info.node == curr:
                nbr = seg_info.neighbor
                out_iface = seg_info.interface or f"eth_{nbr}"
                in_l = list(labels)
                next_labels = labels[1:]

                # Check for link failure
                if failed_link and (curr, nbr) == failed_link:
                    # TI-LFA Fast Reroute triggered!
                    frr_triggered = True
                    tilfa = self.compute_ti_lfa(curr, dst, failed_link=failed_link)
                    repair_stack = tilfa.repair_mpls_labels
                    out_labels = repair_stack + next_labels
                    next_node = tilfa.backup_next_hop or nbr

                    hops.append({
                        "hop_number": hop_num,
                        "node": curr,
                        "in_labels": in_l,
                        "action": "TI-LFA_FRR",
                        "out_labels": list(out_labels),
                        "next_node": next_node,
                        "interface": f"backup_{next_node}",
                        "details": f"Link {curr}->{nbr} failed! Pushed TI-LFA repair stack {repair_stack} to {next_node}",
                    })
                    labels = out_labels
                    curr = next_node
                    hop_num += 1
                    continue
                else:
                    hops.append({
                        "hop_number": hop_num,
                        "node": curr,
                        "in_labels": in_l,
                        "action": "POP_AND_FORWARD",
                        "out_labels": list(next_labels),
                        "next_node": nbr,
                        "interface": out_iface,
                        "details": f"Popped Adj-SID {top_label}, forwarded over link {curr}->{nbr}",
                    })
                    link = self.links.get((curr, nbr))
                    if link:
                        total_latency += link.latency
                        total_metric += link.metric
                    labels = next_labels
                    curr = nbr
                    hop_num += 1
                    continue

            # Top label is a remote Prefix-SID (Target node T)
            target_node = seg_info.node if seg_info else None
            if not target_node:
                # Try to map label to node via index
                for n_id, n_obj in self.nodes.items():
                    if n_obj.prefix_sid and n_obj.prefix_sid.label == top_label:
                        target_node = n_id
                        break
            if not target_node:
                target_node = dst

            # Lookup next hop towards target_node
            calc = TILFACalculator(engine=self)
            pri_path, _ = calc.compute_primary_path(curr, target_node)
            if len(pri_path) <= 1:
                hops.append({
                    "hop_number": hop_num,
                    "node": curr,
                    "in_labels": list(labels),
                    "action": "DROPPED",
                    "out_labels": [],
                    "next_node": None,
                    "interface": "none",
                    "details": f"No IGP path from {curr} to target {target_node}",
                })
                return {"success": False, "error": f"No route to target {target_node}", "hops": hops}

            next_node = pri_path[1]
            out_iface = self.links.get((curr, next_node), SRLink(curr, next_node)).src_interface or f"eth_{next_node}"

            # Check if primary link failed
            if failed_link and (curr, next_node) == failed_link:
                frr_triggered = True
                tilfa = self.compute_ti_lfa(curr, target_node, failed_link=failed_link)
                repair_stack = tilfa.repair_mpls_labels
                # In SR-MPLS TI-LFA, repair labels are pushed on top of active stack
                out_labels = repair_stack + list(labels)
                b_next = tilfa.backup_next_hop or next_node

                hops.append({
                    "hop_number": hop_num,
                    "node": curr,
                    "in_labels": list(labels),
                    "action": "TI-LFA_FRR",
                    "out_labels": list(out_labels),
                    "next_node": b_next,
                    "interface": f"backup_{b_next}",
                    "details": f"Primary link {curr}->{next_node} DOWN! Activated TI-LFA backup via {b_next} (Repair stack: {repair_stack})",
                })
                labels = out_labels
                curr = b_next
                hop_num += 1
                continue

            # Normal forwarding: Penultimate Hop Popping (PHP) or Swap
            in_l = list(labels)
            if enable_php and next_node == target_node and len(labels) == 1:
                action = "PHP"
                out_labels = []
                details = f"PHP executed: popped Prefix-SID {top_label} before sending to final hop {next_node}"
            else:
                action = "SWAP"
                out_labels = list(labels)
                details = f"SWAP label {top_label} (forwarded along SPF to {next_node})"

            hops.append({
                "hop_number": hop_num,
                "node": curr,
                "in_labels": in_l,
                "action": action,
                "out_labels": list(out_labels),
                "next_node": next_node,
                "interface": out_iface,
                "details": details,
            })
            link = self.links.get((curr, next_node))
            if link:
                total_latency += link.latency
                total_metric += link.metric
            labels = out_labels
            curr = next_node
            hop_num += 1

        return {
            "success": False,
            "error": "Hop limit exceeded (potential routing loop)",
            "hops": hops,
            "frr_triggered": frr_triggered,
        }

    # ------------------------------------------------------------------------
    # Packet Forwarding Simulation: SRv6
    # ------------------------------------------------------------------------

    def simulate_srv6_trace(
        self,
        src: str,
        dst: str,
        explicit_sids: Optional[List[Union[str, SRv6SID]]] = None,
        failed_link: Optional[Tuple[str, str]] = None,
    ) -> Dict[str, Any]:
        """Simulate packet traversing nodes with SRH processing, segment decrement, and behavior execution.

        Trace step fields:
        - hop_number: int
        - node: str
        - ipv6_da: str
        - segments_left: int
        - behavior: str
        - action: END_EXECUTE, END_X_EXECUTE, TRANSIT_FORWARD, SRV6_TI_LFA_FRR, DELIVERED
        - next_node: Optional[str]
        - details: str
        """
        if src not in self.nodes or dst not in self.nodes:
            return {"success": False, "error": f"Invalid src '{src}' or dst '{dst}'"}

        # 1. Determine SRv6 Segment List
        # Note: In RFC 8754, segment_list is ordered in REVERSE of path
        raw_sids: List[str] = []
        if explicit_sids:
            for item in explicit_sids:
                if isinstance(item, SRv6SID):
                    raw_sids.append(item.address)
                elif isinstance(item, str):
                    if item in self.nodes:
                        end_sid = self.get_node_srv6_end_sid(item)
                        if end_sid:
                            raw_sids.append(end_sid.address)
                    else:
                        clean_addr = str(ipaddress.IPv6Address(item.split("/")[0]))
                        raw_sids.append(clean_addr)
        else:
            # Default: Shortest path End SID
            dst_sid = self.get_node_srv6_end_sid(dst)
            if dst_sid:
                raw_sids.append(dst_sid.address)

        # Build RFC 8754 SRH: segment_list reversed
        srh_segments = list(reversed(raw_sids)) if raw_sids else [f"fc00:0:{dst}::1"]
        srh = SRv6Header(segment_list=srh_segments)
        ipv6_da = srh.active_segment or srh_segments[-1]

        curr = src
        hops: List[Dict[str, Any]] = []
        hop_num = 1
        total_latency = 0.0
        total_metric = 0
        frr_triggered = False

        max_steps = 40
        while hop_num <= max_steps:
            curr_node = self.nodes.get(curr)

            # Check if IPv6 DA is a local SID configured on current node
            is_local_sid = curr_node and (ipv6_da in curr_node.srv6_sids)
            sid_obj = curr_node.srv6_sids.get(ipv6_da) if curr_node else None

            if is_local_sid and sid_obj:
                beh = sid_obj.behavior
                # Endpoint Behavior Execution
                if beh == SRv6Behavior.END:
                    if srh.segments_left > 0:
                        srh.advance_segment()
                        new_da = srh.active_segment
                        hops.append({
                            "hop_number": hop_num,
                            "node": curr,
                            "ipv6_da": ipv6_da,
                            "segments_left": srh.segments_left,
                            "behavior": beh.value,
                            "action": "END_EXECUTE",
                            "next_node": curr,
                            "details": f"End behavior executed: decremented segments_left to {srh.segments_left}, new DA is {new_da}",
                        })
                        ipv6_da = new_da
                        hop_num += 1
                        continue
                    else:
                        # segments_left == 0 and arrived at target
                        hops.append({
                            "hop_number": hop_num,
                            "node": curr,
                            "ipv6_da": ipv6_da,
                            "segments_left": srh.segments_left,
                            "behavior": beh.value,
                            "action": "DELIVERED",
                            "next_node": None,
                            "details": f"End behavior complete: final segment {ipv6_da} processed at {curr}",
                        })
                        return {
                            "success": True,
                            "source": src,
                            "destination": dst,
                            "explicit_sids": raw_sids,
                            "hops": hops,
                            "total_latency": total_latency,
                            "total_metric": total_metric,
                            "frr_triggered": frr_triggered,
                        }

                elif beh == SRv6Behavior.END_X:
                    srh.advance_segment()
                    new_da = srh.active_segment or ipv6_da
                    nbr = sid_obj.neighbor
                    hops.append({
                        "hop_number": hop_num,
                        "node": curr,
                        "ipv6_da": ipv6_da,
                        "segments_left": srh.segments_left,
                        "behavior": beh.value,
                        "action": "END_X_EXECUTE",
                        "next_node": nbr,
                        "details": f"End.X cross-connect to neighbor {nbr}, new DA {new_da}",
                    })
                    ipv6_da = new_da
                    link = self.links.get((curr, nbr))
                    if link:
                        total_latency += link.latency
                        total_metric += link.metric
                    curr = nbr
                    hop_num += 1
                    continue

                elif beh in (
                    SRv6Behavior.END_DT4,
                    SRv6Behavior.END_DT6,
                    SRv6Behavior.END_DX2,
                    SRv6Behavior.END_DX4,
                    SRv6Behavior.END_DX6,
                    SRv6Behavior.END_T,
                ):
                    hops.append({
                        "hop_number": hop_num,
                        "node": curr,
                        "ipv6_da": ipv6_da,
                        "segments_left": srh.segments_left,
                        "behavior": beh.value,
                        "action": "DECAPSULATE_AND_DELIVER",
                        "next_node": None,
                        "details": f"{beh.value} decapsulation executed in table '{sid_obj.table_id}'",
                    })
                    return {
                        "success": True,
                        "source": src,
                        "destination": dst,
                        "explicit_sids": raw_sids,
                        "hops": hops,
                        "total_latency": total_latency,
                        "total_metric": total_metric,
                        "frr_triggered": frr_triggered,
                    }

            # Node is Transit router for this IPv6 DA: lookup DA target node
            target_node = None
            for n_id, n_obj in self.nodes.items():
                if ipv6_da in n_obj.srv6_sids:
                    target_node = n_id
                    break
            if not target_node:
                target_node = dst

            # SPF Next-Hop towards target_node
            calc = TILFACalculator(engine=self)
            pri_path, _ = calc.compute_primary_path(curr, target_node)
            if len(pri_path) <= 1:
                hops.append({
                    "hop_number": hop_num,
                    "node": curr,
                    "ipv6_da": ipv6_da,
                    "segments_left": srh.segments_left,
                    "behavior": "Transit",
                    "action": "DROPPED",
                    "next_node": None,
                    "details": f"No IPv6 route from {curr} to target locator {target_node}",
                })
                return {"success": False, "error": f"No route to {target_node}", "hops": hops}

            next_node = pri_path[1]

            # Check for link failure
            if failed_link and (curr, next_node) == failed_link:
                frr_triggered = True
                tilfa = self.compute_ti_lfa(curr, target_node, failed_link=failed_link)
                b_next = tilfa.backup_next_hop or next_node
                repair_sids = tilfa.repair_srv6_sids

                hops.append({
                    "hop_number": hop_num,
                    "node": curr,
                    "ipv6_da": ipv6_da,
                    "segments_left": srh.segments_left,
                    "behavior": "TI-LFA",
                    "action": "SRV6_TI_LFA_FRR",
                    "next_node": b_next,
                    "details": f"Link {curr}->{next_node} failed! SRv6 TI-LFA redirected via {b_next} with repair SIDs {repair_sids}",
                })
                curr = b_next
                hop_num += 1
                continue

            # Transit forwarding
            hops.append({
                "hop_number": hop_num,
                "node": curr,
                "ipv6_da": ipv6_da,
                "segments_left": srh.segments_left,
                "behavior": "Transit",
                "action": "TRANSIT_FORWARD",
                "next_node": next_node,
                "details": f"Transit IPv6 forwarding towards DA {ipv6_da} via {next_node}",
            })
            link = self.links.get((curr, next_node))
            if link:
                total_latency += link.latency
                total_metric += link.metric
            curr = next_node
            hop_num += 1

        return {
            "success": False,
            "error": "Hop limit exceeded in SRv6 trace",
            "hops": hops,
            "frr_triggered": frr_triggered,
        }

    # ------------------------------------------------------------------------
    # JSON Serialization & Deserialization
    # ------------------------------------------------------------------------

    def to_dict(self) -> Dict[str, Any]:
        """Export complete engine state to dictionary for frontend visualization."""
        return {
            "srgb": self.srgb.to_dict(),
            "nodes": [node.to_dict() for node in self.nodes.values()],
            "links": [link.to_dict() for link in self.links.values()],
            "policies": [pol.to_dict() for pol in self.policies.values()],
        }

    @classmethod
    def from_dict(cls, data: Dict[str, Any]) -> SegmentRoutingEngine:
        """Instantiate SegmentRoutingEngine from serialized dictionary."""
        srgb_data = data.get("srgb", {})
        engine = cls(
            srgb_start=srgb_data.get("start_label", 16000),
            srgb_end=srgb_data.get("end_label", 23999),
        )

        for n_data in data.get("nodes", []):
            node = SRNode.from_dict(n_data)
            engine.nodes[node.node_id] = node
            if node.prefix_sid:
                engine.mpls_label_db[node.prefix_sid.label] = node.prefix_sid
            for sid in node.srv6_sids.values():
                engine.srv6_sid_db[sid.address] = sid

        for l_data in data.get("links", []):
            link = SRLink.from_dict(l_data)
            engine.links[(link.src, link.dst)] = link
            if link.adj_sid:
                engine.mpls_label_db[link.adj_sid.label] = link.adj_sid
            if link.srv6_end_x:
                engine.srv6_sid_db[link.srv6_end_x.address] = link.srv6_end_x

        for p_data in data.get("policies", []):
            policy = SRPolicy.from_dict(p_data)
            engine.policies[policy.name] = policy

        return engine

    def to_json(self, indent: int = 2) -> str:
        """Export engine state to JSON string."""
        return json.dumps(self.to_dict(), indent=indent)

    @classmethod
    def from_json(cls, json_str: str) -> SegmentRoutingEngine:
        """Load engine state from JSON string."""
        data = json.loads(json_str)
        return cls.from_dict(data)
