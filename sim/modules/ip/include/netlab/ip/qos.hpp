#pragma once
// Output queuing and QoS (spec 14): the classifier, the enqueue tests, every scheduling
// discipline, RED/WRED and the CAR token bucket.
//
// The queue manager owns the packets it holds, so it can be unit tested on its own (that is what
// the analytic QoS tests do) while `ip_output_iface` only drives it.
#include <cstdint>
#include <deque>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "netlab/core/time.hpp"
#include "netlab/netaddr/ipv4.hpp"
#include "netlab/packet/packet.hpp"
#include "netlab/ip/types.hpp"

namespace netlab::ip {

// The node's single packet-buffer pool (spec 12.1): the forwarding CPU's memory buffer and the
// queues of every output interface draw on it, and the output-queue enqueue tests compare the
// POOL's occupancy with the per-interface `Buffer Size` and with the profile's aggregate packet
// limit (spec 14.3, correction 20.36).
struct BufferPool {
    std::uint64_t bytes = 0;
    std::size_t packets = 0;
};

// What the classifier and the policers see of a packet (spec 14.2).
struct PacketInfo {
    std::uint32_t tos = 0;
    std::int32_t protocol = proto::unspecified;
    netaddr::Ipv4Address src{};
    netaddr::Ipv4Address dest{};
    std::uint32_t src_port = 0;
    std::uint32_t dest_port = 0;
    std::int32_t incoming_iface = kIfaceInvalid;
    bool ect = false;
    bool ce = false;
    std::uint64_t size_bytes = 0;

    std::uint32_t precedence() const { return (tos / 32) & 0x7u; }
    std::uint32_t discard_class() const { return (tos & 24u) >> 3; }
};

// One classification criterion. `Any` matches everything, which is what a default queue's rule
// and the built-in "All Traffic" CAR class use.
enum class MatchKind : std::uint8_t {
    Any,
    Tos,            // the whole ToS byte equals `value`
    Precedence,     // tos/32 == value
    Dscp,           // tos == value (the model carries DSCP in the ToS byte)
    Protocol,
    SourcePrefix,
    DestPrefix,
    SourcePort,
    DestPort,
    AnyPort,        // source OR destination port equals `value`
    PacketSizeAtLeast,
    IncomingIface,
};

struct MatchRule {
    MatchKind kind = MatchKind::Any;
    std::int64_t value = 0;
    netaddr::Ipv4Prefix prefix{};
    bool matches(const PacketInfo& p) const;
};

struct RedParams {
    std::uint32_t exponential_weight = 9;  // n, w = 2^-n
    // One row per match value (precedence, DSCP or discard class).
    struct Row {
        std::int64_t match_value = 0;
        double min_threshold = 20;
        double max_threshold = 40;
        double mark_probability_denominator = 10;
    };
    std::vector<Row> rows;
    MatchKind match_property = MatchKind::Precedence;
    bool ce_marking = false;
};

struct QueueConfig {
    std::int32_t label = 0;             // the queue's display number
    double weight = 0;                  // WFQ/WRR/deficit weight
    BandwidthType bandwidth_type = BandwidthType::Relative;
    std::uint64_t byte_count = 5000;    // custom queuing
    std::int32_t priority = 0;          // priority queuing; > 0 also flags an LLQ class
    std::int64_t queue_limit = 500;     // packets
    std::uint64_t burst_size = 0;       // LLQ token bucket, bytes
    RedMode red = RedMode::None;
    RedParams red_params{};
    std::vector<MatchRule> match;       // criteria, scanned from the LAST entry to the first
    bool low_latency = false;           // LLQ sub-pool member
};

struct QueueProfile {
    std::string name;
    QueueScheme scheme = QueueScheme::Fifo;
    std::int32_t default_queue = 0;
    std::int64_t aggregate_limit = 500;  // packets in all queues
    bool llq_pool = false;
    std::vector<QueueConfig> queues;
};

// The built-in profiles registered when no "QoS Attribute Config" node exists (spec 14.8).
QueueProfile default_profile_tos_based(QueueScheme scheme);
QueueProfile default_profile_protocol_based(QueueScheme scheme);
QueueProfile default_profile_port_based(QueueScheme scheme);
QueueProfile default_profile_fifo();
// Looks a built-in profile up by name ("ToS Based", "Protocol Based", "Port Based",
// "FIFO Profile"); nullopt when the name is unknown.
std::optional<QueueProfile> builtin_profile(std::string_view name, QueueScheme scheme);

enum class EnqueueVerdict : std::uint8_t { Accept, AcceptMarkCe, Drop };

struct QueuedPacket {
    packet::Packet pk;
    PacketInfo info{};
    SimTime arrival{};
    double virtual_arrival = 0;
    std::int32_t queue = 0;
};

// Queue-management object of one output interface (OPNET's oms_qm pool plus the IP hooks).
class QueueManager {
public:
    QueueManager() = default;
    // Holds a pointer into itself (the fallback buffer pool), so it never moves or copies.
    QueueManager(const QueueManager&) = delete;
    QueueManager& operator=(const QueueManager&) = delete;

