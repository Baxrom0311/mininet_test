#pragma once
// Vocabulary of the application layer (OPNET Modeler 14.5 parity, clean-room): the `gna`
// application packet, the application types, the service ports, the command and event codes
// and the segmentation/reassembly buffer.
//
// Behaviour specified in sim/docs/spec-udp-apps.md sections 6, 16 and 17.
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "netlab/core/time.hpp"
#include "netlab/packet/format.hpp"
#include "netlab/packet/packet.hpp"
#include "netlab/process/types.hpp"

namespace netlab::apps {

using netlab::process::Evhandle;
using netlab::process::kInvalidObjId;
using netlab::process::ObjId;
using netlab::process::ProHandle;
using netlab::process::Stathandle;

// `GnaT_Application_Type` (spec 6.1). The numbers are the ones the model library uses: they
// travel in the `service type` field of every application packet.
enum class AppType : std::int32_t {
    Custom = 0,
    Database = 1,
    EmailSend = 2,
    EmailRecv = 3,
    FtpGet = 4,
    FtpPut = 5,
    Http = 6,
    Print = 7,
    RemoteLogin = 8,
    Video = 9,
    Voice = 10,
    Ace = 11,
};
std::string_view to_string(AppType t);

// The application *definition* kinds of an Application Config row (spec 12.1). An
// AppType is the type of one request; a definition of kind Email produces EmailSend and
// EmailRecv requests, a definition of kind Ftp produces FtpGet and FtpPut.
enum class AppKind : std::uint8_t { Custom, Database, Email, Ftp, Http, Print, RemoteLogin, Video, Voice };
// Every application type, in enumeration order (a deterministic iteration order).
inline constexpr AppKind kAllAppKinds[] = {AppKind::Custom,      AppKind::Database, AppKind::Email,
                                           AppKind::Ftp,         AppKind::Http,     AppKind::Print,
                                           AppKind::RemoteLogin, AppKind::Video,    AppKind::Voice};
std::string_view to_string(AppKind k);
std::optional<AppKind> app_kind_from(std::string_view s);
AppType default_app_type(AppKind k);

// `command` field values (spec 6.1). They are TPAL command numbers reused inside the packet.
inline constexpr std::int32_t kCmdNone = 0;
inline constexpr std::int32_t kCmdClose = 2;
inline constexpr std::int32_t kCmdCloseConfirm = 5;
inline constexpr std::int32_t kCmdSetup = 201;
inline constexpr std::int32_t kCmdConnect = 202;

// `type_of_request` field values (database).
inline constexpr std::int32_t kReqEntry = -2;
inline constexpr std::int32_t kReqQuery = -3;
inline constexpr std::int32_t kReqUnspec = -4;

// Well-known service ports (spec 6.3).
inline constexpr std::int32_t kPortFtp = 20;
inline constexpr std::int32_t kPortRemoteLogin = 23;
inline constexpr std::int32_t kPortEmail = 25;
inline constexpr std::int32_t kPortHttp = 80;
inline constexpr std::int32_t kPortBase = 100;  // GNAC_PORT_BASE, video conferencing
inline constexpr std::int32_t kPortVideo = 100;
inline constexpr std::int32_t kPortDatabase = 101;
inline constexpr std::int32_t kPortPrint = 102;
inline constexpr std::int32_t kPortCustom = 103;
inline constexpr std::int32_t kPortVoice = 104;
inline constexpr std::int32_t kPortVoiceMcast = 105;
inline constexpr std::int32_t kPortCustomTransport = 450;  // custom application `Transport Port` default
std::int32_t service_port(AppKind k);

// The `gna` field that carries a medium's called-party parameters: the real format has one
// structure field per medium (`voice attributes` / `video attributes`), so ours has one string
// field per medium (spec 6.1).
const char* media_attr_field(AppType t);

// `Application: Transport Protocol Specification` (spec 7.3): the per-application-type
// attribute name and the protocol the `Default` row stands for. Shared by the server manager,
// which reads them through the KP layer at run time, and by `load_configuration`, which reads
// them from the Network before the run.
const char* transport_attr_name(AppKind k);
const char* default_transport(AppKind k);
// Splits a transport specification such as "tcp+udp" (the custom application's `Default` row
// and `TCP + FC`) into its protocols; never empty ("tcp" when the text has none).
std::vector<std::string> split_transport_spec(std::string_view spec);

// Interrupt codes between a client child process and its manager (spec 6.3).
inline constexpr int kIndSessClosed = 1;
inline constexpr int kReqSessAbort = 2;
inline constexpr int kIndSessAborted = 3;
inline constexpr int kTransCompInd = 4;
inline constexpr int kModelRequestTime = 5;
inline constexpr int kIndSessOpenFailed = 6;

// Fixed sizes and counters (spec 17).
inline constexpr std::uint64_t kSegmentSizeDefault = 64000;  // bits, `Application: Segment Size`
inline constexpr std::uint64_t kCloseConfirmBits = 64;       // CLOSE_CONFIRM packet
inline constexpr std::uint64_t kCloseBytes = 1;              // explicit CLOSE packet (8 bits)
inline constexpr double kFtpGetRequestBytes = 512;
inline constexpr double kFtpPutResponseBytes = 512;
inline constexpr double kEmailRequestBytes = 16;
inline constexpr double kEmailResponseBytes = 16;
inline constexpr double kDbFixedBytes = 512;
inline constexpr double kPrinterAckBytes = 512;
inline constexpr double kConnectBytes = 64;         // voice/video CONNECT, through app_pkt_create
inline constexpr std::uint64_t kVideoSetupBits = 64;  // video SETUP, size set directly
inline constexpr int kProfileEndOffset = 100000000;
inline constexpr std::int64_t kMaxSessionId = 1073741823;
inline constexpr int kLowerLayerInitCount = 6;
inline constexpr double kServerSpeedDefault = 1000000;  // bytes/sec
inline constexpr double kServerOverheadDefault = 1e-6;  // sec/request
inline constexpr double kSelectionWeightDefault = 10;

// Special distribution outcomes that stand for a symbol (spec 8, 12.2).
inline constexpr double kEndOfLastApplication = -100;   // profile `Duration`
inline constexpr double kEndOfLastTask = -1000;         // application `Duration`

// Per-application-type dimension limits of the dimensioned client statistics (spec 9).
inline constexpr int kStatDimFtp = 100;
inline constexpr int kStatDimOther = 32;
int stat_dim_limit(AppKind k);

// ---- the `gna` packet format ------------------------------------------------------------------
//
// Every field of the real format is 0 bits wide: the header is modelling data and the simulated
// size is always written with op_pk_total_size_set. Our format registry requires at least one
// bit per integer field, so the fields below are declared 1 bit wide and every creator sets the
// total size explicitly (gna_pk_create does); `gna_own_bits` is what a packet would measure if
// a caller ever forgot, and the tests check that no creator relies on it.
inline constexpr std::string_view kFmtGna = "gna";
inline constexpr std::string_view kFmtPhasePacket = "gna_sup_phase_packet";
inline constexpr std::string_view kFmtHttpSessInfo = "gna_http_sess_info";

// Registers every packet and ICI format the application layer uses. Idempotent per registry.
void register_formats(packet::FormatRegistry& reg);

// ---- helpers ---------------------------------------------------------------------------------

// Bytes -> bits with OPNET's rounding: ceil to whole bytes, times 8, at least 8 bits (spec 6.1).
std::uint64_t app_bits_from_bytes(double bytes);

// `app_pkt_create` (spec 6.1): a `gna` packet of `bytes` bytes carrying the response contract.
// `req_ici` semantics (resetting the request ICI `flags` to 0) belong to the caller.
struct GnaRequest {
    AppType type = AppType::Custom;
    double bytes = 1;              // request size in bytes
    double response_bytes = 0;     // size of each response, in bytes
    std::int32_t command = kCmdNone;
    bool echo_required = false;
    std::int32_t response_count = 0;
    std::string app_name;
    std::vector<double> list_of_sizes;  // per-response sizes in bytes
    std::int32_t type_of_request = kReqUnspec;
    double response_delay = -1;         // custom application; negative = use the server CPU
    std::string http_object_name;
    std::int32_t http_command = -1;
    std::string dest_server_name;
    // The `voice attributes` / `video attributes` field, picked by `type` (see media.hpp).
    std::string attributes;
};

// Creates the packet through the KP layer (op_pk_create_fmt + op_pk_nfd_set + total size).
process::KpResult<packet::Packet> gna_pk_create(const GnaRequest& r);

// Reads the modelling header of a `gna` packet.
struct GnaHeader {
    AppType type = AppType::Custom;
    std::int32_t command = kCmdNone;
    std::int32_t response_count = 0;
    double response_bits = 0;
    bool echo_required = false;
    std::string app_name;
    std::vector<double> list_of_sizes;  // bytes
    std::int32_t type_of_request = kReqUnspec;
    double response_delay = -1;
    std::string http_object_name;
    std::int32_t http_command = -1;
    std::string dest_server_name;
    std::string attributes;
    std::uint64_t bits = 0;  // total size
};
process::KpResult<GnaHeader> gna_header(const packet::Packet& pk);

// A comma separated list of byte sizes, the encoding of the `list of sizes` field.
std::string sizes_to_string(const std::vector<double>& v);
std::vector<double> sizes_from_string(std::string_view s);

// ---- segmentation / reassembly ---------------------------------------------------------------
//
// Spec 6.2: a packet larger than the node's `Application: Segment Size` (in bits) is cut into
// segments of exactly that many bits (the last one smaller); the receiver reassembles and only
// processes the complete packet. The real models use the kernel's op_sar_* buffers, which our
// process module does not implement yet, so the application layer carries its own equivalent.
// Every segment is a copy of the original packet resized to the segment size, so the modelling
// header (and the request stamp time the server and the clients measure response times against)
// travels with each one, exactly as it does in the real model.
class SegmentBuffer {
public:
    // Splits `pk` into segments of `segment_bits`; a single-element vector when it fits.
    // The last segment carries `last` = true.
    struct Segment {
        packet::Packet pk;
        bool last = false;
    };
    static process::KpResult<std::vector<Segment>> split(const packet::Packet& pk, std::uint64_t segment_bits);

    // Reassembly: feed every arriving packet; returns the complete packet when the last segment
    // of a message arrived (a packet that was never segmented is complete at once).
    // `key` separates concurrent messages (we use the session id).
    std::optional<packet::Packet> insert(std::int64_t key, packet::Packet pk, std::uint64_t segment_bits);
    void clear(std::int64_t key);
    std::size_t pending() const { return rsm_.size(); }

private:
    struct Entry {
        std::uint64_t bits = 0;
        packet::Packet first;
    };
    std::vector<std::pair<std::int64_t, Entry>> rsm_;  // ordered by insertion; small
};

}  // namespace netlab::apps
