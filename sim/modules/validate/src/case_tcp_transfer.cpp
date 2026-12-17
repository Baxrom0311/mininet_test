#include "case_tcp_transfer.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "netlab/netaddr/ipv4.hpp"
#include "netlab/process/kp.hpp"
#include "netlab/process/module.hpp"
#include "netlab/process/process.hpp"
#include "netlab/tcp/api.hpp"
#include "netlab/tcp/constants.hpp"
#include "netlab/tcp/formats.hpp"
#include "netlab/tcp/tcp.hpp"
#include "run_support.hpp"

namespace netlab::validate {
namespace {

using namespace netlab::process;
using namespace netlab::tcp;
using netlab::process::kp::op_ici_create;
using netlab::process::kp::op_ici_destroy;
using netlab::process::kp::op_ici_install;
using netlab::process::kp::op_ima_obj_attr_get_dbl;
using netlab::process::kp::op_ima_obj_attr_get_int32;
using netlab::process::kp::op_intrpt_schedule_self;
using netlab::process::kp::op_pk_create;
using netlab::process::kp::op_pk_destroy;
using netlab::process::kp::op_pk_get;
using netlab::process::kp::op_pk_send;
using netlab::process::kp::op_pk_send_delayed;
using netlab::process::kp::op_stat_reg;
using netlab::process::kp::op_stat_write;

// =================================================================================================
// The scenario, in our own words
// =================================================================================================
// client ---- one serial link, `link_rate_bps`, one-way `prop_delay_s` ---- server
//
// Both nodes are three process modules: `app` (an application on the TCP API), `tcp`
// (`tcp_manager_v3`, the real model) and `ip` (this file's `XferIp`, which is an IP relay *and*
// the link transmitter - see below). The client opens a connection at `start_s`, sends a
// `request_bytes` request, and the server answers with `file_bytes` of data followed by an
// `close_confirm_bytes` end marker; then both sides close.
//
// That request/response/end-marker shape is not arbitrary: it is what an FTP *get* over the
// reference simulator's application framework puts on a TCP connection. Its FTP client sends a
// 512-byte request whose `command` field says CLOSE; the generic server answers with the file,
// segmented by the node's `Application: Segment Size` (64 000 bits = 8 000 bytes by default) into
// whole application packets, and then a 64-bit CLOSE_CONFIRM packet; the client closes the session
// when that marker arrives and the server closes right after sending it. Our `apps` module
// implements that framework, but its TCP transport interface (`tpal_intf_tcp_v3`) is not written
// yet, so the harness drives TCP directly and reproduces the *byte stream* and the *command
// order* instead of the framework above it. What that costs is written down in
// sim/validation/cases/tcp-transfer.md.
//
// `XferIp` is a measurement instrument, not a protocol model, and it is deliberately the smallest
// thing that makes the case's claim meaningful:
//   * from TCP it takes a segment, adds `ip_header_bytes` of IP header, and puts it on the wire;
//   * the wire is work-conserving FIFO at `link_rate_bps` with no queue limit: a frame starts at
//     max(now, when the wire goes idle) and the peer sees it `prop_delay_s` after the last bit.
//     That is the reference's own point-to-point transmission + propagation pipeline, and it is
//     what makes the bottleneck a bottleneck;
//   * towards TCP it installs the `inet_encap_ind` ICI the model expects.
// It never drops, reorders or duplicates anything: this operating point is lossless by
// construction and the runner refuses the run if either TCP wrote a retransmission.

struct XferParams {
    double link_rate_bps = 1e6;
    double prop_delay_s = 0.025;
    std::uint64_t file_bytes = 584000;
    std::uint64_t request_bytes = 512;
    std::uint64_t close_confirm_bytes = 8;
    std::uint64_t app_segment_bytes = 8000;
    std::uint64_t ip_header_bytes = 20;
    // The link framing the reference's PPP interface adds to every datagram. MEASURED from the
    // reference run and then confirmed against the installation's own constant: a SYN's one-way
    // segment delay is 25.408 ms on a 1 Mbit/s link with 25 ms of propagation, so the frame is
    // 51 bytes = 24 (TCP with the MSS option) + 20 (IP) + 7; a full data segment's is 37.056 ms,
    // so 1507 = 1460 + 20 + 20 + 7; and `IPC_PPP_HEADER_SIZE_BITS` is 56 bits in the installed
    // headers. Without these 7 bytes our wire carries 2807 bytes less over the 401 data segments,
    // which is 22.456 ms of serialisation that the reference pays and we would not - a difference
    // in the SCENARIO, not in TCP, and it would land in every compared time.
    std::uint64_t link_header_bytes = 7;
    std::uint64_t mss_bytes = 1460;
    std::uint64_t recv_buffer_bytes = 65535;
    double start_s = 1.0;
    int server_port = 20;
    // The service time the reference's generic server spends before it hands the file to TCP,
    // per byte of the file. MEASURED on the reference run: the 512-byte request reaches the
    // server's application at t = 1.080664 s and the server hands all 584008 bytes to TCP in one
    // instant at t = 1.6646650886677068 s, so the service time is 0.5840010886677068 s for
    // 584000 bytes = 1e-6 s/byte plus a 1.09 us overhead that moves with the seed (see below).
    // It is a parameter of THEIR scenario that ours has to reproduce, because it decides whether
    // the server still has an un-acknowledged request to acknowledge when its data is ready -
    // which is one whole segment in the count - and because the compared transfer time starts
    // before it.
    double server_service_s_per_byte = 1e-6;
};

// Statistic the client's application writes, once, when its connection reaches CLOSED. It is the
// counterpart of the reference's `Client Ftp.Download Response Time (sec)`, which its FTP client
// writes on the TPAL close indication and defines as "now minus the instant the session open was
// requested" - connection set-up and tear-down included. Ours is measured between exactly those
// two instants. The name is OURS on purpose: we do not implement FTP, and publishing their
// statistic name for a quantity a different process computed would be a lie in the run directory.
constexpr std::string_view kRespTimeStat = "Harness.Transfer Response Time (sec)";

// =================================================================================================
// the application
// =================================================================================================

struct AppConfig {
    bool client = false;
    XferParams p;
    netaddr::Ipv4Address local{};
    netaddr::Ipv4Address peer{};
};

class XferApp final : public Process {
public:
    explicit XferApp(std::shared_ptr<const AppConfig> c) : cfg_(std::move(c)) {}

