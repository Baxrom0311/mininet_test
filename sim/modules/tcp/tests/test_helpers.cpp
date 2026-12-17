#include "test_helpers.hpp"

#include <algorithm>
#include <utility>

namespace netlab::tcp::testing {

using namespace netlab::process;
using namespace netlab::process::kp;

// ---- application ---------------------------------------------------------------------------------

const FsmDef& TestApp::table() {
    static const FsmDef def = [] {
        FsmDef d;
        d.model = "tcp_test_app";
        d.initial = "init";
        d.states = {{"init", true, "app_init", "", ""}, {"wait", false, "", "app_event", ""}};
        d.transitions = {{"init", "wait", "default", "", "tr_0"}, {"wait", "wait", "", "", "tr_1"}};
        d.intrpts.begsim = true;
        return d;
    }();
    return def;
}

void TestApp::bind(Binder& b) {
    b.exec("app_init", &TestApp::init_enter);
    b.exec("app_event", &TestApp::event_exit);
}

void TestApp::record(const std::string& what, int status, std::uint64_t bytes) {
    if (!script_->log) return;
    AppEvent e;
    e.time = module().now();
    e.module = module().hname();
    e.what = what;
    e.status = status;
    e.conn_id = conn_.conn_id;
    e.bytes = bytes;
    std::lock_guard lk(log_mutex());
    script_->log->push_back(std::move(e));
}

void TestApp::init_enter() {
    (void)api_.attach();
    for (std::size_t i = 0; i < script_->actions.size(); ++i)
        (void)op_intrpt_schedule_self(script_->actions[i].at, static_cast<int>(i));
}

void TestApp::do_action(const AppAction& a) {
    switch (a.kind) {
        case AppAction::Kind::listen: {
            TcpApi::OpenOptions o;
            o.local_port = script_->local_port;
            // `flags != 0`: a passive open that names the peer, so a later SEND can turn the
            // connection into an active one (the arc LISTEN -> SYN_SENT on SEND).
            o.rem_port = a.flags != 0 ? script_->rem_port : TCPC_PORT_UNSPEC;
            if (a.flags != 0) o.rem_addr = script_->rem_addr;
            o.local_addr = script_->local_addr;
            if (auto c = api_.open(false, o)) {
                conn_ = *c;
                record("listen");
            }
            break;
        }
        case AppAction::Kind::open: {
            TcpApi::OpenOptions o;
            o.local_port = script_->local_port;
            o.rem_port = script_->rem_port;
            o.rem_addr = script_->rem_addr;
            o.local_addr = script_->local_addr;
            if (auto c = api_.open(true, o)) {
                conn_ = *c;
                record("open");
            }
            break;
        }
        case AppAction::Kind::send: {
            for (int i = 0; i < a.count; ++i) {
                auto pk = op_pk_create(static_cast<std::uint64_t>(a.bytes) * 8);
                if (!pk) break;
                (void)api_.send(conn_, std::move(*pk), a.flags, (a.flags & TCPC_OPT_URG) != 0 ? 1 : 0);
            }
            break;
        }
        case AppAction::Kind::close: (void)api_.close(conn_); break;
        case AppAction::Kind::abort: (void)api_.abort(conn_); break;
        case AppAction::Kind::receive: (void)api_.receive(conn_, a.count); break;
    }
}

void TestApp::receive_soon() { (void)op_intrpt_schedule_self(module().now(), kDeferredReceive); }

void TestApp::event_exit() {
    const Interrupt& in = intrpt();
    if (in.type == IntrptType::Self) {
        if (in.code == kDeferredReceive) {
            (void)api_.receive(conn_, 1);
            return;
        }
        const std::size_t i = static_cast<std::size_t>(in.code);
        if (i < script_->actions.size()) do_action(script_->actions[i]);
        return;
    }
    if (in.type == IntrptType::Remote && in.code == TCPC_IND_CONNECT_REQUEST && in.ici) {
        // Connection indication at a listener; the application may reject it.
        if (script_->reject_connections) ici_reply_int(*in.ici, "accept status", TCPC_IND_CONNXN_REJECT);
        conn_.conn_id = static_cast<int>(in.ici->get_int("conn id").value_or(0));
        record("open_ind");
        return;
    }
    if (in.type == IntrptType::Remote && in.ici) {
        const int status = static_cast<int>(in.ici->get_int("status").value_or(0));
        switch (status) {
            case TCPC_IND_ESTAB:
                record("estab", status);
                if (script_->auto_receive) receive_soon();
                break;
            case TCPC_IND_CLOSED: record("closed", status); break;
            case TCPC_IND_ABORTED: record("aborted", status); break;
            case TCPC_IND_FIN_RECEIVED: record("fin_received", status); break;
            default: record("status", status); break;
        }
        return;
    }
    if (in.type == IntrptType::Stream) {
        int count = 1;
        if (in.ici) count = static_cast<int>(in.ici->get_int("packet count").value_or(1));
        std::uint64_t bytes = 0;
        std::uint64_t packets = 0;
        for (int i = 0; i < count; ++i) {
            auto pk = op_pk_get(in.strm);
            if (!pk) break;
            bytes += (pk->size_bits() + 7) / 8;
            ++packets;
            (void)op_pk_destroy(*pk);
        }
        if (script_->bytes_received) script_->bytes_received->fetch_add(bytes, std::memory_order_relaxed);
        if (script_->packets_received) script_->packets_received->fetch_add(packets, std::memory_order_relaxed);
        record("data", 0, bytes);
        if (script_->auto_receive) (void)api_.receive(conn_, 1);
        return;
    }
}

// ---- IP relay -------------------------------------------------------------------------------------

const FsmDef& TestIp::table() {
    static const FsmDef def = [] {
        FsmDef d;
        d.model = "tcp_test_ip";
        d.initial = "init";
        d.states = {{"init", true, "ip_init", "", ""}, {"wait", false, "", "ip_event", ""}};
        d.transitions = {{"init", "wait", "default", "", "tr_0"}, {"wait", "wait", "", "", "tr_1"}};
        d.intrpts.begsim = true;
        d.attributes = {AttrDef{"ip address", AttrValue{std::int64_t{0}}, "", "IPv4 address of this node", {}}};
        return d;
    }();
    return def;
}

void TestIp::bind(Binder& b) {
    b.exec("ip_init", &TestIp::init_enter);
    b.exec("ip_event", &TestIp::event_exit);
}

void TestIp::init_enter() {
    if (auto v = op_ima_obj_attr_get_int32(module().objid(), "ip address"))
        addr_ = static_cast<std::uint32_t>(*v);
    for (std::size_t i = 0; i < module().out_streams().size(); ++i)
        if (module().out_streams()[i].dest_module != process::kInvalidObjId && i != 0)
            out_peer_ = static_cast<int>(i);
}

void TestIp::event_exit() {
    const Interrupt& in = intrpt();
    if (in.type != IntrptType::Stream) return;
    auto pk = op_pk_get(in.strm);
    if (!pk) return;
    const SegFields f = read_segment(*pk);
    if (in.strm == 0) {
        // From the local TCP module: route it to the destination node's IP module.
        std::uint32_t dest = 0, src = addr_;
        if (in.ici) {
            // The shared `inet_encap_req` carries addresses as canonical text (the reference
            // declares them InetT_Address structures), so this stand-in for ip_encap reads them
            // the way the real one does.
            const auto addr_of = [&](std::string_view field) -> std::uint32_t {
                auto t = in.ici->get_string(field);
                if (!t || t->empty()) return 0;
                auto a = netaddr::Ipv4Address::parse(*t);
                return a ? a->value() : 0;
            };
            dest = addr_of("dest_addr");
            const std::uint32_t s = addr_of("src_addr");
            if (s != 0) src = s;
        }
        const bool drop = script_->drop && script_->drop(module().objid(), f);
        if (script_->trace) {
            SegRecord r;
            r.time = module().now();
            r.from = module().objid();
            r.src_port = f.src_port;
            r.dest_port = f.dest_port;
            r.seq = f.seq;
            r.ack = f.ack;
            r.flags = f.flags;
            r.data_len = f.data_len;
            r.win = f.rcv_win;
            r.bytes = (pk->size_bits() + 7) / 8;
            r.dropped = drop;
            if (in.ici) r.ecn_request = static_cast<int>(in.ici->get_int("ECN").value_or(-1));
            std::lock_guard lk(log_mutex());
            script_->trace->push_back(r);
        }
        if (drop) {
            script_->dropped.fetch_add(1, std::memory_order_relaxed);
            (void)op_pk_destroy(*pk);
            return;
        }
        auto it = script_->routes.find(dest);
        if (it == script_->routes.end() || out_peer_ < 0) {
            (void)op_pk_destroy(*pk);
            return;
        }
        auto ind = op_ici_create(kEncapIndIci);
        if (!ind) {
            (void)op_pk_destroy(*pk);
            return;
        }
        (void)ind->set_string("src_addr", netaddr::Ipv4Address{src}.to_string());
        (void)ind->set_string("dest_addr", netaddr::Ipv4Address{dest}.to_string());
        (void)ind->set_string("interface_received", "");
        (void)ind->set_int("congestion_experienced",
                           script_->mark_ce && script_->mark_ce(module().objid(), f) ? 1 : 0);
        (void)ind->set_int("Type of Service", 0);
        (void)ind->set_int("vrf_index", -1);
        (void)op_ici_install(*ind);
        const SimTime extra = script_->extra_delay ? script_->extra_delay(module().objid(), f) : SimTime{};
        if (extra > SimTime{})
            (void)op_pk_send_delayed(std::move(*pk), out_peer_, extra);
        else
            (void)op_pk_send(std::move(*pk), out_peer_);
        (void)op_ici_install(std::nullopt);
        (void)op_ici_destroy(*ind);
        return;
    }
    // From the peer IP module: hand it to the local TCP module with the indication ICI. The send
    // is scheduled (zero delay), not forced: TCP answers with a forced send back into this
    // module, which the kernel would refuse while this process is still on the invocation stack.
    if (in.ici) (void)op_ici_install(*in.ici);
    (void)op_pk_send(std::move(*pk), 0);
    (void)op_ici_install(std::nullopt);
}

// ---- builder ---------------------------------------------------------------------------------------

NetBuilder::NetBuilder(NetworkConfig cfg) : net_(std::make_unique<Network>(cfg)) {
    register_tcp(*net_);
}

int NetBuilder::add_node(const std::string& name, netaddr::Ipv4Address addr, AppScript script,
                         const std::string& preset,
                         const std::vector<std::pair<std::string, AttrValue>>& tcp_attrs,
                         kernel::PartitionId partition) {
    Endpoint e;
    e.addr = addr;
    e.node = *net_->add_node(name, partition);
    e.script = std::make_shared<AppScript>(std::move(script));
    if (e.script->local_addr.is_unspecified()) e.script->local_addr = addr;

    // The TCP module is created first so that its objid (and therefore its event order at time 0)
    // comes before the application's.
    ModuleAttrs tcp_attrs_m;
    tcp_attrs_m.process_model = "tcp_manager_v3";
    e.tcp = *net_->add_module(e.node, "tcp", ModuleKind::Processor, tcp_attrs_m);
    net_->set_attr(e.tcp, "TCP Parameters", AttrValue{preset});
    for (const auto& [n, v] : tcp_attrs) net_->set_attr(e.tcp, n, v);

    auto ip_script = ip_;
    (void)net_->models().add("tcp_test_ip_" + name,
                             [ip_script] { return std::unique_ptr<Process>(std::make_unique<TestIp>(ip_script)); });
    ModuleAttrs ip_attrs;
    ip_attrs.process_model = "tcp_test_ip_" + name;
    e.ip = *net_->add_module(e.node, "ip", ModuleKind::Processor, ip_attrs);
    net_->set_attr(e.ip, "ip address", AttrValue{static_cast<std::int64_t>(addr.value())});

    auto app_script = e.script;
    (void)net_->models().add("tcp_test_app_" + name,
                             [app_script] { return std::unique_ptr<Process>(std::make_unique<TestApp>(app_script)); });
    ModuleAttrs app_attrs;
    app_attrs.process_model = "tcp_test_app_" + name;
    e.app = *net_->add_module(e.node, "app", ModuleKind::Processor, app_attrs);

    // app <-> tcp (application stream index 1 at the TCP side), tcp <-> ip (stream 0).
    (void)net_->add_stream(e.app, e.tcp, StreamAttrs{0, 1, SimTime{}, IntrptMethod::Scheduled});
    (void)net_->add_stream(e.tcp, e.app, StreamAttrs{1, 0, SimTime{}, IntrptMethod::Scheduled});
    (void)net_->add_stream(e.tcp, e.ip, StreamAttrs{0, 0, SimTime{}, IntrptMethod::Scheduled});
    (void)net_->add_stream(e.ip, e.tcp, StreamAttrs{0, 0, SimTime{}, IntrptMethod::Scheduled});
    ip_->routes[addr.value()] = e.ip;
    ends_.push_back(e);
    return static_cast<int>(ends_.size()) - 1;
}

void NetBuilder::link(int a, int b, SimTime delay) {
    const Endpoint& ea = ends_[static_cast<std::size_t>(a)];
    const Endpoint& eb = ends_[static_cast<std::size_t>(b)];
    (void)net_->add_stream(ea.ip, eb.ip, StreamAttrs{1, 1, delay, IntrptMethod::Scheduled});
    (void)net_->add_stream(eb.ip, ea.ip, StreamAttrs{1, 1, delay, IntrptMethod::Scheduled});
}

std::vector<Sample> NetBuilder::stat(int endpoint, std::string_view name, int index) const {
    const auto* v = net_->local_stat(ends_[static_cast<std::size_t>(endpoint)].tcp, name, index);
    return v ? *v : std::vector<Sample>{};
}
bool NetBuilder::stat_registered(int endpoint, std::string_view name, int index) const {
    const ProcessorModule* m = net_->module(ends_[static_cast<std::size_t>(endpoint)].tcp);
    return m && m->find_stat(name, index, StatScope::Local) != nullptr;
}

std::string NetBuilder::stat_annotation(int endpoint, std::string_view name, int index) const {
    const ProcessorModule* m = net_->module(ends_[static_cast<std::size_t>(endpoint)].tcp);
    if (!m) return {};
    const auto* rec = m->find_stat(name, index, StatScope::Local);
    return rec ? rec->annotation : std::string{};
}

double NetBuilder::stat_sum(int endpoint, std::string_view name, int index) const {
    double sum = 0;
    for (const Sample& s : stat(endpoint, name, index)) sum += s.value;
    return sum;
}
std::size_t NetBuilder::stat_count(int endpoint, std::string_view name, int index) const {
    return stat(endpoint, name, index).size();
}
double NetBuilder::stat_last(int endpoint, std::string_view name, int index) const {
    auto v = stat(endpoint, name, index);
    return v.empty() ? 0.0 : v.back().value;
}

std::unique_ptr<Scenario> make_scenario(const ScenarioOpts& o) {
    constexpr std::uint32_t kClientIp = 0xC0A80001;  // 192.168.0.1
    constexpr std::uint32_t kServerIp = 0xC0A80002;  // 192.168.0.2
    auto s = std::make_unique<Scenario>();
    s->b = std::make_unique<NetBuilder>(o.config);
    s->b->ip()->trace = &s->trace;

    AppScript client;
    client.actions = o.client_actions;
    client.local_port = TCPC_PORT_UNSPEC;
    client.rem_port = o.server_port;
    client.rem_addr = netaddr::Ipv4Address{kServerIp};
    client.log = &s->log;
    client.auto_receive = o.client_auto_receive;
    AppScript server;
    server.actions = o.server_actions;
    server.local_port = o.server_port;
    server.log = &s->log;
    server.auto_receive = o.server_auto_receive;
    server.reject_connections = o.reject_connections;
    server.bytes_received = &s->rx_bytes;
    server.packets_received = &s->rx_packets;

    s->client = s->b->add_node("client", netaddr::Ipv4Address{kClientIp}, std::move(client), o.client_preset,
                               o.client_attrs, 0);
    s->server = s->b->add_node("server", netaddr::Ipv4Address{kServerIp}, std::move(server), o.server_preset,
                               o.server_attrs, o.server_partition);
    for (const auto& [n, v] : o.client_node_attrs) s->b->net().set_attr(s->b->at(s->client).node, n, v);
    for (const auto& [n, v] : o.server_node_attrs) s->b->net().set_attr(s->b->at(s->server).node, n, v);
    s->b->link(s->client, s->server, o.delay);
    s->client_ip = s->b->at(s->client).ip;
    s->server_ip = s->b->at(s->server).ip;
    return s;
}

std::vector<SegRecord> segs_from(const Scenario& s, bool client) {
    const ObjId from = client ? s.client_ip : s.server_ip;
    return filter(s.trace, [from](const SegRecord& r) { return r.from == from; });
}

std::vector<SegRecord> data_segs_from(const Scenario& s, bool client) {
    const ObjId from = client ? s.client_ip : s.server_ip;
    return filter(s.trace, [from](const SegRecord& r) {
        if (r.from != from) return false;
        std::uint32_t len = r.data_len;
        if (has_flags(r, flag::syn) && len > 0) --len;
        if (has_flags(r, flag::fin) && len > 0) --len;
        return len > 0;
    });
}

std::vector<SegRecord> pure_acks_from(const Scenario& s, bool client) {
    const ObjId from = client ? s.client_ip : s.server_ip;
    return filter(s.trace, [from](const SegRecord& r) {
        return r.from == from && r.data_len == 0 && has_flags(r, flag::ack) && !has_flags(r, flag::syn) &&
               !has_flags(r, flag::fin) && !has_flags(r, flag::rst);
    });
}

std::vector<AppEvent> events_of(const Scenario& s, std::string_view what) {
    std::vector<AppEvent> out;
    for (const AppEvent& e : s.log)
        if (e.what == what) out.push_back(e);
    return out;
}

std::string describe(const SegRecord& r) {
    std::string flags;
    if (r.flags & flag::syn) flags += "S";
    if (r.flags & flag::fin) flags += "F";
    if (r.flags & flag::rst) flags += "R";
    if (r.flags & flag::psh) flags += "P";
    if (r.flags & flag::ack) flags += "A";
    if (r.flags & flag::urg) flags += "U";
    if (r.flags & flag::ece) flags += "E";
    if (r.flags & flag::cwr) flags += "C";
    return std::to_string(r.time.ps()) + "ps mod=" + std::to_string(r.from) + " " + std::to_string(r.src_port) + "->" +
           std::to_string(r.dest_port) + " seq=" + std::to_string(r.seq) + " ack=" + std::to_string(r.ack) + " [" +
           flags + "] len=" + std::to_string(r.data_len) + " win=" + std::to_string(r.win) +
           " bytes=" + std::to_string(r.bytes) + (r.dropped ? " DROPPED" : "");
}

std::vector<SegRecord> filter(const std::vector<SegRecord>& trace,
                              const std::function<bool(const SegRecord&)>& pred) {
    std::vector<SegRecord> out;
    for (const SegRecord& r : trace)
        if (pred(r)) out.push_back(r);
    return out;
}

bool has_flags(const SegRecord& r, std::uint32_t f) { return (r.flags & f) == f; }

}  // namespace netlab::tcp::testing
