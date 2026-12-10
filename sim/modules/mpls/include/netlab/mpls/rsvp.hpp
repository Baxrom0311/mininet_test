#pragma once
// RSVP messages, their objects and the size arithmetic (spec-mpls.md section 14).
//
// There is one packet format for every message type: unused objects are simply left
// uninitialised and excluded from the size arithmetic. There are no object headers, no
// class/C-type numbers and no object ordering rules (spec 23 item 23). The label travels in the
// flowspec (`RsvpT_Tspec::lsp_label`), not in an RFC 3209 LABEL object.
#include <cstdint>
#include <memory>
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

namespace netlab::mpls::rsvp {

// ---- 14.2 header and message types -----------------------------------------------------------
enum class MessageType : std::int32_t {
    RsvpC_Message_Type_Undef = -1,
    RsvpC_Path = 1,
    RsvpC_Resv = 2,
    RsvpC_Path_Error = 3,
    RsvpC_Resv_Error = 4,
    RsvpC_Path_Tear = 5,
    RsvpC_Resv_Tear = 6,
    RsvpC_Resv_Conf = 7,
    // An OPNET-internal marker written into the event info, never put on the wire.
    RsvpC_Set_LSP = 8,
};
std::string_view to_string(MessageType t);

// ---- 13.3 interrupt codes --------------------------------------------------------------------
enum class IntrptCode : std::int32_t {
    RsvpC_Ip_Notif = 0,
    RsvpC_Sender = 1,
    RsvpC_Reserve = 2,
    RsvpC_Resv_Release = 3,
    RsvpC_Path_Release = 4,
    RsvpC_State_Refresh = 5,
    RsvpC_Resv_State_Refresh = 6,
    RsvpC_Setup_Lsp = 7,
    RsvpC_Send_Label = 8,
    RsvpC_Lsps_exist = 9,
    RsvpC_Wait = 10,
    RsvpC_Intrpt_Invalid = 11,
    RsvpC_Reroute_LSP = 12,
    RsvpC_Setup_Bypass_Tunnel = 13,
    RsvpC_Lsp_End = 14,
    RsvpC_Mpls_Ingress_Ler_Notif = 100,
    RsvpC_Mpls_Notif = 101,
};

// ---- 14.3 reservation styles, error codes, flags ---------------------------------------------
enum class Style : std::int32_t {
    RsvpC_Style_Undef = 0,
    RsvpC_Wild_Card = 1,
    RsvpC_Fixed_Filter = 2,
    RsvpC_Shared_Explicit = 3,
};

enum class ErrorCode : std::int32_t {
    RsvpC_Err_Confirmation = 0,
    RsvpC_Err_Admis_Cntrl_Fail = 1,
    // 2 is never used.
    RsvpC_Err_No_Path_Inf = 3,
    RsvpC_Err_No_Sender = 4,
    RsvpC_Err_Confl_Resv_Style = 5,
    RsvpC_Err_LSPs_Not_Supported = 6,
    RsvpC_Err_LSP_Res_Not_Avail = 7,
    RsvpC_Err_Not_Used = -1,
};

// Session flags.
inline constexpr unsigned RSVPC_LOCAL_PROTECTION_DESIRED = 0x01;
inline constexpr unsigned RSVPC_LABEL_RECORDING_DESIRED = 0x02;
inline constexpr unsigned RSVPC_BANDWIDTH_PROTECTION_DESIRED = 0x04;
inline constexpr unsigned RSVPC_NODE_PROTECTION_DESIRED = 0x08;
// Route-hop flags.
inline constexpr unsigned RSVPC_LOCAL_PROTECTION_AVAILABLE = 0x01;
inline constexpr unsigned RSVPC_LOCAL_PROTECTION_IN_USE = 0x02;
inline constexpr unsigned RSVPC_BANDWIDTH_PROTECTION = 0x04;
inline constexpr unsigned RSVPC_NODE_PROTECTION = 0x08;
inline constexpr unsigned RSVPC_INITIALIZE_FLAGS = 0;

inline constexpr std::int32_t RSVP_ANY_SENDER_OBJID = -1;
inline constexpr double RSVP_TIMER_UNDEF = -1.0;
inline constexpr std::int32_t RSVPC_NOT_USED = -1;
inline constexpr std::int32_t STRICT_HOP = 0;
inline constexpr std::int32_t LOOSE_HOP = 1;
// `rsvp_start_lsp_switchover`'s two reasons.
inline constexpr int RSVPC_LSP_RETRY_ON_TIMER_EXPIRY = 0;
inline constexpr int RSVPC_LSP_RETRY_BEFORE_TIMER_EXPIRY = 1;

// ---- 15.6 traffic-control downcall types -----------------------------------------------------
enum class TcCall : std::int32_t {
    RsvpC_Invalid = -1,
    RsvpC_TC_Add_Flowspec = 1,
    RsvpC_TC_Mod_Flowspec = 2,
    RsvpC_TC_Del_Flowspec = 3,
    RsvpC_TC_Add_Filter = 4,
    RsvpC_TC_Del_Filter = 5,
};

// Application upcalls.
inline constexpr std::int32_t RsvpC_Appl_Path_Event = 1;
inline constexpr std::int32_t RsvpC_Appl_Resv_Error = 4;

// ---- 14.3 the objects ------------------------------------------------------------------------
struct LspIdentifier {
    std::string lsp_name;
    process::ObjId lsp_objid = process::kInvalidObjId;
};

struct Session {
    netaddr::Ipv4Address dest_address{};
    std::int32_t dest_port = 0;
    std::int32_t protocol_id = 0;
    std::optional<LspIdentifier> lsp_id;
    unsigned fast_reroute_flags = RSVPC_INITIALIZE_FLAGS;
};

// Session identity, which is what every state match is keyed on: the destination triple plus,
// for a tunnel, the LSP it belongs to. The fast-reroute flags are carried in the object but are
// not part of its identity.
inline bool same_session(const Session& a, const Session& b) {
    if (a.dest_address != b.dest_address || a.dest_port != b.dest_port || a.protocol_id != b.protocol_id) {
        return false;
    }
    if (a.lsp_id.has_value() != b.lsp_id.has_value()) return false;
    if (!a.lsp_id.has_value()) return true;
    return a.lsp_id->lsp_name == b.lsp_id->lsp_name;
}

// SENDER_TEMPLATE and FILTER_SPEC are the same object here.
struct Sender {
    netaddr::Ipv4Address sender_addr{};
    std::int32_t sender_port = 0;
    std::optional<LspIdentifier> lsp_id;
};

// SENDER_TSPEC and FLOWSPEC are the same object here, and the label rides in it.
struct Tspec {
    double bucket_rate = 0;
    double bucket_size = 0;
    double delay = 0;  // documented as not used when signalling LSPs
    std::uint32_t lsp_label = 0;
};

struct RouteHop {
    std::int32_t L = STRICT_HOP;
    std::int32_t type = 1;  // 1 = IPv4 prefix, 2 = IPv6 prefix, 32 = AS number
    netaddr::Ipv4Address hop_address{};
    std::string node_name;
    std::uint32_t incoming_label = 0;
    unsigned frr_flags = 0;
};

struct ExplicitRoute {
    std::vector<RouteHop> hops;
};
struct RecordRoute {
    std::vector<RouteHop> hops;
};

struct LabelRequest {
    std::int32_t type = 0;  // 0 = no range, 1 = ATM, 2 = Frame Relay
    std::int32_t layer_3_protocol_id = 0;
};

struct ErrorSpec {
    netaddr::Ipv4Address node_address{};
    ErrorCode error_code = ErrorCode::RsvpC_Err_Not_Used;
    bool in_place_flag = false;
};

struct SenderDescr {
    std::optional<Tspec> traff_spec;
    std::vector<Sender> senders;
    std::optional<RecordRoute> record_route;
};

// `RsvpT_Message_Fields`: the body of every RSVP message.
struct MessageFields {
    std::optional<Session> session;
    netaddr::Ipv4Address hop{};  // previous hop for Path, next hop for Resv
    double time_values = 0;      // the sender's refresh period R
    std::optional<ExplicitRoute> explicit_route;
    std::optional<LabelRequest> label_request;
    std::optional<ErrorSpec> error_spec;
    std::vector<netaddr::Ipv4Address> scope_list;
    Style style = Style::RsvpC_Style_Undef;
    netaddr::Ipv4Address nd_to_confirm{};
    bool nd_to_confirm_valid = false;
    std::vector<SenderDescr> sender_descrs;
    // The five members the reference header documents as simulation-only: they contribute
    // nothing to the packet size.
    std::optional<Tspec> in_tspec;
    process::ObjId sender_nd_objid = process::kInvalidObjId;
    process::ObjId downstream_nd_objid = process::kInvalidObjId;
    TunnelType msg_tunnel_type = TunnelType::MplsC_Lsp_Tunnel;
    std::vector<std::string> route_data;
};

// ---- 14.4 message sizes (bytes) --------------------------------------------------------------
inline constexpr std::uint64_t RSVP_MSG_HEADER_SIZE = 8;
inline constexpr std::uint64_t RSVP_MSG_PATH_SIZE = 112;
inline constexpr std::uint64_t RSVP_MSG_PATH_TEAR_SIZE = 76;
inline constexpr std::uint64_t RSVP_MSG_RESV_FIXED_PART_SIZE = 48;
inline constexpr std::uint64_t RSVP_MSG_RESV_ERR_FIXED_PART_SIZE = 52;
inline constexpr std::uint64_t RSVP_MSG_RESV_TEAR_FIXED_PART_SIZE = 40;
inline constexpr std::uint64_t RSVP_MSG_RESV_CONF_FIXED_PART_SIZE = 48;
inline constexpr std::uint64_t RSVP_MSG_OBJECT_HEADER_SIZE = 4;
inline constexpr std::uint64_t RSVP_MSG_SCOPE_ADDR_SIZE = 4;
inline constexpr std::uint64_t RSVP_MSG_RESV_CONFIRM_OBJ_SIZE = 8;
inline constexpr std::uint64_t RSVP_MSG_TSPEC_SIZE = 32;
inline constexpr std::uint64_t RSVP_MSG_SENDER_TEMPLATE_SIZE = 12;

// The arithmetic of spec 14.4. Path and PathTear return early, so the sender-descriptor
// contribution is *not* added to them: a Path message is always 112 bytes however many senders
// or explicit-route hops it carries.
std::uint64_t msg_size_bytes(MessageType type, const MessageFields& f);

// ---- the packet format -----------------------------------------------------------------------
namespace field {
inline constexpr std::string_view header = "header";
inline constexpr std::string_view fields = "fields";
}  // namespace field
inline constexpr std::string_view kRsvpFormat = "rsvp";

void register_formats(packet::FormatRegistry& reg);

// `rsvp_msg_packet_create`: the header field is set to RSVP_MSG_HEADER_SIZE * 8, the fields
// field to (packet_size - RSVP_MSG_HEADER_SIZE) * 8, and the whole packet to packet_size * 8.
packet::Packet msg_packet_create(packet::PacketIdGenerator& ids, SimTime now,
                                 const std::shared_ptr<const packet::Format>& fmt, MessageType type,
                                 const MessageFields& f);
std::optional<MessageType> message_type(const packet::Packet& pk);
// Byte length the header carries (`RsvpT_Header::message_length`).
std::uint64_t message_length(const packet::Packet& pk);
MessageFields fields_get(const packet::Packet& pk);
bool fields_set(packet::Packet& pk, MessageType type, const MessageFields& f);

// ---- 22.2 the fast-reroute session flags -----------------------------------------------------
// `rsvp_fast_reroute_flags_in_session_set`. With the node Enabled the three bits are requested
// for *every* LSP and the flags are cleared first; with `Use LSP Configuration` only the
// many-to-one scheme turns protection on and the flags are *not* cleared, so they accumulate.
void fast_reroute_flags_in_session_set(Session& session, std::int32_t node_frr_status, const PathAttrs& attrs);

}  // namespace netlab::mpls::rsvp