    static const FsmDef& table() {
        static const FsmDef def = [] {
            FsmDef d;
            d.model = "nltcp_xfer_app";
            d.initial = "init";
            d.states = {{"init", true, "app_init", "", ""}, {"wait", false, "", "app_event", ""}};
            d.transitions = {{"init", "wait", "default", "", "tr_0"}, {"wait", "wait", "", "", "tr_1"}};
            d.intrpts.begsim = true;
            return d;
        }();
        return def;
    }
    const FsmDef& fsm() const override { return table(); }
    void bind(Binder& b) override {
        b.exec("app_init", &XferApp::init_enter);
        b.exec("app_event", &XferApp::event_exit);
    }

private:
    // Self-interrupt codes. The engine refuses a re-entrant invocation, so a command that would
    // be issued from inside a status indication (which TCP delivers as a *forced* remote
    // interrupt, i.e. with TCP still on the invocation stack) is deferred to a self interrupt at
    // the same simulation time. Simulation-time results are unaffected; only the order of events
    // inside the instant changes.
    enum : int { kOpen = 1, kListen = 2, kAfterEstab = 3, kRespond = 4 };

    void init_enter() {
        (void)api_.attach();
        if (cfg_->client) {
            resp_ = op_stat_reg(kRespTimeStat, kStatIndexNone, StatScope::Local).value_or(Stathandle{});
            (void)op_intrpt_schedule_self(SimTime::from_seconds(cfg_->p.start_s), kOpen);
        } else {
            (void)op_intrpt_schedule_self(module().now(), kListen);
        }
    }

    void event_exit() {
        const Interrupt& in = intrpt();
        if (in.type == IntrptType::Self) {
            on_self(in.code);
            return;
        }
        if (in.type == IntrptType::Remote && in.code == TCPC_IND_CONNECT_REQUEST && in.ici) {
            // A SYN matched our listener: TCP binds the listening TCB, so the connection id does
            // not change, but read it back rather than assume it.
            conn_.conn_id = static_cast<int>(in.ici->get_int("conn id").value_or(conn_.conn_id));
            return;
        }
        if (in.type == IntrptType::Remote && in.ici) {
            on_status(static_cast<int>(in.ici->get_int("status").value_or(0)));
            return;
        }
        if (in.type == IntrptType::Stream) on_data(in);
    }

    void on_self(int code) {
        switch (code) {
            case kListen: {
                tcp::TcpApi::OpenOptions o;
                o.local_port = cfg_->p.server_port;
                o.rem_port = TCPC_PORT_UNSPEC;
                o.local_addr = cfg_->local;
                if (auto c = api_.open(false, o)) conn_ = *c;
                break;
            }
            case kOpen: {
                open_time_ = module().now();
                tcp::TcpApi::OpenOptions o;
                o.local_port = TCPC_PORT_UNSPEC;  // the node's next available ephemeral port
                o.rem_port = cfg_->p.server_port;
                o.rem_addr = cfg_->peer;
                o.local_addr = cfg_->local;
                if (auto c = api_.open(true, o)) conn_ = *c;
                break;
            }
            case kAfterEstab:
                if (cfg_->client) send_packet(cfg_->p.request_bytes);
                (void)api_.receive(conn_, 1);
                break;
            case kRespond: respond(); break;
            default: break;
        }
    }

    // The server's answer: the file in whole application packets exactly as the reference's
    // sender splits it, then the end marker, then CLOSE. It runs `server_service_s_per_byte *
    // file_bytes` after the request arrived, which is the service time measured on the reference
    // run - see XferParams. Issuing it from a self interrupt rather than from inside the stream
    // interrupt also keeps the engine's re-entrancy rule.
    void respond() {
        const XferParams& p = cfg_->p;
        std::uint64_t left = p.file_bytes;
        while (left > 0) {
            const std::uint64_t n = std::min(left, p.app_segment_bytes);
            send_packet(n);
            left -= n;
        }
        send_packet(p.close_confirm_bytes);
        (void)api_.close(conn_);
    }

    void on_status(int status) {
        switch (status) {
            case TCPC_IND_ESTAB: (void)op_intrpt_schedule_self(module().now(), kAfterEstab); break;
            case TCPC_IND_CLOSED:
                if (cfg_->client && !response_written_) {
                    response_written_ = true;
                    if (resp_.valid())
                        (void)op_stat_write(resp_, (module().now() - open_time_).seconds());
                }
                break;
            default: break;
        }
    }

    void on_data(const Interrupt& in) {
        int count = 1;
        if (in.ici) count = static_cast<int>(in.ici->get_int("packet count").value_or(1));
        for (int i = 0; i < count; ++i) {
            auto pk = op_pk_get(in.strm);
            if (!pk) break;
            rx_bytes_ += (pk->size_bits() + 7) / 8;
            (void)op_pk_destroy(*pk);
        }
        (void)api_.receive(conn_, 1);
        const XferParams& p = cfg_->p;
        if (!cfg_->client) {
            // The whole request has arrived: schedule the answer one service time from now.
            if (!responded_ && rx_bytes_ >= p.request_bytes) {
                responded_ = true;
                const double service_s = p.server_service_s_per_byte * static_cast<double>(p.file_bytes);
                (void)op_intrpt_schedule_self(module().now() + SimTime::from_seconds(service_s), kRespond);
            }
            return;
        }
        if (!closed_ && rx_bytes_ >= p.file_bytes + p.close_confirm_bytes) {
            closed_ = true;
            (void)api_.close(conn_);
        }
    }

    void send_packet(std::uint64_t bytes) {
        auto pk = op_pk_create(bytes * 8);
        if (!pk) return;
        (void)api_.send(conn_, std::move(*pk), 0, 0);
    }

