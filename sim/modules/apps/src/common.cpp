#include "netlab/apps/common.hpp"

#include <algorithm>
#include <cmath>
#include <charconv>

#include "netlab/apps/tpal.hpp"
#include "netlab/process/kp.hpp"

namespace netlab::apps {
namespace kp = netlab::process::kp;
using netlab::process::KpError;
using netlab::process::KpResult;
using netlab::process::kp_fail;

std::string_view to_string(AppType t) {
    switch (t) {
        case AppType::Custom: return "Custom";
        case AppType::Database: return "Database";
        case AppType::EmailSend: return "Email Send";
        case AppType::EmailRecv: return "Email Receive";
        case AppType::FtpGet: return "Ftp Get";
        case AppType::FtpPut: return "Ftp Put";
        case AppType::Http: return "Http";
        case AppType::Print: return "Print";
        case AppType::RemoteLogin: return "Remote Login";
        case AppType::Video: return "Video Conferencing";
        case AppType::Voice: return "Voice";
        case AppType::Ace: return "Ace";
    }
    return "?";
}

std::string_view to_string(AppKind k) {
    switch (k) {
        case AppKind::Custom: return "Custom";
        case AppKind::Database: return "Database";
        case AppKind::Email: return "Email";
        case AppKind::Ftp: return "Ftp";
        case AppKind::Http: return "Http";
        case AppKind::Print: return "Print";
        case AppKind::RemoteLogin: return "Remote Login";
        case AppKind::Video: return "Video Conferencing";
        case AppKind::Voice: return "Voice";
    }
    return "?";
}

std::optional<AppKind> app_kind_from(std::string_view s) {
    if (s == "Custom") return AppKind::Custom;
    if (s == "Database") return AppKind::Database;
    if (s == "Email") return AppKind::Email;
    if (s == "Ftp" || s == "FTP") return AppKind::Ftp;
    if (s == "Http" || s == "HTTP") return AppKind::Http;
    if (s == "Print") return AppKind::Print;
    if (s == "Remote Login") return AppKind::RemoteLogin;
    if (s == "Video Conferencing" || s == "Video") return AppKind::Video;
    if (s == "Voice") return AppKind::Voice;
    return std::nullopt;
}

AppType default_app_type(AppKind k) {
    switch (k) {
        case AppKind::Custom: return AppType::Custom;
        case AppKind::Database: return AppType::Database;
        case AppKind::Email: return AppType::EmailSend;
        case AppKind::Ftp: return AppType::FtpGet;
        case AppKind::Http: return AppType::Http;
        case AppKind::Print: return AppType::Print;
        case AppKind::RemoteLogin: return AppType::RemoteLogin;
        case AppKind::Video: return AppType::Video;
        case AppKind::Voice: return AppType::Voice;
    }
    return AppType::Custom;
}

const char* media_attr_field(AppType t) {
    return t == AppType::Video ? "video attributes" : "voice attributes";
}

std::int32_t service_port(AppKind k) {
    switch (k) {
        case AppKind::Ftp: return kPortFtp;
        case AppKind::RemoteLogin: return kPortRemoteLogin;
        case AppKind::Email: return kPortEmail;
        case AppKind::Http: return kPortHttp;
        case AppKind::Video: return kPortVideo;
        case AppKind::Database: return kPortDatabase;
        case AppKind::Print: return kPortPrint;
        case AppKind::Custom: return kPortCustom;
        case AppKind::Voice: return kPortVoice;
    }
    return 0;
}

const char* transport_attr_name(AppKind k) {
    switch (k) {
        case AppKind::Custom: return "Custom Application Transport";
        case AppKind::Database: return "Database Transport";
        case AppKind::Email: return "Email Transport";
        case AppKind::Ftp: return "Ftp Transport";
        case AppKind::Http: return "Http Transport";
        case AppKind::Print: return "Print Transport";
        case AppKind::RemoteLogin: return "Remote Login Transport";
        case AppKind::Video: return "Video Conferencing Transport";
        case AppKind::Voice: return "Voice Transport";
    }
    return "Custom Application Transport";
}

const char* default_transport(AppKind k) {
    // The `Default` row is TCP for everything but Voice and Video Conferencing (spec 7.3).
    return (k == AppKind::Voice || k == AppKind::Video) ? "udp" : "tcp";
}

std::vector<std::string> split_transport_spec(std::string_view spec) {
    std::vector<std::string> protocols;
    for (std::size_t b = 0, e = 0; e <= spec.size(); ++e)
        if (e == spec.size() || spec[e] == '+') {
            if (e > b) protocols.emplace_back(spec.substr(b, e - b));
            b = e + 1;
        }
    if (protocols.empty()) protocols.emplace_back("tcp");
    return protocols;
}

int stat_dim_limit(AppKind k) { return k == AppKind::Ftp ? kStatDimFtp : kStatDimOther; }

// ---- formats ----------------------------------------------------------------------------------

void register_formats(packet::FormatRegistry& reg) {
    using packet::FieldDef;
    if (!reg.find(kFmtGna)) {
        // Field names are the model's; every field of the real format is 0 bits wide and the
        // simulated size is always set explicitly, so the widths below are storage widths only.
        (void)reg.add({std::string(kFmtGna),
                       {FieldDef::int_("service type", 32), FieldDef::int_("command", 32),
                        FieldDef::int_("response count", 32), FieldDef::real("response size"),
                        FieldDef::int_("echo required", 32), FieldDef::string("app name"),
                        FieldDef::string("list of sizes"), FieldDef::int_("type_of_request", 32),
                        FieldDef::real("response delay"), FieldDef::string("http obj name"),
                        FieldDef::int_("http command", 32), FieldDef::string("dest server name"),
                        // The real format carries the called party's parameters in two
                        // separate structure fields, one per medium; ours carry the same data
                        // as a string (spec 21 item 12).
                        FieldDef::string("voice attributes"), FieldDef::string("video attributes"),
                        FieldDef::uint_("seg total bits", 64),
                        FieldDef::int_("seg index", 32),
                        // The sequence number and timestamp the real voice model carries in the
                        // RTP header; we have no RTP module yet (see media.hpp).
                        FieldDef::int_("rtp sequence", 32), FieldDef::real("rtp timestamp")}});
    }
    if (!reg.find(kFmtPhasePacket)) {
        // Custom application phase traffic (spec 11); all fields are modelling data.
        (void)reg.add({std::string(kFmtPhasePacket),
                       {FieldDef::int_("task index", 32), FieldDef::int_("phase index", 32),
                        FieldDef::int_("request index", 32), FieldDef::int_("packet index", 32),
                        FieldDef::int_("end marker", 32), FieldDef::int_("is response", 32),
                        FieldDef::int_("packets per response", 32), FieldDef::real("response packet bytes"),
                        FieldDef::real("request processing time"), FieldDef::real("interpacket time"),
                        FieldDef::int_("request packets", 32), FieldDef::string("phase name")}});
    }
    if (!reg.find(kFmtHttpSessInfo)) {
        (void)reg.add({std::string(kFmtHttpSessInfo),
                       {FieldDef::int_("server_index", 32), FieldDef::int_("session_key", 32),
                        FieldDef::int_("http_command", 32), FieldDef::int_("pkt_id", 32)}});
    }
    tpal::register_formats(reg);
}

// ---- helpers ----------------------------------------------------------------------------------

std::uint64_t app_bits_from_bytes(double bytes) {
    const double b = std::ceil(bytes) * 8.0;
    if (!(b > 8.0)) return 8;
    return static_cast<std::uint64_t>(b);
}

std::string sizes_to_string(const std::vector<double>& v) {
    std::string s;
    for (std::size_t i = 0; i < v.size(); ++i) {
        if (i) s += ',';
        char buf[32];
        const auto r = std::to_chars(buf, buf + sizeof buf, v[i]);
        s.append(buf, static_cast<std::size_t>(r.ptr - buf));
    }
    return s;
}

std::vector<double> sizes_from_string(std::string_view s) {
    std::vector<double> out;
    while (!s.empty()) {
        const auto comma = s.find(',');
        std::string_view tok = comma == std::string_view::npos ? s : s.substr(0, comma);
        double v = 0;
        if (std::from_chars(tok.data(), tok.data() + tok.size(), v).ec == std::errc{}) out.push_back(v);
        if (comma == std::string_view::npos) break;
        s.remove_prefix(comma + 1);
    }
    return out;
}

KpResult<packet::Packet> gna_pk_create(const GnaRequest& r) {
    auto pk = kp::op_pk_create_fmt(kFmtGna);
    if (!pk) return kp_fail(pk.error());
    const std::uint64_t bits = app_bits_from_bytes(r.bytes);
    if (auto s = kp::op_pk_total_size_set(*pk, bits); !s) return kp_fail(s.error());
    const double resp_bits = static_cast<double>(app_bits_from_bytes(r.response_bytes));
    if (auto s = kp::op_pk_nfd_set_int32(*pk, "service type", static_cast<std::int32_t>(r.type)); !s)
        return kp_fail(s.error());
    if (auto s = kp::op_pk_nfd_set_int32(*pk, "command", r.command); !s) return kp_fail(s.error());
    if (auto s = kp::op_pk_nfd_set_int32(*pk, "response count", r.response_count); !s) return kp_fail(s.error());
    if (auto s = kp::op_pk_nfd_set_dbl(*pk, "response size", resp_bits); !s) return kp_fail(s.error());
    if (auto s = kp::op_pk_nfd_set_int32(*pk, "echo required", r.echo_required ? 1 : 0); !s)
        return kp_fail(s.error());
    if (auto s = kp::op_pk_nfd_set_int32(*pk, "type_of_request", r.type_of_request); !s) return kp_fail(s.error());
    if (auto s = kp::op_pk_nfd_set_dbl(*pk, "response delay", r.response_delay); !s) return kp_fail(s.error());
    if (auto s = kp::op_pk_nfd_set_int32(*pk, "http command", r.http_command); !s) return kp_fail(s.error());
    if (!r.app_name.empty())
        if (auto s = kp::op_pk_nfd_set(*pk, "app name", packet::Value{r.app_name}); !s) return kp_fail(s.error());
    if (!r.list_of_sizes.empty())
        if (auto s = kp::op_pk_nfd_set(*pk, "list of sizes", packet::Value{sizes_to_string(r.list_of_sizes)}); !s)
            return kp_fail(s.error());
    if (!r.http_object_name.empty())
        if (auto s = kp::op_pk_nfd_set(*pk, "http obj name", packet::Value{r.http_object_name}); !s)
            return kp_fail(s.error());
    if (!r.dest_server_name.empty())
        if (auto s = kp::op_pk_nfd_set(*pk, "dest server name", packet::Value{r.dest_server_name}); !s)
            return kp_fail(s.error());
    if (!r.attributes.empty())
        if (auto s = kp::op_pk_nfd_set(*pk, media_attr_field(r.type), packet::Value{r.attributes}); !s)
            return kp_fail(s.error());
    if (auto s = kp::op_pk_stamp(*pk); !s) return kp_fail(s.error());
    return pk;
}

KpResult<GnaHeader> gna_header(const packet::Packet& pk) {
    if (!pk.valid()) return kp_fail(KpError::InvalidArgument);
    auto fmt = kp::op_pk_format(pk);
    if (!fmt || *fmt != kFmtGna) return kp_fail(KpError::InvalidFormat);
    GnaHeader h;
    auto gi = [&](std::string_view f, std::int32_t& out) -> bool {
        auto v = kp::op_pk_nfd_get_int32(pk, f);
        if (!v) return false;
        out = *v;
        return true;
    };
    std::int32_t type = 0;
    if (!gi("service type", type)) return kp_fail(KpError::InvalidFormat);
    h.type = static_cast<AppType>(type);
    (void)gi("command", h.command);
    (void)gi("response count", h.response_count);
    (void)gi("type_of_request", h.type_of_request);
    (void)gi("http command", h.http_command);
    std::int32_t echo = 0;
    (void)gi("echo required", echo);
    h.echo_required = echo != 0;
    if (auto v = kp::op_pk_nfd_get_dbl(pk, "response size")) h.response_bits = *v;
    if (auto v = kp::op_pk_nfd_get_dbl(pk, "response delay")) h.response_delay = *v;
    auto gs = [&](std::string_view f, std::string& out) {
        if (auto v = kp::op_pk_nfd_get(pk, f); v && std::holds_alternative<std::string>(*v))
            out = std::get<std::string>(*v);
    };
    gs("app name", h.app_name);
    gs("http obj name", h.http_object_name);
    gs("dest server name", h.dest_server_name);
    gs(media_attr_field(h.type), h.attributes);
    std::string sizes;
    gs("list of sizes", sizes);
    h.list_of_sizes = sizes_from_string(sizes);
    auto bits = kp::op_pk_total_size_get(pk);
    h.bits = bits ? *bits : 0;
    return h;
}

// ---- segmentation -----------------------------------------------------------------------------

KpResult<std::vector<SegmentBuffer::Segment>> SegmentBuffer::split(const packet::Packet& pk,
                                                                   std::uint64_t segment_bits) {
    auto total = kp::op_pk_total_size_get(pk);
    if (!total) return kp_fail(total.error());
    std::vector<Segment> out;
    if (segment_bits == 0 || *total <= segment_bits) {
        auto c = kp::op_pk_copy(pk);
        if (!c) return kp_fail(c.error());
        out.push_back({std::move(*c), true});
        return out;
    }
    std::uint64_t left = *total;
    std::int32_t index = 0;
    while (left > 0) {
        const std::uint64_t take = std::min(left, segment_bits);
        auto c = kp::op_pk_copy(pk);
        if (!c) return kp_fail(c.error());
        if (auto s = kp::op_pk_total_size_set(*c, take); !s) return kp_fail(s.error());
        if (auto s = kp::op_pk_nfd_set(*c, "seg total bits", packet::Value{*total}); !s) return kp_fail(s.error());
        if (auto s = kp::op_pk_nfd_set_int32(*c, "seg index", index); !s) return kp_fail(s.error());
        left -= take;
        out.push_back({std::move(*c), left == 0});
        ++index;
    }
    return out;
}

std::optional<packet::Packet> SegmentBuffer::insert(std::int64_t key, packet::Packet pk, std::uint64_t segment_bits) {
    std::uint64_t total = 0;
    if (auto v = kp::op_pk_nfd_get(pk, "seg total bits"); v && std::holds_alternative<std::uint64_t>(*v))
        total = std::get<std::uint64_t>(*v);
    if (total == 0) return pk;  // never segmented
    auto it = std::find_if(rsm_.begin(), rsm_.end(), [key](const auto& e) { return e.first == key; });
    if (it == rsm_.end()) {
        rsm_.push_back({key, Entry{0, pk}});
        it = rsm_.end() - 1;
    }
    auto size = kp::op_pk_total_size_get(pk);
    it->second.bits += size ? *size : segment_bits;
    if (it->second.bits < total) return std::nullopt;
    packet::Packet complete = std::move(it->second.first);
    rsm_.erase(it);
    (void)kp::op_pk_total_size_set(complete, total);
    (void)kp::op_pk_nfd_set(complete, "seg total bits", packet::Value{std::uint64_t{0}});
    return complete;
}

void SegmentBuffer::clear(std::int64_t key) {
    rsm_.erase(std::remove_if(rsm_.begin(), rsm_.end(), [key](const auto& e) { return e.first == key; }), rsm_.end());
}

}  // namespace netlab::apps
