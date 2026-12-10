// UDP over IP over ATM: the real `udp` module, the real `ip` module and the ATM cloud in one
// stack, with nothing stubbed between the application and the cells.
//
//   application -> tpal -> udp -> ip_encap -> ip -> aal5 -> switch -> aal5 -> ip -> ... -> app
//
// The point of this test is that no layer was adapted to make it work: `udp` and `ip` are used
// exactly as their own modules ship them, and ATM appears to IP as an interface whose lower
// layer is ATM. See sim/docs/atm.md section 11.
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "harness.hpp"  // the udp module's own application stub
#include "netlab/atm/builder.hpp"
#include "netlab/ip/config.hpp"
#include "netlab/ip/module_data.hpp"
#include "netlab/ip/processes.hpp"
#include "netlab/udp/formats.hpp"
#include "netlab/udp/tpal.hpp"

using namespace netlab;
using namespace netlab::atm;
using namespace netlab::udp;
using namespace netlab::udp::testing;
using netlab::process::IntrptType;
using netlab::process::kInvalidObjId;
using netlab::process::Network;
using netlab::process::ObjId;
using Catch::Matchers::WithinAbs;

namespace {

constexpr std::uint64_t kAppBits = 8000;  // 1000 octets of application data
constexpr std::string_view kClientIp = "10.0.1.2";
constexpr std::string_view kServerIp = "10.0.1.3";

// One application packet, sized by a pseudo field so the simulated size is exactly what the
// application asked for - the same device the udp module's own tests use.
packet::FormatDef gna_format() {
    return {"gna_atm", {packet::FieldDef::int_("command", 0)}};
}

netlab::process::KpResult<packet::Packet> app_packet(std::uint64_t bits) {
    using namespace netlab::process::kp;
    auto pk = op_pk_create_fmt("gna_atm");
    if (!pk) return pk;
    (void)op_pk_nfd_set_int64(*pk, "command", TPALC_CMD_UNDEF);
    (void)op_pk_total_size_set(*pk, bits);
    return pk;
}

void join(Network& net, ObjId a, ObjId b, int a_out, int b_in, int b_out, int a_in) {
    (void)net.add_stream(a, b,
                         process::StreamAttrs{a_out, b_in, SimTime{}, process::IntrptMethod::Scheduled});
    (void)net.add_stream(b, a,
                         process::StreamAttrs{b_out, a_in, SimTime{}, process::IntrptMethod::Scheduled});
}

struct Stack {
    ObjId node = kInvalidObjId, udp = kInvalidObjId, encap = kInvalidObjId, ip = kInvalidObjId;
    ObjId tpal = kInvalidObjId, app = kInvalidObjId;
};

// Creation order is part of the node model and it is NOT the order of the layers: `udp` has to
// exist before `ip_encap` so that its process-registry entry is there when ip_encap walks its
// neighbours, and before the application so that UDP has left `init` by the time the
// application's own t = 0 interrupt opens a session. The layer order lives in the streams.
Stack add_host(Network& net, const std::string& name, const std::string& address,
               const std::string& app_model, kernel::PartitionId part) {
    Stack s;
    s.node = net.add_node(name, part).value_or(kInvalidObjId);
    auto mod = [&](const char* mname, const std::string& model) {
        process::ModuleAttrs a;
        a.process_model = model;
        return net.add_module(s.node, mname, process::ModuleKind::Processor, a).value_or(kInvalidObjId);
    };
    s.udp = mod("udp", std::string(kUdpModel));
    s.encap = mod("ip_encap", std::string(ip::kModelEncap));
    s.ip = mod("ip", std::string(ip::kModelDispatch));
    s.tpal = mod("tpal", "tpal_v3");
    s.app = mod("application", app_model);
    join(net, s.app, s.tpal, 0, 0, 0, 0);
    join(net, s.tpal, s.udp, 1, 0, 0, 1);
    join(net, s.udp, s.encap, 1, 0, 0, 1);
    join(net, s.encap, s.ip, 1, 0, 0, 1);
    // TPAL reads its own address from this node attribute; the ip module is configured with the
    // same one below, so the two layers agree.
    net.set_attr(s.node, "Primary IP Address", process::AttrValue{address});
    return s;
}

ip::IfaceConfig atm_iface(std::string_view address) {
    ip::IfaceConfig f;
    f.name = "IF0";
    f.address = std::string(address);
    f.subnet_mask = "255.255.255.0";
    f.mtu = 1500;
    f.lower = ip::LowerLayer::Atm;
    return f;
}

ip::NodeIpConfig atm_host_config(std::string_view address) {
    ip::NodeIpConfig c;
    c.gateway = false;
    c.processing.forwarding_rate = -1;
    c.loopbacks.push_back(ip::default_loopback());
    c.interfaces.push_back(atm_iface(address));
    return c;
}

// The whole scenario: two IP hosts with a full UDP stack, each attached to one ATM switch by an
// OC-3 line, with a PVC in each direction.
struct UdpOverAtm {
    Network net;
    AtmBuilder b;
    SwitchNode sw;
    HostNode a, c;
    Stack client, server;
    std::vector<AppEvent> client_log, server_log;
    std::shared_ptr<AppHooks> client_hooks = std::make_shared<AppHooks>();
    std::shared_ptr<AppHooks> server_hooks = std::make_shared<AppHooks>();
    SessionId session = kNoSession;
    SimTime link_delay = SimTime::from_us(50);

