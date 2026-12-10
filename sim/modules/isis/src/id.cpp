#include "netlab/isis/id.hpp"

#include <algorithm>

namespace netlab::isis {
namespace {

constexpr char kHex[] = "0123456789ABCDEF";

std::optional<int> hex_digit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return std::nullopt;
}

}  // namespace

std::optional<Id> Id::from_hex(std::string_view hex) {
    std::array<std::uint8_t, kIdCapacity> bytes{};
    std::size_t digits = 0;
    int high = 0;
    for (const char c : hex) {
        if (c == '.') continue;
        const auto d = hex_digit(c);
        if (!d) return std::nullopt;
        if (digits % 2 == 0) {
            high = *d;
        } else {
            const std::size_t i = digits / 2;
            if (i >= kIdCapacity) return std::nullopt;
            bytes[i] = static_cast<std::uint8_t>((high << 4) | *d);
        }
        ++digits;
    }
    if (digits % 2 != 0) return std::nullopt;
    if (digits / 2 > kIdCapacity) return std::nullopt;
    return Id{bytes.data(), digits / 2};
}

std::string Id::hex() const {
    std::string s;
    s.reserve(static_cast<std::size_t>(len_) * 2);
    for (std::size_t i = 0; i < len_; ++i) {
        s.push_back(kHex[b_[i] >> 4]);
        s.push_back(kHex[b_[i] & 0x0F]);
    }
    return s;
}

std::string Id::dotted() const {
    std::string s;
    for (std::size_t i = 0; i < len_; ++i) {
        if (i > 0 && i % 2 == 0) s.push_back('.');
        s.push_back(kHex[b_[i] >> 4]);
        s.push_back(kHex[b_[i] & 0x0F]);
    }
    return s;
}

Id Id::with_byte(std::uint8_t v) const {
    Id out = *this;
    if (out.len_ < kIdCapacity) {
        out.b_[out.len_] = v;
        out.len_ = static_cast<std::uint8_t>(out.len_ + 1);
    }
    return out;
}

int Id::compare(const Id& a, const Id& b, int len) {
    if (a.empty() || b.empty()) return kIncomparable;
    // kDefaultIdLen (-1) means "as far as the shorter id goes" -- a prefix comparison.
    std::size_t n = len < 0 ? std::min(a.len_, b.len_) : static_cast<std::size_t>(len);
    n = std::min(n, static_cast<std::size_t>(std::min(a.len_, b.len_)));
    for (std::size_t i = 0; i < n; ++i) {
        if (a.b_[i] != b.b_[i]) return a.b_[i] < b.b_[i] ? -1 : 1;
    }
    // Both ids agree over `n` bytes. The model compares the NUL-terminated hex strings with
    // strncmp, so when one string is shorter than the requested length the shorter one sorts
    // first; with len == kDefaultIdLen the requested length IS the shorter one, so they are
    // equal (spec 3.1).
    if (len < 0) return 0;
    const std::size_t want = static_cast<std::size_t>(len);
    if (a.len_ >= want && b.len_ >= want) return 0;
    if (a.len_ == b.len_) return 0;
    return a.len_ < b.len_ ? -1 : 1;
}

int Id::compare_with_length(const Id& a, const Id& b) {
    // 255 whenever EITHER id is nil, both included, which is correction 24.4's reading of the
    // model's null guard. It is only a sentinel for callers that test `== 0`; the ORDER that
    // sorted containers and `std::lower_bound` need is `Id::operator<`, which is total.
    if (a.empty() || b.empty()) return kIncomparable;
    if (a.len_ != b.len_) return a.len_ < b.len_ ? -1 : 1;
    for (std::size_t i = 0; i < a.len_; ++i) {
        if (a.b_[i] != b.b_[i]) return a.b_[i] < b.b_[i] ? -1 : 1;
    }
    return 0;
}

bool area_lists_compare(const std::vector<Id>& a, const std::vector<Id>& b) {
    for (const Id& x : a) {
        for (const Id& y : b) {
            // `isis_id_area_lists_compare` compares with the DEFAULT length sentinel, so this is
            // a PREFIX test: two area ids of different lengths match when the shorter is a
            // prefix of the longer (49 and 49.0001 are the same area here). The exact-length
            // comparison would refuse a level-1 adjacency the model forms, and would give the
            // two routers separate level-1 databases (spec 3.4).
            if (Id::compare(x, y, kDefaultIdLen) == 0) return true;
        }
    }
    return false;
}

