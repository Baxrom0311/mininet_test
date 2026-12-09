#pragma once
// Constants of the UDP socket layer and of the transport adaptation layer (TPAL), with the
// names and values the reference implementation uses. Public vocabulary only; see
// sim/docs/spec-udp-apps.md sections 4.8 and 5.1.
#include <cstdint>

namespace netlab::udp {

// ---- UDP (udp_api.h vocabulary) ---------------------------------------------------------------
// Remote-interrupt command codes the application (or TPAL) sends to the udp module. Only
// CREATE_PORT is used: sending is a stream interrupt with an installed udp_command_* ICI.
inline constexpr int UDPC_COMMAND_CREATE_PORT = 1;
inline constexpr int UDPC_COMMAND_SEND = 2;     // declared, never used
inline constexpr int UDPC_COMMAND_RECEIVE = 3;  // declared, never used

// `status` written back into the CREATE_PORT ICI.
inline constexpr int UDPC_IND_NONE = 0;
inline constexpr int UDPC_IND_SUCCESS = 1;
inline constexpr int UDPC_IND_EADDRINUSE = 2;

inline constexpr int UDPC_STRM_INDEX_UNSPEC = 0;
inline constexpr int UDPC_NET_UNSPEC = -1;
inline constexpr int UDPC_NODE_UNSPEC = -1;
inline constexpr int UDPC_PORT_UNSPEC = -1;

// (65535 - 8) * 8: the largest payload a datagram may carry, in bits.
inline constexpr std::uint64_t UDPC_MAX_PAYLOAD = 524216;
inline constexpr std::uint64_t UDPC_DGRAM_HEADER_LEN_BYTES = 8;
inline constexpr std::uint64_t UDPC_DGRAM_HEADER_LEN_BITS = 64;

// The first ephemeral port counter value of a udp module. The counter is post-incremented
// inside the "is this port free" test, so the first port handed out is 256 and the sequence
// continues 258, 260, ... (spec section 4.3 rule 2).
inline constexpr int kUdpFirstPortCounter = 255;

// Ports the SEND state special-cases when filling the IP request ICI.
inline constexpr int kPortRip = 520;
inline constexpr int kPortRipng = 521;
inline constexpr int kPortHsrp = 1985;
inline constexpr int kPortOlsr = 698;
inline constexpr int kPortDhcpv6Client = 546;

// IPv4 protocol number of UDP, and the higher-layer protocol label the udp module registers.
inline constexpr int kIpProtocolUdp = 17;

// 254.254.254.254 is the invalid IPv4 address; an IPv4 ICI field holds it as this int32.
inline constexpr std::int32_t kIpv4AddrInvalid = -16843010;
inline constexpr std::uint32_t kIpv4AddrInvalidU = 4278124286u;

// ---- TPAL (tpal.h vocabulary) -----------------------------------------------------------------
inline constexpr int TPALC_CMD_UNDEF = 0;
inline constexpr int TPALC_CMD_OPEN = 1;
inline constexpr int TPALC_CMD_CLOSE = 2;
inline constexpr int TPALC_CMD_ABORT = 3;
inline constexpr int TPALC_CMD_SERV_REG = 4;
inline constexpr int TPALC_CMD_CLOSE_CONFIRM = 5;
inline constexpr int TPALC_CMD_REMOTE_DATA_REQUEST = 6;

// Event codes are bit masks; the composite codes below are what travels as an interrupt code.
inline constexpr int TPALC_EV_MASK_REQ = 0x0001;
inline constexpr int TPALC_EV_MASK_IND = 0x0002;
inline constexpr int TPALC_EV_MASK_CONF = 0x0004;
inline constexpr int TPALC_EV_MASK_FIN_RECEIVE = 0x0008;
inline constexpr int TPALC_EV_MASK_OPEN = 0x0010;
inline constexpr int TPALC_EV_MASK_DATA = 0x0020;
inline constexpr int TPALC_EV_MASK_CLOSE = 0x0040;
inline constexpr int TPALC_EV_MASK_ABORT = 0x0080;

inline constexpr int TPALC_EV_UNKNOWN = 0x0000;
inline constexpr int TPALC_EV_SERV_REGISTER = 0x0100;
inline constexpr int TPALC_EV_NET_QUERY = 0x0200;
inline constexpr int TPALC_EV_REMOTE_DATA = 0x0400;
inline constexpr int TPALC_EV_SERVER_BUSY = 0x0800;
inline constexpr int TPALC_EV_ERROR = 0x1000;

inline constexpr int TPALC_EV_REQ_OPEN = TPALC_EV_MASK_REQ | TPALC_EV_MASK_OPEN;    // 0x11
inline constexpr int TPALC_EV_REQ_DATA = TPALC_EV_MASK_REQ | TPALC_EV_MASK_DATA;    // 0x21
inline constexpr int TPALC_EV_REQ_CLOSE = TPALC_EV_MASK_REQ | TPALC_EV_MASK_CLOSE;  // 0x41
inline constexpr int TPALC_EV_REQ_ABORT = TPALC_EV_MASK_REQ | TPALC_EV_MASK_ABORT;  // 0x81
inline constexpr int TPALC_EV_IND_OPEN = TPALC_EV_MASK_IND | TPALC_EV_MASK_OPEN;    // 0x12
inline constexpr int TPALC_EV_IND_DATA = TPALC_EV_MASK_IND | TPALC_EV_MASK_DATA;    // 0x22
inline constexpr int TPALC_EV_IND_CLOSE = TPALC_EV_MASK_IND | TPALC_EV_MASK_CLOSE;  // 0x42
inline constexpr int TPALC_EV_IND_ABORT = TPALC_EV_MASK_IND | TPALC_EV_MASK_ABORT;  // 0x82
inline constexpr int TPALC_EV_IND_FIN_RECEIVE = TPALC_EV_MASK_IND | TPALC_EV_MASK_FIN_RECEIVE;
inline constexpr int TPALC_EV_CONF_OPEN = TPALC_EV_MASK_CONF | TPALC_EV_MASK_OPEN;    // 0x14
inline constexpr int TPALC_EV_CONF_CLOSE = TPALC_EV_MASK_CONF | TPALC_EV_MASK_CLOSE;  // 0x44

constexpr bool tpal_is_ind(int ev) { return (ev & TPALC_EV_MASK_IND) != 0; }
constexpr bool tpal_is_req(int ev) { return (ev & TPALC_EV_MASK_REQ) != 0; }

// OPEN flags.
inline constexpr int TPALC_OPT_NONE = 0;
inline constexpr int TPALC_OPT_ACTIVE = 1 << 0;
inline constexpr int TPALC_OPT_PASSIVE = 1 << 1;
inline constexpr int TPALC_OPT_EXPEDITED_DATA = 1 << 2;

inline constexpr int TPALC_PORT_UNSPEC = -1;
inline constexpr int TPALC_DDP_STRM_IDX = 10;

// Server type of a service registration.
inline constexpr int TPALC_SERVER_STANDALONE = 0;
inline constexpr int TPALC_SERVER_LLM = 1;

// Symbolic remote-address strings, with the reference implementation's own spellings (an
// application compares against these constants, never against a literal). An *empty* remote
// address is not one of them: the TPAL root turns it into the random host with a log entry, the
// way the reference's `strlen (host_spec) == 0` test does.
// `TpalC_Host_Unspec` is a host in its own right: it is registered in the address map with the
// invalid IP address, and a passive open names it to say "no destination yet".
inline constexpr const char* TPALC_BROADCAST_ADDRESS = "broadcast";
inline constexpr const char* TPALC_MPLS_BROADCAST_ADDRESS = "mpls_broadcast";
inline constexpr const char* TpalC_Host_Unspec = "Unspecified TPAL Host";
inline constexpr const char* TpalC_Host_Random = "Random TPAL Host";
inline constexpr const char* TpalC_Host_Random_Local = "Random, Local TPAL Host";
inline constexpr const char* TpalC_Host_Random_Remote = "Random, Remote TPAL Host";
// `Address` attribute value that means "use the node name".
inline constexpr const char* kTpalAutoAssigned = "Auto Assigned";
// Remote TPAL address adopted by a passive session whose sender has no registered TPAL name.
inline constexpr const char* kTpalNatAddress = "NAT Address";

// TPAL ephemeral ports. The scan pre-increments the counter before testing it, so with the
// counter starting at 1024 the first port handed out is 1025 (spec section 5.2, corrected).
inline constexpr int kTpalMinAssignedPort = 1024;
inline constexpr int kTpalMaxAssignedPort = 2147483646;  // OPC_INT_INFINITY - 1

// Session flags of a tpal_intf_udp_v3 session record.
inline constexpr int TPALC_UDP_SESS_FLAG_OPEN = 1 << 0;
inline constexpr int TPALC_UDP_SESS_FLAG_ACTIVE = 1 << 1;
inline constexpr int TPALC_UDP_SESS_FLAG_BOUND = 1 << 2;

// Process-model names, used when a node model names the process of a module.
inline constexpr const char* kUdpModel = "rip_udp_v3";
inline constexpr const char* kTpalModel = "tpal_v3";
inline constexpr const char* kTpalIntfUdpModel = "tpal_intf_udp_v3";

// Process-registry `protocol` attribute values this module registers / looks for.
inline constexpr const char* kProtocolUdp = "udp";
inline constexpr const char* kProtocolTcp = "tcp";
inline constexpr const char* kProtocolIpEncap = "ip_encap";

}  // namespace netlab::udp
