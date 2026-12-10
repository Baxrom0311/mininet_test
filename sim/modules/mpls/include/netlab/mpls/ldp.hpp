#pragma once
// The LDP PDU, its TLVs and the LDP manager's tables (spec-mpls.md sections 7 to 12).
//
// One packet format and one port carry both plain LDP and CR-LDP; the extra non-RFC `LDP Type`
// field tells them apart (spec 7.7, 23 item 18). Every TLV field has a *constant* declared size
// independent of its contents, so the PDU's simulated size is the format's fixed 168 bits plus
// the per-message constants of section 12.5 and nothing else.
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "netlab/core/time.hpp"
#include "netlab/netaddr/ipv4.hpp"
#include "netlab/packet/format.hpp"
#include "netlab/packet/packet.hpp"
#include "netlab/process/types.hpp"
#include "netlab/mpls/path.hpp"
#include "netlab/mpls/types.hpp"

namespace netlab::mpls {

// ---- 12.2 message types ----------------------------------------------------------------------
enum class LdpMessageType : std::int32_t {
    MplsC_Ldp_Notification = 0x0001,
    MplsC_Ldp_Hello = 0x0100,
    MplsC_Ldp_Initialization = 0x0200,
    MplsC_Ldp_KeepAlive = 0x0201,
    MplsC_Ldp_Address = 0x0300,
    MplsC_Ldp_Address_Withdraw = 0x0301,
    MplsC_Ldp_Label_Mapping = 0x0400,
    MplsC_Ldp_Label_Request = 0x0401,
    MplsC_Ldp_Label_Withdraw = 0x0402,
    MplsC_Ldp_Label_Release = 0x0403,
    MplsC_Ldp_Label_Abort_Request = 0x0404,
};
std::string_view to_string(LdpMessageType t);

// ---- 12.3 TLV type codes ---------------------------------------------------------------------
enum class LdpTlvType : std::int32_t {
    MplsC_Ldp_FEC = 0x0100,
    MplsC_Ldp_Address_List = 0x0101,
    MplsC_Ldp_Hop_Count = 0x0103,
    MplsC_Ldp_Path_Vector = 0x0104,
    MplsC_Ldp_Generic_Label = 0x0200,
    MplsC_Ldp_ATM_Label = 0x0201,
    MplsC_Ldp_Frame_Relay_Label = 0x0202,
    MplsC_Ldp_Status = 0x0300,
    MplsC_Ldp_Extended_Status = 0x0301,
    MplsC_Ldp_Returned_PDU = 0x0302,
    MplsC_Ldp_Returned_Message = 0x0303,
    MplsC_Ldp_Common_Hello_Params = 0x0400,
    MplsC_Ldp_IPv4_Transport_Address = 0x0401,
    MplsC_Ldp_Configuration_Sequence_Number = 0x0402,
    MplsC_Ldp_IPv6_Transport_Address = 0x0403,
    MplsC_Ldp_Common_Session_Params = 0x0500,
    MplsC_Ldp_ATM_Session_Parameters = 0x0501,
    MplsC_Ldp_Frame_Relay_Session_Params = 0x0502,
    MplsC_Ldp_Label_Request_Message_Id = 0x0600,
};

// ---- 12.6 status codes, in declaration order so the integer values are fixed ------------------
enum class StatusCode : std::int32_t {
    MplsC_LDP_Success = 0,
    MplsC_LDP_Bad_LDP_Identifier = 1,
    MplsC_LDP_Bad_Protocol_Version = 2,
    MplsC_LDP_Bad_PDU_Length = 3,
    MplsC_LDP_Unknown_Message_Type = 4,
    MplsC_LDP_Bad_Message_Length = 5,
    MplsC_LDP_Unknown_TLV = 6,
    MplsC_LDP_Bad_TLV_Length = 7,
    MplsC_LDP_Malformed_TLV_Value = 8,
    // The ninth name repeats its own prefix in the reference header; kept verbatim.
    MplsC_LDP_MplsC_LDP_Hold_Timer_Expired = 9,
    MplsC_LDP_Shutdown = 10,
    MplsC_LDP_Loop_Detected = 11,
    MplsC_LDP_Unknown_FEC = 12,
    MplsC_LDP_No_Route = 13,
    MplsC_LDP_No_Label_Resources = 14,
    MplsC_LDP_Label_Resources_Available = 15,
    MplsC_LDP_Session_Rejected_No_Hello = 16,
    MplsC_LDP_Session_Rejected_Parameters_Advertisement_Mode = 17,
    MplsC_LDP_Session_Rejected_Parameters_Max_PDU_Length = 18,
    MplsC_LDP_KeepAlive_Timer_Expired = 19,
    MplsC_LDP_Label_Request_Aborted = 20,
    MplsC_LDP_Missing_Message_Parameters = 21,
    MplsC_LDP_Unsupported_Address_Family = 22,
    MplsC_LDP_Session_Rejected_Bad_KeepAlive_Time = 23,
    MplsC_LDP_Internal_Error = 24,
    // An OPNET extension with no RFC counterpart.
    MplsC_LDP_Route_Recovered = 25,
};

// ---- 12.7 request types (not on the wire) ----------------------------------------------------
inline constexpr std::int32_t MPLSC_NON_EGRESS_ROUTER_REQUEST = 1;
inline constexpr std::int32_t MPLSC_EGRESS_ROUTER_REQUEST = 2;

// ---- 7.7 the LDP / CR-LDP selector -----------------------------------------------------------
inline constexpr std::int32_t MPLSC_LDP_TYPE_LDP = 1;
inline constexpr std::int32_t MPLSC_LDP_TYPE_CR_LDP = 2;

// ---- 8.1 targeted-hello modes ----------------------------------------------------------------
inline constexpr std::int32_t MplsC_LDP_No_Targeted_Hellos = -1;
inline constexpr std::int32_t MplsC_LDP_Send_Targeted_Hellos = 0;
inline constexpr std::int32_t MplsC_LDP_Send_And_Rcv_Targeted_Hellos = 1;

// ---- 7.11 the manager's commands to its children ---------------------------------------------
enum class LdpMgrCommand : std::int32_t {
    MplsC_LDP_Mgr_Operational = 0,
    MplsC_LDP_Mgr_Internal_Destroy = 1,
    MplsC_LDP_Mgr_Incoming_Packet = 2,
    MplsC_LDP_Mgr_Internal_Init = 3,
    MplsC_LDP_Mgr_Label_Request = 4,
    MplsC_LDP_Mgr_Label_Request_Switchover = 5,
    MplsC_LDP_Mgr_Label_Mapping = 6,
    MplsC_LDP_Mgr_Label_Release = 7,
    MplsC_LDP_Mgr_Start_Label_Release = 8,
    MplsC_LDP_Mgr_Ingress_Notification = 9,
};
// Interrupt codes the manager uses towards itself or the MPLS manager.
inline constexpr int MPLSC_LDP_SESSION_ESTABLISHED = -1;
inline constexpr int MPLSC_LDP_START_LSPS = -2;
// `mpls_ldp_mgr`'s own local codes.
inline constexpr int MPLSC_LOWER_LAYER_INIT_WAIT = -1;
inline constexpr int MPLSC_SELF_INIT_START = -2;
inline constexpr int MPLSC_SELF_INIT2_START = -3;
inline constexpr int MPLSC_LSP_END = -4;
inline constexpr int MPLSC_LOWER_LAYER_INIT_INTRPT_COUNT = 6;
inline constexpr int Detect_Immediately = 0;
// `mpls_discovery_mgr` and `mpls_session_mgr`.
inline constexpr int Send_Hello_Message = -1;
inline constexpr int MplsC_Keepalive_Expire = -1;
inline constexpr int MplsC_Keepalive_Send = -2;

// ---- 12.1 / 8.4 the identifiers --------------------------------------------------------------
// OPNET's LDP identifier is a node-name string plus an integer, not the RFC's 4-byte router id
// plus a 2-byte label space id; the label space id is the receiving interface index (spec 23
// item 7).
struct LdpIdentifier {
    std::string router_name;
    std::int32_t label_space_id = 0;
    std::string key() const;  // "<router_name>:<label_space_id>"
    bool operator==(const LdpIdentifier&) const = default;
    auto operator<=>(const LdpIdentifier&) const = default;
};

struct LspIdentifier {
    std::string router_name;
    std::int32_t lsp_id = 0;
    std::string lsp_name;
    process::ObjId lsp_objid = process::kInvalidObjId;
    netaddr::Ipv4Address next_hop_addr{};
    std::string key() const;  // "<router_name>:<lsp_id>", the LSP hash table's key
};

// ---- 12.4 the TLV payloads -------------------------------------------------------------------
struct TlvHelloMand {
    double hello_hold_time = 0;
    std::int32_t T = 0;
    std::int32_t R = 0;
};

struct TlvInitMand {
    std::int32_t protocol_version = 0;
    std::uint32_t keep_alive_time = 0;
    std::int32_t A = 0;
    std::int32_t D = 0;
    std::int32_t PVlim = 0;
    std::int32_t Max_PDU_Length = 0;
};

struct TlvStatus {
    std::int32_t U = 0;
    std::int32_t F = 0;
    std::int32_t Error_Bit = 0;
    // `Forward_Bit` is declared and never written by the reference model; kept for shape.
    std::int32_t Forward_Bit = 0;
    StatusCode Status_Data = StatusCode::MplsC_LDP_Success;
    std::int32_t Message_Id = 0;
    std::int32_t Message_Type = 0;
};

struct TlvErHop {
    std::int32_t L = MPLSC_Node_Specification_Strict;
    std::string hop_address;  // a node NAME: the LSP manager compares this, not the address
    netaddr::Ipv4Address hop_ip_address{};
    std::string link_name;
};

struct TlvEr {
    std::int32_t priority = 0;
    std::vector<TlvErHop> routes;
};

struct TlvFec {
    std::vector<std::string> fecs;  // a list of FEC name strings
};

// The whole payload of one PDU: the three structure fields of the format, as far as any sender
// fills them.
struct LdpPdu {
    // Mandatory Parameters, per message type.
    std::optional<TlvHelloMand> hello;
    std::optional<TlvInitMand> init;
    std::optional<TlvStatus> status;
    std::optional<TlvFec> fec;                // plain-LDP label request, CR-LDP label release
    std::optional<std::int32_t> label;        // the generic label of a mapping
    std::optional<LspIdentifier> lsp_id;      // CR-LDP label request's mandatory parameters
    // Optional Parameters.
    std::optional<TlvEr> er;
    std::optional<LspIdentifier> opt_lsp_id;
    std::optional<std::int32_t> released_label;
};

// ---- 12.1 the packet format ------------------------------------------------------------------
namespace ldp_field {
inline constexpr std::string_view version = "Version";
inline constexpr std::string_view pdu_length = "PDU Length";
inline constexpr std::string_view ldp_identifier = "LDP Identifier";
inline constexpr std::string_view u_bit = "U";
inline constexpr std::string_view message_type = "Message Type";
inline constexpr std::string_view message_length = "Message Length";
inline constexpr std::string_view message_id = "Message Id";
inline constexpr std::string_view mandatory = "Mandatory Parameters";
inline constexpr std::string_view ldp_type = "LDP Type";
inline constexpr std::string_view optional = "Optional Parameters";
inline constexpr std::string_view prev_hop = "prev_hop";
// Two carriers of our own, both pseudo fields that add nothing to the packet's size: the
// format's `Message Type` is seven bits wide while the message codes run up to 0x0404, and its
// `LDP Identifier` is a 48-bit integer while the identifier it stands for is a node name plus an
// integer. The reference model stores the full values in those fields regardless, because a
// field's declared width is a size declaration there and not a layout (spec 26 item 13); we keep
// the declared widths and carry the values that do not fit beside them.
inline constexpr std::string_view message_type_code = "Message Type Code";
inline constexpr std::string_view ldp_identifier_name = "LDP Identifier Name";
}  // namespace ldp_field

inline constexpr std::string_view kLdpPduFormat = "ldp_pdu";
// 16 + 16 + 48 + 1 + 7 + 16 + 64: the format's own fixed overhead.
inline constexpr std::uint64_t kLdpPduFixedBits = 168;
inline constexpr std::int32_t kLdpVersion = 1;

void register_formats(packet::FormatRegistry& reg);

// ---- 12.5 per-message TLV sizes --------------------------------------------------------------
struct PduSizes {
    std::uint64_t mandatory_bits = 0;
    std::uint64_t optional_bits = 0;
    std::uint64_t total_bits() const { return kLdpPduFixedBits + mandatory_bits + optional_bits; }
};
// The constant sizes the senders declare. `cr_ldp` picks between the CR-LDP and the plain-LDP
// row where both exist; `with_lsp_id` is the Notification's optional parameter, which only the
// three forwarded status codes carry.
PduSizes pdu_sizes(LdpMessageType type, bool cr_ldp, bool with_lsp_id = false);
// True for the three status codes the reference model ever puts on the wire.
bool status_code_is_forwarded(StatusCode c);

// ---- building and reading a PDU --------------------------------------------------------------
// `mpls_support_ldp_packet_create`: creates the PDU, optionally sets the LDP identifier, sets
// `Message Id`, the message type and the LDP type.
//
// `message_id` is the sender's own monotone per-run counter, which the LDP manager owns. It must
// NOT be derived from the packet id: a packet id's high bits are the partition number, so the
// field's value would depend on how the scenario was partitioned and CONTRACT.md's "same seed =>
// bit-identical results for any thread count" would not hold for a packet trace.
packet::Packet ldp_packet_create(packet::PacketIdGenerator& ids, SimTime now,
                                 const std::shared_ptr<const packet::Format>& fmt, LdpMessageType type,
                                 std::int32_t ldp_type, const LdpIdentifier* local_id,
                                 std::uint32_t message_id = 0);
// Writes the payload and sets the three declared sizes, i.e. the whole packet size.
bool ldp_pdu_set(packet::Packet& pk, const LdpPdu& pdu, LdpMessageType type, bool cr_ldp);
LdpPdu ldp_pdu_get(const packet::Packet& pk);
std::optional<LdpMessageType> ldp_message_type(const packet::Packet& pk);
std::int32_t ldp_type_get(const packet::Packet& pk);
// `mpls_support_ldp_packet_is_cr_ldp`.
bool ldp_packet_is_cr_ldp(const packet::Packet& pk);
std::optional<LdpIdentifier> ldp_identifier_get(const packet::Packet& pk);

// ---- 7.9 the active/passive role -------------------------------------------------------------
enum class SessionRole : std::uint8_t { LDP_Session_Active = 0, LDP_Session_Passive = 1 };
// The roles are decided by a plain string comparison of the two advertised router names: if the
// peer's name sorts strictly after ours we are *passive*. The sense is the opposite of the
// intuitive reading, which is why acceptance test 18 exists.
SessionRole session_role_determine(std::string_view peer_name, std::string_view my_name);

// ---- 8.4 the hello adjacency -----------------------------------------------------------------
enum class LdpSearchType : std::uint8_t {
    MplsC_LDP_Search_By_Iface = 0,
    MplsC_LDP_Search_By_Address = 1,
    MplsC_LDP_Search_By_LDP_ID = 2,
    MplsC_LDP_Search_By_Link_Name = 3,
    MplsC_LDP_Search_By_LDP_ID_String = 4,
    MplsC_LDP_Search_By_Node_And_Iface = 5,
};

struct HelloAdjacency {
    LdpIdentifier local_ldp_identifier;
    LdpIdentifier remote_ldp_identifier;
    std::vector<LspIdentifier> upstream_lsps;
    std::string session_identifier;
    std::string link_name;
    std::int32_t iface_index = kNoOutgoingInterface;
    process::Evhandle hello_timer{};
    process::Evhandle keepalive_timer{};
    process::ProHandle session_mgr_prohandle{};
    bool session_up = false;  // the session ICI the model stores; a boolean is enough here
};

// The adjacency table. One adjacency is stored under five keys, which is what lets the manager
// find it by interface, by link, by peer name, by LDP identifier and by (node, interface). The
// hyphen in the last key is deliberate so that the two key spaces cannot collide (spec 8.4).
class AdjacencyTable {
public:
    // Adds `adj` under all five keys and returns the stable index it was stored at.
    std::size_t add(HelloAdjacency adj);
    HelloAdjacency* find(LdpSearchType type, std::string_view key);
    HelloAdjacency* find_by_ldp_id(const LdpIdentifier& id);
    HelloAdjacency* find_by_iface(std::int32_t iface);
    HelloAdjacency* find_by_node_and_iface(std::string_view node, std::int32_t iface);
    HelloAdjacency* at(std::size_t index);
    std::size_t size() const { return adjacencies_.size(); }
    // Every key the table holds, in order: the acceptance test counts them.
    std::vector<std::string> keys() const;
    std::size_t key_count() const;
    std::vector<HelloAdjacency>& all() { return adjacencies_; }
    const std::vector<HelloAdjacency>& all() const { return adjacencies_; }
    static std::string node_and_iface_key(std::string_view node, std::int32_t iface);

private:
    // The string-keyed index, with a heterogeneous comparator so a lookup by `string_view` does
    // not have to materialise a std::string first. The by-interface key space is an integer map
    // of its own, because `find_by_iface` runs on essentially every LDP control event and used
    // to format the index into a fresh string before the comparison even started.
    struct AdjKey {
        LdpSearchType type = LdpSearchType::MplsC_LDP_Search_By_LDP_ID;
        std::string key;
    };
    struct AdjKeyLess {
        using is_transparent = void;
        using View = std::pair<LdpSearchType, std::string_view>;
        bool operator()(const AdjKey& a, const AdjKey& b) const {
            if (a.type != b.type) return a.type < b.type;
            return a.key < b.key;
        }
        bool operator()(const AdjKey& a, const View& b) const {
            if (a.type != b.first) return a.type < b.first;
            return std::string_view(a.key) < b.second;
        }
        bool operator()(const View& a, const AdjKey& b) const {
            if (a.first != b.type) return a.first < b.type;
            return a.second < std::string_view(b.key);
        }
    };