    UdpOverAtm() : net(process::NetworkConfig{}), b(net) {
        clear_atm_setups();
        REQUIRE(register_udp(net));
        ip::register_models(net);
        register_models(net);
        REQUIRE(net.formats().add(gna_format()));

        server_hooks->log = &server_log;
        server_hooks->wake_at = SimTime::from_seconds(1);
        server_hooks->on_wake = [](process::Process& p) {
            const ObjId tpal = dynamic_cast<AppStub&>(p).tpal();
            ServiceRegistration reg;
            reg.protocol = kProtocolUdp;
            reg.service_name = "Voice";
            reg.port = 2000;
            CHECK(tpal_register_service(tpal, reg));
            OpenRequest req;
            req.protocol = kProtocolUdp;
            req.remote_address = TpalC_Host_Unspec;
            req.service = "Voice";
            req.local_port = 2000;
            req.flags = TPALC_OPT_PASSIVE;
            req.sess_type = 2;
            req.type_of_service = -1;
            req.want_indication = false;
            CHECK(tpal_open(tpal, req));
        };
        client_hooks->log = &client_log;
        client_hooks->wake_at = SimTime::from_seconds(2);
        client_hooks->on_wake = [this](process::Process& p) {
            const ObjId tpal = dynamic_cast<AppStub&>(p).tpal();
            OpenRequest req;
            req.protocol = kProtocolUdp;
            req.remote_address = "server";
            req.service = "Voice";
            req.remote_port = 2000;
            req.sess_type = 1;
            auto r = tpal_open(tpal, req);
            REQUIRE(r);
            REQUIRE(r->ok());
            session = r->session;
            auto pk = app_packet(kAppBits);
            REQUIRE(pk);
            CHECK(tpal_send(tpal, session, std::move(*pk)));
        };
        register_test_models(net, "atm_client_app", client_hooks);
        (void)net.models().add("atm_server_app", [h = server_hooks] {
            return std::unique_ptr<process::Process>(std::make_unique<AppStub>(h));
        });

        client = add_host(net, "client", std::string(kClientIp), "atm_client_app", 0);
        server = add_host(net, "server", std::string(kServerIp), "atm_server_app", 0);
        REQUIRE(client.ip != kInvalidObjId);
        REQUIRE(server.ip != kInvalidObjId);
        ip::apply_config(net, client.ip, atm_host_config(kClientIp));
        ip::apply_config(net, server.ip, atm_host_config(kServerIp));

        SwitchOptions so;
        so.rate_bps = kRateOc3;
        so.buffer_cells = 1000;
        sw = b.add_switch("sw", 2, so);
        HostOptions ho;
        ho.rate_bps = kRateOc3;
        ho.buffer_cells = 10000;
        ho.thresholds.efci = 1.0;
        ho.thresholds.clp0_epd = 1.1;
        ho.thresholds.clp1_epd = 1.1;
        ho.thresholds.clp0_ppd = 1.1;
        ho.thresholds.clp1_ppd = 1.1;
        a = b.attach_host(client.node, ho);
        c = b.attach_host(server.node, ho);
        REQUIRE(b.connect(a.port, sw.ports[0], link_delay));
        REQUIRE(b.connect(c.port, sw.ports[1], link_delay));

        PvcHop ac;
        ac.sw = &sw;
        ac.in_port = 0;
        ac.out_port = 1;
        ac.in_vpi = 1;
        ac.in_vci = 100;
        ac.out_vpi = 2;
        ac.out_vci = 200;
        PvcHop ca = ac;
        ca.in_port = 1;
        ca.out_port = 0;
        ca.in_vpi = 3;
        ca.in_vci = 300;
        ca.out_vpi = 4;
        ca.out_vci = 400;
        REQUIRE(b.add_pvc(a, c, {ac}, ServiceCategory::NrtVbr));
        REQUIRE(b.add_pvc(c, a, {ca}, ServiceCategory::NrtVbr));
        REQUIRE(b.set_host_connection_next_hop(a, 0, *netaddr::Ipv4Address::parse(std::string(kServerIp))));
        REQUIRE(b.set_host_connection_next_hop(c, 0, *netaddr::Ipv4Address::parse(std::string(kClientIp))));
        b.commit();

        wire(client, a);
        wire(server, c);
    }