    std::shared_ptr<const AppConfig> cfg_;
    tcp::TcpApi api_;
    tcp::TcpApi::Connection conn_{};
    Stathandle resp_{};
    SimTime open_time_{};
    std::uint64_t rx_bytes_ = 0;
    bool responded_ = false;
    bool closed_ = false;
    bool response_written_ = false;
};

// =================================================================================================
// the IP relay and the link transmitter
// =================================================================================================

class XferIp final : public Process {
public:
    static const FsmDef& table() {
        static const FsmDef def = [] {
            FsmDef d;
            d.model = "nltcp_xfer_ip";
            d.initial = "init";
            d.states = {{"init", true, "ip_init", "", ""}, {"wait", false, "", "ip_event", ""}};
            d.transitions = {{"init", "wait", "default", "", "tr_0"}, {"wait", "wait", "", "", "tr_1"}};
            d.intrpts.begsim = true;
            d.attributes = {
                AttrDef{"ip address", AttrValue{std::int64_t{0}}, "", "IPv4 address of this node", {}},
                AttrDef{"link rate", AttrValue{1e6}, "bits/sec", "serialisation rate of the outgoing wire", {}},
                AttrDef{"ip header bytes", AttrValue{std::int64_t{20}}, "bytes", "IP header added per segment", {}},
                AttrDef{"link header bytes",
                        AttrValue{std::int64_t{7}},
                        "bytes",
                        "link framing added per frame, on top of the IP header",
                        {}},
            };
            return d;
        }();
        return def;
    }
    const FsmDef& fsm() const override { return table(); }
    void bind(Binder& b) override {
        b.exec("ip_init", &XferIp::init_enter);
        b.exec("ip_event", &XferIp::event_exit);
    }

private:
    void init_enter() {
        const ObjId me = module().objid();
        if (auto v = op_ima_obj_attr_get_int32(me, "ip address")) addr_ = static_cast<std::uint32_t>(*v);
        if (auto v = op_ima_obj_attr_get_dbl(me, "link rate")) rate_ = *v;
        std::uint64_t ip_bytes = 20, link_bytes = 7;
        if (auto v = op_ima_obj_attr_get_int32(me, "ip header bytes")) ip_bytes = static_cast<std::uint64_t>(*v);
        if (auto v = op_ima_obj_attr_get_int32(me, "link header bytes"))
            link_bytes = static_cast<std::uint64_t>(*v);
        hdr_bits_ = (ip_bytes + link_bytes) * 8;
    }

    void event_exit() {
        const Interrupt& in = intrpt();
        if (in.type != IntrptType::Stream) return;
        auto pk = op_pk_get(in.strm);
        if (!pk) return;
        if (in.strm == kFromTcp) {
            transmit(std::move(*pk), in);
            return;
        }
        // From the peer's IP module: hand it up with the indication ICI the model expects. The
        // send is scheduled (zero delay), not forced: TCP answers with a forced send back into
        // this module, which the kernel refuses while this process is still on the stack.
        if (in.ici) (void)op_ici_install(*in.ici);
        (void)op_pk_send(std::move(*pk), kFromTcp);
        (void)op_ici_install(std::nullopt);
    }

    void transmit(packet::Packet pk, const Interrupt& in) {
        std::uint32_t dest = 0;
        std::uint32_t src = addr_;
        if (in.ici) {
            // The shared `inet_encap_req` carries addresses as canonical text, the way the
            // reference's InetT_Address structures do, so this stand-in for ip_encap reads them
            // as the real one does.
            const auto addr_of = [&](std::string_view field) -> std::uint32_t {
                auto t = in.ici->get_string(field);
                if (!t || t->empty()) return 0;
                auto a = netaddr::Ipv4Address::parse(*t);
                return a ? a->value() : 0;
            };
            dest = addr_of("dest_addr");
            const auto s = addr_of("src_addr");
            if (s != 0) src = s;
        }
        // A work-conserving FIFO wire: the frame starts when the wire next goes idle, and this
        // module hands it to the outgoing stream at the instant its LAST BIT leaves.
        // `next_free_` is per module, so each direction of the full-duplex link has its own
        // transmitter, and it is only ever advanced by this module's own events, which a
        // partition executes in time order.
        //
        // The propagation delay is NOT added here: it is the delay of the stream that connects
        // the two IP modules (see `run_tcp_transfer`), where it is also the parallel engine's
        // lookahead. Adding it in both places - which this runner did until 2026-12-10 - makes
        // the one-way delay `serialisation + 2 * prop_delay_s`, i.e. a 100.7 ms round trip on a
        // scenario that declares 50.4 ms, and a doubled round trip makes slow start take twice as
        // long to fill the pipe. It was found by comparing a SYN's one-way delay against the
        // reference's: 50.352 ms here against 25.408 ms there.
        const SimTime now = module().now();
        const std::uint64_t bits = pk.size_bits() + hdr_bits_;
        const SimTime tx = SimTime::from_seconds(static_cast<double>(bits) / rate_);
        const SimTime start = std::max(now, next_free_);
        next_free_ = start + tx;
        const SimTime delay = next_free_ - now;

        auto ind = op_ici_create(tcp::kEncapIndIci);
        if (!ind) {
            (void)op_pk_destroy(pk);
            return;
        }
        (void)ind->set_string("src_addr", netaddr::Ipv4Address{src}.to_string());
        (void)ind->set_string("dest_addr", netaddr::Ipv4Address{dest}.to_string());
        (void)ind->set_string("interface_received", "");
        (void)ind->set_int("congestion_experienced", 0);
        (void)ind->set_int("Type of Service", 0);
        (void)ind->set_int("vrf_index", -1);
        (void)op_ici_install(*ind);
        (void)op_pk_send_delayed(std::move(pk), kToPeer, delay);
        (void)op_ici_install(std::nullopt);
        (void)op_ici_destroy(*ind);
    }

    static constexpr int kFromTcp = 0;  // stream index towards (and from) the local TCP module
    static constexpr int kToPeer = 1;   // stream index towards (and from) the peer's IP module

    std::uint32_t addr_ = 0;
    double rate_ = 1e6;
    std::uint64_t hdr_bits_ = (20 + 7) * 8;
    SimTime next_free_{};
};

// =================================================================================================
// the runner
// =================================================================================================

// Reads parameters into their fields and keeps the FIRST failure, so the reader below stays a
// list of parameters instead of a ladder of early returns.
class ParamReader {
public:
    explicit ParamReader(const Params& p) : p_(p) {}

