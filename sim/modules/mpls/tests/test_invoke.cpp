// MPLS is *called*, not interrupted (spec-mpls.md section 1.2): the IP forwarding process
// invokes `mpls_mgr` synchronously, inside IP's own event, with an argument-memory block, and
// MPLS hands a packet back by delivering it to IP's own input stream. This is the single most
// important structural fact of the port, so it gets a test of its own on the real engine.
#include <catch2/catch_test_macros.hpp>

#include "mplsnet.hpp"
#include "netlab/ip/formats.hpp"

using namespace netlab;
using namespace netlab::mpls;
using namespace netlab::mpls::testing;

namespace {

// Stands in for `ip_dispatch`: at its scheduled time it builds a datagram, classifies it into a
// FEC and invokes the MPLS manager, exactly as IP's forwarding path does.
class IpDriver final : public process::Process {
public:
    struct Shared {
        process::ObjId mpls_module = process::kInvalidObjId;
        std::string fec_name;
        std::uint64_t bits = 1000;
        std::int32_t ttl = 64;
        // Filled by the driver.
        std::vector<Outcome> outcomes;
        std::vector<LabelOperation> operations;
        std::vector<std::uint64_t> sizes;
        std::vector<std::int32_t> ttls;
        std::size_t returned_to_ip = 0;
        std::uint64_t invocations = 0;
    };
    static Shared& shared() {
        static Shared s;
        return s;
    }

    const process::FsmDef& fsm() const override {
        static const process::FsmDef def = [] {
            process::FsmDef d;
            d.model = "ip_driver";
            d.initial = "init";
            d.states = {{"init", true, "init", "", ""}, {"wait", false, "", "wait", ""}};
            d.transitions = {{"init", "wait", "default", "", "tr_0"}, {"wait", "wait", "", "", "tr_1"}};
            d.intrpts.begsim = true;
            return d;
        }();
        return def;
    }
    void bind(process::Binder& b) override {
        b.exec("init", &IpDriver::init_enter);
        b.exec("wait", &IpDriver::wait_exit);
    }

private:
    void init_enter() {
        fmt_ = module().network().formats().find(ip::fmt_name::dgram_v4);
        (void)process::kp::op_intrpt_schedule_self(SimTime::from_seconds(10.0), 1);
    }
    void wait_exit() {
        Shared& s = shared();
        const process::Interrupt& in = intrpt();
        if (in.type == process::IntrptType::Stream) {
            // The packet MPLS handed back to us, delivered on our own input stream.
            auto pk = process::kp::op_pk_get(in.strm);
            if (pk) {
                ++s.returned_to_ip;
                (void)process::kp::op_pk_destroy(*pk);
            }
            return;
        }
        if (in.type != process::IntrptType::Self || fmt_ == nullptr) return;
        packet::Packet pk = packet::Packet::create(module().network().packet_ids(module().partition()),
                                                   module().now(), fmt_);
        pk.set_abstract_size(s.bits);

        PacketArrival arrival;
        arrival.pkt = &pk;
        arrival.inv.intf_recvd_index = 0;
        arrival.inv.instrm = 0;
        arrival.inv.mpls_fec_name = s.fec_name;
        arrival.dg.ttl = s.ttl;
        InvokeInfo info;
        info.type = InvokeType::MplsC_Invoke_Packet_Arrival;
        info.arrival = &arrival;

        process::ProcessorModule* m = module().network().module(s.mpls_module);
        REQUIRE(m != nullptr);
        ++s.invocations;
        const auto r = process::kp::op_pro_invoke(m->root(), &info);
        REQUIRE(r.has_value());
        s.outcomes.push_back(arrival.result.outcome);
        s.operations.push_back(arrival.result.operation);
        s.ttls.push_back(arrival.dg.ttl);
        if (pk.valid()) {
            s.sizes.push_back(pk.size_bits());
            (void)process::kp::op_pk_destroy(pk);
        }
    }

    std::shared_ptr<const packet::Format> fmt_;
};

}  // namespace