    std::vector<HelloAdjacency> adjacencies_;
    std::map<AdjKey, std::size_t, AdjKeyLess> index_;
    std::map<std::int32_t, std::size_t> by_iface_;
};

// The LSP table the manager keeps, keyed "<router>:<lsp_id>" (spec 7.4).
struct LspInfo {
    LspIdentifier lsp_id;
    LdpIdentifier ldp_id;
    std::int32_t request_type = MPLSC_NON_EGRESS_ROUTER_REQUEST;
    process::ProHandle lsp_mgr_prohandle{};
    double weight = 0;
    double end_time = -1.0;
    TlvEr er;
};

// ---- 8.1 the configured values and their clamps ----------------------------------------------
struct DiscoveryConfig {
    bool link_hellos = true;
    double link_hello_interval = 20.0;
    double link_hello_hold_time = 1000000.0;
    bool targeted_hellos = false;
    struct Targeted {
        std::string target_lsr_name;
        std::int32_t hello_mode = MplsC_LDP_Send_Targeted_Hellos;
    };
    std::vector<Targeted> targets;
};

struct SessionConfig {
    double keepalive_interval = -1.0;  // symbol `No Keepalive Messages`
    double hold_time = -1.0;           // symbol `None`
};

// The four clamps of spec 8.1, applied exactly as the reference model applies them: the session
// values only for an exact zero, the discovery values for anything non-positive.
void clamp_session_config(SessionConfig& c);
void clamp_discovery_config(DiscoveryConfig& c);
// min(local hold time, the hold time the hello advertised), which is what arms the timer.
double hello_hold_time_resolve(double local_hold_time, double advertised_hold_time);

}  // namespace netlab::mpls
