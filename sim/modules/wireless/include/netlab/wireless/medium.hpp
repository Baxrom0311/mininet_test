#pragma once
// The radio medium: the three process models that drive the pipeline of pipeline.hpp inside a
// `netlab::process` network, and the shared state they read.
//
// Why a medium module at all. netmodel::Network runs the radio pipeline itself, but it offers
// `ProcessBehaviour`, not the FSM / KP process layer the house style requires for a MAC.
// process::Network offers the process layer but knows only processor modules, streams and
// statistic wires. So this module supplies the missing piece: three process models that
// reproduce, on process::Network, the wiring the reference's own WLAN station node model has
// (MEASURED, fact 6): the transmitter's `radio transmitter.busy` statistic is wired to the MAC's
// input statistic 1, and the receiver's `radio receiver.received power (W)` to input statistic 0.
//
// THE PROPAGATION-DELAYED CARRIER SENSE. The defect recorded as E-V6 against the Ethernet model
// is that its shared medium raises carrier at every tap at the instant the transmission starts,
// with no propagation delay, so two stations that defer to the same frame almost never collide.
// Nothing here can do that, by construction: the medium never writes a receiver's statistics and
// never touches a receiver's state. The ONLY thing it does for a receiver is post two remote
// interrupts, at `start_tx + prop_delay` and at `start_tx + tx_delay + end_prop_delay`, where
// prop_delay is whatever the `propdel` stage computed. A receiver's power therefore rises
// strictly after the signal has travelled, and a station closer to the transmitter senses the
// carrier strictly earlier than one further away. sim/docs/wireless.md section 6 states how this
// is tested.
#include <cstdint>
#include <deque>
#include <expected>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "netlab/core/time.hpp"
#include "netlab/netmodel/geometry.hpp"
#include "netlab/process/kp.hpp"
#include "netlab/process/process.hpp"
#include "netlab/wireless/pipeline.hpp"

namespace netlab::wireless {

using netmodel::Trajectory;
using process::Binder;
using process::Evhandle;
using process::FsmDef;
using process::ObjId;
using process::Process;
using process::Stathandle;

// Interrupt codes. Self codes are private to one model, remote codes cross modules.
enum RadioCode : int {
    kTxStart = 301,       // medium <- transmitter (forced): a transmission begins
    kTxEnd = 302,         // transmitter self: the last bit has left
    kRxBegin = 311,       // receiver <- medium: the first bit of a reception arrives
    kRxEnd = 312,         // receiver <- medium: the last bit arrives
    kRxGroupRecompute = 321,  // medium self: recompute the receiver groups
};

// One radio transmitter or receiver channel registered with the medium. Positions are a function
// of time, so a mobile node needs no other machinery: every stage that reads a position gets it
// from `position_at`.
struct RadioRegistration {
    ObjId node = process::kInvalidObjId;
    ObjId module = process::kInvalidObjId;   // the tx or rx module
    ObjId mac = process::kInvalidObjId;      // the MAC behind it (informational)
    std::uint32_t channel = 0;
    Position initial_position{};
    Trajectory trajectory{};
    // Exactly one of the two is filled in.
    std::optional<TxChannelAttrs> tx;
    std::optional<RxChannelAttrs> rx;
    // The receiver's reception power threshold in W; the MAC reads the same number out of its
    // own attribute and compares the statistic wire against it.
    double rx_power_threshold_w = 0.0;
};

// A reception in progress at one receiver channel, with the pipeline record it carries.
struct Reception {
    std::uint64_t id = 0;
    TransmissionData td{};
    packet::Packet pk{};
    SimTime last_segment;   // when the current segment began
    bool prologue_done = false;
};

// Shared, single-partition state. Every radio node and the medium live in one partition (the
// same rule netmodel applies, and for the same reason: a radio's propagation delay varies with
// mobility and its receiver group is global), so this is plain single-threaded state. Holding it
// outside the modules is the pattern the Ethernet model uses for `EthShared`.
class WirelessShared {
public:
    WirelessShared();
    ~WirelessShared();
    WirelessShared(const WirelessShared&) = delete;
    WirelessShared& operator=(const WirelessShared&) = delete;