    // `pool` is the node's shared buffer pool; nullptr gives this manager a private one, which
    // is what the analytic unit tests use.
    void configure(QueueProfile profile, double service_rate_bps, std::uint64_t max_buffer_bytes,
                   std::uint32_t mtu, BufferPool* pool = nullptr);
    const QueueProfile& profile() const { return profile_; }
    double service_rate() const { return service_rate_; }
    std::size_t queue_count() const { return queues_.size(); }

    // The LLQ policer's derived rate and bucket, for the tests that pin the conversion. They are
    // read-only and derived in configure(); nothing outside the policer uses them.
    double llq_rate_bytes_for(std::size_t i) const { return queues_.at(i).llq_rate_bytes; }
    std::uint64_t llq_burst_bytes_for(std::size_t i) const { return queues_.at(i).llq_burst_bytes; }

    // The queue a packet is classified into (spec 14.2).
    std::int32_t classify(const PacketInfo& p) const;

    // Runs the five enqueue checks of spec 14.3 and, on Accept, stores the packet.
    // `u` draws uniform [0,1) for RED; `busy` says whether the server is in service.
    EnqueueVerdict enqueue(packet::Packet pk, const PacketInfo& info, SimTime now, bool busy,
                           const std::function<double()>& u);

    // Picks the next queue by the configured discipline and removes its head.
    std::optional<QueuedPacket> dequeue(SimTime now);
    // Service time of a packet of `bits` at this interface.
    SimTime service_time(std::uint64_t bits) const;

    bool empty() const { return packets_ == 0; }
    std::size_t packets() const { return packets_; }
    std::uint64_t bytes() const { return bytes_; }
    std::size_t packets_in(std::int32_t q) const;
    std::uint64_t bytes_in(std::int32_t q) const;
    // Average queue size RED keeps for queue `q` (packets).
    double red_average(std::int32_t q) const;
    // Called when the server goes idle so RED's idle decay and the schedulers reset (spec 14.4).
    void server_idle(SimTime now);
    // Called on the service completion of the packet `dequeue` handed out last. This is where
    // WFQ raises the pool's virtual clock to that packet's finish time and where a queue that
    // ran empty stops counting towards the active weight (spec 14.4).
    void service_complete();
    // The virtual clock and the sum of the weights of the active queues (diagnostics/tests).
    double virtual_time() const { return virtual_time_; }
    double active_weight() const { return active_weight_; }

    // Per-queue counters the statistics of spec 14.5 are written from.
    struct Counters {
        std::uint64_t sent_packets = 0;
        std::uint64_t sent_bits = 0;
        std::uint64_t received_packets = 0;
        std::uint64_t received_bits = 0;
        std::uint64_t dropped_packets = 0;
        std::uint64_t dropped_bits = 0;
        double last_delay = 0;
    };
    const Counters& counters(std::int32_t q) const;

private:
    struct Queue {
        QueueConfig cfg{};
        std::deque<QueuedPacket> pk;
        // scheduler state
        double previous_finish = 0;
        double finish = -1;         // -1 = uncomputed
        std::uint64_t bytes_served = 0;  // custom queuing byte counter
        double counter = 0;         // WRR
        double deficit = 0;         // deficit schemes
        double quantum = 0;         // bytes per round (deficit schemes)
        double red_average = 0;
        SimTime idle_start{};
        bool was_idle = true;
        std::uint64_t tokens = 0;   // LLQ bucket
        SimTime token_update{};
        // The LLQ policer's rate is a BYTE RATE and its own quantity, not the scheduling weight:
        // the reference keeps the two in separate attribute structures (`llq_attribs_ptr` against
        // `attribs_ptr`, ip_qos_support.ex.c:788) and converts only the former
        // (ip_qos_llq_parameters_finalize, ip_qos_support.ex.c:3716-3768). Computed in configure()
        // from the ORIGINAL cfg.weight, because configure() rewrites that for the scheduler.
        double llq_rate_bytes = 0;
        std::uint64_t llq_burst_bytes = 0;
        Counters cnt{};
    };

