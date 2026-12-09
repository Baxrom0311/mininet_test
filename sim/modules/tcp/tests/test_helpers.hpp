#pragma once
// Test harness: a scripted application process on the TCP API, a minimal IP relay that carries
// segments between nodes (with scripted drops, reordering and CE marking) and a builder for
// small networks of such nodes.
#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "netlab/netaddr/ipv4.hpp"
#include "netlab/process/kp.hpp"
#include "netlab/process/module.hpp"
#include "netlab/process/process.hpp"
#include "netlab/tcp/api.hpp"
#include "netlab/tcp/conn.hpp"
#include "netlab/tcp/formats.hpp"
#include "netlab/tcp/manager.hpp"
#include "netlab/tcp/tcp.hpp"

namespace netlab::tcp::testing {

inline SimTime sec(double s) { return SimTime::from_seconds(s); }
inline SimTime ms(std::int64_t v) { return SimTime::from_ms(v); }
inline SimTime us(std::int64_t v) { return SimTime::from_us(v); }

inline std::mutex& log_mutex() {
    static std::mutex m;
    return m;
}

// ---- application script -------------------------------------------------------------------------

struct AppAction {
    SimTime at{};
    enum class Kind { listen, open, send, close, abort, receive } kind = Kind::open;
    std::uint32_t bytes = 0;  // send
    int flags = 0;            // send: TCPC_OPT_FIN / TCPC_OPT_URG
    int count = 1;            // send: how many packets; receive: credits
};

struct AppEvent {
    SimTime time{};
    std::string module;
    std::string what;  // "estab", "closed", "aborted", "fin_received", "open_ind", "data", "open"
    int status = 0;
    int conn_id = 0;
    std::uint64_t bytes = 0;
};

struct AppScript {
    std::vector<AppAction> actions;
    bool auto_receive = true;  // RECEIVE(1) on ESTAB and after every delivery
    int local_port = kEphemeralPortBase;
    int rem_port = TCPC_PORT_UNSPEC;
    netaddr::Ipv4Address rem_addr{};
    netaddr::Ipv4Address local_addr{};
    bool reject_connections = false;
    std::vector<AppEvent>* log = nullptr;
    std::atomic<std::uint64_t>* bytes_received = nullptr;
    std::atomic<std::uint64_t>* packets_received = nullptr;
};

class TestApp final : public process::Process {
public:
    explicit TestApp(std::shared_ptr<AppScript> s) : script_(std::move(s)) {}
    static const process::FsmDef& table();
    const process::FsmDef& fsm() const override { return table(); }
    void bind(process::Binder& b) override;

    // Our FSM engine refuses a re-entrant invocation, so a command issued while TCP has invoked
    // us (a forced status indication) is deferred to a self interrupt at the same simulation
    // time. Simulation-time results are unaffected; only the event order inside the instant is.
    static constexpr int kDeferredReceive = 1'000'000;

private:
    void init_enter();
    void event_exit();
    void do_action(const AppAction& a);
    void record(const std::string& what, int status = 0, std::uint64_t bytes = 0);
    void receive_soon();

    std::shared_ptr<AppScript> script_;
    TcpApi api_;
    TcpApi::Connection conn_{};
};

// ---- IP relay ------------------------------------------------------------------------------------

struct SegRecord {
    SimTime time{};
    process::ObjId from = process::kInvalidObjId;
    int src_port = 0, dest_port = 0;
    Seq seq = 0, ack = 0;
    std::uint32_t flags = 0, data_len = 0, win = 0;
    std::uint64_t bytes = 0;  // on-wire size of the segment
    bool dropped = false;
    // What TCP asked IP for in `inet_encap_req.ECN` (1 = mark the datagram ECT); -1 if the
    // request ICI was missing.
    int ecn_request = -1;
};

struct IpScript {
    std::map<std::uint32_t, process::ObjId> routes;  // destination address -> IP module objid
    // Called for every segment leaving an IP module; true drops it.
    std::function<bool(process::ObjId from, const SegFields&)> drop;
    // Called for every segment leaving an IP module; true marks it congestion-experienced.
    std::function<bool(process::ObjId from, const SegFields&)> mark_ce;
    // Extra delay on top of the link delay, per segment: a non-zero value reorders this segment
    // behind the ones that follow it.
    std::function<SimTime(process::ObjId from, const SegFields&)> extra_delay;
    std::vector<SegRecord>* trace = nullptr;
    std::atomic<int> dropped{0};
};

class TestIp final : public process::Process {
public:
    explicit TestIp(std::shared_ptr<IpScript> s) : script_(std::move(s)) {}
    static const process::FsmDef& table();
    const process::FsmDef& fsm() const override { return table(); }
    void bind(process::Binder& b) override;

private:
    void init_enter();
    void event_exit();