    // Installs `s` in `net` so every process of the network can find it. The simulation
    // attribute holds a small integer handle into a private table, never an address: the same
    // rule EthShared follows, for the same reason.
    //
    // One WirelessShared belongs to ONE network and ONE run: it holds the radio registry, the
    // receiver-group cache, every receiver's reception state and every receiver's RNG. Installing
    // it into a second network would carry all of that over, and the second run's answer would
    // then depend on what the first run did - a cached value surviving across runs, which is
    // exactly what the determinism contract forbids. `try_install` refuses that; `install`
    // refuses it too and reports the refusal on the network, so a run built that way fails
    // loudly instead of being quietly wrong. `reset()` makes the object reusable on purpose.
    static std::expected<void, std::string> try_install(process::Network& net, WirelessShared& s);
    static void install(process::Network& net, WirelessShared& s);
    static WirelessShared* of(const process::Network& net);
    static constexpr std::string_view kSimAttr = "wireless shared state";

    // Drops every piece of per-run state (radios, groups, receptions, RNG streams, counters, the
    // pending hand-over) and detaches the object from the network it was installed in. The
    // pipeline, the antenna registry and the modulation table are configuration and are kept.
    void reset();
    // The network this object was installed into, or null.
    const process::Network* installed_in() const { return installed_in_; }

    // The transmission a transmitter has handed over and the medium has not consumed yet.
    struct PendingTransmission {
        std::size_t tx_radio = 0;
        packet::Packet pk{};
        std::uint64_t size_bits = 0;
        SimTime start_tx, end_tx, tx_delay;
        bool valid = false;
    };
    PendingTransmission& pending() { return pending_; }

    // ---- configuration (before the run) -----------------------------------------------------
    RadioPipeline& pipeline() { return pipeline_; }
    const RadioPipeline& pipeline() const { return pipeline_; }
    AntennaRegistry& antennas() { return antennas_; }
    ModulationTable& modulations() { return modulations_; }
    const ModulationTable& modulations() const { return modulations_; }
    // Rebuild the pipeline from `d`, with this object's antenna registry installed.
    void install_standard_pipeline(PipelineDefaults d);

    void set_medium(ObjId m) { medium_ = m; }
    ObjId medium() const { return medium_; }

    // Registers a transmitter or receiver channel. Returns its dense index.
    std::size_t add_radio(RadioRegistration r);
    std::size_t radio_count() const { return radios_.size(); }
    const RadioRegistration& radio(std::size_t i) const { return radios_[i]; }
    RadioRegistration& radio_mut(std::size_t i) { return radios_[i]; }
    // Index of the registration of module `m`, channel `ch`.
    std::optional<std::size_t> find_radio(ObjId m, std::uint32_t ch = 0) const;

    // Position of a registered radio's node at `t`.
    Position position_at(std::size_t radio, SimTime t) const;
    Position position_of_node(ObjId node, SimTime t) const;

    // ---- the ChannelRef space ----------------------------------------------------------------
    // The pipeline speaks netmodel's ChannelRef (node, module, channel). Our object ids are
    // 32-bit dense indices into process::Network, which is exactly what ChannelRef holds, so the
    // mapping is the identity and the sort order of ChannelRef is the sort order of (node,
    // module, channel). That is what makes the receiver-group order reproducible.
    ChannelRef ref_of(std::size_t radio) const;
    std::optional<std::size_t> radio_of(const ChannelRef& c) const;
    // Every registered receiver channel, sorted by ChannelRef.
    const std::vector<ChannelRef>& all_receivers() const { return all_rx_; }

    // ---- receiver-group cache ----------------------------------------------------------------
    // Computed once at the first transmission of a transmitter channel and whenever
    // `recompute_groups()` is called. MEASURED (fact 3): the reference computes the group at a
    // configured start time and recomputes it on a configured interval, whose special value
    // "Never" means "once".
    const std::vector<ChannelRef>& receiver_group(std::size_t tx_radio, SimTime now);
    void recompute_groups() { groups_.clear(); }

    // ---- per-receiver reception state ---------------------------------------------------------
    // The inbox is keyed by (start_rx in ps, reception id) because receptions do NOT arrive in
    // the order they were sent: a transmission that starts later but travels a shorter distance
    // arrives first. The key is a total order that does not depend on insertion order.
    using RxKey = std::pair<std::int64_t, std::uint64_t>;
    struct RxState {
        std::vector<Reception> active;     // in arrival order
        std::map<RxKey, Reception> inbox;  // posted by the medium, not yet begun
        double total_power_w = 0.0;
    };
    RxState& rx_state(std::size_t radio) { return rx_states_[radio]; }

    std::uint64_t next_reception_id() { return ++reception_counter_; }

    // RNG stream of a receiver channel: the error stage must draw from a stream that belongs to
    // the receiver, never from a global generator, so the bit errors of a reception do not
    // depend on what any other node did. Keyed by the receiver's dense radio index.
    rng::Rng& rx_rng(std::size_t radio);
    void set_seed(std::uint64_t s) { seed_ = s; }