    // A double that `SimTime` or the wire arithmetic will use. A non-finite value here is worse
    // than wrong: NaN passes every `<=` and `>=` test the runner makes afterwards.
    void real(double& field, const std::string& key) {
        const double v = param_or(p_, key, field);
        if (!std::isfinite(v)) {
            keep(key, v, "a finite number");
            return;
        }
        field = v;
    }

    // A byte count. 2^53 is where a double stops representing every integer, so it is the honest
    // ceiling for a count read out of one.
    void whole(std::uint64_t& field, const std::string& key) {
        const double v = param_or(p_, key, static_cast<double>(field));
        constexpr double kMaxExact = 9007199254740992.0;  // 2^53
        if (!std::isfinite(v) || v < 0.0 || v > kMaxExact || std::trunc(v) != v) {
            keep(key, v, "a whole non-negative number of at most 2^53");
            return;
        }
        field = static_cast<std::uint64_t>(v);
    }

    // The port is an `int` on the TCP API, so it carries the narrower range of the two.
    void port(int& field, const std::string& key) {
        const double v = param_or(p_, key, static_cast<double>(field));
        if (!std::isfinite(v) || v < 0.0 || v > 65535.0 || std::trunc(v) != v) {
            keep(key, v, "a TCP port number");
            return;
        }
        field = static_cast<int>(v);
    }

    const std::optional<Error>& error() const { return err_; }

private:
    void keep(const std::string& key, double v, const char* want) {
        if (err_) return;
        err_ = Error{Errc::InvalidArgument,
                     "case parameter '" + key + "' must be " + want + ", not " + std::to_string(v)};
    }

