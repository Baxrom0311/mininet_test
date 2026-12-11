#include "netlab/wireless/medium.hpp"

#include <algorithm>
#include <cmath>
#include <mutex>
#include <utility>

#include "netlab/wireless/constants.hpp"
#include "netlab/wireless/frames.hpp"

namespace netlab::wireless {

using namespace process::kp;
using process::IntrptType;
using process::StatScope;

namespace {


// Bits of a reception that have arrived by `now`: size * (now - start) / (end - start), in exact
// 128-bit integer arithmetic. The same formula netmodel uses, so a segment boundary falls on the
// same bit whichever medium drives the pipeline.
std::uint64_t bits_arrived(const TransmissionData& td, SimTime now) {
    const std::int64_t span = td.end_rx.ps() - td.start_rx.ps();
    if (span <= 0) return td.size_bits;
    std::int64_t elapsed = now.ps() - td.start_rx.ps();
    if (elapsed <= 0) return 0;
    if (elapsed >= span) return td.size_bits;
#if defined(__SIZEOF_INT128__)
    __extension__ using u128 = unsigned __int128;
    const auto n = static_cast<u128>(td.size_bits) * static_cast<u128>(elapsed);
    return static_cast<std::uint64_t>(n / static_cast<u128>(span));
#else
    return static_cast<std::uint64_t>(static_cast<long double>(td.size_bits) *
                                      static_cast<long double>(elapsed) / static_cast<long double>(span));
#endif
}

// Which format's `Accept` field a frame carries. Both WLAN formats declare one (fact 32).
std::string_view accept_field_of(const packet::Packet& pk) {
    const bool control = pk.format() && pk.format()->name() == fmt_name::kWlanControl;
    return control ? cfd::kAccept : fd::kAccept;
}

std::mutex g_instances_mu;
std::vector<WirelessShared*> g_instances;

// Every radio node must share the medium's partition. The transmitter reaches the medium with a
// FORCED remote interrupt and the medium reaches a receiver with a scheduled one whose delay is
// the propagation delay - a few nanoseconds, and a function of positions that move - so neither
// can be given a lookahead a conservative window could use. The kernel refuses both across a
// boundary, but it refuses them during the run: the forced one fails silently at the call site
// (its status is a KpStatus the caller has to look at), so a scenario built that way would
// otherwise produce a run with no radio traffic and no complaint. This checks it at INIT, before
// a single frame moves, and names the cause.
bool check_medium_partition(process::ProcessorModule& me, const WirelessShared& shared,
                            std::string_view model) {
    const process::ProcessorModule* medium = me.network().module(shared.medium());
    if (medium == nullptr || medium->partition() == me.partition()) return true;
    me.network().report({process::RunError::Kind::Kp, me.objid(),
                         std::string(model) +
                             ": this radio is in partition " + std::to_string(me.partition()) +
                             " but the radio medium is in partition " +
                             std::to_string(medium->partition()) +
                             "; every radio node must share the medium's partition (the "
                             "propagation delay gives a partition boundary no usable lookahead)",
                         me.now()});
    return false;
}

}  // namespace

// ---- WirelessShared --------------------------------------------------------------------------

WirelessShared::WirelessShared() : modulations_(ModulationTable::standard()) {
    install_standard_pipeline(PipelineDefaults{});
}

WirelessShared::~WirelessShared() {
    std::lock_guard lk(g_instances_mu);
    for (WirelessShared*& e : g_instances)
        if (e == this) e = nullptr;
}

void WirelessShared::install_standard_pipeline(PipelineDefaults d) {
    d.antennas = &antennas_;
    // The reception-power threshold is the RECEIVER's, not the network's (fact 7): the reference
    // copies each MAC's "Packet Reception-Power Threshold" into its own receiver channel's
    // state. Registering the lookup here is what makes a station built by WlanBuilder use its
    // own attribute instead of a single global number that nothing set.
    if (!d.rx_power_threshold_of) {
        const double fallback = d.rx_power_threshold_w;
        d.rx_power_threshold_of = [this, fallback](const ChannelRef& c) {
            const auto r = radio_of(c);
            if (!r) return fallback;
            const double t = radios_[*r].rx_power_threshold_w;
            return t > 0.0 ? t : fallback;
        };
    }
    pipeline_ = RadioPipeline::standard(d);
}

void WirelessShared::reset() {
    radios_.clear();
    by_module_.clear();
    by_ref_.clear();
    all_rx_.clear();
    groups_.clear();
    rx_states_.clear();
    rx_rngs_.clear();
    medium_ = process::kInvalidObjId;
    installed_in_ = nullptr;
    reception_counter_ = 0;
    transmissions_ = receptions_begun_ = receptions_accepted_ = receptions_rejected_ = 0;
    pending_ = PendingTransmission{};
}

std::expected<void, std::string> WirelessShared::try_install(process::Network& net, WirelessShared& s) {
    if (s.installed_in_ != nullptr && s.installed_in_ != &net)
        return std::unexpected(
            "this WirelessShared is already installed in another network: its radio registry, "
            "receiver groups, reception state and per-receiver RNG streams would carry over into "
            "the new run. Use a fresh WirelessShared, or call reset() first.");
    std::int64_t handle = 0;
    {
        std::lock_guard lk(g_instances_mu);
        for (std::size_t i = 0; i < g_instances.size() && handle == 0; ++i)
            if (g_instances[i] == &s) handle = static_cast<std::int64_t>(i) + 1;
        // Reuse a slot a destroyed instance left behind, so the table cannot grow without bound
        // over a process that builds many scenarios in sequence.
        for (std::size_t i = 0; i < g_instances.size() && handle == 0; ++i)
            if (g_instances[i] == nullptr) {
                g_instances[i] = &s;
                handle = static_cast<std::int64_t>(i) + 1;
            }
        if (handle == 0) {
            g_instances.push_back(&s);
            handle = static_cast<std::int64_t>(g_instances.size());
        }
    }
    s.installed_in_ = &net;
    s.set_seed(net.config().seed);
    net.set_sim_attr(kSimAttr, handle);
    return {};
}

void WirelessShared::install(process::Network& net, WirelessShared& s) {
    if (auto r = try_install(net, s); !r)
        net.report({process::RunError::Kind::Kp, process::kInvalidObjId,
                    "WirelessShared::install: " + r.error(), SimTime{}});
}

WirelessShared* WirelessShared::of(const process::Network& net) {
    auto v = net.sim_attr(kSimAttr);
    if (!v) return nullptr;
    auto* i = std::get_if<std::int64_t>(&*v);
    if (i == nullptr || *i <= 0) return nullptr;
    const std::size_t index = static_cast<std::size_t>(*i - 1);
    std::lock_guard lk(g_instances_mu);
    if (index >= g_instances.size()) return nullptr;
    WirelessShared* found = g_instances[index];
    // The handle is an index into a process-wide table whose slots are REUSED once an instance is
    // destroyed, so a handle left in an old network's attributes can name a different, live
    // instance. Check that the instance agrees it belongs to this network: the alternative is a
    // run that silently drives somebody else's radio registry. `reset()` clears `installed_in_`,
    // so a reset instance fails this too, which is right - the old network's radios are gone.
    if (found != nullptr && found->installed_in_ != &net) return nullptr;
    return found;
}

std::size_t WirelessShared::add_radio(RadioRegistration r) {
    const std::size_t idx = radios_.size();
    radios_.push_back(std::move(r));
    const RadioRegistration& reg = radios_[idx];
    by_module_[{reg.module, reg.channel}] = idx;
    by_ref_[ChannelRef{reg.node, reg.module, reg.channel}] = idx;
    if (reg.rx) {
        all_rx_.push_back(ChannelRef{reg.node, reg.module, reg.channel});
        std::sort(all_rx_.begin(), all_rx_.end());
    }
    groups_.clear();
    return idx;
}

std::optional<std::size_t> WirelessShared::find_radio(ObjId m, std::uint32_t ch) const {
    const auto it = by_module_.find({m, ch});
    if (it == by_module_.end()) return std::nullopt;
    return it->second;
}

ChannelRef WirelessShared::ref_of(std::size_t radio) const {
    const RadioRegistration& r = radios_[radio];
    return ChannelRef{r.node, r.module, r.channel};
}

std::optional<std::size_t> WirelessShared::radio_of(const ChannelRef& c) const {
    const auto it = by_ref_.find(c);
    if (it == by_ref_.end()) return std::nullopt;
    return it->second;
}

Position WirelessShared::position_at(std::size_t radio, SimTime t) const {
    const RadioRegistration& r = radios_[radio];
    if (r.trajectory.empty()) return r.initial_position;
    return r.trajectory.at(t, r.initial_position);
}

Position WirelessShared::position_of_node(ObjId node, SimTime t) const {
    for (std::size_t i = 0; i < radios_.size(); ++i)
        if (radios_[i].node == node) return position_at(i, t);
    return Position{};
}

const std::vector<ChannelRef>& WirelessShared::receiver_group(std::size_t tx_radio, SimTime now) {
    const auto it = groups_.find(tx_radio);
    if (it != groups_.end()) return it->second;
    RxGroupQuery q;
    q.tx = ref_of(tx_radio);
    q.tx_attrs = radios_[tx_radio].tx ? &*radios_[tx_radio].tx : nullptr;
    q.tx_pos = position_at(tx_radio, now);
    q.now = now;
    q.all_rx = all_rx_;
    q.position_of = [this, now](const ChannelRef& c) {
        const auto r = radio_of(c);
        return r ? position_at(*r, now) : Position{};
    };
    q.attrs_of = [this](const ChannelRef& c) -> const RxChannelAttrs* {
        const auto r = radio_of(c);
        return (r && radios_[*r].rx) ? &*radios_[*r].rx : nullptr;
    };
    std::vector<ChannelRef> g;
    if (pipeline_.rxgroup()) g = pipeline_.rxgroup()(q);
    return groups_.emplace(tx_radio, std::move(g)).first->second;
}

rng::Rng& WirelessShared::rx_rng(std::size_t radio) {
    auto it = rx_rngs_.find(radio);
    if (it == rx_rngs_.end()) {
        // Per receiver channel, derived from the run seed and the receiver's dense index: never a
        // global generator, and independent of how the nodes are partitioned.
        auto r = std::make_unique<rng::Rng>(seed_, static_cast<std::uint64_t>(radio) | (1ULL << 40));
        it = rx_rngs_.emplace(radio, std::move(r)).first;
    }
    return *it->second;
}

// ---- RadioTransmitter ------------------------------------------------------------------------

const FsmDef& RadioTransmitter::table() {
    static const FsmDef def = [] {
        FsmDef d;
        d.model = "wlan_radio_tx";
        d.doc = "One radio transmitter channel: serialises frames and reports transmitter.busy.";
        d.initial = "INIT";
        d.states = {
            {"INIT", true, "init_enter", "", "Finds its registration and registers the busy statistic."},
            {"IDLE", false, "", "idle_exit", "Waits for a frame from the MAC or for the end of a transmission."},
        };
        d.transitions = {
            {"INIT", "IDLE", "", "", "tr_init"},
            {"IDLE", "IDLE", "", "", "tr_idle"},
        };
        d.intrpts.begsim = true;
        return d;
    }();
    return def;
}

void RadioTransmitter::bind(Binder& b) {
    b.exec("init_enter", &RadioTransmitter::init_enter);
    b.exec("idle_exit", &RadioTransmitter::idle_exit);
}

void RadioTransmitter::init_enter() {
    shared_ = WirelessShared::of(module().network());
    self_ = op_id_self().value_or(process::kInvalidObjId);
    if (shared_ == nullptr) {
        module().network().report({process::RunError::Kind::Kp, self_,
                                   "wlan_radio_tx: no wireless shared state installed", module().now()});
        return;
    }
    const auto r = shared_->find_radio(self_);
    if (!r) {
        module().network().report({process::RunError::Kind::Kp, self_,
                                   "wlan_radio_tx: this module is not a registered radio", module().now()});
        return;
    }
    radio_ = *r;
    registered_ = true;
    (void)check_medium_partition(module(), *shared_, "wlan_radio_tx");
    if (auto h = op_stat_reg(stat::kRadioTxBusy, process::kStatIndexNone, StatScope::Local)) {
        busy_stat_ = *h;
        op_stat_write(busy_stat_, 0.0);
    }
}

void RadioTransmitter::idle_exit() {
    if (!registered_) return;
    const auto type = op_intrpt_type();
    if (!type) return;
    if (*type == IntrptType::Stream) {
        const int strm = op_intrpt_strm().value_or(0);
        if (auto pk = op_pk_get(strm)) queue_.push_back(std::move(*pk));
        if (!busy_) start_next();
        return;
    }
    if (*type == IntrptType::Self && op_intrpt_code().value_or(-1) == kTxEnd) {
        busy_ = false;
        op_stat_write(busy_stat_, 0.0);
        if (!queue_.empty()) start_next();
    }
}

void RadioTransmitter::start_next() {
    if (queue_.empty()) return;
    packet::Packet pk = std::move(queue_.front());
    queue_.pop_front();
    const SimTime now = module().now();

    // The transmission delay is produced by the pipeline's `txdel` stage, not by a second copy
    // of the arithmetic here: the pipeline is the only owner of the formula.
    TransmissionData td;
    td.kind = netmodel::LinkKind::Radio;
    td.tx = shared_->ref_of(radio_);
    td.size_bits = pk.size_bits();
    td.tx_attrs = shared_->radio(radio_).tx ? &*shared_->radio(radio_).tx : nullptr;
    StageContext c;
    c.now = now;
    c.packet = &pk;
    c.modulations = &shared_->modulations();
    shared_->pipeline().run_txdel(td, c);

    auto& p = shared_->pending();
    p.tx_radio = radio_;
    p.pk = pk;
    p.size_bits = td.size_bits;
    p.start_tx = now;
    p.tx_delay = td.tx_delay;
    p.end_tx = now + td.tx_delay;
    p.valid = true;

    busy_ = true;
    op_stat_write(busy_stat_, 1.0);
    ++sent_;
    // Forced, so the medium fans the transmission out inside this same event: the receivers'
    // boundary interrupts are posted before anything else at this time can run.
    if (auto st = op_intrpt_force_remote(kTxStart, shared_->medium()); !st) {
        // The medium did not take it. Without this the frame would vanish without a word and
        // `pending()` would stay valid, so the NEXT transmitter to come along would fan out this
        // frame instead of its own.
        p.valid = false;
        module().network().report(
            {process::RunError::Kind::Kp, self_,
             "wlan_radio_tx: the radio medium refused the transmission (" +
                 std::string(process::to_string(st.error())) +
                 "); the medium must be reachable and in this node's partition",
             now});
    }
    if (auto h = op_intrpt_schedule_self(p.end_tx, kTxEnd)) done_ = *h;
}

// ---- RadioMedium -----------------------------------------------------------------------------

const FsmDef& RadioMedium::table() {
    static const FsmDef def = [] {
        FsmDef d;
        d.model = "wlan_radio_medium";
        d.doc = "The radio medium: runs the transmitter-side pipeline stages per (tx, rx, channel) "
                "triple of the receiver group and posts the two boundary interrupts at each "
                "receiver, at the propagated times.";
        d.initial = "INIT";
        d.states = {
            {"INIT", true, "init_enter", "", "Records itself as the medium."},
            {"IDLE", false, "", "idle_exit", "Waits for a transmission to fan out."},
        };
        d.transitions = {
            {"INIT", "IDLE", "", "", "tr_init"},
            {"IDLE", "IDLE", "", "", "tr_idle"},
        };
        d.intrpts.begsim = true;
        return d;
    }();
    return def;
}

void RadioMedium::bind(Binder& b) {
    b.exec("init_enter", &RadioMedium::init_enter);
    b.exec("idle_exit", &RadioMedium::idle_exit);
}

void RadioMedium::init_enter() {
    shared_ = WirelessShared::of(module().network());
    self_ = op_id_self().value_or(process::kInvalidObjId);
    if (shared_ != nullptr) shared_->set_medium(self_);
}

void RadioMedium::idle_exit() {
    if (shared_ == nullptr) return;
    const auto type = op_intrpt_type();
    if (!type) return;
    const int code = op_intrpt_code().value_or(-1);
    if (*type == IntrptType::Remote && code == kTxStart) {
        start_transmission();
    } else if (*type == IntrptType::Self && code == kRxGroupRecompute) {
        shared_->recompute_groups();
    }
}

void RadioMedium::start_transmission() {
    auto& p = shared_->pending();
    if (!p.valid) return;
    p.valid = false;
    const std::size_t tx_radio = p.tx_radio;
    const RadioRegistration& txreg = shared_->radio(tx_radio);
    if (!txreg.tx) return;
    shared_->count_transmission();
    ++fanouts_;

    const Position tx_pos = shared_->position_at(tx_radio, p.start_tx);
    const Position tx_pos_end = shared_->position_at(tx_radio, p.end_tx);
    StageContext c;
    c.now = p.start_tx;
    c.packet = &p.pk;
    c.modulations = &shared_->modulations();

    // The receiver group is evaluated here, once, and the per-receiver loop walks it in
    // ChannelRef order, which fixes the order in which equal-time interrupts are posted.
    // A reference, not a copy: the group lives in a std::map node inside WirelessShared, nothing
    // in the loop below touches `groups_`, and a map node does not move. Copying it cost one
    // O(group size) allocation per transmission, which in a network with the shipped (infinite)
    // group thresholds means one per receiver channel in the whole network, per frame.
    const std::vector<ChannelRef>& group = shared_->receiver_group(tx_radio, p.start_tx);
    for (const ChannelRef& ref : group) {
        const auto rx_index = shared_->radio_of(ref);
        if (!rx_index) continue;
        const RadioRegistration& rxreg = shared_->radio(*rx_index);
        if (!rxreg.rx) continue;

        TransmissionData td;
        td.kind = netmodel::LinkKind::Radio;
        td.tx = shared_->ref_of(tx_radio);
        td.rx = ref;
        td.size_bits = p.size_bits;
        td.tx_attrs = &*txreg.tx;
        td.rx_attrs = &*rxreg.rx;
        td.start_tx = p.start_tx;
        td.end_tx = p.end_tx;
        td.tx_delay = p.tx_delay;
        td.tx_pos = tx_pos;
        td.tx_pos_end = tx_pos_end;
        td.rx_pos = shared_->position_at(*rx_index, p.start_tx);
        td.rx_pos_end = shared_->position_at(*rx_index, p.end_tx);

        shared_->pipeline().run_tx_side(td, c);
        // Closure failed, or the bands do not overlap at all: the two radios do not interact,
        // which is the whole point of having a closure stage. Nothing is posted.
        if (!td.closure || td.match == MatchStatus::Ignore) continue;

        td.start_rx = td.start_tx + td.prop_delay;
        td.end_rx = td.end_tx + td.end_prop_delay;
        if (td.end_rx < td.start_rx) td.end_rx = td.start_rx;

        Reception rec;
        rec.id = shared_->next_reception_id();
        rec.td = td;
        rec.pk = p.pk;
        auto& st = shared_->rx_state(*rx_index);
        st.inbox.emplace(WirelessShared::RxKey{td.start_rx.ps(), rec.id}, std::move(rec));

        // The two boundary interrupts, at the PROPAGATED times. This is the only thing the
        // medium does to a receiver.
        (void)op_intrpt_schedule_remote(td.start_rx, kRxBegin, rxreg.module);
        (void)op_intrpt_schedule_remote(td.end_rx, kRxEnd, rxreg.module);
    }
}

// ---- RadioReceiver ---------------------------------------------------------------------------

const FsmDef& RadioReceiver::table() {
    static const FsmDef def = [] {
        FsmDef d;
        d.model = "wlan_radio_rx";
        d.doc = "One radio receiver channel: owns its receptions, runs the receiver-side pipeline "
                "stages per segment and publishes received power, busy and SNR.";
        d.initial = "INIT";
        d.states = {
            {"INIT", true, "init_enter", "", "Finds its registration and registers its statistics."},
            {"IDLE", false, "", "idle_exit", "Waits for a reception boundary."},
        };
        d.transitions = {
            {"INIT", "IDLE", "", "", "tr_init"},
            {"IDLE", "IDLE", "", "", "tr_idle"},
        };
        d.intrpts.begsim = true;
        return d;
    }();
    return def;
}

void RadioReceiver::bind(Binder& b) {
    b.exec("init_enter", &RadioReceiver::init_enter);
    b.exec("idle_exit", &RadioReceiver::idle_exit);
}

void RadioReceiver::init_enter() {
    shared_ = WirelessShared::of(module().network());
    self_ = op_id_self().value_or(process::kInvalidObjId);
    if (shared_ == nullptr) {
        module().network().report({process::RunError::Kind::Kp, self_,
                                   "wlan_radio_rx: no wireless shared state installed", module().now()});
        return;
    }
    const auto r = shared_->find_radio(self_);
    if (!r) {
        module().network().report({process::RunError::Kind::Kp, self_,
                                   "wlan_radio_rx: this module is not a registered radio", module().now()});
        return;
    }
    radio_ = *r;
    registered_ = true;
    (void)check_medium_partition(module(), *shared_, "wlan_radio_rx");
    if (auto h = op_stat_reg(stat::kRadioRxPower, process::kStatIndexNone, StatScope::Local)) {
        power_stat_ = *h;
        op_stat_write(power_stat_, 0.0);
    }
    if (auto h = op_stat_reg(stat::kRadioRxBusy, process::kStatIndexNone, StatScope::Local)) {
        busy_stat_ = *h;
        op_stat_write(busy_stat_, 0.0);
    }
    if (auto h = op_stat_reg(stat::kRadioRxSnr, process::kStatIndexNone, StatScope::Local))
        snr_stat_ = *h;
}

std::size_t RadioReceiver::active_receptions() const {
    if (shared_ == nullptr || !registered_) return 0;
    return const_cast<WirelessShared*>(shared_)->rx_state(radio_).active.size();
}

void RadioReceiver::idle_exit() {
    if (!registered_) return;
    const auto type = op_intrpt_type();
    if (!type || *type != IntrptType::Remote) return;
    switch (op_intrpt_code().value_or(-1)) {
        case kRxBegin: begin_reception(); break;
        case kRxEnd: end_reception(); break;
        default: break;
    }
}

void RadioReceiver::close_segments(SimTime now) {
    auto& st = shared_->rx_state(radio_);
    StageContext c;
    c.now = now;
    c.modulations = &shared_->modulations();
    c.rng = &shared_->rx_rng(radio_);
    for (Reception& r : st.active) {
        const std::uint64_t upto = bits_arrived(r.td, now);
        const std::uint64_t already = bits_arrived(r.td, r.last_segment);
        if (upto > already) {
            r.td.segment_bits = upto - already;
            c.packet = &r.pk;
            shared_->pipeline().run_segment(r.td, c);
        }
        r.last_segment = now;
    }
}

void RadioReceiver::refresh_noise() {
    auto& st = shared_->rx_state(radio_);
    double total = 0.0;
    for (const Reception& r : st.active) total += r.td.rcvd_power_w;
    st.total_power_w = total;
    for (Reception& r : st.active) {
        const double other = total - r.td.rcvd_power_w;
        r.td.noise_accum_w = other > 0.0 ? other : 0.0;
    }
}

void RadioReceiver::publish_power() {
    auto& st = shared_->rx_state(radio_);
    op_stat_write(power_stat_, st.total_power_w);
    const bool busy = !st.active.empty();
    if (busy != busy_) {
        busy_ = busy;
        op_stat_write(busy_stat_, busy ? 1.0 : 0.0);
    }
}

void RadioReceiver::begin_reception() {
    const SimTime now = module().now();
    auto& st = shared_->rx_state(radio_);
    // The earliest pending reception whose first bit arrives now. The inbox key is
    // (start_rx, id), so this is the lowest id among those starting now: a total order.
    auto it = st.inbox.begin();
    if (it == st.inbox.end() || it->first.first != now.ps()) return;

    // Every reception already in progress ends a segment here, because the interference set is
    // about to change.
    close_segments(now);

    Reception rec = std::move(it->second);
    st.inbox.erase(it);
    rec.last_segment = now;

    StageContext c;
    c.now = now;
    c.packet = &rec.pk;
    c.modulations = &shared_->modulations();
    c.rng = &shared_->rx_rng(radio_);
    shared_->pipeline().run_rx_prologue(rec.td, c);
    rec.prologue_done = true;
    st.active.push_back(std::move(rec));
    shared_->count_begin();

    refresh_noise();
    publish_power();
}

void RadioReceiver::end_reception() {
    const SimTime now = module().now();
    auto& st = shared_->rx_state(radio_);
    // Close every segment first, so the reception that is ending is charged for its last bits
    // under the interference that was present.
    close_segments(now);

    // The active reception that ends now, lowest (end_rx, id) first.
    std::size_t pick = st.active.size();
    WirelessShared::RxKey best{0, 0};
    for (std::size_t i = 0; i < st.active.size(); ++i) {
        if (st.active[i].td.end_rx != now) continue;
        const WirelessShared::RxKey k{st.active[i].td.end_rx.ps(), st.active[i].id};
        if (pick == st.active.size() || k < best) {
            pick = i;
            best = k;
        }
    }
    if (pick == st.active.size()) return;

    Reception rec = std::move(st.active[pick]);
    st.active.erase(st.active.begin() + static_cast<std::ptrdiff_t>(pick));

    StageContext c;
    c.now = now;
    c.packet = &rec.pk;
    c.modulations = &shared_->modulations();
    c.rng = &shared_->rx_rng(radio_);
    shared_->pipeline().run_ecc(rec.td, c);

    if (snr_stat_.valid()) op_stat_write(snr_stat_, rec.td.snr_db);

    // The frame reaches the MAC BEFORE the falling edge of the received-power statistic, which
    // is the event order a MAC reading carrier sense off that statistic relies on (the same
    // order netmodel's own radio receiver produces).
    //
    // MEASURED (fact 32): the `Accept` field of both WLAN formats is the ecc stage's verdict -
    // the reference's own description of it is "enabled by the pipeline stage when the received
    // frame is an erroneous frame" - and a reception the receiver LOCKED ON TO (channel match
    // Valid) is handed up either way, with the field cleared when it could not be decoded. The
    // MAC needs that: 802.11 9.2.3.4 makes a station defer for an EIFS rather than a DIFS after
    // a reception it could not decode, and a receiver that quietly destroys the frame leaves the
    // MAC unable to know. A reception whose match is only Noise (a foreign channel, or this
    // node's own transmitter) was never locked on to and is still destroyed here.
    const bool locked_on = rec.td.match == MatchStatus::Valid;
    if (rec.td.accept) {
        ++accepted_;
        shared_->count_accept();
        (void)rec.pk.set_int(accept_field_of(rec.pk), 1);
        (void)op_pk_send(std::move(rec.pk), 0);
    } else if (locked_on) {
        ++rejected_;
        shared_->count_reject();
        (void)rec.pk.set_int(accept_field_of(rec.pk), 0);
        (void)op_pk_send(std::move(rec.pk), 0);
    } else {
        ++rejected_;
        shared_->count_reject();
        op_pk_destroy(rec.pk);
    }

    refresh_noise();
    publish_power();
}

// ---- registration ----------------------------------------------------------------------------

void register_radio_models(process::ProcessModelRegistry& reg) {
    (void)reg.add<RadioTransmitter>("wlan_radio_tx");
    (void)reg.add<RadioReceiver>("wlan_radio_rx");
    (void)reg.add<RadioMedium>("wlan_radio_medium");
}

}  // namespace netlab::wireless