TEST_CASE("IP invokes the MPLS manager synchronously and MPLS pushes the label") {
    IpDriver::Shared& s = IpDriver::shared();
    s = IpDriver::Shared{};

    process::Network net({.seed = 3});
    clear_mpls_setups();
    register_models(net.models());
    register_all_formats(net.formats());
    ip::register_formats(net.formats());
    (void)net.models().add<IpDriver>("ip_driver");

    const process::ObjId node = *net.add_node("R1");
    process::ModuleAttrs a;
    a.process_model = std::string(model::mpls_mgr);
    const process::ObjId mpls = *net.add_module(node, "mpls", process::ModuleKind::Processor, a);
    a.process_model = "ip_driver";
    const process::ObjId ip_mod = *net.add_module(node, "ip", process::ModuleKind::Processor, a);
    // MPLS hands a packet back to IP on a stream, so the two modules are connected.
    process::StreamAttrs sa;
    sa.src_index = 0;
    sa.dest_index = 0;
    (void)net.add_stream(mpls, ip_mod, sa);
    process::StreamAttrs out;
    out.src_index = 1;
    out.dest_index = 1;
    (void)net.add_stream(mpls, ip_mod, out);  // stands in for the outgoing interface

    NodeData nd;
    nd.node_name = "R1";
    nd.gateway = true;
    PathList paths;
    nd.paths = &paths;
    nd.spaces.set_global(true);
    LabelSpace& ls = nd.spaces.handle_get(0);
    nd.ifaces[1].status = true;
    Nhlfe n;
    n.outgoing_label = 16;
    n.outgoing_interface = 1;
    n.lsp_name = "L1";
    const std::int32_t index = ls.nhlfe_add(n);
    NhlfeInfo bindng;
    bindng.nhlfe_index = index;
    bindng.weight = 1.0;
    bindng.original_weight = 1.0;
    bindng.lsp_name = "L1";
    const FecInfo fec = fec_info_create(-1, 6, std::nullopt, std::nullopt, -1, 80, -1);
    ls.bind_nhlfe_to_fec(fec.fec_name, bindng);

    MplsSetup setup;
    setup.data = &nd;
    setup.mpls_module = mpls;
    setup.ip_module = ip_mod;
    setup.mpls_status = true;
    setup.iface_out_strm[1] = 1;
    set_mpls_setup(mpls, setup);

    s.mpls_module = mpls;
    s.fec_name = fec.fec_name;

    REQUIRE(net.run_until(sec(20)).has_value());

    // The invocation happened inside IP's own event and the manager answered in place.
    CHECK(s.invocations == 1);
    REQUIRE(s.outcomes.size() == 1);
    CHECK(s.outcomes[0] == Outcome::ForwardedToInterface);
    CHECK(s.operations[0] == LabelOperation::Label_Operation_Push);
    CHECK(nd.pushed == 1);
    CHECK(nd.forwarded == 1);
    CHECK(net.errors().empty());
    // The packet left on the outgoing interface's stream, so IP saw it come back as an ordinary
    // arrival on the stream MPLS sent it on.
    CHECK(s.returned_to_ip == 1);
    clear_mpls_setups();
}

TEST_CASE("an unlabelled packet with no FEC is handed straight back to IP on its own stream") {
    IpDriver::Shared& s = IpDriver::shared();
    s = IpDriver::Shared{};

    process::Network net({.seed = 3});
    clear_mpls_setups();
    register_models(net.models());
    register_all_formats(net.formats());
    ip::register_formats(net.formats());
    (void)net.models().add<IpDriver>("ip_driver");

    const process::ObjId node = *net.add_node("R1");
    process::ModuleAttrs a;
    a.process_model = std::string(model::mpls_mgr);
    const process::ObjId mpls = *net.add_module(node, "mpls", process::ModuleKind::Processor, a);
    a.process_model = "ip_driver";
    const process::ObjId ip_mod = *net.add_module(node, "ip", process::ModuleKind::Processor, a);
    process::StreamAttrs sa;
    sa.src_index = 0;
    sa.dest_index = 0;
    (void)net.add_stream(mpls, ip_mod, sa);

    NodeData nd;
    nd.node_name = "R1";
    PathList paths;
    nd.paths = &paths;
    nd.spaces.set_global(true);
    (void)nd.spaces.handle_get(0);
    MplsSetup setup;
    setup.data = &nd;
    setup.mpls_module = mpls;
    setup.ip_module = ip_mod;
    setup.mpls_status = true;
    set_mpls_setup(mpls, setup);
    s.mpls_module = mpls;
    s.fec_name.clear();  // IP classified nothing

    REQUIRE(net.run_until(sec(20)).has_value());
    REQUIRE(s.outcomes.size() == 1);
    CHECK(s.outcomes[0] == Outcome::DeliveredToIp);
    CHECK(nd.delivered_to_ip == 1);
    CHECK(s.returned_to_ip == 1);
    clear_mpls_setups();
}
