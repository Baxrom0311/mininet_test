#include <algorithm>
#include <format>

#include "netlab/ip/processes.hpp"
#include "netlab/ip/stats.hpp"

namespace netlab::ip {

using namespace netlab::process;
using namespace netlab::process::kp;

const FsmDef& IpIcmp::table() {
    static const FsmDef def = [] {
        FsmDef d;
        d.model = std::string(kModelIcmp);
        d.initial = "init";
        d.states = {
            {"init", true, "", "init", "reads this node's ping demands and schedules the first request of each"},
            {"wait", false, "", "wait", "idle; classifies what woke the process"},
            {"request_gen", true, "request_gen", "", "builds and injects an echo request"},
            {"request_rcvd", true, "request_rcvd", "", "turns a request into a reply"},
            {"reply_received", true, "reply_received", "", "response-time statistics"},
            // Our addition: OPNET schedules the reply hand-over as a procedure interrupt that
            // calls a function directly; we model it as one more forced state so that the FSM
            // table stays the whole description of the process.
            {"reply_handover", true, "reply_handover", "", "hands a finished reply to IP"},
        };
        d.transitions = {
            {"init", "wait", "default", "", "tr_init"},
            {"wait", "request_gen", "ECHO_REQUEST_GEN", "", "tr_gen"},
            {"wait", "request_rcvd", "ECHO_REQUEST_RCVD", "", "tr_rcvd"},
            {"wait", "reply_received", "ECHO_REPLY_RCVD", "", "tr_reply"},
            {"wait", "reply_handover", "REPLY_HANDOVER", "", "tr_handover"},
            {"wait", "wait", "", "", "tr_idle"},
            {"request_gen", "wait", "default", "", "tr_gen_done"},
            {"request_rcvd", "wait", "default", "", "tr_rcvd_done"},
            {"reply_received", "wait", "default", "", "tr_reply_done"},
            {"reply_handover", "wait", "default", "", "tr_handover_done"},
        };
        // Our own state, in our own names and types -- the convention is in
        // sim/docs/model-authoring.md: this field describes what the class actually holds,
        // never a transliteration of the reference's declarations.
        d.state_vars = {"ModuleData* md_",
                        "std::vector<Spec> specs_",
                        "std::int32_t current_",
                        "std::optional<packet::Packet> pending_",
                        "std::deque<packet::Packet> replies_",
                        "std::optional<IcmpEcho> echo_"};
        d.doc = "ICMP: echo request generation per ping specification, echo reply, ping statistics.";
        return d;
    }();
    return def;
}

void IpIcmp::bind(Binder& b) {
    b.exec("init", &IpIcmp::init_exit);
    b.exec("wait", &IpIcmp::wait_exit);
    b.exec("request_gen", &IpIcmp::request_gen_enter);
    b.exec("request_rcvd", &IpIcmp::request_rcvd_enter);
    b.exec("reply_received", &IpIcmp::reply_received_enter);
    b.exec("reply_handover", &IpIcmp::reply_handover_enter);
    b.cond("ECHO_REQUEST_GEN", &IpIcmp::is_request_gen);
    b.cond("ECHO_REQUEST_RCVD", &IpIcmp::is_request_rcvd);
    b.cond("ECHO_REPLY_RCVD", &IpIcmp::is_reply_rcvd);
    b.cond("REPLY_HANDOVER", &IpIcmp::is_reply_handover);
}

void IpIcmp::init_exit() {
    md_ = static_cast<ModuleData*>(parmem());
    if (md_ == nullptr) return;
    const ObjId self_module = op_id_self().value_or(kInvalidObjId);
    for (const PingDemand& demand : md_->ping_demands) {
        const PingPattern* pattern = nullptr;
        for (const PingPattern& p : md_->ping_patterns) {
            if (p.name == demand.pattern) {
                pattern = &p;
                break;
            }
        }
        if (pattern == nullptr) {
            (void)op_sim_error(OPC_SIM_ERROR_WARNING,
                               std::format("{}: ping pattern \"{}\" is unknown; the demand is ignored",
                                           md_->node_name, demand.pattern),
                               "");
            continue;
        }
        Spec s;
        s.demand = demand;
        s.pattern = *pattern;
        const auto index = static_cast<std::int32_t>(specs_.size());
        if (index < kIcmpMaxDimension) {
            s.response = op_stat_reg(stat_name::ping_response_time, index, OPC_STAT_LOCAL).value_or(Stathandle{});
            s.requests = op_stat_reg(stat_name::ping_requests_sent, index, OPC_STAT_LOCAL).value_or(Stathandle{});
            s.replies = op_stat_reg(stat_name::ping_replies_received, index, OPC_STAT_LOCAL).value_or(Stathandle{});
            const std::string dest = demand.dest_node_name.empty() ? demand.dest.to_string() : demand.dest_node_name;
            (void)op_stat_annotate(s.response, std::format("{} <--> {} Ping Response Time (sec)", md_->node_name, dest));
            (void)op_stat_annotate(s.requests, std::format("{} --> {} Ping Replies Sent (packets)", md_->node_name, dest));
            (void)op_stat_annotate(s.replies,
                                   std::format("{} <-- {} Ping Replies Received (packets)", md_->node_name, dest));
        }
        specs_.push_back(std::move(s));
        (void)op_intrpt_schedule_self(SimTime::from_seconds(demand.start_time), kCodeIcmpRequest + index);
    }
    (void)self_module;
}

bool IpIcmp::is_request_gen() const {
    return op_intrpt_type().value_or(IntrptType::Invalid) == IntrptType::Self &&
           op_intrpt_code().value_or(0) >= kCodeIcmpRequest;
}

bool IpIcmp::is_reply_handover() const {
    return op_intrpt_type().value_or(IntrptType::Invalid) == IntrptType::Process &&
           op_intrpt_code().value_or(0) == kCodeIcmpReplyHandover;
}

bool IpIcmp::is_request_rcvd() const { return echo_.has_value() && echo_->type == icmp::echo_type_request; }

bool IpIcmp::is_reply_rcvd() const { return echo_.has_value() && echo_->type == icmp::echo_type_reply; }

void IpIcmp::wait_exit() {
    echo_.reset();
    current_ = -1;
    if (md_ == nullptr) return;
    if (op_intrpt_type().value_or(IntrptType::Invalid) == IntrptType::Self) {
        const int code = op_intrpt_code().value_or(0);
        if (code >= kCodeIcmpRequest) current_ = code - kCodeIcmpRequest;
        return;
    }
    auto* arg = static_cast<ChildArg*>(argmem());
    if (arg == nullptr || arg->pk == nullptr || !arg->pk->valid()) return;
    pending_ = std::move(*arg->pk);
    if (const packet::Packet* icmp_pk = pending_->payload(); icmp_pk != nullptr) {
        if (const packet::Packet* echo_pk = icmp_pk->payload(); echo_pk != nullptr) {
            echo_ = echo_get(*echo_pk);
        }
    }
    if (!echo_.has_value()) {
        // Not an echo message: nothing in this model handles it (spec 11.1).
        fwd::detach_record(*md_, *pending_, false);
        (void)op_pk_destroy(*pending_);
        pending_.reset();
    }
}

void IpIcmp::inject(packet::Packet pk) {
    packet::Packet handed = std::move(pk);
    ChildArg arg{&handed, kPortNumInvalid};
    (void)op_pro_invoke(parent(), &arg);
    if (handed.valid()) (void)op_pk_destroy(handed);
}

void IpIcmp::request_gen_enter() {
    if (md_ == nullptr || current_ < 0 || static_cast<std::size_t>(current_) >= specs_.size()) return;
    Spec& s = specs_[static_cast<std::size_t>(current_)];
    const SimTime now = op_sim_time().value_or(SimTime{});

    auto echo_pk = op_pk_create_fmt(fmt_name::icmp_echo);
    auto icmp_pk = op_pk_create_fmt(fmt_name::icmp);
    auto dgram = op_pk_create_fmt(fmt_name::dgram_v4);
    if (!echo_pk || !icmp_pk || !dgram) return;

    IcmpEcho e;
    e.type = icmp::echo_type_request;
    e.code = 0;
    e.identifier = static_cast<std::uint32_t>(current_);
    e.sequence = s.sequence++;
    e.source_module = static_cast<std::int64_t>(md_->module);
    (void)echo_set(*echo_pk, e);
    echo_pk->set_abstract_size(kIcmpEchoHeaderBits + 8ull * s.pattern.packet_size);

    IcmpMessage m;
    m.message_type = icmp::msg_echo_request;
    (void)icmp_set(*icmp_pk, m);
    icmp_pk->set_abstract_size(icmp_own_bits(icmp::msg_echo_request));
    icmp_pk->encapsulate(std::move(*echo_pk));

    Dgram d;
    d.dest = s.demand.dest;
    d.src = s.demand.src;
    d.protocol = proto::icmp;
    d.ttl = kTtlUnset;  // IP fills in 32
    d.tos = s.demand.tos;
    d.orig_len = s.pattern.packet_size + 8;
    d.frag_len = d.orig_len;
    d.options_set = s.pattern.record_route;
    d.icmp_type = icmp::msg_echo_request;
    (void)dgram_set(*dgram, d);
    dgram->set_abstract_size(dgram_own_bits(d));
    dgram->encapsulate(std::move(*icmp_pk));
    Dgram with_size = d;
    with_size.original_size = dgram->size_bits();
    (void)dgram_set(*dgram, with_size);

    if (current_ < kIcmpMaxDimension) (void)op_stat_write(s.requests, 1.0);
    ++s.sent;

    // Only the FIRST request of a specification arms the timeout timer (spec 15.3).
    if (!s.timeout_set) {
        const std::int32_t which = current_;
        const std::string node = md_->node_name;
        const double timeout = s.pattern.timeout;
        auto r = op_intrpt_schedule_call(
            now + SimTime::from_seconds(timeout), which,
            [node, timeout](void*) {
                (void)op_sim_message(std::format(
                    "{}: an echo request failed to receive a response before the timeout of {:.5f} s", node,
                    timeout));
            },
            nullptr);
        if (r) s.timeout = *r;
        s.timeout_set = true;
    }

    // Schedule the next request of this session, or the next session (spec 15.2).
    if (s.pattern.count < 0 || s.sent < static_cast<std::uint32_t>(s.pattern.count)) {
        (void)op_intrpt_schedule_self(now + SimTime::from_seconds(s.pattern.interval),
                                      kCodeIcmpRequest + current_);
    } else if (s.demand.max_repetitions < 0 || s.sessions < s.demand.max_repetitions) {
        ++s.sessions;
        s.sent = 0;
        (void)op_intrpt_schedule_self(now + SimTime::from_seconds(s.demand.inter_repetition_time),
                                      kCodeIcmpRequest + current_);
    }
    inject(std::move(*dgram));
}

void IpIcmp::request_rcvd_enter() {
    if (md_ == nullptr || !pending_.has_value()) return;
    packet::Packet pk = std::move(*pending_);
    pending_.reset();
    // The request's datagram is reused: source and destination swap, TTL becomes 32 again.
    fwd::detach_record(*md_, pk, false);
    auto maybe = dgram_get(pk);
    if (!maybe) {
        (void)op_pk_destroy(pk);
        return;
    }
    Dgram d = *maybe;
    std::swap(d.src, d.dest);
    d.connection_class = 0;
    d.frag_len = d.orig_len;
    d.frag = false;
    d.offset = 0;
    d.ttl = kDefaultTtl;
    d.icmp_type = icmp::msg_echo_reply;
    d.original_size = kIpv4HeaderBits + 8ull * d.orig_len;
    d.next_addr = netaddr::Ipv4Address::unspecified();
    d.src_hops_module = kInvalidObjId;
    (void)dgram_set(pk, d);

    if (packet::Packet* icmp_pk = pk.payload_mut(); icmp_pk != nullptr) {
        if (auto m = icmp_get(*icmp_pk)) {
            IcmpMessage reply = *m;
            reply.message_type = icmp::msg_echo_reply;
            (void)icmp_set(*icmp_pk, reply);
        }
        if (packet::Packet* echo_pk = icmp_pk->payload_mut(); echo_pk != nullptr) {
            if (auto e = echo_get(*echo_pk)) {
                IcmpEcho reply = *e;
                reply.type = icmp::echo_type_reply;
                (void)echo_set(*echo_pk, reply);
            }
        }
    }
    replies_.push_back(std::move(pk));
    // The hand-over to IP is a new event, not a nested invocation (spec 15.4). One event per
    // answered request: two requests delivered in the same instant both get their reply.
    (void)op_intrpt_schedule_process(self(), op_sim_time().value_or(SimTime{}), kCodeIcmpReplyHandover);
}

void IpIcmp::reply_handover_enter() {
    if (replies_.empty()) return;
    packet::Packet pk = std::move(replies_.front());
    replies_.pop_front();
    inject(std::move(pk));
}

void IpIcmp::reply_received_enter() {
    if (md_ == nullptr || !pending_.has_value()) return;
    packet::Packet pk = std::move(*pending_);
    pending_.reset();
    fwd::detach_record(*md_, pk, false);
    const std::int32_t index = echo_.has_value() ? static_cast<std::int32_t>(echo_->identifier) : -1;
    SimTime created{};
    if (const packet::Packet* icmp_pk = pk.payload(); icmp_pk != nullptr) {
        if (const packet::Packet* echo_pk = icmp_pk->payload(); echo_pk != nullptr) {
            created = echo_pk->creation_time();
        }
    }
    if (index < 0 || static_cast<std::size_t>(index) >= specs_.size()) {
        (void)op_pk_destroy(pk);
        return;
    }
    Spec& s = specs_[static_cast<std::size_t>(index)];
    // A reply whose source module is neither "unknown" nor this module was misdelivered.
    if (echo_.has_value() && echo_->source_module != -1 &&
        echo_->source_module != static_cast<std::int64_t>(md_->module)) {
        (void)op_sim_message(
            std::format("{}: an echo reply for another node arrived and was ignored", md_->node_name));
        (void)op_pk_destroy(pk);
        return;
    }
    const double rtt = (op_sim_time().value_or(SimTime{}) - created).seconds();
    if (rtt <= s.pattern.timeout && index < kIcmpMaxDimension) {
        (void)op_stat_write(s.replies, 1.0);
        (void)op_stat_write(s.response, rtt);
    }
    (void)op_ev_cancel_if_pending(s.timeout);
    (void)op_pk_destroy(pk);
}

}  // namespace netlab::ip
