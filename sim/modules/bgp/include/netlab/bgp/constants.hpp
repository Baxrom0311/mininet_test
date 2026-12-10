#pragma once
// spec-bgp.md section 2: the interrupt codes, sentinels, well-known communities, address
// families, enumerations, per-address-family connection flags, the bit sizes the UPDATE size
// calculation charges, the MRAI hash key sizes and the four packet-format names.
//
// Every identifier below keeps the name the reference model exposes, because our implementation
// has to publish the same vocabulary. Values are the enum ordinals / macro values the spec
// records; nothing here is copied from the reference sources.
#include <cstdint>
#include <string_view>

#include "netlab/tcp/constants.hpp"

namespace netlab::bgp {

// ---- 2.1 interrupt codes ----------------------------------------------------------------------
inline constexpr int BGPC_TCP_ABORT = 0;
inline constexpr int BGPC_PROCESS_START = -11;
inline constexpr int BGPC_CONNECT_RETRY_TIMER_EXPIRY = -12;
inline constexpr int BGPC_KEEP_ALIVE_TIMER_EXPIRY = -13;
inline constexpr int BGPC_HOLD_TIMER_EXPIRY = -14;
inline constexpr int BGPC_DUPLICATE_CONN_CLOSE = -15;
inline constexpr int BGPC_RECOVERY_WAIT_EXPIRY = -16;
inline constexpr int BGPC_RESTART_TIMER_EXPIRY = -17;
inline constexpr int BGPC_SCAN_NEIGHBOR_DOWN = -18;

// ---- 2.2 sentinels and defaults ---------------------------------------------------------------
inline constexpr int BGPC_AS_NUM_AUTO_ASSGN = -1;
inline constexpr int BGPC_AS_NUM_UNASSIGNED = -2;
inline constexpr int BGPC_DEFAULT_AS_NUMBER = 0;
inline constexpr int BGPC_INVALID_CONFED_ID = -1;
inline constexpr int BGPC_NO_EBGP_MULTIHOP = -1;
inline constexpr int BGPC_DEFAULT_EBGP_MULTIHOP = -2;
inline constexpr std::int64_t BGPC_DEFAULT_LOCAL_PREF = 100;
inline constexpr std::int64_t BGPC_LOCAL_PREF_UNSET = -1;
inline constexpr std::int64_t BGPC_DEFAULT_MULTI_EXIT_DISC = 0;
inline constexpr std::int64_t BGPC_MULTI_EXIT_DISC_UNSET = -1;
inline constexpr int BGPC_DEFAULT_DEGREE_OF_PREF = 100;
inline constexpr std::int64_t BGPC_IGP_LOCAL_PREF = 100;
inline constexpr int BGPC_DEFAULT_LOCAL_RTE_WEIGHT = 32768;
inline constexpr double BGPC_INITIAL_HOLD_TIMER_VALUE = 240.0;
inline constexpr int MAX_CONNECT_RETRY_COUNT = 3;
inline constexpr double RESTART_TIMER_VALUE = 60.0;
// 3.8: the recovery wait is MAX(failure_time + router hold time, now + 70 s). The second term is
// a hard-coded allowance for the IGP to reconverge after the node comes back.
inline constexpr double BGPC_RECOVERY_IGP_WAIT = 70.0;
inline constexpr double BGPC_MRAI_TIMER_FOR_IBGP = 30.0;  // dead in the reference model (5.5)
inline constexpr double BGPC_MRAI_TIMER_JITTER = 0.001;
// 11.3: the `Next Hop Self` attribute's own symbol map, which is what the model reads. The
// reference's header also defines BGPC_NEXT_HOP_SELF_DEFAULT = 0 / _ENABLED = 1 / _DISABLED = 2,
// which no line of the model uses and whose names do not line up with this map -- its 2 is
// "Disable Inherited", not "Disabled". Recorded as dead code in 18.5.
inline constexpr int BGPC_NEXT_HOP_SELF_NOT_CONFIGURED = -1;
inline constexpr int BGPC_NEXT_HOP_SELF_DISABLED = 0;
inline constexpr int BGPC_NEXT_HOP_SELF_ENABLED = 1;
inline constexpr int BGPC_NEXT_HOP_SELF_DISABLE_INHERITED = 2;
inline constexpr int BGPC_FAST_EXTERNAL_FALLOVER = 0;
inline constexpr int BGPC_NETWORK_REACHABILITY_PEER_ID = -1;
inline constexpr int BGPC_REDIST_ROUTE_PEER_ID = -2;
inline constexpr int BGPC_INITIAL_PEER_ID = 0;
inline constexpr double BGPC_TIMER_SCAN_NOT_USED = -1.0;
// 5.5: the two defaults the MRAI falls back to when nothing is configured.
inline constexpr double BGPC_DEFAULT_MRAI_EBGP = 30.0;
inline constexpr double BGPC_DEFAULT_MRAI_IBGP = 5.0;
// 14.2.2 metric sentinels. BGPC_REDIST_METRIC_NOT_CONFIGURED is a local variable in the
// reference model, not a macro, but the value it stands for is part of the behaviour.
inline constexpr std::int64_t BGPC_REDIST_METRIC_USE_IGP_METRIC = -2;
inline constexpr std::int64_t BGPC_REDIST_METRIC_USE_DEFAULT_METRIC = -1;
inline constexpr std::int64_t BGPC_REDIST_METRIC_NOT_CONFIGURED = -1;
// 15.2 the two administrative-weight defaults.
inline constexpr int BGPC_DEFAULT_EBGP_ADMIN_WEIGHT = 20;
inline constexpr int BGPC_DEFAULT_IBGP_ADMIN_WEIGHT = 200;
// 6: the reserved TCP port.
inline constexpr int BGPC_TCP_RESERVED_PORT = 179;
// 9.4: the "host route" test of the own-interface filter is `mask length == IPC_ADDR_STR_LEN`,
// and that macro is 32 -- which is why the filter never catches an IPv6 /128 (18.5 row 43's
// sibling defect).
inline constexpr unsigned IPC_ADDR_STR_LEN = 32;

// ---- 2.3 well-known communities ---------------------------------------------------------------
using CommunityNumber = std::uint64_t;
inline constexpr CommunityNumber BGPC_COMMUNITY_INTERNET = 0;
inline constexpr CommunityNumber BGPC_COMMUNITY_NO_EXPORT = 0xFFFFFF01u;
inline constexpr CommunityNumber BGPC_COMMUNITY_NO_ADVERTISE = 0xFFFFFF02u;
inline constexpr CommunityNumber BGPC_COMMUNITY_NO_EXPORT_SUBCONFED = 0xFFFFFF03u;
// 8.5: an ordinary 32-bit community is stored with 0xFFFF in the top two octets; an extended
// community is a genuine 64-bit value, i.e. its top two octets are something else.
inline constexpr CommunityNumber kStdCommunityTag = 0xFFFFull << 48;
inline constexpr bool ip_acl_comm_is_ext(CommunityNumber c) { return (c >> 48) != 0xFFFFull; }
// The stored form of a configured 32-bit community value.
inline constexpr CommunityNumber std_community(std::uint32_t v) { return kStdCommunityTag | v; }
// The low 32 bits of a standard community.
inline constexpr std::uint32_t std_community_value(CommunityNumber c) {
    return static_cast<std::uint32_t>(c & 0xFFFFFFFFull);
}
// The well-known communities as they are stored in a community set.
inline constexpr CommunityNumber kNoExport = std_community(0xFFFFFF01u);
inline constexpr CommunityNumber kNoAdvertise = std_community(0xFFFFFF02u);
inline constexpr CommunityNumber kNoExportSubconfed = std_community(0xFFFFFF03u);

// ---- 2.4 address families and AFI/SAFI --------------------------------------------------------
inline constexpr int BGPC_AFI_IPV4 = 1;
inline constexpr int BGPC_AFI_IPV6 = 2;
inline constexpr int BGPC_SAFI_UNICAST = 1;
inline constexpr int BGPC_SAFI_VPNV4 = 128;

// The internal family index -- an array index, NOT the IANA AFI.
enum class AddrFamily : std::uint8_t { Ipv4 = 0, Vpnv4 = 1, Ipv6 = 2 };
inline constexpr std::size_t BgpC_Addr_Family_Count = 3;
std::string_view to_string(AddrFamily f);

// 15.2: the integer codes the `Address Family` attribute uses. Note they are not the family
// index: IPv6 is 4.
inline constexpr int BGPC_ADDR_FAMILY_ATTR_IPV4 = 0;
inline constexpr int BGPC_ADDR_FAMILY_ATTR_VPNV4 = 1;
inline constexpr int BGPC_ADDR_FAMILY_ATTR_IPV6 = 4;

// ---- 2.5 enumerations -------------------------------------------------------------------------
enum class ConnState : std::uint8_t { Idle = 0, Connect = 1, Active = 2, OpenSent = 3, OpenConfirm = 4, Established = 5 };
inline constexpr std::size_t kConnStateCount = 6;
// The printable names of the reference model's conn_state_array -- note the two spaces.
std::string_view conn_state_name(ConnState s);

// 2.5: these ordinals are also the wire codes, and they are NOT the RFC 4271 codes.
enum class PacketType : std::uint8_t { None = 0, Open = 1, KeepAlive = 2, Update = 3, Notification = 4 };
std::string_view to_string(PacketType t);

enum class SpeakerState : std::uint8_t { Init = 0, InitToo = 1, NodeFailure = 2, Active = 3 };

enum class TimerType : std::uint8_t { ConnectRetry = 0, Hold = 1, KeepAlive = 2, Restart = 3 };
inline constexpr std::size_t kTimerCount = 4;
std::string_view to_string(TimerType t);

// 2.5: the first five are RFC 4271's codes 1..5 shifted down by one; 5..8 are the model's own.
enum class ErrorCode : std::uint8_t {
    MessageHeader = 0,
    OpenMessage = 1,
    UpdateMessage = 2,
    HoldTimeExpiry = 3,
    Fsm = 4,
    MaxRetries = 5,
    TcpAbort = 6,
    FastFallover = 7,
    Cease = 8,
};
std::string_view to_string(ErrorCode e);

enum class ConnType : std::uint8_t { None = 0, Ibgp = 1, Ebgp = 2, ConfedEbgp = 3 };
std::string_view conn_type_name(ConnType t);  // "NONE" / "IBGP" / "EBGP" / "CONFED_EBGP"

enum class NeighborType : std::uint8_t { None = 0, Client = 1, NonClient = 2 };

enum class PathOrigin : std::uint8_t { Igp = 0, Egp = 1, Incomplete = 2 };
std::string_view to_string(PathOrigin o);

// 2.5: these ordinals are not the RFC wire codes either.
enum class PathSegType : std::uint8_t { AsSet = 0, AsSequence = 1, AsConfedSet = 2, AsConfedSequence = 3 };
std::string_view to_string(PathSegType t);

enum class RteTableType : std::uint8_t { RibIn = 0, RibOut = 1, LocRib = 2 };

enum class AcceptStatus : std::uint8_t { Failure = 0, Success = 1 };
enum class UpdateDir : std::uint8_t { In = 0, Out = 1 };

enum class RtmapMatchProperty : std::uint8_t { None = 0, IpAddress = 1, AsPath = 2, Community = 3 };
enum class RtmapSetAttr : std::uint8_t { None = 0, LocalPref = 1, Med = 2, DegreeOfPref = 3, Community = 4 };
enum class RtmapSetOper : std::uint8_t { SetAs = 0, AddTo = 1, SubtractFrom = 2 };
enum class MatchCondition : std::uint8_t { Equals = 0, Contains = 1, StartsWith = 2, EndsWith = 3 };
// Note: starts at 1, not 0.
enum class PathMatchCondition : std::uint8_t { Contains = 1, StartsWith = 2, EndsWith = 3 };
enum class RtmapAction : std::uint8_t { Permit = 0, Deny = 1, Default = 2 };
enum class ExtComType : std::uint8_t { RouteOrigin = 0, RouteTarget = 1 };

// 2.5: the TCP indication codes BGP aliases. The reference defines each member AS the
// corresponding TCPC_IND_* macro, so the values are the transport's, not a dense enumeration of
// its own: the five status codes BGP cares about are 0..4, and FIN_RECEIVED is 9 because the four
// codes in between belong to the connection-request handshake. The static_asserts below make the
// aliasing the compiler's business rather than a comment's.
enum class TcpConnStatus : std::int32_t {
    None = tcp::TCPC_IND_NONE,
    OpenRequested = tcp::TCPC_IND_SEG_FWD,
    Established = tcp::TCPC_IND_ESTAB,
    Closed = tcp::TCPC_IND_CLOSED,
    Aborted = tcp::TCPC_IND_ABORTED,
    FinReceived = tcp::TCPC_IND_FIN_RECEIVED,
};
static_assert(static_cast<int>(TcpConnStatus::None) == 0);
static_assert(static_cast<int>(TcpConnStatus::OpenRequested) == 1);
static_assert(static_cast<int>(TcpConnStatus::Established) == 2);
static_assert(static_cast<int>(TcpConnStatus::Closed) == 3);
static_assert(static_cast<int>(TcpConnStatus::Aborted) == 4);
static_assert(static_cast<int>(TcpConnStatus::FinReceived) == 9);
std::string_view to_string(TcpConnStatus s);

// ---- 2.6 per-address-family connection flags --------------------------------------------------
inline constexpr std::uint32_t BGPC_CONN_AF_FLAG_SEND_COMM_EBGP = 1u << 0;
inline constexpr std::uint32_t BGPC_CONN_AF_FLAG_SEND_COMM_IBGP = 1u << 1;
inline constexpr std::uint32_t BGPC_CONN_AF_FLAG_SEND_EXTCOMM_EBGP = 1u << 2;
inline constexpr std::uint32_t BGPC_CONN_AF_FLAG_SEND_EXTCOMM_IBGP = 1u << 3;
inline constexpr std::uint32_t BGPC_CONN_AF_FLAG_NHS = 1u << 4;
inline constexpr std::uint32_t BGPC_CONN_AF_FLAG_DIO = 1u << 5;
inline constexpr std::uint32_t BGPC_CONN_AF_FLAG_RR_CLIENT = 1u << 6;
inline constexpr std::uint32_t BGPC_CONN_AF_FLAG_CLI_TO_CLI_REFL = 1u << 7;

// Connection-level flags (1.1).
inline constexpr std::uint32_t BGPC_CONN_FLAG_ALLOW_AS_IN = 1u << 1;
inline constexpr std::uint32_t BGPC_CONN_FLAG_AS_OVERRIDE = 1u << 2;

// ---- 2.7 bit sizes charged when building path attributes --------------------------------------
inline constexpr std::uint64_t BGPC_PATH_ATTR_TYPE_SIZE = 16;
inline constexpr std::uint64_t BGPC_PATH_ATTR_LENGTH_SIZE = 8;
inline constexpr std::uint64_t BGPC_SEGMENT_TYPE_SIZE = 8;
inline constexpr std::uint64_t BGPC_SEGMENT_LENGTH_SIZE = 8;
inline constexpr std::uint64_t BGPC_AS_NUMBER_SIZE = 16;
inline constexpr std::uint64_t BGPC_IPV4_NEXT_HOP_SIZE = 32;
inline constexpr std::uint64_t BGPC_IPV6_NEXT_HOP_SIZE = 128;
inline constexpr std::uint64_t BGPC_LOCAL_PREF_SIZE = 32;
inline constexpr std::uint64_t BGPC_MED_SIZE = 32;
inline constexpr std::uint64_t BGPC_PATH_ORIGIN_SIZE = 32;  // 4 octets, although the RFC says 1
inline constexpr std::uint64_t BGPC_ORIGINATOR_ID_SIZE = 32;
inline constexpr std::uint64_t BGPC_CLUSTER_ID_SIZE = 32;
inline constexpr std::uint64_t BGPC_STD_COMM_NUMBER_SIZE = 32;
inline constexpr std::uint64_t BGPC_EXT_COMM_NUMBER_SIZE = 64;
inline constexpr std::uint64_t BGPC_PREFIX_LEN_SIZE = 8;
inline constexpr std::uint64_t BGPC_MP_AFI_SAFI_SIZE = 24;
inline constexpr std::uint64_t BGPC_MP_NEXT_HOP_LEN_SIZE = 8;
inline constexpr std::uint64_t BGPC_MP_RTE_DIST_SIZE = 64;
inline constexpr std::uint64_t BGPC_MP_NLRI_LEN_SIZE = 8;
inline constexpr std::uint64_t BGPC_MP_VPNV4_NLRI_LABEL_SIZE = 24;

// ---- 2.8 MRAI hash key sizes ------------------------------------------------------------------
inline constexpr std::size_t IPV4_MRAI_HASH_KEY_SIZE = 8;
inline constexpr std::size_t VPNV4_MRAI_HASH_KEY_SIZE = 16;
inline constexpr std::size_t IPV6_MRAI_HASH_KEY_SIZE = 16;
inline constexpr std::size_t MAX_MRAI_KEY_BUFFER_DIM = 4;

// ---- 2.9 packet-format names ------------------------------------------------------------------
inline constexpr std::string_view BGPC_OPEN_PACKET = "bgp_open_packet";
inline constexpr std::string_view BGPC_UPDATE_PACKET = "bgp_update_packet";
inline constexpr std::string_view BGPC_KEEPALIVE_PACKET = "bgp_keepalive_packet";
inline constexpr std::string_view BGPC_NOTIFICATION_PACKET = "bgp_notification_packet";

// 10.5: the metric sentinel the IGP-metric rule uses. Same value as the kernel's
// OPC_DBL_INFINITY, which is the reference model's own infinity.
inline constexpr double kInfiniteMetric = 1e100;

// 4.1: `JITTER` = 1 - U(0, 0.25). `op_dist_uniform(x)` draws from [0, x), so the multiplier lies
// in (0.75, 1.0] -- 1.0 is attainable, 0.75 is not. The keepalive interval is multiplied by it.
inline constexpr double BGPC_KEEPALIVE_JITTER_LIMIT = 0.25;
inline constexpr double keepalive_jitter_multiplier(double uniform_0_to_quarter) {
    return 1.0 - uniform_0_to_quarter;
}

// 5.5: the two MRAI compliance result codes.
inline constexpr bool BGPC_MRAI_COMPLIANT = true;
inline constexpr bool BGPC_MRAI_NONCOMPLIANT = false;

// ---- 18.6: the compatibility switch -----------------------------------------------------------
// The reference model has five defects that a validation run has to reproduce bit for bit
// (spec 18.6). `opnet_bug_compat` selects the reference arithmetic and control flow; it is OFF by
// default, so our own behaviour is the intended one, and every affected test asserts both.
struct Deviations {
    // 18.2 row 17: the MED size term is guarded by LOCAL_PREF instead of by the MED, so MED's
    // 56 bits are charged whenever LOCAL_PREF is set and never otherwise.
    bool med_size_guarded_by_local_pref = false;
    // 18.2 row 18: the extended-community size term multiplies by the count of STANDARD
    // communities.
    bool ext_comm_size_uses_std_count = false;
    // 18.4 row 37: the "is this a BGP route" test of the IGP-metric rule is written with `||`
    // and is therefore always true, which makes the one-level recursion dead code.
    bool igp_metric_skips_bgp_recursion = false;
    // 18.5 row 43: the positional AS-path conditions (Equals / StartsWith / EndsWith) return from
    // inside the first loop iteration, so only the head segment is ever examined. This one is
    // protocol-visible, so it defaults to the reference behaviour (18.6).
    bool as_path_match_head_segment_only = true;
    // 18.5 row 46: `allow-as-in` disables all four import loop checks, not only the AS-path
    // ones. Protocol-visible, so it also defaults to the reference behaviour.
    bool allow_as_in_disables_all_checks = true;

    // Everything the reference does, for a validation run.
    static Deviations opnet_bug_compat() {
        Deviations d;
        d.med_size_guarded_by_local_pref = true;
        d.ext_comm_size_uses_std_count = true;
        d.igp_metric_skips_bgp_recursion = true;
        d.as_path_match_head_segment_only = true;
        d.allow_as_in_disables_all_checks = true;
        return d;
    }
    bool operator==(const Deviations&) const = default;
};

}  // namespace netlab::bgp