    std::shared_ptr<IpScript> script_;
    std::uint32_t addr_ = 0;
    int out_peer_ = -1;
};

// ---- builder --------------------------------------------------------------------------------------

struct Endpoint {
    process::ObjId node = process::kInvalidObjId;
    process::ObjId app = process::kInvalidObjId;
    process::ObjId tcp = process::kInvalidObjId;
    process::ObjId ip = process::kInvalidObjId;
    netaddr::Ipv4Address addr{};
    std::shared_ptr<AppScript> script;
};

class NetBuilder {
public:
    explicit NetBuilder(process::NetworkConfig cfg);

    int add_node(const std::string& name, netaddr::Ipv4Address addr, AppScript script,
                 const std::string& preset = "Default",
                 const std::vector<std::pair<std::string, process::AttrValue>>& tcp_attrs = {},
                 kernel::PartitionId partition = 0);
    void link(int a, int b, SimTime delay);
    process::Network& net() { return *net_; }
    const Endpoint& at(int i) const { return ends_[static_cast<std::size_t>(i)]; }
    std::shared_ptr<IpScript> ip() { return ip_; }
    process::KpStatus run(SimTime until) { return net_->run_until(until); }
    process::KpStatus fail(process::ObjId obj, SimTime at) { return net_->fail(obj, at); }
    process::KpStatus recover(process::ObjId obj, SimTime at) { return net_->recover(obj, at); }

    // Statistic helpers.
    std::vector<process::Sample> stat(int endpoint, std::string_view name, int index = process::kStatIndexNone) const;
    bool stat_registered(int endpoint, std::string_view name, int index = process::kStatIndexNone) const;
    std::string stat_annotation(int endpoint, std::string_view name, int index = process::kStatIndexNone) const;
    double stat_sum(int endpoint, std::string_view name, int index = process::kStatIndexNone) const;
    std::size_t stat_count(int endpoint, std::string_view name, int index = process::kStatIndexNone) const;
    double stat_last(int endpoint, std::string_view name, int index = process::kStatIndexNone) const;

private:
    std::unique_ptr<process::Network> net_;
    std::vector<Endpoint> ends_;
    std::shared_ptr<IpScript> ip_ = std::make_shared<IpScript>();
};

// ---- ready-made client/server scenario -----------------------------------------------------------

struct Scenario {
    std::vector<AppEvent> log;
    std::vector<SegRecord> trace;
    std::unique_ptr<NetBuilder> b;
    int client = 0, server = 0;
    std::atomic<std::uint64_t> rx_bytes{0};
    std::atomic<std::uint64_t> rx_packets{0};
    process::ObjId client_ip = process::kInvalidObjId;
    process::ObjId server_ip = process::kInvalidObjId;
};

struct ScenarioOpts {
    SimTime delay = ms(50);
    std::vector<AppAction> client_actions;
    std::vector<AppAction> server_actions;
    std::string client_preset = "Default";
    std::string server_preset = "Default";
    std::vector<std::pair<std::string, process::AttrValue>> client_attrs;
    std::vector<std::pair<std::string, process::AttrValue>> server_attrs;
    std::vector<std::pair<std::string, process::AttrValue>> client_node_attrs;
    std::vector<std::pair<std::string, process::AttrValue>> server_node_attrs;
    bool server_auto_receive = true;
    bool client_auto_receive = true;
    bool reject_connections = false;
    int server_port = 80;
    process::NetworkConfig config{.seed = 1};
    kernel::PartitionId server_partition = 0;
};

std::unique_ptr<Scenario> make_scenario(const ScenarioOpts& o);

// Client-side and server-side views of a trace.
std::vector<SegRecord> segs_from(const Scenario& s, bool client);
std::vector<SegRecord> data_segs_from(const Scenario& s, bool client);
std::vector<SegRecord> pure_acks_from(const Scenario& s, bool client);
std::vector<AppEvent> events_of(const Scenario& s, std::string_view what);

// One line describing a traced segment (test diagnostics).
std::string describe(const SegRecord& r);

// Segments of a trace that match a predicate.
std::vector<SegRecord> filter(const std::vector<SegRecord>& trace,
                              const std::function<bool(const SegRecord&)>& pred);
bool has_flags(const SegRecord& r, std::uint32_t f);

}  // namespace netlab::tcp::testing
