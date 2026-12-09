#pragma once
// Vocabulary of the OPNET 14.5 TCP model (sim/docs/spec-tcp.md sections 2, 7, 11). The names are
// the public model vocabulary (command codes, status indications, internal event codes, header
// flag bits, attribute enumerations and the numeric constants the model computes with); the
// implementation behind them is ours.
#include <cstdint>

#include "netlab/core/time.hpp"

namespace netlab::tcp {

// ---- application -> TCP command codes (remote-interrupt code, ICI tcp_command_v3) -------------
inline constexpr int TCPC_COMMAND_OPEN_ACTIVE = 1;
inline constexpr int TCPC_COMMAND_OPEN_PASSIVE = 2;
inline constexpr int TCPC_COMMAND_SEND = 3;  // never an interrupt code: SEND is a packet on a stream > 0
inline constexpr int TCPC_COMMAND_RECEIVE = 4;
inline constexpr int TCPC_COMMAND_CLOSE = 5;
inline constexpr int TCPC_COMMAND_ABORT = 6;
inline constexpr int TCPC_COMMAND_STATUS_IND = 10;  // connection child -> manager

// ---- TCP -> application status values (tcp_status_ind.status) ---------------------------------
inline constexpr int TCPC_IND_NONE = 0;
inline constexpr int TCPC_IND_SEG_FWD = 1;
inline constexpr int TCPC_IND_ESTAB = 2;
inline constexpr int TCPC_IND_CLOSED = 3;
inline constexpr int TCPC_IND_ABORTED = 4;
inline constexpr int TCPC_IND_CONNECT_REQUEST = 5;  // forced remote-interrupt code of tcp_open_ind
inline constexpr int TCPC_IND_CONNXN_REJECT = 6;
inline constexpr int TCPC_IND_CONNXN_ACCEPT = 7;
inline constexpr int TCPC_IND_CONNECT = 8;
inline constexpr int TCPC_IND_FIN_RECEIVED = 9;

// ---- internal event codes handed from the manager to the connection child ---------------------
namespace ev {
inline constexpr int NONE = 0;
inline constexpr int OPEN_ACTIVE = 1;
inline constexpr int OPEN_PASSIVE = 2;
inline constexpr int SEND = 3;
inline constexpr int RECEIVE = 4;
inline constexpr int CLOSE = 5;
inline constexpr int ABORT = 6;
inline constexpr int SEG_ARRIVAL = 7;
inline constexpr int RCV_SYN = 8;
inline constexpr int RCV_SYN_ACK = 9;
inline constexpr int RCV_ACK_OF_SYN = 10;
inline constexpr int RCV_FIN = 11;
inline constexpr int RCV_ACK_OF_FIN = 12;
inline constexpr int RCV_FIN_ACK_OF_FIN = 13;
inline constexpr int TIMEOUT_TIME_WAIT = 17;  // self-interrupt code
inline constexpr int PASSIVE_RESET = 18;
inline constexpr int ABORT_NO_RST = 19;
inline constexpr int RCV_SYN_TAO = 20;
inline constexpr int RCV_SYN_TAO_FIN = 21;
inline constexpr int CLOSE_TAO = 22;
inline constexpr int RCV_FIN_ACK_OF_SYN = 23;
inline constexpr int SEND_CLOSE = 24;
}  // namespace ev

// ---- header flag bits -------------------------------------------------------------------------
namespace flag {
inline constexpr std::uint32_t fin = 0x01, syn = 0x02, rst = 0x04, psh = 0x08, ack = 0x10, urg = 0x20, ece = 0x40,
                               cwr = 0x80;
}

// Options the application may set on a SEND (tcp_command_v3.flags).
inline constexpr int TCPC_OPT_FIN = 0x01;
inline constexpr int TCPC_OPT_URG = 0x20;

// Which option fields of a segment are set. OPNET's packet fields carry a per-field "set" flag;
// our packet module has no such flag, so the segment carries this bitmask instead and the size
// accounting reads it (sim/docs/spec-tcp.md section 8.1).
namespace opt {
inline constexpr std::uint32_t mss = 0x01, sack_permitted = 0x02, window_scale = 0x04, timestamps = 0x08,
                               sack = 0x10;
}

// ECN status bits (TcpT_Ecn_Status).
namespace ecn {
inline constexpr std::uint32_t supported = 0x01, send_ece = 0x02, ece_rcvd = 0x04, send_cwr = 0x08, cwr_sent = 0x10,
                               cwr_rcvd = 0x20;
}

// ---- attribute enumerations -------------------------------------------------------------------
enum class OptStatus : std::uint8_t { disabled = 0, enabled = 1, passive = 2 };
enum class DelayedAckMode : std::uint8_t { clock_based = 0, segment_and_clock = 1 };
enum class Flavour : std::uint8_t { basic, tahoe, reno, new_reno };
enum class FastRecovery : std::uint8_t { none = 0, reno = 1, new_reno = 2 };
enum class SendThreshold : std::uint8_t { mss_boundary = 0, byte_boundary = 1 };
enum class BufferAdjust : std::uint8_t { none = 0, windows_based = 1, solaris_based = 2 };
enum class NagleMode : std::uint8_t { disabled = 0, enabled_rfc = 1, per_send = 2 };
enum class RetransLimitMode : std::uint8_t { attempts_based = 0, time_based = 1 };

// ---- numeric constants ------------------------------------------------------------------------
inline constexpr SimTime kTimeWait = SimTime::from_ms(10'000);  // 2MSL as the model defines it
inline constexpr std::uint32_t kMaxWindowUnscaled = 65535;
inline constexpr std::uint32_t kMaxWindowScale = 14;
inline constexpr std::uint32_t kMaxWindowScaled = 1'073'725'440u;  // 65535 << 14
inline constexpr std::uint32_t kSackBlockBytes = 8;
inline constexpr std::uint32_t kSackMaxBlocks = 4;          // 3 when timestamps are also used
inline constexpr std::uint32_t kTimestampOptionBytes = 12;  // padded on-wire size
inline constexpr std::uint32_t kKindLengthBytes = 2;        // kind/length block of a SACK option
inline constexpr std::uint32_t kMssOptionBytes = 4;
inline constexpr std::uint32_t kWindowScaleOptionBytes = 4;
inline constexpr std::uint32_t kSackPermittedOptionBytes = 4;
inline constexpr std::uint32_t kHeaderBytes = 20;
inline constexpr std::int64_t TCPC_MSS_AUTO_ASSIGNED = 2'147'483'000;
inline constexpr std::int64_t TCPC_ISS_AUTO_COMPUTE = -1;
inline constexpr std::uint32_t kDefaultMss = 1460;  // auto-assign fallback when no IP module is found
inline constexpr int kConnStatDim = 32;             // per-connection statistics exist for ids 1..31
inline constexpr int TCPC_PORT_UNSPEC = -1;
inline constexpr int TCPC_NO_AVAIL_PORT = 0;
inline constexpr int kEphemeralPortBase = 1024;
inline constexpr int kInvalidConnId = -1;
inline constexpr int kInvalidKey = -1;
inline constexpr int kBgpPort = 179;
inline constexpr double kTimerGranularityNotUsed = -1.0;

// Stream indices of the TCP module: 0 towards ip_encap, every index >= 1 is an application.
inline constexpr int TCPC_INSTRM_NETWORK = 0;
inline constexpr int TCPC_OUTSTRM_NETWORK = 0;

}  // namespace netlab::tcp
