#pragma once
// Vocabulary of the MPLS module: the label values, the FEC sentinels, the traffic-trunk
// defaults, the LSP weights and every enumeration of spec-mpls.md section 2.
//
// The names are the reference model's names, because a results comparison is only meaningful if
// our constants carry the same spelling and the same numbers. The values are the ones the
// specification records as VERIFIED.
#include <cstdint>
#include <string>
#include <string_view>

namespace netlab::mpls {

// ---- 2.1 label values and the shim header ----------------------------------------------------
// Labels 0..15 are reserved (RFC 3032); the label space pre-creates their ILM entries.
inline constexpr std::int32_t MPLSC_MAX_RESERVED_LABEL = 15;
// The label an egress advertises upstream so that the penultimate hop pops.
inline constexpr std::int32_t MPLSC_NULL_LABEL = 3;
// Same numeric value, used as a fast-reroute placeholder.
inline constexpr std::int32_t MPLSC_FRR_DUMMY_LABEL = 3;
// Bottom label of a 6PE stack.
inline constexpr std::int32_t MPLSC_IPV6_LABEL = 2;
inline constexpr std::int32_t MPLSC_Label_Invalid = -1;
inline constexpr std::int32_t MplsC_Label_Not_Used = -1;
inline constexpr std::int32_t MplsC_New_NHLFE = -1;
inline constexpr std::int32_t NHLFE_INDEX_NOT_SET = -1;
// Bits per label-stack entry. The whole stack is written back as one field whose size is
// MplsC_Shim_Header_Size * depth (spec 4.4).
inline constexpr std::uint32_t MplsC_Shim_Header_Size = 32;
inline constexpr std::int32_t MPLSC_VPN_LABEL_SPACE_INDEX = 0;
inline constexpr std::int32_t VPNs_LSP = -100;

// ---- 2.2 FEC "unspecified" sentinels ---------------------------------------------------------
inline constexpr std::int32_t Unspecified_Int = -1;
inline constexpr std::uint32_t Unspecified_Address = 0;
inline constexpr std::int32_t No_Match_Int = -2;
inline constexpr std::int32_t MplsC_Default_Tos = -1;
inline constexpr std::int32_t MplsC_Default_Protocol = -1;
inline constexpr std::int32_t MplsC_Default_Src_Port = -1;
inline constexpr std::int32_t MplsC_Default_Dest_Port = -1;
inline constexpr std::int32_t MplsC_Default_Remark_Value = -1;

// ---- 2.3 traffic-trunk defaults --------------------------------------------------------------
// The DSCP byte of EF (DSCP 46 shifted left by two).
inline constexpr std::int32_t MplsC_Default_Traffic_Class = 184;
inline constexpr double MplsC_Default_MBR = 32000.0;  // bit/s
inline constexpr double MplsC_Default_ABR = 32000.0;  // bit/s
inline constexpr double MplsC_Default_MBS = 32000.0;  // bits

// ---- 2.4 LSP weights -------------------------------------------------------------------------
// weight >= 0: an operational primary LSP taking that fraction of the traffic;
// -1: an operational backup; -2: the LSP has failed.
inline constexpr double Backup_LSP_Weight = -1.0;
inline constexpr double Failed_LSP_Weight = -2.0;

// ---- 2.5 enumerations ------------------------------------------------------------------------
enum class NodeType : std::uint8_t {
    MplsC_Node_Type_Ingress = 0,
    MplsC_Node_Type_Egress = 1,
    MplsC_Node_Type_Transit = 2,
};

enum class LabelOperation : std::uint8_t {
    Label_Operation_Push = 0,
    Label_Operation_Pop = 1,
    Label_Operation_Swap = 2,
};
std::string_view to_string(LabelOperation op);

enum class ObjectType : std::uint8_t { MplsC_FEC = 0, MplsC_Trunk = 1, MplsC_LSP = 2 };

enum class TcAction : std::uint8_t {
    MplsC_TC_Action_Discard = 0,
    MplsC_TC_Action_Shape = 1,
    MplsC_TC_Action_Transmit = 2,
    MplsC_TC_Action_Transmit_Remarked = 3,
};
std::string_view to_string(TcAction a);

enum class TunnelType : std::uint8_t {
    MplsC_Lsp_Tunnel = 0,
    MplsC_Bypass_Tunnel = 1,
    MplsC_VPN_Tunnel = 2,
};

enum class MemCategory : std::uint8_t {
    MplsC_Mem_Category_Traffic_Trunk = 0,
    MplsC_Mem_Category_Traffic_Profile = 1,
    MplsC_Mem_Category_Policy_Action = 2,
};

enum class BypassTunnelErrCode : std::uint8_t {
    MplsC_Not_Nhop_Nnhop = 0,
    MplsC_Not_Nnhop = 1,
    MplsC_Not_Enough_BW = 2,
    MplsC_Egress_Not_GLA = 3,
    MplsC_Bypass_Does_Not_Exist = 4,
};

// `MplsT_Lsp_Type` is a bit field, not a dense enum. The two predicates below are the model's,
// and the consequence the spec insists on is that MplsC_Lsp_Type_Static (0x0003) tests true for
// *both* static masks and MplsC_Lsp_Type_Dynamic (0x0030) for both dynamic ones.
using LspType = std::uint32_t;
inline constexpr LspType MplsC_Lsp_Type_Unspec = 0x0000;
inline constexpr LspType MplsC_Lsp_Type_Elsp = 0x0001;
inline constexpr LspType MplsC_Lsp_Type_Llsp = 0x0002;
inline constexpr LspType MplsC_Lsp_Type_Static = 0x0003;
inline constexpr LspType MplsC_Lsp_Type_Dyn_Elsp = 0x0010;
inline constexpr LspType MplsC_Lsp_Type_Dyn_Llsp = 0x0020;
inline constexpr LspType MplsC_Lsp_Type_Dynamic = 0x0030;
constexpr bool MPLS_IS_STATIC_LSP(LspType t) { return (t & 0x000Fu) != 0; }
constexpr bool MPLS_IS_DYNAMIC_LSP(LspType t) { return (t & 0x00F0u) != 0; }

// ---- 2.6 signalling protocol selector and failure codes --------------------------------------
inline constexpr std::int32_t MPLSC_LSP_SIGNALING_PROTOCOL_CR_LDP = 0;
inline constexpr std::int32_t MPLSC_LSP_SIGNALING_PROTOCOL_RSVP = 1;
inline constexpr std::int32_t MPLSC_LSP_FAILURE = 0;
inline constexpr std::int32_t MPLSC_LSP_RECOVERY = 1;
// The root process's *local* object-index markers. A different numbering from the two header
// constants above, which is why the two name spaces are kept apart (spec 2.6).
inline constexpr std::int32_t LSP_FAILURE = -1;
inline constexpr std::int32_t LSP_RECOVERY = -2;

// Node role and hop position, as `mpls_mgr` numbers them.
inline constexpr std::int32_t LER = 0;
inline constexpr std::int32_t LSR = 1;
inline constexpr std::int32_t Not_Mpls_Node = 2;
inline constexpr std::int32_t First_Node = 0;
inline constexpr std::int32_t Last_Node = 1;
inline constexpr std::int32_t Intermediate_Node = 2;

// ---- 2.7 binding types -----------------------------------------------------------------------
inline constexpr std::int32_t Bind_NHLFE_To_FEC = 0;
inline constexpr std::int32_t Bind_NHLFE_To_Label = 1;
inline constexpr std::int32_t One_Directional = 0;
inline constexpr std::int32_t Dual = 1;

// ---- 1.2 / 1.3 invocation and interrupt codes ------------------------------------------------
enum class InvokeType : std::uint8_t {
    MplsC_Invoke_Invalid = 0,
    MplsC_Invoke_Packet_Arrival = 1,
    MplsC_Invoke_Fail_Rec = 2,
};

// `mpls_mgr` towards the signalling protocols.
inline constexpr int MplsC_Ingress_Ler_Intrpt = 100;
inline constexpr int MplsC_Rsvp_TE_Intrpt = 101;
inline constexpr int MplsC_LDP_Invoke_Intrpt = 102;

// LDP's transport port, used for both the UDP discovery and the TCP session.
inline constexpr int MPLSC_LDP_PORT_NUMBER = 646;

// Discard reasons MPLS hands to IP's drop accounting. These strings are identifiers of the
// results surface, not prose, so they are spelled exactly as the reference model spells them.
inline constexpr std::string_view kDropNoNhlfe = "Dropped by MPLS (no NHLFE for FEC)";
inline constexpr std::string_view kDropNull0 = "Null0 next hop";
inline constexpr std::string_view kDropRoutingLoop = "Routing Loop";

// The interface-table index sentinels an NHLFE may carry are the ip module's own
// (`netlab::ip::kIfaceNull0`, `kIfaceLdpBind`): IP is what writes them onto a next hop, so there
// is exactly one definition of each and the forwarding path tests the value IP really writes
// (spec 3.5, 11.7).
// "hand the packet back to IP" on an NHLFE.
inline constexpr std::int32_t kNoOutgoingInterface = -1;

// `IPC_OBSERVER_INTRPT_LIMIT`: the root process treats any interrupt code below this as a
// failure/recovery notification from the IP observer (spec 3.1). Our ip module's observer codes
// are -9001..-9004.
inline constexpr int IPC_OBSERVER_INTRPT_LIMIT = -9000;

}  // namespace netlab::mpls