    const Params& p_;
    std::optional<Error> err_;
};

// Converting a double that is negative, NaN, infinite or too large to an unsigned integer is
// UNDEFINED BEHAVIOUR, and a negative one that survived the conversion would read as a huge
// positive and walk straight through the `> 0` guards in the runner - so the guards run on the
// DOUBLE, before the cast. The runner's own validation cannot do this job: by the time it sees
// the value, the conversion has already happened. Not reachable today (these parameters are
// catalogue constants and no option overrides them), which is exactly why it is worth closing
// now rather than after the option that does override them exists; `server_service_s_per_byte`,
// the one parameter that stays a double, has carried its guard since commit 967761f.
Result<XferParams> read_params(const Params& p) {
    XferParams x;
    ParamReader r(p);
    r.real(x.link_rate_bps, "link_rate_bps");
    r.real(x.prop_delay_s, "prop_delay_s");
    r.whole(x.file_bytes, "file_bytes");
    r.whole(x.request_bytes, "request_bytes");
    r.whole(x.close_confirm_bytes, "close_confirm_bytes");
    r.whole(x.app_segment_bytes, "app_segment_bytes");
    r.whole(x.ip_header_bytes, "ip_header_bytes");
    r.whole(x.link_header_bytes, "link_header_bytes");
    r.whole(x.mss_bytes, "mss_bytes");
    r.whole(x.recv_buffer_bytes, "recv_buffer_bytes");
    r.real(x.start_s, "start_s");
    r.port(x.server_port, "server_port");
    r.real(x.server_service_s_per_byte, "server_service_s_per_byte");
    if (r.error()) return std::unexpected(*r.error());
    return x;
}

// The TCP Parameters rows the reference scenario sets on both of its hosts, which our "Default"
// preset does not already give us. Everything not listed here is identical on both sides:
// measured 2026-12-10 by generating EMA code for the shipped scenario and reading the whole
// 32-row compound out of it, then comparing it row by row with `tcp_preset("Default")` and the
// base defaults of `TcpParams` (sim/validation/cases/tcp-transfer.md has the table).
void set_reference_tcp_rows(Network& net, ObjId tcp, const XferParams& p) {
    net.set_attr(tcp, "TCP Parameters", AttrValue{std::string("Default")});
    net.set_attr(tcp, "TCP Parameters.Maximum Segment Size", AttrValue{static_cast<std::int64_t>(p.mss_bytes)});
    net.set_attr(tcp, "TCP Parameters.Receive Buffer", AttrValue{static_cast<std::int64_t>(p.recv_buffer_bytes)});
    net.set_attr(tcp, "TCP Parameters.Fast Retransmit", AttrValue{std::string("Disabled")});
    net.set_attr(tcp, "TCP Parameters.Fast Recovery", AttrValue{std::string("Disabled")});
    net.set_attr(tcp, "TCP Parameters.Initial RTO", AttrValue{1.0});
    net.set_attr(tcp, "TCP Parameters.Minimum RTO", AttrValue{0.5});
}

struct Host {
    ObjId node = kInvalidObjId, app = kInvalidObjId, tcp = kInvalidObjId, ip = kInvalidObjId;
};

Result<Host> add_host(Network& net, const std::string& name, const AppConfig& cfg, const XferParams& p,
                      kernel::PartitionId part) {
    Host h;
    auto node = net.add_node(name, part);
    if (!node) return fail(Errc::Run, "cannot create node " + name);
    h.node = *node;

    ModuleAttrs ta;
    ta.process_model = "tcp_manager_v3";
    auto tcp_mod = net.add_module(h.node, "tcp", ModuleKind::Processor, ta);
    if (!tcp_mod) return fail(Errc::Run, "cannot create the tcp module of " + name);
    h.tcp = *tcp_mod;
    set_reference_tcp_rows(net, h.tcp, p);

    ModuleAttrs ia;
    ia.process_model = "nltcp_xfer_ip";
    auto ip_mod = net.add_module(h.node, "ip", ModuleKind::Processor, ia);
    if (!ip_mod) return fail(Errc::Run, "cannot create the ip module of " + name);
    h.ip = *ip_mod;
    net.set_attr(h.ip, "ip address", AttrValue{static_cast<std::int64_t>(cfg.local.value())});
    net.set_attr(h.ip, "link rate", AttrValue{p.link_rate_bps});
    net.set_attr(h.ip, "ip header bytes", AttrValue{static_cast<std::int64_t>(p.ip_header_bytes)});
    net.set_attr(h.ip, "link header bytes", AttrValue{static_cast<std::int64_t>(p.link_header_bytes)});

    auto shared = std::make_shared<const AppConfig>(cfg);
    const std::string model = "nltcp_xfer_app_" + name;
    (void)net.models().add(model,
                           [shared] { return std::unique_ptr<Process>(std::make_unique<XferApp>(shared)); });
    ModuleAttrs aa;
    aa.process_model = model;
    auto app_mod = net.add_module(h.node, "app", ModuleKind::Processor, aa);
    if (!app_mod) return fail(Errc::Run, "cannot create the app module of " + name);
    h.app = *app_mod;

    // app <-> tcp (application stream index 1 at the TCP side), tcp <-> ip (stream 0 both ways).
    if (!net.add_stream(h.app, h.tcp, StreamAttrs{0, 1, SimTime{}, IntrptMethod::Scheduled}) ||
        !net.add_stream(h.tcp, h.app, StreamAttrs{1, 0, SimTime{}, IntrptMethod::Scheduled}) ||
        !net.add_stream(h.tcp, h.ip, StreamAttrs{0, 0, SimTime{}, IntrptMethod::Scheduled}) ||
        !net.add_stream(h.ip, h.tcp, StreamAttrs{0, 0, SimTime{}, IntrptMethod::Scheduled}))
        return fail(Errc::Run, "cannot wire the modules of " + name);
    return h;
}

std::size_t stat_samples(const Network& net, ObjId module, std::string_view name) {
    const auto* s = net.local_stat(module, name);
    return s == nullptr ? 0 : s->size();
}

Result<RunOutcome> run_tcp_transfer(const RunRequest& rq) {
    const ValidationCase& c = *rq.kase;
    auto params = read_params(c.model.params);
    if (!params) return std::unexpected(params.error());
    const XferParams p = *params;

    if (!(p.link_rate_bps > 0 && p.prop_delay_s >= 0 && p.file_bytes > 0 && p.mss_bytes > 0 &&
          p.recv_buffer_bytes > 0 && p.app_segment_bytes > 0 && p.server_service_s_per_byte >= 0))
        return fail(Errc::InvalidArgument,
                    "the tcp-transfer case needs a positive link rate, file size, MSS, receive buffer and "
                    "application segment size and a non-negative propagation delay and server service time");
    // The case's own invariant, and the reason its segment count is exact: the file is a whole
    // number of maximum-sized segments and a whole number of application packets. The reference
    // scenario builder refuses the same thing, so neither side can drift into a short last
    // segment while the arithmetic in the case notes quietly stays the same.
    if (p.file_bytes % p.mss_bytes != 0 || p.file_bytes % p.app_segment_bytes != 0)
        return fail(Errc::InvalidArgument,
                    "file_bytes must be a whole number of both mss_bytes and app_segment_bytes, so that the "
                    "segment and application-packet counts are exact");
    if (p.start_s <= c.warmup_s)
        return fail(Errc::InvalidArgument, "the transfer must start inside the measurement window");

    // Two nodes, one link, nothing shared: the model can use two partitions, and the cross-
    // partition stream carries the whole propagation delay as lookahead.
    const std::uint32_t parts = rq.partitions == 0 ? 1u : rq.partitions;
    const auto client_part = static_cast<kernel::PartitionId>(0);
    const auto server_part = static_cast<kernel::PartitionId>(1 % parts);

    Network net({.seed = rq.seed, .partitions = parts, .threads = rq.threads});
    tcp::register_tcp(net);
    (void)net.models().add("nltcp_xfer_ip",
                           [] { return std::unique_ptr<Process>(std::make_unique<XferIp>()); });

    const netaddr::Ipv4Address client_addr{192, 168, 0, 1};
    const netaddr::Ipv4Address server_addr{192, 168, 0, 2};

    AppConfig cc;
    cc.client = true;
    cc.p = p;
    cc.local = client_addr;
    cc.peer = server_addr;
    AppConfig sc;
    sc.client = false;
    sc.p = p;
    sc.local = server_addr;
    sc.peer = client_addr;

    auto client = add_host(net, "client", cc, p, client_part);
    if (!client) return std::unexpected(client.error());
    auto server = add_host(net, "server", sc, p, server_part);
    if (!server) return std::unexpected(server.error());

    // The wire itself: stream index 1 of each IP module, carrying the propagation delay. The
    // serialisation is inside the sending IP module (XferIp::transmit), because it is a property
    // of the transmitter and has to queue; the stream delay is the propagation alone.
    const SimTime prop = SimTime::from_seconds(p.prop_delay_s);
    if (!net.add_stream(client->ip, server->ip, StreamAttrs{1, 1, prop, IntrptMethod::Scheduled}) ||
        !net.add_stream(server->ip, client->ip, StreamAttrs{1, 1, prop, IntrptMethod::Scheduled}))
        return fail(Errc::Run, "cannot connect the two IP modules");

    if (auto r = net.run_until(SimTime::from_seconds(c.duration_s)); !r)
        return fail(Errc::Run, "the tcp-transfer run was refused by the engine");
    const auto errors = net.errors();
    if (!errors.empty()) return fail(Errc::Run, "the tcp-transfer run reported an error: " + errors.front().message);

    // The claims this operating point rests on, checked instead of assumed.
    // 1. The transfer completed exactly once: the response-time statistic has one sample.
    const std::size_t resp = stat_samples(net, client->app, kRespTimeStat);
    if (resp != 1)
        return fail(Errc::Run, "the transfer did not complete exactly once (" + std::to_string(resp) +
                                   " response-time samples): the run is too short, or the connection was aborted");
    // 2. It was lossless: neither TCP wrote a retransmission. A retransmission here would mean
    //    the instrument lost a segment or a timer fired, and then nothing in the case's notes -
    //    the segment count, the bytes, the congestion-window trajectory - would still hold.
    const std::size_t retx = stat_samples(net, client->tcp, "TCP.Retransmission Count") +
                             stat_samples(net, server->tcp, "TCP.Retransmission Count");
    if (retx != 0)
        return fail(Errc::Run,
                    "this operating point claims to be lossless but TCP wrote " + std::to_string(retx) +
                        " retransmission sample(s); the case's segment counts and trajectory do not hold");

    auto w = make_writer(rq);
    if (!w) return std::unexpected(w.error());
    if (auto r = net.write_results(*w); !r) return fail(Errc::Io, "writing results failed: " + r.error().message);
    if (auto r = w->close(); !r) return fail(Errc::Io, "closing the run directory failed: " + r.error().message);

    RunOutcome out;
    out.seed = rq.seed;
    out.dir = rq.out_dir;
    out.events = net.sim().events_executed();
    const std::vector<kernel::PartitionId> placed{client_part, server_part};
    out.partitions = distinct_partitions(placed);
    out.threads = rq.threads == 0 ? 1u : rq.threads;
    return out;
}

// -------------------------------------------------------------------------------------------------
// the case
// -------------------------------------------------------------------------------------------------

StatTarget target(std::string owner, std::string name, Reduction red, std::string title, std::string unit,
                  EquivalenceBand band, std::string opnet_pattern, std::string comment) {
    StatTarget t;
    t.key = StatKey{std::move(owner), std::move(name), red};
    t.title = std::move(title);
    t.unit = std::move(unit);
    t.band = band;
    t.opnet_pattern = std::move(opnet_pattern);
    t.comment = std::move(comment);
    return t;
}

}  // namespace

ValidationCase tcp_transfer() {
    ValidationCase c;
    c.id = "tcp-transfer";
    c.title = "TCP bulk transfer over a bandwidth-limited link";
    c.description =
        "One TCP connection carries a 584 000-byte transfer over a 1 Mbit/s serial link with a 25 ms one-way "
        "propagation delay, on a LOSSLESS path: the client opens the connection, sends a 512-byte request, the "
        "server spends its service time and answers with the file in 8 000-byte application packets followed by an "
        "8-byte end marker, and both sides close. The operating point is chosen so that nothing about it is random "
        "- no loss, constant sizes, a fixed start time - so every compared number is exact on our side and a "
        "disagreement is a modelling difference and not noise. What it exercises is the whole TCP SEND path at "
        "once: the handshake, the Jacobson RTO while it is never used, the delayed-ACK clock of the receiver, slow "
        "start from an initial window of 2 MSS up to ssthresh = 65535 and congestion avoidance beyond it, the "
        "receive-window limit, the segmentation of a byte stream into 1460-byte segments, and the graceful close. "
        "It exercises NOTHING a loss triggers - no fast retransmit, no fast recovery, no RTO expiry, no duplicate "
        "acknowledgement - and the runner refuses the run unless the transfer completed exactly once and neither "
        "TCP wrote a single retransmission, so both the claim 'lossless' and the limit of what the case proves "
        "are checked rather than assumed. Three of its parameters are measured properties of the reference "
        "scenario rather than choices - the 7 bytes of PPP framing on every frame, the server's service time of "
        "1e-6 s per byte of the file, and the 20-byte IP header - and sim/validation/cases/tcp-transfer.md says "
        "for each how it was measured and what assuming it away cost.";
    c.model.kind = ModelKind::Builtin;
    c.model.builder = "tcp-transfer";
    c.model.params = {
        {"link_rate_bps", 1e6},   {"prop_delay_s", 0.025},    {"file_bytes", 584000.0},
        {"request_bytes", 512.0}, {"close_confirm_bytes", 8.0}, {"app_segment_bytes", 8000.0},
        {"ip_header_bytes", 20.0}, {"link_header_bytes", 7.0}, {"mss_bytes", 1460.0},
        {"recv_buffer_bytes", 65535.0}, {"start_s", 1.0},       {"server_port", 20.0},
        {"server_service_s_per_byte", 1e-6},
    };
    // Deterministic on both sides: the seeds are there to PROVE that (every run must give the
    // same number to the last bit) rather than to average anything, and the list is the same on
    // both sides so the replications are paired. Ten widely separated seeds, the same form the
    // coax case settled on after the reference simulator's seed stream was checked for an
    // ordering effect (sim/docs/validation.md section 12).
    c.seeds = {1, 9001, 17001, 25001, 33001, 41001, 49001, 57001, 65001, 73001};
    // The lattice gate of `validate()` (sim/docs/validation.md section 12.1). Six of the eight
    // compared statistics have zero spread on both sides, so for them the seeds prove
    // reproducibility and there is nothing to bias. The two TIMES are the exception and are
    // bounded instead of waved away:
    c.seeds_arithmetic_ok =
        "six of the eight compared statistics are bit-identical across all ten runs on both "
        "sides, so no distribution is estimated from them. The two times are not: the reference's "
        "TCP-level duration spans 1e-15 s over the ten runs (its own double clock) and its "
        "response time 2.81e-7 s, which is the whole support of the one random quantity in the "
        "scenario - their generic server's per-byte service overhead. A rank-1 lattice of first "
        "draws can at worst place the mean of that overhead anywhere inside its own support, i.e. "
        "move the compared mean by at most 2.81e-7 s, which is 36 times smaller than the 1e-5 s "
        "band on that statistic and 1e5 times larger than nothing it could do to the other six. "
        "So the lattice cannot decide any verdict of this case. It is still a worse seed list than "
        "a sampled one, and a RE-capture of this case should use one.";
    c.duration_s = 15.0;
    // The window has to contain the whole connection, because the transfer time is written when
    // it closes. Nothing is written before t = 1 s (the client opens then) or after about 6.6 s,
    // so both edges sit in silence - which is the point of step 4 of "adding a case": a window
    // edge must never fall on a write instant, where a few picoseconds of the reference's clock
    // drift decide a whole sample.
    c.warmup_s = 0.5;
    // Two nodes, one link, nothing shared, so the model really occupies two partitions and the
    // gate exercises the parallel engine. The cross-partition stream delay is the 25 ms
    // propagation, which is a comfortable lookahead.
    c.partitions = 2;
    c.threads = 2;

    const std::string kBandNote =
        "Both sides are deterministic, so the verdict takes the exact branch |d| <= Delta and no t-test is "
        "involved; the band is sized from the arithmetic, not from a spread.";
    c.stats = {
        target("client.tcp", "TCP.Traffic Received (bytes)", Reduction::Sum, "bytes delivered to the client",
               "bytes", EquivalenceBand{.absolute = 0.5},
               "...client.TCP.Traffic Received (bytes)",
               "exact: file_bytes + close_confirm_bytes = 584008. A whole-byte count on both sides, so the band is "
               "half a byte - it refuses a difference of one byte and accepts nothing else. " +
                   kBandNote),
        target("client.tcp", "TCP.Traffic Received (bytes/sec)", Reduction::SumPerTime,
               "throughput over the window", "bytes/sec", EquivalenceBand{.absolute = 1e-6, .relative = 1e-9},
               "...client.TCP.Traffic Received (bytes/sec)",
               "exact: (file_bytes + close_confirm_bytes) / (duration - warmup) = 584008 / 14.5 = 40276.4137... "
               "This is the throughput of the WINDOW, not of the connection: the connection's own average rate is "
               "file bytes / response time and is compared through the response time below. Note that our side "
               "writes this statistic as the value followed by an extra 0.0 sample, as the reference model does, so "
               "the sum is unaffected. IT IS NOT INDEPENDENT EVIDENCE: both models write the byte count into this "
               "statistic and into `TCP.Traffic Received (bytes)` from the same place, so this reduction is "
               "identically that statistic's sum divided by the window length on both sides and cannot disagree "
               "unless the byte sum already does. It is a formatting check on the same samples - that a rate "
               "statistic written as value-then-zero reduces the way both models intend - and the case's eight "
               "comparisons are therefore six independent quantities, not eight. " +
                   kBandNote),
        target("server.tcp", "TCP.Load (bytes)", Reduction::Sum, "bytes the server handed to TCP", "bytes",
               EquivalenceBand{.absolute = 0.5}, "...server.TCP.Load (bytes)",
               "exact: the same 584008 bytes, counted where they enter TCP instead of where they leave it. The "
               "pair pins that nothing was lost, duplicated or added between the two ends. " +
                   kBandNote),
        // ---- the segment count ----------------------------------------------------------------
        // Every segment the model sends writes one sample of this statistic, so its `count` IS
        // the number of segments the server put on the wire. 405 of them, and all five parts of
        // that number are a consequence of the parameters (see `analytic.ref`): one SYN-ACK, one
        // STANDALONE acknowledgement of the request - which exists only because the server's
        // service time, 0.584 s, outlasts the 200 ms delayed-ACK clock tick, so the ACK cannot
        // ride on the first data segment - 401 data segments, one FIN (`Acceleration.Send FIN
        // with Data` is Disabled on both sides) and one ACK of the client's FIN.
        target("server.tcp", "TCP Connection.Sent Segment Sequence Number [1]", Reduction::Count,
               "segments the server sent", "segments", EquivalenceBand{.absolute = 0.5},
               "...server.TCP Connection.Sent Segment Sequence Number <Conn 1 [Ftp]: (Port 20) <-> "
               "Logical_Network_client (Port 1024)>",
               "The number of segments the server put on the wire, as the count of this statistic's samples. A "
               "count is a whole number on both sides, so the band is half a segment: it refuses a difference of "
               "one segment and accepts nothing else. This is the discrete test of the send path - segmentation, "
               "the handshake, the delayed-ACK clock and the close all contribute to it, and no two of them can "
               "cancel. " +
                   kBandNote),
        // ---- the LAST sequence number of that same series -------------------------------------
        // `count` is the one reduction of this series that cannot see WHICH sequence numbers the
        // segments carried, and the first review of this case found a real disagreement hiding
        // there: our last segment's sequence number was one higher than the reference's, on both
        // connections and on every seed, because the reference turns a pure acknowledgement
        // offered one past an unacknowledged FIN back into that FIN and we did not (issue 16 of
        // sim/docs/tcp.md). So the series is now compared through a reduction that CAN see it.
        // `max` is that reduction: the series is monotonically non-decreasing here apart from
        // the handshake, so its maximum is the highest sequence number the server ever put on
        // the wire - the initial sequence number plus every byte and every control that occupied
        // sequence space - and it moves by one if a single segment is numbered differently.
        target("server.tcp", "TCP Connection.Sent Segment Sequence Number [1]", Reduction::Max,
               "highest sequence number the server sent", "bytes", EquivalenceBand{.absolute = 0.5},
               "...server.TCP Connection.Sent Segment Sequence Number <Conn 1 [Ftp]: (Port 20) <-> "
               "Logical_Network_client (Port 1024)>",
               "The highest sequence number the server put on the wire: 840360 on both sides, which is its initial "
               "sequence number 256351 plus the 584008 bytes of the stream plus the SYN - and NOT one more for the "
               "FIN, because the last segment of the close repeats the FIN's own sequence number rather than "
               "advancing past it. A whole number on both sides, so the band is half a unit: it refuses a "
               "difference of one sequence number and accepts nothing else. It is reduced from the SAME samples as "
               "the segment count above and is not a second measurement of the count - it is the measurement of a "
               "different property of the same series, and the one the count is blind to. Both are needed: the "
               "count sees a segment that should not exist, the maximum sees a segment numbered wrongly, and "
               "neither sees the other. " +
                   kBandNote),
        // ---- the peak congestion window -------------------------------------------------------
        target("server.tcp", "TCP Connection.Congestion Window Size (bytes) [1]", Reduction::Max,
               "peak congestion window", "bytes", EquivalenceBand{.absolute = 0.5},
               "...server.TCP Connection.Congestion Window Size (bytes) <Conn 1 [Ftp]: (Port 20) <-> "
               "Logical_Network_client (Port 1024)>",
               "The highest value the sender's congestion window reaches. It has NO closed form - it is the "
               "outcome of slow start up to ssthresh = 65535 and then of congestion avoidance, and which value "
               "the window holds at the last acknowledgement depends on exactly when every acknowledgement "
               "arrived - which is why it is compared against the reference simulator and not against theory. It "
               "is a whole number of bytes on both sides, so the band is half a byte. " +
                   kBandNote),
        // ---- the TCP-level duration of the transfer -------------------------------------------
        // The quantity the case is really about, and the one place where the two sides measure
        // between the SAME two instants: `TCP.Delay (sec)` is the end-to-end delay of an
        // application packet, from the instant the sender's application handed it to the
        // transport to the instant the receiver's application got it. Its MAXIMUM over the run is
        // the last packet's delay, and because the server hands the whole file to TCP in one
        // instant, that is exactly the duration of the transfer as TCP sees it. It is immune to
        // the one difference this case cannot remove - the ~1.09 us service overhead of their
        // generic server - because that offset sits in the start instant of BOTH sides of the
        // subtraction and cancels.
        target("(global)", "TCP.Delay (sec)", Reduction::Max, "TCP-level duration of the transfer", "sec",
               EquivalenceBand{.absolute = 1e-10}, "TCP.Delay (sec)",
               "The delay of the LAST application packet: the time from the server's application handing the file "
               "to TCP to the client's application holding the last byte of it. No closed form (it is the slow-"
               "start ramp plus the saturated phase); `analytic.ref` carries a two-sided bound instead. The band "
               "is a bound on the two sides' time arithmetic and nothing else: our instants are exact integer "
               "picoseconds, theirs are doubles on a double clock, so their absolute times accumulate at most "
               "`events * ulp(duration)` = 8546 * ulp(15 s) = 1.5e-11 s of drift over the run; 1e-10 s covers "
               "that with 6.5x. It is still 1.2e8 times smaller than one segment time on this link (12.056 ms), "
               "2.5e8 times smaller than one propagation delay and 1e4 times smaller than one BIT of frame size "
               "(1 us at this rate), so it accepts the arithmetic and refuses every modelling difference this "
               "case could produce. OUR side is deterministic over the ten seeds and so is every count and sum of "
               "theirs, but THIS quantity carries a spread on their side - 5.1e-16 s of standard deviation, which "
               "is their clock and not their model - so this one verdict takes the TOST branch rather than the "
               "exact |d| <= Delta branch. The band is still sized from the arithmetic and not from that spread."),
        target("client.app", std::string(kRespTimeStat), Reduction::Mean, "transfer response time", "sec",
               EquivalenceBand{.absolute = 1e-5},
               "...client.Client Ftp.Download Response Time (sec) <FTP traffic / File Transfer (custom)>",
               "The connection's total transfer time: from the instant the application asked for the connection to "
               "the instant it was told the connection had closed. The two sides compute it between the same two "
               "instants but PUBLISH it under different names - theirs is written by the FTP client of their "
               "application framework, ours by the harness's own application, because our apps module has no TCP "
               "transport interface yet. There is no closed form; the analytic file carries a two-sided bound. "
               "THE BAND, 10 us, IS SIZED FROM THE ONE NON-CORRESPONDENCE THIS CASE CANNOT REMOVE, not from the "
               "arithmetic: their generic server spends `1e-6 s per byte of the file` plus a small overhead "
               "before it hands the data to TCP, and that overhead is a draw of their generator - MEASURED over "
               "the ten captured runs, as their response time minus ours: mean 1.000e-6 s, range 8.94e-7 .. "
               "1.17e-6 s (2.81e-7 s wide), sd 8.31e-8 s. Our side reproduces the 0.584 s but "
               "deliberately not the overhead, because inventing a distribution for it would be modelling their "
               "random number stream rather than their protocol. So the two response times differ by that "
               "overhead by construction, the band covers its mean 10.0x and its largest observed draw 8.5x, and "
               "the quantity that is free of it - the "
               "TCP-level duration above - carries a band 1e5 times tighter. Sizing a band from a known "
               "non-correspondence is only honest when the non-correspondence is MEASURED and named, which is "
               "what this paragraph is."),
    };
    c.opnet_scenario = "NLTCP-xfer";
    c.opnet_probe = "NLTCP-xfer";
    c.opnet_note =
        "The reference scenario is built by `nltcp.em.c` in ~/netlab-oracles/opnet/ema/ (outside this repository), "
        "which READS the installation's own shipped TCP example scenario "
        "'slow_start_and_congestion_avoidance' - a ppp workstation and a ppp server on one serial link, driven by "
        "an FTP get through the application and profile configuration nodes - sets the six parameters of this "
        "operating point on it by name, and writes it out under a new base name, so the installation is never "
        "modified and the diff against the shipped scenario is exactly this program's argument list: "
        "`nltcp.em.x NLTCP-ssref NLTCP-xfer 1e6 0.025 584000 1460 65535 1.0 0.0`. What it changes: the link's "
        "`data rate` from PPP_DS1_int's own 1 544 000 bit/s to 1e6 (it was NOT a parameter until 2026-12-10, and "
        "the first capture therefore compared a 1.544 Mbit/s reference against a 1 Mbit/s run of ours and differed "
        "by 26 % in the transfer time for that reason alone); the link's `delay` from the symbol 'Distance Based' "
        "(which in that scenario is a third of a microsecond, so the round trip is pure serialisation) to 0.025 s; "
        "`Maximum Segment Size` from 'Auto-Assigned' to 1460 and `Receive Buffer` to 65535 on both hosts; the FTP "
        "`File Size` to constant (584000) bytes; the profile `Start Time` to constant (1) and the application "
        "`Start Time Offset` to constant (0). Everything else is that scenario's own value, including the TCP "
        "Parameters rows this case's runner reproduces on our side (Fast Retransmit and Fast Recovery Disabled, "
        "Initial RTO 1.0, Minimum RTO 0.5, and the whole 'Default' compound underneath) and the server's service "
        "time, which is NOT zero - see the case notes. MEASURED and worth knowing: the installation's `mod_dirs` "
        "preference names the user model directory only, so EMA - unlike the simulation kernel - cannot resolve "
        "the shipped node and link models, and the generator's write step warns that model files are missing and that attribute data may be "
        "lost, naming all six. That report is a WARNING: the written model carries every "
        "leaf, which was checked the only way that is independent of the API that wrote it - run the scenario and "
        "read its own statistics (the FTP file size shows up as 584008 bytes delivered, the profile start time as "
        "a first segment at t = 1.0253 s). A read-back through the generator suggests otherwise and is "
        "wrong, because that read suffers the same model shortage as the write. The probe list of the same base "
        "name carries one probe per compared statistic with `capture mode \"normal\"`, so every sample is "
        "recorded - and MEASURED, these statistics' hierarchical names carry no module component even so, which "
        "is why every pattern above stops at the node.";
    return c;
}

void register_tcp_transfer_runner(RunnerRegistry& r) { r.add("tcp-transfer", run_tcp_transfer); }

}  // namespace netlab::validate
