#pragma once
// The IP process models, written on the netlab::process engine exactly as OPNET writes them:
// a static FSM table plus executives bound by name, talking to the kernel only through the
// op_* KP layer.
//
//   ip_dispatch           the root IP process (spec 6)
//   ip_rte_central_cpu    the forwarding CPU of the Central Processing scheme (spec 12.1)
//   ip_output_iface       one per interface with a queuing scheme (spec 14.1)
//   ip_icmp               echo request/reply and the ping specifications (spec 15)
//   ip_encap_v4           the protocol multiplexer between IP and the transports (spec 7)
#include <cstdint>
#include <deque>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "netlab/process/kp.hpp"
#include "netlab/process/process.hpp"
#include "netlab/ip/config.hpp"
#include "netlab/ip/forwarding.hpp"
#include "netlab/ip/module_data.hpp"
#include "netlab/ip/qos.hpp"

namespace netlab::ip {

inline constexpr std::string_view kModelDispatch = "ip_dispatch";
inline constexpr std::string_view kModelCentralCpu = "ip_rte_central_cpu";
inline constexpr std::string_view kModelOutputIface = "ip_output_iface";
inline constexpr std::string_view kModelIcmp = "ip_icmp";
inline constexpr std::string_view kModelEncap = "ip_encap_v4";

// Interrupt codes the children use among themselves.
inline constexpr int kCodeCpuServiceDone = 1;
inline constexpr int kCodeQueueServiceDone = 2;
inline constexpr int kCodeIcmpRequest = 100;  // + specification index

// ---- ip_dispatch -----------------------------------------------------------------------------
class IpDispatch final : public process::Process {
public:
    static const process::FsmDef& table();
    const process::FsmDef& fsm() const override { return table(); }
    void bind(process::Binder& b) override;

    ModuleData& data() { return *md_; }
    const ModuleData& data() const { return *md_; }

private:
    // phases
    void init_enter();
    void phase_schedule();
    void wait_exit();
    void phase2_exit();
    void distribute_routing_info();
    void wake_routing_protocols();
    void init_too_exit();
    void inactive_enter();
    void inactive_default();
    // idle
    void idle_exit();
    // conditions
    bool self_notification() const;
    bool is_inactive() const;
    bool child_invocation() const;
    bool stream_interrupt() const;
    bool fail_rec() const;
    bool reassembly_flush_due() const;
    // work
    void discover_streams();
    void build_interface_table(const NodeIpConfig& cfg);
    void insert_connected_routes();
    void remove_connected_routes(std::int32_t iface);
    void add_connected_routes(std::int32_t iface);
    void parse_static_routes(const NodeIpConfig& cfg);
    void process_default_route(const NodeIpConfig& cfg);
    void create_children();
    void forward_packet(packet::Packet pk);
    void deliver_up(packet::Packet pk);
    void handle_stream(int instrm);
    void handle_fail_rec();
    void publish_registry();

    std::unique_ptr<ModuleData> md_;
    NodeIpConfig cfg_{};
    // Discovered (in, out) stream index per `Interface Information` row.
    std::vector<std::pair<std::int32_t, std::int32_t>> iface_streams_;
    int phase_ = 0;
};

// ---- ip_rte_central_cpu ------------------------------------------------------------------------
class IpRteCentralCpu final : public process::Process {
public:
    static const process::FsmDef& table();
    const process::FsmDef& fsm() const override { return table(); }
    void bind(process::Binder& b) override;

private:
    void init_exit();
    void arrival_exit();
    void send_head_exit();
    void start_processing_exit();
    bool processing_done() const;
    bool incoming_packet() const;
    bool finite_rate() const;
    bool can_start() const;
    bool buffer_not_empty() const;

    ModuleData* md_ = nullptr;
    std::deque<packet::Packet> buffer_;
    std::uint64_t buffer_bytes_ = 0;
    bool cpu_busy_ = false;
};

// ---- ip_output_iface ---------------------------------------------------------------------------
class IpOutputIface final : public process::Process {
public:
    static const process::FsmDef& table();
    const process::FsmDef& fsm() const override { return table(); }
    void bind(process::Binder& b) override;

    const QueueManager& queues() const { return qm_; }

private:
    void do_init();
    void allocate_buffers();
    void idle_exit();
    void enqueue_packet(packet::Packet pk);
    void extract_and_send();
    void send_now(QueuedPacket qp);
    void write_occupancy(std::int32_t queue);