    // IP interface 0 hands datagrams to the AAL5 entity and takes them back. Interface k uses
    // stream index k + 1 on the ip module; the AAL5 entity's higher layer is stream 0.
    void wire(const Stack& s, const HostNode& h) {
        auto down = net.add_stream(
            s.ip, h.module,
            process::StreamAttrs{1, h.higher_in_strm, SimTime{}, process::IntrptMethod::Scheduled});
        auto up = net.add_stream(
            h.module, s.ip,
            process::StreamAttrs{h.higher_out_strm, 1, SimTime{}, process::IntrptMethod::Scheduled});
        REQUIRE(down);
        REQUIRE(up);
        net.set_attr(*down, "ip addr index", process::AttrValue{static_cast<std::int64_t>(0)});
        net.set_attr(*up, "ip addr index dest", process::AttrValue{static_cast<std::int64_t>(0)});
    }

    const AtmUniProcess* aal(const HostNode& h) { return uni_process_of(net, h.module); }
    const AtmSwitchProcess* fabric() { return switch_process_of(net, sw.module); }
};

}  // namespace

TEST_CASE("an application datagram crosses an ATM cloud through the real udp and ip modules") {
    UdpOverAtm f;
    REQUIRE(f.net.run_until(SimTime::from_seconds(3)));
    CHECK(f.net.errors().empty());

    // The server application received exactly the payload the client sent.
    int opens = 0, payloads = 0;
    SimTime arrival{};
    for (const AppEvent& e : f.server_log) {
        if (e.type == IntrptType::Remote && e.code == TPALC_EV_IND_OPEN) ++opens;
        if (e.type == IntrptType::Stream) {
            ++payloads;
            arrival = e.time;
            CHECK(e.pk_bits == kAppBits);
            REQUIRE(e.ind.has_value());
            CHECK(e.ind->remote_address == "client");
        }
    }
    CHECK(opens == 1);
    CHECK(payloads == 1);

    // The cell arithmetic for the whole stack: 1000 octets of application data, 8 of UDP header
    // and 20 of IP header is a 1028-octet datagram; plus the 8-octet CPCS-PDU trailer is 1036,
    // padded to 1056, which is 22 cells. Hand-computed, and the AAL agrees.
    const Aal5Sizing z = aal5_sizing(1028);
    CHECK(z.pdu_octets == 1056);
    CHECK(z.pad_octets == 20);
    CHECK(z.cells == 22);

    const AtmUniProcess* sender = f.aal(f.a);
    const AtmUniProcess* receiver = f.aal(f.c);
    REQUIRE(sender != nullptr);
    REQUIRE(receiver != nullptr);
    CHECK(sender->sdus_sent() == 1);
    CHECK(sender->cells_sent() == 22);
    CHECK(receiver->cells_received() == 22);
    CHECK(receiver->sdus_delivered() == 1);
    CHECK(receiver->reassembly_errors() == 0);
    CHECK(sender->sdus_unroutable() == 0);

    // The switch translated 1/100 to 2/200 and charged 424 bits a cell.
    const AtmSwitchProcess* sw = f.fabric();
    REQUIRE(sw != nullptr);
    CHECK(sw->fabric().counters(0).cells_rcvd == 22);
    CHECK(sw->fabric().counters(0).bits_rcvd == 22 * kCellBits);
    CHECK(sw->fabric().counters(1).cells_sent == 22);
    CHECK(sw->fabric().counters(0).unknown_vc == 0);
    CHECK(sw->fabric().counters(0).cells_dropped == 0);
    CHECK(sw->fabric().counters(1).cells_dropped == 0);

    // The one-way time is the ATM path and nothing else: UDP, TPAL and IP all use forced,
    // zero-time sends here, so the delay is 22 cells out of the client's line, the last cell
    // across the switch, and two propagation delays.
    const double tx = static_cast<double>(kCellBits) / kRateOc3;
    const double expected = 23 * tx + 2 * f.link_delay.seconds();
    REQUIRE(arrival != SimTime{});
    CHECK_THAT((arrival - SimTime::from_seconds(2)).seconds(), WithinAbs(expected, 5e-9));

    // And UDP's own session-delay statistic agrees, measured TPAL to TPAL.
    const auto delay = netlab::udp::testing::stat(f.net, f.server.tpal, "UDP.Session Delay (sec)");
    REQUIRE(delay.size() == 1);
    CHECK_THAT(delay[0].value, WithinAbs(expected, 5e-9));
}
