#include "netlab/apps/traf_gen.hpp"

#include <cmath>

#include "netlab/process/kp.hpp"

namespace netlab::apps {
namespace kp = netlab::process::kp;
using process::AttrDef;
using process::AttrValue;
using process::FsmDef;
using process::IntrptType;
using process::StateDef;
using process::TransitionDef;

// ---- simple_source ----------------------------------------------------------------------------

const FsmDef& simple_source_table() {
    static const FsmDef def = [] {
        FsmDef d;
        d.model = "simple_source";
        d.initial = "init";
        // `init` is unforced: the model leaves it on the START self interrupt it scheduled for
        // the start time (a forced `init` would generate the first packet at t = 0).
        d.states = {StateDef{"init", false, "init", "", "read the attributes"},
                    StateDef{"generate", false, "generate", "", "schedule the next packet"},
                    StateDef{"stop", false, "stop", "", "generation is over"}};
        d.transitions = {TransitionDef{"init", "generate", "START", "generate_packet", "tr_start"},
                         TransitionDef{"init", "stop", "DISABLED", "", "tr_disabled"},
                         TransitionDef{"generate", "generate", "PACKET_GENERATE", "generate_packet", "tr_gen"},
                         TransitionDef{"generate", "stop", "STOP", "", "tr_stop"}};
        d.attributes = {
            AttrDef{"Packet Interarrival Time", AttrValue{std::string("constant (1.0)")}, "secs", "", {}},
            AttrDef{"Packet Size", AttrValue{std::string("constant (1024)")}, "bits", "", {}},
            AttrDef{"Packet Format", AttrValue{std::string("NONE")}, "", "", {}},
            AttrDef{"Start Time", AttrValue{10.0}, "secs", "", {{"Infinity", SimpleSource::kInfinity}}},
            AttrDef{"Stop Time", AttrValue{SimpleSource::kInfinity}, "secs", "",
                    {{"Infinity", SimpleSource::kInfinity}}},
        };
        d.intrpts.begsim = true;
        d.doc = "constant-format packet generator (spec 15.1)";
        return d;
    }();
    return def;
}

void SimpleSource::bind(process::Binder& b) {
    b.exec("init", &SimpleSource::init_enter);
    b.exec("generate", &SimpleSource::generate_enter);
    b.exec("stop", &SimpleSource::stop_enter);
    b.exec("generate_packet", &SimpleSource::generate_packet);
    b.cond("START", &SimpleSource::is_start);
    b.cond("DISABLED", &SimpleSource::is_disabled);
    b.cond("PACKET_GENERATE", &SimpleSource::is_generate);
    b.cond("STOP", &SimpleSource::is_stop);
}

bool SimpleSource::is_start() const {
    return kp::op_intrpt_type().value_or(IntrptType::Invalid) == IntrptType::Self &&
           kp::op_intrpt_code().value_or(-1) == kCodeStart;
}
bool SimpleSource::is_generate() const {
    return kp::op_intrpt_type().value_or(IntrptType::Invalid) == IntrptType::Self &&
           kp::op_intrpt_code().value_or(-1) == kCodeGenerate;
}
bool SimpleSource::is_stop() const {
    return kp::op_intrpt_type().value_or(IntrptType::Invalid) == IntrptType::Self &&
           kp::op_intrpt_code().value_or(-1) == kCodeStop;
}
bool SimpleSource::is_disabled() const { return is_stop(); }

void SimpleSource::init_enter() {
    const ObjId me = kp::op_id_self().value_or(kInvalidObjId);
    interarrival_ = DistAttr::load(kp::op_ima_obj_attr_get_str(me, "Packet Interarrival Time")
                                       .value_or("constant (1.0)"));
    size_ = DistAttr::load(kp::op_ima_obj_attr_get_str(me, "Packet Size").value_or("constant (1024)"));
    format_ = kp::op_ima_obj_attr_get_str(me, "Packet Format").value_or("NONE");
    start_ = kp::op_ima_obj_attr_get_dbl(me, "Start Time").value_or(10.0);
    stop_ = kp::op_ima_obj_attr_get_dbl(me, "Stop Time").value_or(kInfinity);
    bits_sec_ = kp::op_stat_reg("Generator.Traffic Sent (bits/sec)", process::kStatIndexNone,
                                process::StatScope::Local)
                    .value_or(Stathandle{});
    pkts_sec_ = kp::op_stat_reg("Generator.Traffic Sent (packets/sec)", process::kStatIndexNone,
                                process::StatScope::Local)
                    .value_or(Stathandle{});
    size_stat_ =
        kp::op_stat_reg("Generator.Packet Size (bits)", process::kStatIndexNone, process::StatScope::Local)
            .value_or(Stathandle{});
    interarrival_stat_ = kp::op_stat_reg("Generator.Packet Interarrival Time (secs)", process::kStatIndexNone,
                                         process::StatScope::Local)
                             .value_or(Stathandle{});
    const SimTime now = kp::op_sim_time().value_or(SimTime{});
    if (start_ == kInfinity) {
        // disabled: a self interrupt at the current time moves us to `stop`
        (void)kp::op_intrpt_schedule_self(now, kCodeStop);
        return;
    }
    if (stop_ != kInfinity && stop_ <= start_) {
        (void)kp::op_sim_error(process::SimErrorKind::Warning, "simple_source: stop time is not after the start time",
                               "");
        (void)kp::op_intrpt_schedule_self(now, kCodeStop);
        return;
    }
    (void)kp::op_intrpt_schedule_self(SimTime::from_seconds(start_), kCodeStart);
    if (stop_ != kInfinity) (void)kp::op_intrpt_schedule_self(SimTime::from_seconds(stop_), kCodeStop);
    // The real model draws the first interarrival here, at the end of the enabled branch of
    // `init`, and `ss_packet_generate` - the transition executive - writes whatever
    // `next_intarr_time` holds. The first `Generator.Packet Interarrival Time (secs)` sample is
    // therefore that first drawn value, and the model consumes one draw more than there are
    // packets (spec 15.1, acceptance test 30).
    double ia = interarrival_.present() ? interarrival_.outcome().value_or(0) : 0;
    if (ia < 0) ia = 0;
    last_interarrival_ = ia;
}

void SimpleSource::generate_enter() {
    double ia = interarrival_.present() ? interarrival_.outcome().value_or(0) : 0;
    if (ia < 0) ia = 0;  // negative outcomes are clamped
    last_interarrival_ = ia;
    const SimTime at = kp::op_sim_time().value_or(SimTime{}) + SimTime::from_seconds(ia);
    if (stop_ != kInfinity && at.seconds() > stop_) return;
    if (auto h = kp::op_intrpt_schedule_self(at, kCodeGenerate)) next_ = *h;
}

void SimpleSource::generate_packet() {
    const double raw = size_.present() ? size_.outcome().value_or(0) : 0;
    const std::uint64_t bits = raw > 0 ? static_cast<std::uint64_t>(std::ceil(raw)) : 0;
    std::optional<packet::Packet> pk;
    if (format_.empty() || format_ == "NONE") {
        if (auto p = kp::op_pk_create(bits)) pk = std::move(*p);
    } else if (auto formatted = kp::op_pk_create_fmt(format_)) {
        (void)kp::op_pk_total_size_set(*formatted, bits);
        pk = std::move(*formatted);
    } else {
        (void)kp::op_sim_error(process::SimErrorKind::Warning, "simple_source: unknown packet format", format_);
        if (auto plain = kp::op_pk_create(bits)) pk = std::move(*plain);
    }
    if (!pk) return;
    (void)kp::op_stat_write(pkts_sec_, 1.0);
    (void)kp::op_stat_write(pkts_sec_, 0.0);
    (void)kp::op_stat_write(bits_sec_, static_cast<double>(bits));
    (void)kp::op_stat_write(bits_sec_, 0.0);
    (void)kp::op_stat_write(size_stat_, static_cast<double>(bits));
    (void)kp::op_stat_write(interarrival_stat_, last_interarrival_);
    (void)kp::op_pk_send(std::move(*pk), 0);
}

void SimpleSource::stop_enter() { (void)kp::op_ev_cancel_if_pending(next_); }

// ---- bursty_source ----------------------------------------------------------------------------

const FsmDef& bursty_source_table() {
    static const FsmDef def = [] {
        FsmDef d;
        d.model = "bursty_source";
        d.initial = "init";
        d.states = {StateDef{"init", false, "init", "", "read the attributes"},
                    StateDef{"off", false, "off", "", "the OFF period"},
                    StateDef{"on", false, "on", "", "the ON period: generate packets"}};
        d.transitions = {TransitionDef{"init", "off", "START", "", "tr_start"},
                         TransitionDef{"off", "on", "INACTIVE_TO_ACTIVE", "", "tr_on"},
                         TransitionDef{"on", "on", "REMAIN_ACTIVE", "", "tr_remain"},
                         TransitionDef{"on", "off", "ACTIVE_TO_INACTIVE", "", "tr_off"}};
        d.attributes = {
            AttrDef{"Start Time", AttrValue{std::string("constant (5.0)")}, "secs", "",
                    {{"Never", BurstySource::kNever}}},
            AttrDef{"ON State Time", AttrValue{std::string("exponential (10.0)")}, "secs", "", {}},
            AttrDef{"OFF State Time", AttrValue{std::string("exponential (90.0)")}, "secs", "", {}},
            AttrDef{"Interarrival Time", AttrValue{std::string("exponential (1.0)")}, "secs", "", {}},
            AttrDef{"Packet Size", AttrValue{std::string("exponential (1024)")}, "bytes", "", {}},
            AttrDef{"Segmentation Size", AttrValue{-1.0}, "bytes", "", {{"No Segmentation", -1.0}}},
            AttrDef{"Stop Time", AttrValue{BurstySource::kNever}, "secs", "", {{"Never", BurstySource::kNever}}},
        };
        d.intrpts.begsim = true;
        d.doc = "ON/OFF packet generator (spec 15.2)";
        return d;
    }();
    return def;
}

void BurstySource::bind(process::Binder& b) {
    b.exec("init", &BurstySource::init_enter);
    b.exec("off", &BurstySource::off_enter);
    b.exec("on", &BurstySource::on_enter);
    b.cond("START", &BurstySource::is_start);
    b.cond("INACTIVE_TO_ACTIVE", &BurstySource::is_off_to_on);
    b.cond("REMAIN_ACTIVE", &BurstySource::is_on_to_on);
    b.cond("ACTIVE_TO_INACTIVE", &BurstySource::is_on_to_off);
}

// Every transition of this model is driven by one of our own self interrupts. The interrupt
// type has to be part of the condition: a stream interrupt carries code 0, which is kCodeStart,
// so a packet arriving on an input stream would otherwise restart the ON/OFF cycle.
bool BurstySource::is_self(int code) {
    return kp::op_intrpt_type().value_or(IntrptType::Invalid) == IntrptType::Self &&
           kp::op_intrpt_code().value_or(-1) == code;
}
bool BurstySource::is_start() const { return is_self(kCodeStart); }
bool BurstySource::is_off_to_on() const { return is_self(kCodeOffToOn); }
bool BurstySource::is_on_to_on() const { return is_self(kCodeOnToOn); }
bool BurstySource::is_on_to_off() const { return is_self(kCodeOnToOff); }

void BurstySource::init_enter() {
    const ObjId me = kp::op_id_self().value_or(kInvalidObjId);
    const DistAttr start = DistAttr::load(kp::op_ima_obj_attr_get_str(me, "Start Time").value_or("constant (5.0)"));
    on_time_ = DistAttr::load(kp::op_ima_obj_attr_get_str(me, "ON State Time").value_or("exponential (10.0)"));
    off_time_ = DistAttr::load(kp::op_ima_obj_attr_get_str(me, "OFF State Time").value_or("exponential (90.0)"));
    interarrival_ =
        DistAttr::load(kp::op_ima_obj_attr_get_str(me, "Interarrival Time").value_or("exponential (1.0)"));
    size_ = DistAttr::load(kp::op_ima_obj_attr_get_str(me, "Packet Size").value_or("exponential (1024)"));
    segmentation_ = kp::op_ima_obj_attr_get_dbl(me, "Segmentation Size").value_or(-1.0);
    stop_ = kp::op_ima_obj_attr_get_dbl(me, "Stop Time").value_or(kNever);
    auto reg = [](const char* name, process::StatScope scope) {
        return kp::op_stat_reg(name, process::kStatIndexNone, scope).value_or(Stathandle{});
    };
    status_ = reg("Traffic Source.Packet Generation Status", process::StatScope::Local);
    bits_ = reg("Traffic Source.Traffic Sent (bits)", process::StatScope::Local);
    bits_sec_ = reg("Traffic Source.Traffic Sent (bits/sec)", process::StatScope::Local);
    pkts_ = reg("Traffic Source.Traffic Sent (packets)", process::StatScope::Local);
    pkts_sec_ = reg("Traffic Source.Traffic Sent (packets/sec)", process::StatScope::Local);
    gbits_ = reg("Traffic Source.Traffic Sent (bits)", process::StatScope::Global);
    gbits_sec_ = reg("Traffic Source.Traffic Sent (bits/sec)", process::StatScope::Global);
    gpkts_ = reg("Traffic Source.Traffic Sent (packets)", process::StatScope::Global);
    gpkts_sec_ = reg("Traffic Source.Traffic Sent (packets/sec)", process::StatScope::Global);

    // The start time is drawn once from its distribution (spec 15.2).
    const double at = start.present() ? start.outcome().value_or(kNever) : kNever;
    if (at < 0) return;  // `Never`
    (void)kp::op_intrpt_schedule_self(kp::op_sim_time().value_or(SimTime{}) + SimTime::from_seconds(at), kCodeStart);
}

void BurstySource::off_enter() {
    const SimTime now = kp::op_sim_time().value_or(SimTime{});
    const double off = off_time_.present() ? off_time_.outcome().value_or(0) : 0;
    const SimTime at = now + SimTime::from_seconds(off);
    if (stop_ == kNever || at.seconds() < stop_) (void)kp::op_intrpt_schedule_self(at, kCodeOffToOn);
}

void BurstySource::on_enter() {
    const SimTime now = kp::op_sim_time().value_or(SimTime{});
    if (kp::op_intrpt_code().value_or(-1) == kCodeOffToOn) {
        const double on = on_time_.present() ? on_time_.positive().value_or(0) : 0;
        off_state_start_ = now + SimTime::from_seconds(on);
        (void)kp::op_intrpt_schedule_self(off_state_start_, kCodeOnToOff);
    }
    // one packet now, so there is at least one packet per ON period
    const double bytes = size_.present() ? size_.positive().value_or(1) : 1;
    const std::uint64_t bits = static_cast<std::uint64_t>(std::floor(bytes)) * 8;
    auto pk = kp::op_pk_create(bits);
    if (pk) {
        (void)kp::op_stat_write(status_, 1.0);
        (void)kp::op_stat_write(bits_, static_cast<double>(bits));
        (void)kp::op_stat_write(gbits_, static_cast<double>(bits));
        (void)kp::op_stat_write(bits_sec_, static_cast<double>(bits));
        (void)kp::op_stat_write(bits_sec_, 0.0);
        (void)kp::op_stat_write(gbits_sec_, static_cast<double>(bits));
        (void)kp::op_stat_write(gbits_sec_, 0.0);
        (void)kp::op_stat_write(pkts_, 1.0);
        (void)kp::op_stat_write(gpkts_, 1.0);
        (void)kp::op_stat_write(pkts_sec_, 1.0);
        (void)kp::op_stat_write(pkts_sec_, 0.0);
        (void)kp::op_stat_write(gpkts_sec_, 1.0);
        (void)kp::op_stat_write(gpkts_sec_, 0.0);
        (void)kp::op_pk_send(std::move(*pk), 0);
    }
    const double ia = interarrival_.present() ? interarrival_.positive().value_or(0) : 0;
    const SimTime next = now + SimTime::from_seconds(ia);
    if (next + SimTime::from_ps(1) < off_state_start_ && (stop_ == kNever || next.seconds() < stop_))
        (void)kp::op_intrpt_schedule_self(next, kCodeOnToOn);
}

}  // namespace netlab::apps