    ModuleData* md_ = nullptr;
    std::int32_t iface_ = kIfaceInvalid;
    QueueManager qm_{};
    bool busy_ = false;
    // The eleven per-queue `IP Interface` statistics of spec 14.5, one handle per queue each.
    std::vector<process::Stathandle> delay_stats_, delay_dev_stats_, sent_pkts_, sent_bits_, dropped_pkts_,
        dropped_bits_, rcvd_pkts_, rcvd_bits_, usage_pkts_, usage_bytes_, red_avg_;
    // Running mean of the queuing delay per queue, for the delay-deviation statistic.
    std::vector<double> delay_mean_;
    std::vector<std::uint64_t> delay_count_;
};

// ---- ip_icmp -----------------------------------------------------------------------------------
class IpIcmp final : public process::Process {
public:
    static const process::FsmDef& table();
    const process::FsmDef& fsm() const override { return table(); }
    void bind(process::Binder& b) override;

private:
    struct Spec {
        PingDemand demand{};
        PingPattern pattern{};
        std::uint32_t sent = 0;
        std::uint32_t sequence = 0;
        std::int32_t sessions = 1;
        bool timeout_set = false;
        process::Evhandle timeout{};
        process::Stathandle requests{}, replies{}, response{};
    };

    void init_exit();
    void wait_exit();
    void request_gen_enter();
    void request_rcvd_enter();
    void reply_received_enter();
    bool is_request_gen() const;
    bool is_request_rcvd() const;
    bool is_reply_rcvd() const;
    bool is_reply_handover() const;
    void reply_handover_enter();
    void inject(packet::Packet pk);

    ModuleData* md_ = nullptr;
    std::vector<Spec> specs_;
    std::int32_t current_ = -1;
    std::optional<packet::Packet> pending_;   // the packet handed in by the parent
    // Replies waiting for their hand-over event. OPNET schedules one procedure interrupt per
    // answered request, so several requests delivered in the same instant each keep their reply;
    // FIFO order is the order the hand-over interrupts run in.
    std::deque<packet::Packet> replies_;
    std::optional<IcmpEcho> echo_;
};

// ---- ip_encap_v4 -------------------------------------------------------------------------------
class IpEncap final : public process::Process {
public:
    static const process::FsmDef& table();
    const process::FsmDef& fsm() const override { return table(); }
    void bind(process::Binder& b) override;

    // Protocol number of a registered protocol name, or proto::unspecified.
    static std::int32_t protocol_number(std::string_view name);

private:
    struct Neighbour {
        std::int32_t protocol = proto::unspecified;
        std::string name;
        std::int32_t in_strm = kPortNumInvalid;
        std::int32_t out_strm = kPortNumInvalid;
    };

    void init_enter();
    void demux_enter();
    void encap_enter();
    void decap_enter();
    bool from_network() const;
    bool from_transport() const;

    const Neighbour* by_in_stream(std::int32_t strm) const;
    const Neighbour* by_protocol(std::int32_t protocol) const;

    std::vector<Neighbour> neighbours_;
    std::int32_t instrm_from_network_ = 0;
    std::int32_t outstrm_to_network_ = 0;
    bool gateway_ = false;
    bool discovered_ = false;
};

// Registers all five models under their OPNET names, plus the packet and ICI formats.
void register_models(process::Network& net);

// Code that injects an interface (link) failure or recovery from outside a run. Our Network has
// no link objects to fail, so the observer's -9001/-9002 events are injected as remote
// interrupts carrying the interface index in the code (spec 20.25).
inline constexpr int kCodeIfaceEventBase = -30000;
constexpr int iface_event_code(std::int32_t iface, bool fail) {
    return kCodeIfaceEventBase - 2 * iface - (fail ? 0 : 1);
}
constexpr bool is_iface_event_code(int code) { return code <= kCodeIfaceEventBase && code > kCodeIfaceEventBase - 2048; }
constexpr std::int32_t iface_of_event_code(int code) { return static_cast<std::int32_t>((kCodeIfaceEventBase - code) / 2); }
constexpr bool is_fail_event_code(int code) { return ((kCodeIfaceEventBase - code) % 2) == 0; }
process::KpStatus post_iface_event(process::Network& net, process::ObjId ip_module, std::int32_t iface, bool fail,
                                   SimTime at);

}  // namespace netlab::ip
