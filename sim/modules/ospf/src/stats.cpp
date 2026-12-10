#include "netlab/ospf/stats.hpp"

#include <format>

namespace netlab::ospf {

using namespace netlab::process;
using namespace netlab::process::kp;

namespace {

// `op_stat_reg` + `op_stat_annotate`: the dimensioned registration of spec 14.2 / 14.4.
Stathandle reg(std::string_view name, int index, StatScope scope, std::string_view annotation) {
    auto h = op_stat_reg(name, index, scope);
    if (!h) return Stathandle{};
    if (!annotation.empty()) (void)op_stat_annotate(*h, annotation);
    return *h;
}

}  // namespace

std::string process_stat_rename(std::string_view base, std::int32_t tag) {
    constexpr std::string_view prefix = "OSPF Process.";
    std::string_view body = base;
    if (body.starts_with(prefix)) body.remove_prefix(prefix.size());
    return std::format("{} [Process ({})]", body, tag);
}

std::string process_stat_annotation(std::int32_t tag) { return std::format("[Process ({})]", tag); }

std::string area_stat_annotation(std::size_t area_index) { return std::format("Area ID ({})", area_index); }

void write_rate(const Stathandle& h, double value) {
    if (!op_stat_valid(h)) return;
    (void)op_stat_write(h, value);
    (void)op_stat_write(h, 0.0);
}

void register_process_stats(ProcessStats& out, std::int32_t tag, int index) {
    if (out.registered) return;
    out.registered = true;
    // The first two are registered plainly and renamed; everything else is annotated (14.2).
    out.traffic_sent_bits = reg(stat_name::proc_traffic_sent_bits, index, OPC_STAT_LOCAL,
                                process_stat_rename(stat_name::proc_traffic_sent_bits, tag));
    out.traffic_sent_pkts = reg(stat_name::proc_traffic_sent_pkts, index, OPC_STAT_LOCAL,
                                process_stat_rename(stat_name::proc_traffic_sent_pkts, tag));
    const std::string ann = process_stat_annotation(tag);
    out.hello_bits = reg(stat_name::proc_hello_bits, index, OPC_STAT_LOCAL, ann);
    out.hello_pkts = reg(stat_name::proc_hello_pkts, index, OPC_STAT_LOCAL, ann);
    out.dd_bits = reg(stat_name::proc_dd_bits, index, OPC_STAT_LOCAL, ann);
    out.dd_pkts = reg(stat_name::proc_dd_pkts, index, OPC_STAT_LOCAL, ann);
    out.lsr_bits = reg(stat_name::proc_lsr_bits, index, OPC_STAT_LOCAL, ann);
    out.lsr_pkts = reg(stat_name::proc_lsr_pkts, index, OPC_STAT_LOCAL, ann);
    out.lsu_mcast_bits = reg(stat_name::proc_lsu_mcast_bits, index, OPC_STAT_LOCAL, ann);
    out.lsu_mcast_pkts = reg(stat_name::proc_lsu_mcast_pkts, index, OPC_STAT_LOCAL, ann);
    out.lsu_ucast_bits = reg(stat_name::proc_lsu_ucast_bits, index, OPC_STAT_LOCAL, ann);
    out.lsu_ucast_pkts = reg(stat_name::proc_lsu_ucast_pkts, index, OPC_STAT_LOCAL, ann);
    out.lsack_mcast_bits = reg(stat_name::proc_lsack_mcast_bits, index, OPC_STAT_LOCAL, ann);
    out.lsack_mcast_pkts = reg(stat_name::proc_lsack_mcast_pkts, index, OPC_STAT_LOCAL, ann);
    out.lsack_ucast_bits = reg(stat_name::proc_lsack_ucast_bits, index, OPC_STAT_LOCAL, ann);
    out.lsack_ucast_pkts = reg(stat_name::proc_lsack_ucast_pkts, index, OPC_STAT_LOCAL, ann);
}

void register_global_stats(GlobalStats& out) {
    if (out.registered) return;
    out.registered = true;
    out.traffic_sent = reg(stat_name::traffic_sent, OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL, "");
    out.traffic_received = reg(stat_name::traffic_received, OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL, "");
    out.total_sent_bits = reg(stat_name::total_sent_bits, OPC_STAT_INDEX_NONE, OPC_STAT_GLOBAL, "");
    out.total_sent_pkts = reg(stat_name::total_sent_pkts, OPC_STAT_INDEX_NONE, OPC_STAT_GLOBAL, "");
    out.hello_bits = reg(stat_name::adv_hello_bits, OPC_STAT_INDEX_NONE, OPC_STAT_GLOBAL, "");
    out.hello_pkts = reg(stat_name::adv_hello_pkts, OPC_STAT_INDEX_NONE, OPC_STAT_GLOBAL, "");
    out.dd_bits = reg(stat_name::adv_dd_bits, OPC_STAT_INDEX_NONE, OPC_STAT_GLOBAL, "");
    out.dd_pkts = reg(stat_name::adv_dd_pkts, OPC_STAT_INDEX_NONE, OPC_STAT_GLOBAL, "");
    out.lsr_bits = reg(stat_name::adv_lsr_bits, OPC_STAT_INDEX_NONE, OPC_STAT_GLOBAL, "");
    out.lsr_pkts = reg(stat_name::adv_lsr_pkts, OPC_STAT_INDEX_NONE, OPC_STAT_GLOBAL, "");
    out.lsu_mcast_bits = reg(stat_name::adv_lsu_mcast_bits, OPC_STAT_INDEX_NONE, OPC_STAT_GLOBAL, "");
    out.lsu_mcast_pkts = reg(stat_name::adv_lsu_mcast_pkts, OPC_STAT_INDEX_NONE, OPC_STAT_GLOBAL, "");
    out.lsu_ucast_bits = reg(stat_name::adv_lsu_ucast_bits, OPC_STAT_INDEX_NONE, OPC_STAT_GLOBAL, "");
    out.lsu_ucast_pkts = reg(stat_name::adv_lsu_ucast_pkts, OPC_STAT_INDEX_NONE, OPC_STAT_GLOBAL, "");
    out.lsack_mcast_bits = reg(stat_name::adv_lsack_mcast_bits, OPC_STAT_INDEX_NONE, OPC_STAT_GLOBAL, "");
    out.lsack_mcast_pkts = reg(stat_name::adv_lsack_mcast_pkts, OPC_STAT_INDEX_NONE, OPC_STAT_GLOBAL, "");
    out.lsack_ucast_bits = reg(stat_name::adv_lsack_ucast_bits, OPC_STAT_INDEX_NONE, OPC_STAT_GLOBAL, "");
    out.lsack_ucast_pkts = reg(stat_name::adv_lsack_ucast_pkts, OPC_STAT_INDEX_NONE, OPC_STAT_GLOBAL, "");
    out.rxmt_bits = reg(stat_name::adv_rxmt_bits, OPC_STAT_INDEX_NONE, OPC_STAT_GLOBAL, "");
    out.rxmt_pkts = reg(stat_name::adv_rxmt_pkts, OPC_STAT_INDEX_NONE, OPC_STAT_GLOBAL, "");
    for (std::size_t i = 0; i < kMaxAreaStat; ++i) {
        const int index = static_cast<int>(i);
        const std::string ann = area_stat_annotation(i);
        out.lsa_origination[i] = reg(stat_name::lsa_origination_rate, index, OPC_STAT_GLOBAL, ann);
        out.lsa_installation[i] = reg(stat_name::lsa_installation_rate, index, OPC_STAT_GLOBAL, ann);
        out.lsa_ack[i] = reg(stat_name::lsa_ack_rate, index, OPC_STAT_GLOBAL, ann);
        out.lsa_rxmt[i] = reg(stat_name::lsa_rxmt_rate, index, OPC_STAT_GLOBAL, ann);
    }
}

void account_sent(ProcessStats& ps, GlobalStats& gs, SentKind kind, std::uint64_t bits, bool rxmt) {
    // Spec 6.14: the traffic statistics are written only after time 0.
    const SimTime now = op_sim_time().value_or(SimTime{});
    if (now <= SimTime{}) return;
    const auto b = static_cast<double>(bits);
    write_rate(ps.traffic_sent_bits, b);
    write_rate(ps.traffic_sent_pkts, 1.0);
    write_rate(gs.traffic_sent, b);
    write_rate(gs.total_sent_bits, b);
    write_rate(gs.total_sent_pkts, 1.0);
    if (rxmt) {
        // Spec 14.3: the only write site of the Retransmission series is the resend of the
        // stored Database Description / LS Request copy, and that resend does NOT also count
        // towards its own message type's series.
        write_rate(gs.rxmt_bits, b);
        write_rate(gs.rxmt_pkts, 1.0);
        return;
    }
    switch (kind) {
        case SentKind::Hello:
            write_rate(ps.hello_bits, b);
            write_rate(ps.hello_pkts, 1.0);
            write_rate(gs.hello_bits, b);
            write_rate(gs.hello_pkts, 1.0);
            break;
        case SentKind::DbaseDesc:
            write_rate(ps.dd_bits, b);
            write_rate(ps.dd_pkts, 1.0);
            write_rate(gs.dd_bits, b);
            write_rate(gs.dd_pkts, 1.0);
            break;
        case SentKind::LsRequest:
            write_rate(ps.lsr_bits, b);
            write_rate(ps.lsr_pkts, 1.0);
            write_rate(gs.lsr_bits, b);
            write_rate(gs.lsr_pkts, 1.0);
            break;
        case SentKind::LsUpdateUnicast:
            write_rate(ps.lsu_ucast_bits, b);
            write_rate(ps.lsu_ucast_pkts, 1.0);
            write_rate(gs.lsu_ucast_bits, b);
            write_rate(gs.lsu_ucast_pkts, 1.0);
            break;
        case SentKind::LsUpdateMulticast:
            write_rate(ps.lsu_mcast_bits, b);
            write_rate(ps.lsu_mcast_pkts, 1.0);
            write_rate(gs.lsu_mcast_bits, b);
            write_rate(gs.lsu_mcast_pkts, 1.0);
            break;
        case SentKind::LsAckUnicast:
            write_rate(ps.lsack_ucast_bits, b);
            write_rate(ps.lsack_ucast_pkts, 1.0);
            write_rate(gs.lsack_ucast_bits, b);
            write_rate(gs.lsack_ucast_pkts, 1.0);
            break;
        case SentKind::LsAckMulticast:
            write_rate(ps.lsack_mcast_bits, b);
            write_rate(ps.lsack_mcast_pkts, 1.0);
            write_rate(gs.lsack_mcast_bits, b);
            write_rate(gs.lsack_mcast_pkts, 1.0);
            break;
    }
}

void account_received(GlobalStats& gs, std::uint64_t bits) {
    const SimTime now = op_sim_time().value_or(SimTime{});
    if (now <= SimTime{}) return;
    write_rate(gs.traffic_received, static_cast<double>(bits));
}

void account_retransmission(GlobalStats& gs, std::uint64_t bits) {
    const SimTime now = op_sim_time().value_or(SimTime{});
    if (now <= SimTime{}) return;
    write_rate(gs.rxmt_bits, static_cast<double>(bits));
    write_rate(gs.rxmt_pkts, 1.0);
}

}  // namespace netlab::ospf