    void reset_scheduler();
    void red_update(Queue& q, SimTime now);
    bool red_drop(const Queue& q, const PacketInfo& p, const std::function<double()>& u) const;
    bool llq_under_limit(Queue& q, const PacketInfo& p, SimTime now);
    double finish_time(const Queue& q) const;
    std::int32_t select_queue();

    QueueProfile profile_{};
    std::vector<Queue> queues_;
    std::vector<std::int32_t> priority_order_;  // PQ: queues by descending priority
    double service_rate_ = 1e6;
    std::uint64_t max_buffer_bytes_ = 1000000;
    std::uint32_t mtu_ = 1500;
    double total_weight_ = 0;
    double virtual_time_ = 0;
    // Sum of the weights of the active queues, kept incrementally: a queue stays active while
    // its packet is in service even though its backlog is empty, which a recomputation from the
    // backlogs cannot express (spec 14.4).
    double active_weight_ = 0;
    std::int32_t in_service_ = -1;  // the queue whose packet is being served, or -1
    SimTime last_event_{};
    std::int32_t current_ = 0;  // round-robin / deficit cursor
    std::size_t packets_ = 0;
    std::uint64_t bytes_ = 0;
    BufferPool own_pool_{};
    BufferPool* pool_ = &own_pool_;
    Counters zero_{};
};

// ---- CAR (committed access rate) policing, spec 14.7 ------------------------------------------
enum class CarAction : std::uint8_t { Transmit, Drop, Continue };

struct CarClass {
    std::vector<MatchRule> match;
    // The policer meters in BITS: `ip_qos_pk_info_get` hands the CAR limiter
    // `op_pk_total_size_get`, which is a bit count, and nothing divides it by 8 on the way (the
    // output-queue enqueue test does divide, which is what made this easy to get wrong).
    double average_rate = 0;          // bits/s  (`Average Rate`)
    double conform_burst = 0;         // bits    (`Conform Burst Size`)
    // bits (`Excess Burst Size`); a negative value means "same as the conform burst".
    double excess_burst = 0;
    CarAction conform_action = CarAction::Transmit;
    CarAction exceed_action = CarAction::Drop;
    std::int32_t conform_set_dscp = -1;
    std::int32_t conform_set_precedence = -1;
    std::int32_t exceed_set_dscp = -1;
    std::int32_t exceed_set_precedence = -1;
};

struct CarProfile {
    std::string name;
    std::vector<CarClass> classes;
};

// The built-in CAR profiles of spec 14.7 ("All Traffic Limit", "HTTP Traffic Limit").
CarProfile builtin_car_all_traffic();
CarProfile builtin_car_http();

enum class CarVerdict : std::uint8_t { Keep, Drop };

// One token bucket per class. Debt state starts at 0 (OPNET leaves it uninitialised; spec 20.17).
class CarPolicer {
public:
    struct State;
    void configure(CarProfile profile);
    const CarProfile& profile() const { return profile_; }
    // Runs the profile over `p`; may rewrite `p.tos` through a set-DSCP/precedence action.
    CarVerdict apply(PacketInfo& p, SimTime now);
    // Diagnostics for the tests: the state of class `k` after the last packet.
    struct State {
        double tokens = 0;
        SimTime last_update{};
        double actual_debt = 0;
        double compounded_debt = 0;
    };
    const State& state(std::size_t k) const { return state_.at(k); }

private:
    CarProfile profile_{};
    std::vector<State> state_;
};

// Rewrites the ToS byte the way a set-DSCP / set-precedence action does.
std::uint32_t apply_dscp(std::uint32_t tos, std::int32_t dscp);
std::uint32_t apply_precedence(std::uint32_t tos, std::int32_t precedence);

}  // namespace netlab::ip