    // Statistics / counters for the tests.
    std::uint64_t transmissions() const { return transmissions_; }
    std::uint64_t receptions_begun() const { return receptions_begun_; }
    std::uint64_t receptions_accepted() const { return receptions_accepted_; }
    std::uint64_t receptions_rejected() const { return receptions_rejected_; }
    void count_transmission() { ++transmissions_; }
    void count_begin() { ++receptions_begun_; }
    void count_accept() { ++receptions_accepted_; }
    void count_reject() { ++receptions_rejected_; }

private:
    RadioPipeline pipeline_;
    AntennaRegistry antennas_;
    ModulationTable modulations_;
    ObjId medium_ = process::kInvalidObjId;
    std::vector<RadioRegistration> radios_;
    std::map<std::pair<ObjId, std::uint32_t>, std::size_t> by_module_;
    std::map<ChannelRef, std::size_t> by_ref_;
    std::vector<ChannelRef> all_rx_;
    std::map<std::size_t, std::vector<ChannelRef>> groups_;
    std::map<std::size_t, RxState> rx_states_;
    std::map<std::size_t, std::unique_ptr<rng::Rng>> rx_rngs_;
    const process::Network* installed_in_ = nullptr;
    std::uint64_t seed_ = 1;
    std::uint64_t reception_counter_ = 0;
    std::uint64_t transmissions_ = 0, receptions_begun_ = 0;
    std::uint64_t receptions_accepted_ = 0, receptions_rejected_ = 0;
    PendingTransmission pending_{};
};

// `wlan_radio_tx`: one radio transmitter channel. Input stream 0 from the MAC; no output stream
// (the medium takes the frame). Registers `radio transmitter.busy`, which it holds at 1 for the
// transmission delay the `txdel` stage computed and drops to 0 when the last bit has left.
class RadioTransmitter final : public Process {
public:
    static const FsmDef& table();
    const FsmDef& fsm() const override { return table(); }
    void bind(Binder& b) override;

    std::uint64_t sent() const { return sent_; }

private:
    void init_enter();
    void idle_exit();
    void start_next();

    ObjId self_ = process::kInvalidObjId;
    std::size_t radio_ = 0;
    bool registered_ = false;
    bool busy_ = false;
    Evhandle done_{};
    Stathandle busy_stat_{};
    std::deque<packet::Packet> queue_;
    std::uint64_t sent_ = 0;
    WirelessShared* shared_ = nullptr;
};

// `wlan_radio_rx`: one radio receiver channel. Output stream 0 to the MAC. Registers
// `radio receiver.received power (W)`, `radio receiver.busy` and
// `radio receiver.signal/noise ratio (dB)`.
//
// It owns its own reception state: the medium only tells it *when* a reception begins and ends.
// Every power write therefore happens in the receiver's own context at the propagated time.
class RadioReceiver final : public Process {
public:
    static const FsmDef& table();
    const FsmDef& fsm() const override { return table(); }
    void bind(Binder& b) override;

    std::uint64_t accepted() const { return accepted_; }
    std::uint64_t rejected() const { return rejected_; }
    std::size_t active_receptions() const;

private:
    void init_enter();
    void idle_exit();
    void begin_reception();
    void end_reception();
    // Closes the current segment of every active reception at `now` (snr -> ber -> error over the
    // bits that segment carried) and starts a new one with the updated interference.
    void close_segments(SimTime now);
    void refresh_noise();
    void publish_power();

    ObjId self_ = process::kInvalidObjId;
    std::size_t radio_ = 0;
    bool registered_ = false;
    bool busy_ = false;
    Stathandle power_stat_{}, busy_stat_{}, snr_stat_{};
    std::uint64_t accepted_ = 0, rejected_ = 0;
    WirelessShared* shared_ = nullptr;
};

// `wlan_radio_medium`: one per network. The only module that knows every radio. It runs the
// transmitter-side stages for each (transmitter, receiver, channel) triple of the receiver
// group and posts the two boundary interrupts at the receivers. It never writes another
// module's statistics and never mutates a receiver's active set.
class RadioMedium final : public Process {
public:
    static const FsmDef& table();
    const FsmDef& fsm() const override { return table(); }
    void bind(Binder& b) override;

    std::uint64_t fanouts() const { return fanouts_; }

private:
    void init_enter();
    void idle_exit();
    void start_transmission();

    ObjId self_ = process::kInvalidObjId;
    std::uint64_t fanouts_ = 0;
    WirelessShared* shared_ = nullptr;
};

void register_radio_models(process::ProcessModelRegistry& reg);

}  // namespace netlab::wireless