std::expected<ParsedNet, NetError> net_parse(std::string_view net, std::size_t sys_id_len) {
    const std::size_t sys_id_str_len = 2 * sys_id_len;
    if (sys_id_str_len < 2 || sys_id_str_len > kSystemIdStrMaxLen) {
        return std::unexpected(NetError::InvalidSysIdLen);
    }
    // Strip every '.', refuse anything that is neither a dot nor a hex digit.
    std::string s;
    s.reserve(net.size());
    for (const char c : net) {
        if (c == '.') continue;
        if (!hex_digit(c)) return std::unexpected(NetError::BadNet);
        s.push_back(static_cast<char>(c >= 'a' && c <= 'f' ? c - 'a' + 'A' : c));
    }
    std::size_t n = s.size();
    if (n == 0 || n < sys_id_str_len + 4) return std::unexpected(NetError::BadNet);
    // The N-selector must be exactly "00".
    if (s[n - 2] != '0' || s[n - 1] != '0') return std::unexpected(NetError::BadNet);
    n -= 2;
    const std::string_view sys_hex{s.data() + (n - sys_id_str_len), sys_id_str_len};
    n -= sys_id_str_len;
    if (n > kAreaIdStrMaxLen) return std::unexpected(NetError::BadNet);
    // `isis_id_set` left-pads an odd-length id string with a '0' before storing it, and the NET
    // parser hands it whatever is left of the string with no parity check of its own, so
    // `4.0001.0000.0000.0001.00` is a NET the model accepts with area id `040001`. `Id::from_hex`
    // stays strict -- it is the general hex parser -- and the padding is done here, which is the
    // only path the model pads (spec 3.2).
    std::string area_padded;
    area_padded.reserve(n + 1);
    if (n % 2 != 0) area_padded.push_back('0');
    area_padded.append(s.data(), n);
    ParsedNet out;
    const auto area = Id::from_hex(area_padded);
    const auto system = Id::from_hex(sys_hex);
    if (!area || !system) return std::unexpected(NetError::BadNet);
    out.area = *area;
    out.system = *system;
    return out;
}

std::string_view to_string(NetError e) {
    switch (e) {
        case NetError::None: return "ok";
        case NetError::InvalidSysIdLen: return "invalid system id length";
        case NetError::BadNet: return "malformed network entity title";
    }
    return "?";
}

std::string_view to_string(Level l) {
    switch (l) {
        case Level::None: return "none";
        case Level::L1: return "Level-1";
        case Level::L2: return "Level-2";
        case Level::L1L2: return "Level-1-2";
    }
    return "?";
}

std::string_view to_string(IntfState s) {
    switch (s) {
        case IntfState::Down: return "Down";
        case IntfState::Up: return "Up";
        case IntfState::P2P: return "Point-to-Point";
        case IntfState::Waiting: return "Waiting";
        case IntfState::CalcDis: return "Calc DIS";
        case IntfState::Dis: return "DIS";
        case IntfState::DisOther: return "DIS-Other";
        case IntfState::Loopback: return "Loopback";
    }
    return "?";
}

std::string_view to_string(NbrState s) {
    switch (s) {
        case NbrState::Down: return "Down";
        case NbrState::Initializing: return "Initializing";
        case NbrState::Up: return "Up";
    }
    return "?";
}

std::string_view to_string(RteType t) {
    switch (t) {
        case RteType::L1Internal: return "L1 internal";
        case RteType::L2Internal: return "L2 internal";
        case RteType::External: return "external";
    }
    return "?";
}

std::string_view to_string(PduType t) {
    switch (t) {
        case PduType::Invalid: return "invalid";
        case PduType::L1LanIih: return "L1 LAN IIH";
        case PduType::L2LanIih: return "L2 LAN IIH";
        case PduType::P2PIsh: return "P2P ISH";
        case PduType::P2PIih: return "P2P IIH";
        case PduType::L1Lsp: return "L1 LSP";
        case PduType::L2Lsp: return "L2 LSP";
        case PduType::L1Csnp: return "L1 CSNP";
        case PduType::L2Csnp: return "L2 CSNP";
        case PduType::L1Psnp: return "L1 PSNP";
        case PduType::L2Psnp: return "L2 PSNP";
        case PduType::Max: return "max";
    }
    return "?";
}

std::string_view to_string(Trace t) {
    switch (t) {
        case Trace::Isis: return "isis";
        case Trace::IntfFsm: return "isis_intf_fsm";
        case Trace::Level1: return "isis_level_1";
        case Trace::Level2: return "isis_level_2";
        case Trace::LsDatabase: return "isis_ls_database";
        case Trace::LsDatabaseDetail: return "isis_ls_database_detail";
        case Trace::Message: return "isis_message";
        case Trace::MessageDetail: return "isis_message_detail";
        case Trace::NbrFsm: return "isis_nbr_fsm";
        case Trace::ProgFlow: return "isis_prog_flow";
        case Trace::RteCalc: return "isis_rte_calc";
        case Trace::RteTable: return "isis_rte_table";
        case Trace::Start: return "isis_start";
        case Trace::System: return "isis_system";
        case Trace::Te: return "isis_te";
        case Trace::TeGraph: return "isis_te_graph";
        case Trace::Timers: return "isis_timers";
        case Trace::MtMessage: return "isis_mt_message";
        case Trace::PduCsnp: return "isis_pdu_csnp";
        case Trace::PduPsnp: return "isis_pdu_psnp";
        case Trace::PduIih: return "isis_pdu_iih";
        case Trace::PduLsp: return "isis_pdu_lsp";
        case Trace::Summary: return "isis_summary";
        case Trace::GraphDebug: return "isis_graph_debug";
        case Trace::Djk: return "isis_djk";
        case Trace::PerPrefixDistance: return "per_prefix_distance";
    }
    return "?";
}

}  // namespace netlab::isis
