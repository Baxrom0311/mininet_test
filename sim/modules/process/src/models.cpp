#include "netlab/process/models.hpp"

#include <cmath>
#include <limits>

namespace netlab::process::models {

using namespace kp;

namespace {
double attr_double(ObjId self, std::string_view name, double fallback) {
    double v = fallback;
    if (auto r = op_ima_obj_attr_get(self, name, v); !r) return fallback;
    return v;
}
std::string attr_string(ObjId self, std::string_view name, std::string fallback) {
    std::string v;
    if (auto r = op_ima_obj_attr_get(self, name, v); !r) return fallback;
    return v;
}
}  // namespace

// ---- SimpleSource -------------------------------------------------------------------------------

const FsmDef& SimpleSource::table() {
    static const FsmDef def = [] {
        FsmDef d;
        d.model = "simple_source";
        d.initial = "init";
        d.states = {
            {"init", true, "init", "", "reads attributes, loads distributions, schedules the start"},
            {"generate", false, "", "generate", "creates and sends one packet per self interrupt"},
            {"stop", false, "", "", "generation finished"},
        };
        d.transitions = {
            {"init", "generate", "default", "", "tr_init"},
            {"generate", "stop", "STOP", "", "tr_stop"},
            {"generate", "generate", "", "", "tr_generate"},
        };
        d.attributes = {
            {"Packet Interarrival Time", AttrValue{std::string("constant (1.0)")}, "seconds",
             "distribution of the time between packets", {}},
            {"Packet Size", AttrValue{std::string("constant (1024)")}, "bits", "distribution of the packet size", {}},
            {"Packet Format", AttrValue{std::string("NONE")}, "", "NONE = unformatted", {}},
            {"Start Time", AttrValue{10.0}, "secs", "Infinity disables the source", {{"Infinity", kInfiniteTime}}},
            {"Stop Time", AttrValue{std::string("Infinity")}, "secs", "Infinity = until the end of the run",
             {{"Infinity", kInfiniteTime}}},
        };
        // Our own state, in our own names and types -- the convention is in
        // sim/docs/model-authoring.md: this field describes what the class actually holds,
        // never a transliteration of the reference's declarations.
        d.state_vars = {"std::optional<rng::Distribution> interarrival_, size_",
                        "std::string format_",
                        "SimTime start_",
                        "bool stop_at_infinity_",
                        "double next_gap_",
                        "Evhandle next_",
                        "Stathandle bitssec_, pktssec_, pksize_, interarr_",
                        "std::uint64_t sent_"};
        d.temp_vars = {"Packet pk", "double size"};
        d.intrpts.begsim = true;
        d.doc = "Ideal packet source: packets of a random size at random intervals on output stream 0.";
        return d;
    }();
    return def;
}

void SimpleSource::bind(Binder& b) {
    b.exec("init", &SimpleSource::init_enter);
    b.exec("generate", &SimpleSource::generate_exit);
    b.cond("STOP", &SimpleSource::is_stop);
}

void SimpleSource::init_enter() {
    const ObjId self_id = op_id_self().value_or(kInvalidObjId);
    auto ia = op_dist_load_from_string(attr_string(self_id, "Packet Interarrival Time", "constant (1.0)"));
    auto sz = op_dist_load_from_string(attr_string(self_id, "Packet Size", "constant (1024)"));
    if (ia) interarrival_ = *ia;
    if (sz) size_ = *sz;
    format_ = attr_string(self_id, "Packet Format", "NONE");
    double start = attr_double(self_id, "Start Time", 10.0);
    const double stop = attr_double(self_id, "Stop Time", kInfiniteTime);
    // the four local statistics of the model's "Generator" group
    bitssec_ = op_stat_reg("Generator.Traffic Sent (bits/sec)", OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL).value_or(Stathandle{});
    pktssec_ =
        op_stat_reg("Generator.Traffic Sent (packets/sec)", OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL).value_or(Stathandle{});
    pksize_ = op_stat_reg("Generator.Packet Size (bits)", OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL).value_or(Stathandle{});
    interarr_ = op_stat_reg("Generator.Packet Interarrival Time (secs)", OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL)
                    .value_or(Stathandle{});
    if (stop <= start && stop != kInfiniteTime) start = kInfiniteTime;  // nothing to generate
    if (start == kInfiniteTime || !interarrival_ || !size_) return;     // disabled source
    start_ = SimTime::from_seconds(std::max(start, 0.0));
    const SimTime now = op_sim_time().value_or(SimTime{});
    if (start_ < now) start_ = now;
    next_ = op_intrpt_schedule_self(start_, kCodeStart).value_or(Evhandle{});
    if (stop != kInfiniteTime) {
        stop_at_infinity_ = false;
        stop_ = SimTime::from_seconds(std::max(stop, 0.0));
        if (stop_ < start_) stop_ = start_;
        (void)op_intrpt_schedule_self(stop_, kCodeStop);
    }
    next_gap_ = std::max(0.0, op_dist_outcome(*interarrival_).value_or(0.0));
}

bool SimpleSource::is_stop() const { return op_intrpt_code().value_or(0) == kCodeStop; }

void SimpleSource::generate_exit() {
    const int code = op_intrpt_code().value_or(0);
    if (code == kCodeStop) {
        (void)op_ev_cancel_if_pending(next_);
        return;
    }
    if (code != kCodeStart && code != kCodeGenerate) return;
    if (!stop_at_infinity_ && op_sim_time().value_or(SimTime{}) >= stop_) return;
    const double raw = op_dist_outcome(*size_).value_or(0.0);
    const double rounded = raw <= 0.0 ? 0.0 : std::ceil(raw);  // the model rounds the size up
    const std::uint64_t bits = static_cast<std::uint64_t>(rounded);
    KpResult<packet::Packet> pk = (format_.empty() || format_ == "NONE") ? op_pk_create(bits) : op_pk_create_fmt(format_);
    if (!pk) return;
    if (!(format_.empty() || format_ == "NONE")) (void)op_pk_total_size_set(*pk, bits);
    (void)op_stat_write(pktssec_, 1.0);
    (void)op_stat_write(pktssec_, 0.0);
    (void)op_stat_write(bitssec_, rounded);
    (void)op_stat_write(bitssec_, 0.0);
    (void)op_stat_write(pksize_, rounded);
    (void)op_stat_write(interarr_, next_gap_);
    ++sent_;
    (void)op_pk_send(std::move(*pk), 0);
    schedule_next();
}

void SimpleSource::schedule_next() {
    next_gap_ = std::max(0.0, op_dist_outcome(*interarrival_).value_or(0.0));
    const SimTime at = op_sim_time().value_or(SimTime{}) + SimTime::from_seconds(next_gap_);
    if (!stop_at_infinity_ && at >= stop_) return;
    next_ = op_intrpt_schedule_self(at, kCodeGenerate).value_or(Evhandle{});
}

// ---- AcbFifo ------------------------------------------------------------------------------------

const FsmDef& AcbFifo::table() {
    static const FsmDef def = [] {
        FsmDef d;
        d.model = "acb_fifo";
        d.initial = "init";
        d.states = {
            {"init", true, "init", "", "server idle; read service_rate"},
            {"arrival", true, "arrival", "", "enqueue the arriving packet at the tail of subqueue 0"},
            {"idle", false, "", "", "wait for an arrival or a service completion"},
            {"svc_start", true, "svc_start", "", "schedule the completion of the head packet"},
            {"svc_compl", true, "svc_compl", "", "forward the head packet on stream 0"},
        };
        // Nine transitions in the studied order and with the studied labels. tr_1 matters when
        // the module has no begsim interrupt: the first invocation is then the first arrival,
        // and the forced init state falls straight through into `arrival` instead of idling.
        d.transitions = {
            {"init", "arrival", "ARRIVAL", "", "tr_1"},
            {"init", "idle", "default", "", "tr_2"},
            {"arrival", "svc_start", "CAN_START", "", "tr_3"},
            {"arrival", "idle", "default", "", "tr_4"},
            {"idle", "arrival", "ARRIVAL", "", "tr_5"},
            {"idle", "svc_compl", "SVC_COMPLETION", "", "tr_6"},
            {"svc_start", "idle", "", "", "tr_7"},
            {"svc_compl", "svc_start", "QUEUE_NOT_EMPTY", "", "tr_8"},
            {"svc_compl", "idle", "default", "", "tr_9"},
        };
        d.attributes = {{"service_rate", AttrValue{9600.0}, "bits/sec", "bits completing service per second", {}}};
        // Our own state, in our own names and types -- the convention is in
        // sim/docs/model-authoring.md: this field describes what the class actually holds,
        // never a transliteration of the reference's declarations.
        d.state_vars = {"bool server_busy_",
                        "double service_rate_",
                        "ObjId own_id_"};
        d.temp_vars = {"auto pk", "const double len", "const double svc",
                       "bool insert_ok_"};
        d.intrpts.begsim = true;
        d.intrpts.endsim = false;
        d.subqueue_count = 1;
        d.doc = "Autonomous single-server FIFO queue: service time = packet size / service_rate.";
        return d;
    }();
    return def;
}

void AcbFifo::bind(Binder& b) {
    b.exec("init", &AcbFifo::init_enter);
    b.exec("arrival", &AcbFifo::arrival_enter);
    b.exec("svc_start", &AcbFifo::svc_start_enter);
    b.exec("svc_compl", &AcbFifo::svc_compl_enter);
    b.cond("ARRIVAL", &AcbFifo::arrival);
    b.cond("SVC_COMPLETION", &AcbFifo::svc_completion);
    b.cond("CAN_START", &AcbFifo::can_start);
    b.cond("QUEUE_NOT_EMPTY", &AcbFifo::queue_not_empty);
}

void AcbFifo::init_enter() {
    server_busy_ = false;
    own_id_ = op_id_self().value_or(kInvalidObjId);
    service_rate_ = attr_double(own_id_, "service_rate", 9600.0);
    if (!(service_rate_ > 0)) service_rate_ = 9600.0;
}

void AcbFifo::arrival_enter() {
    auto pk = op_pk_get(op_intrpt_strm().value_or(0));
    if (!pk) {
        insert_ok_ = false;
        return;
    }
    auto ins = op_subq_pk_insert(0, std::move(*pk), OPC_QPOS_TAIL);
    insert_ok_ = ins && *ins == OPC_QINS_OK;
    // on failure the subqueue did not take ownership: the moved-from packet was dropped
}

void AcbFifo::svc_start_enter() {
    auto head = op_subq_pk_access(0, OPC_QPOS_HEAD);
    if (!head) return;
    const double len = static_cast<double>((*head)->size_bits());
    const double svc = len / service_rate_;
    const SimTime now = op_sim_time().value_or(SimTime{});
    (void)op_intrpt_schedule_self(now + SimTime::from_seconds(svc), 0);
    server_busy_ = true;
}

void AcbFifo::svc_compl_enter() {
    auto pk = op_subq_pk_remove(0, OPC_QPOS_HEAD);
    if (pk) (void)op_pk_send_forced(std::move(*pk), 0);
    server_busy_ = false;
}

bool AcbFifo::arrival() const { return op_intrpt_type().value_or(IntrptType::Invalid) == OPC_INTRPT_STRM; }
bool AcbFifo::svc_completion() const { return op_intrpt_type().value_or(IntrptType::Invalid) == OPC_INTRPT_SELF; }
bool AcbFifo::can_start() const { return !server_busy_ && insert_ok_; }
bool AcbFifo::queue_not_empty() const { return !op_q_empty().value_or(true); }

// ---- Sink ---------------------------------------------------------------------------------------

const FsmDef& Sink::table() {
    static const FsmDef def = [] {
        FsmDef d;
        d.model = "sink";
        d.initial = "INIT";
        d.states = {
            {"INIT", true, "init", "", "register statistics"},
            {"DISCARD", false, "", "discard", "take the packet, record statistics, destroy it"},
        };
        d.transitions = {
            {"INIT", "DISCARD", "default", "", "tr_12"},
            {"DISCARD", "DISCARD", "", "", ""},
        };
        // Our own state, in our own names and types -- the convention is in
        // sim/docs/model-authoring.md: this field describes what the class actually holds,
        // never a transliteration of the reference's declarations.
        d.state_vars = {"Stathandle bits_, bitssec_, pkts_, pktssec_, delay_",
                        "Stathandle gbits_, gbitssec_, gpkts_, gpktssec_, gdelay_",
                        "std::uint64_t received_"};
        d.temp_vars = {"auto pk", "const double size", "const double delay"};
        d.intrpts.begsim = true;
        d.doc = "Terminal module: takes every arriving packet, records received traffic and end-to-end delay, then frees it.";
        return d;
    }();
    return def;
}

void Sink::bind(Binder& b) {
    b.exec("init", &Sink::init_enter);
    b.exec("discard", &Sink::discard_exit);
}

void Sink::init_enter() {
    auto reg = [](const char* name, StatScope s) { return op_stat_reg(name, OPC_STAT_INDEX_NONE, s).value_or(Stathandle{}); };
    bits_ = reg("Traffic Sink.Traffic Received (bits)", OPC_STAT_LOCAL);
    bitssec_ = reg("Traffic Sink.Traffic Received (bits/sec)", OPC_STAT_LOCAL);
    pkts_ = reg("Traffic Sink.Traffic Received (packets)", OPC_STAT_LOCAL);
    pktssec_ = reg("Traffic Sink.Traffic Received (packets/sec)", OPC_STAT_LOCAL);
    delay_ = reg("Traffic Sink.End-to-End Delay (seconds)", OPC_STAT_LOCAL);
    gbits_ = reg("Traffic Sink.Traffic Received (bits)", OPC_STAT_GLOBAL);
    gbitssec_ = reg("Traffic Sink.Traffic Received (bits/sec)", OPC_STAT_GLOBAL);
    gpkts_ = reg("Traffic Sink.Traffic Received (packets)", OPC_STAT_GLOBAL);
    gpktssec_ = reg("Traffic Sink.Traffic Received (packets/sec)", OPC_STAT_GLOBAL);
    gdelay_ = reg("Traffic Sink.End-to-End Delay (seconds)", OPC_STAT_GLOBAL);
}

void Sink::discard_exit() {
    auto strm = op_intrpt_strm();
    if (!strm) return;  // not a stream interrupt (e.g. endsim): nothing to take
    auto pk = op_pk_get(*strm);
    if (!pk) return;
    const double size = static_cast<double>(pk->size_bits());
    const double delay = (op_sim_time().value_or(SimTime{}) - pk->creation_time()).seconds();
    (void)op_stat_write(bits_, size);
    (void)op_stat_write(pkts_, 1.0);
    (void)op_stat_write(delay_, delay);
    (void)op_stat_write(bitssec_, size);
    (void)op_stat_write(bitssec_, 0.0);
    (void)op_stat_write(pktssec_, 1.0);
    (void)op_stat_write(pktssec_, 0.0);
    (void)op_stat_write(gbits_, size);
    (void)op_stat_write(gpkts_, 1.0);
    (void)op_stat_write(gdelay_, delay);
    (void)op_stat_write(gbitssec_, size);
    (void)op_stat_write(gbitssec_, 0.0);
    (void)op_stat_write(gpktssec_, 1.0);
    (void)op_stat_write(gpktssec_, 0.0);
    ++received_;
    (void)op_pk_destroy(*pk);
}

// ---- PcFifo -------------------------------------------------------------------------------------

const FsmDef& PcFifo::table() {
    static const FsmDef def = [] {
        FsmDef d;
        d.model = "pc_fifo";
        d.initial = "BRANCH";
        d.states = {
            {"BRANCH", false, "", "", "wait for an arrival or an access request"},
            {"INS_TAIL", true, "ins_tail", "", "insert the new packet at the tail of subqueue 0"},
            {"SEND_HEAD", true, "send_head", "", "forward the head packet quietly"},
        };
        d.transitions = {
            {"INS_TAIL", "BRANCH", "", "", ""},
            {"SEND_HEAD", "BRANCH", "", "", ""},
            {"BRANCH", "SEND_HEAD", "SERVICE", "", ""},
            {"BRANCH", "INS_TAIL", "ARRIVAL", "", ""},
        };
        // the real model leaves `begsim intrpt` at its (disabled) default: the first interrupt
        // is spent entering the unforced initial state, the packet stays in the input stream
        d.subqueue_count = 1;
        d.doc = "Pull-driven FIFO: a packet stays enqueued until a downstream module asks for one with an access interrupt.";
        return d;
    }();
    return def;
}

void PcFifo::bind(Binder& b) {
    b.exec("ins_tail", &PcFifo::ins_tail_enter);
    b.exec("send_head", &PcFifo::send_head_enter);
    b.cond("ARRIVAL", &PcFifo::arrival);
    b.cond("SERVICE", &PcFifo::service);
}

void PcFifo::ins_tail_enter() {
    auto pk = op_pk_get(op_intrpt_strm().value_or(0));
    if (!pk) return;
    (void)op_subq_pk_insert(0, std::move(*pk), OPC_QPOS_TAIL);
}

void PcFifo::send_head_enter() {
    if (op_subq_empty(0).value_or(true)) return;
    auto pk = op_subq_pk_remove(0, OPC_QPOS_HEAD);
    if (pk) (void)op_pk_send_quiet(std::move(*pk), 0);
}

bool PcFifo::arrival() const { return op_intrpt_type().value_or(IntrptType::Invalid) == OPC_INTRPT_STRM; }
bool PcFifo::service() const { return op_intrpt_type().value_or(IntrptType::Invalid) == OPC_INTRPT_ACCESS; }

void register_std_models(ProcessModelRegistry& reg) {
    (void)reg.add<SimpleSource>("simple_source");
    (void)reg.add<AcbFifo>("acb_fifo");
    (void)reg.add<Sink>("sink");
    (void)reg.add<PcFifo>("pc_fifo");
}

}  // namespace netlab::process::models
