// The edges: the smallest and the largest SDU, a port with no rate and no buffer, a run that
// lasts no time at all, a host with nothing attached to it, and a switch with no ports.
//
// None of these is a scenario anyone would build on purpose. They are here because every one of
// them reaches a division, a cast or a loop bound in this module, and a model that answers them
// with a crash, a hang or a silent wrong number is worse than one that refuses them.
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "atmfix.hpp"
#include "netlab/atm/builder.hpp"
#include "netlab/atm/scenario.hpp"
#include "netlab/atm/switch.hpp"
#include "netlab/process/models.hpp"

using namespace netlab;
using namespace netlab::atm;
using namespace netlab::atm::test;
using Catch::Matchers::WithinAbs;

namespace {

// One source host, one switch, one destination host, one PVC - the smallest thing that can
// carry an SDU end to end. `sdu_bits` of 0 is allowed on purpose.
struct Tiny {
    process::Network net;
    AtmBuilder b{net};
    HostNode src, dst;
    SwitchNode sw;
    process::ObjId gen = process::kInvalidObjId;
    process::ObjId sink = process::kInvalidObjId;

    Tiny(std::uint32_t sdu_bits, int sdus, double host_rate = kRateOc3, std::uint32_t host_buffer = 10000)
        : net({.seed = 1, .partitions = 1, .threads = 1}) {
        process::models::register_std_models(net.models());
        HostOptions ho;
        ho.rate_bps = host_rate;
        ho.buffer_cells = host_buffer;
        ho.thresholds.efci = 1.0;
        ho.thresholds.clp0_epd = 1.1;
        ho.thresholds.clp1_epd = 1.1;
        ho.thresholds.clp0_ppd = 1.1;
        ho.thresholds.clp1_ppd = 1.1;
        SwitchOptions so;
        so.buffer_cells = 20000;
        sw = b.add_switch("sw", 2, so);
        src = b.add_host("src", ho);
        dst = b.add_host("dst", ho);
        REQUIRE(b.connect(src.port, sw.ports[0], SimTime::from_us(10)));
        REQUIRE(b.connect(dst.port, sw.ports[1], SimTime::from_us(10)));

        process::ModuleAttrs sa;
        sa.process_model = "simple_source";
        gen = *net.add_module(src.node, "gen", process::ModuleKind::Processor, sa);
        net.set_attr(gen, "Packet Interarrival Time", process::AttrValue{std::string("constant (0.01)")});
        net.set_attr(gen, "Packet Size", process::AttrValue{std::format("constant ({})", sdu_bits)});
        net.set_attr(gen, "Start Time", process::AttrValue{0.0});
        net.set_attr(gen, "Stop Time", process::AttrValue{0.01 * sdus - 0.005});
        (void)net.add_stream(gen, src.module,
                             process::StreamAttrs{.src_index = 0, .dest_index = src.higher_in_strm});

        process::ModuleAttrs ka;
        ka.process_model = "sink";
        sink = *net.add_module(dst.node, "sink", process::ModuleKind::Processor, ka);
        (void)net.add_stream(dst.module, sink,
                             process::StreamAttrs{.src_index = dst.higher_out_strm, .dest_index = 0});

        PvcHop hop;
        hop.sw = &sw;
        hop.in_port = 0;
        hop.out_port = 1;
        hop.in_vpi = 1;
        hop.in_vci = 100;
        hop.out_vpi = 2;
        hop.out_vci = 200;
        REQUIRE(b.add_pvc(src, dst, {hop}, ServiceCategory::Ubr));
        b.commit();
    }

    ~Tiny() { clear_atm_setups_for(net); }
};

// A source that hands the AAL one SDU a millisecond into the run with its next hop on an ICI
// rather than in a field of the SDU, which is how the ip module tells an output interface where
// a datagram is going. The attribute is a signed 64-bit value there, so that is what this
// writes, and the address is fixed so the test needs no handle on the live process.
constexpr std::string_view kIciFormat = "atm_test_next_hop_ici";
constexpr std::uint32_t kIciNextHop = 0x0A000207u;  // 10.0.2.7

class IciSource final : public process::Process {
public:
    static constexpr int kCodeSend = 11;

    const process::FsmDef& fsm() const override {
        static const process::FsmDef def = [] {
            process::FsmDef d;
            d.model = "ici_source";
            d.initial = "init";
            d.states = {{"init", true, "init", "", "arm the single send"},
                        {"idle", false, "", "", "waiting for the send interrupt"},
                        {"send", true, "send", "", "hand one SDU down with an ICI"}};
            d.transitions = {{"init", "idle", "default", "", "tr_0"},
                             {"idle", "send", "SEND", "", "tr_1"},
                             {"idle", "idle", "default", "", "tr_2"},
                             {"send", "idle", "default", "", "tr_3"}};
            d.intrpts.begsim = true;
            return d;
        }();
        return def;
    }

    void bind(process::Binder& b) override {
        b.exec("init", &IciSource::init_enter);
        b.exec("send", &IciSource::send_enter);
        b.cond("SEND", &IciSource::is_send);
    }

private:
    void init_enter() {
        (void)netlab::process::kp::op_intrpt_schedule_self(SimTime::from_ms(1), kCodeSend);
    }
    bool is_send() const { return intrpt().type == process::IntrptType::Self && intrpt().code == kCodeSend; }
    void send_enter() {
        using namespace netlab::process::kp;
        const SimTime now = op_sim_time().value_or(SimTime{});
        packet::Packet sdu =
            packet::Packet::abstract(module().network().packet_ids(module().partition()), now, 320);
        if (auto ici = op_ici_create(kIciFormat); ici) {
            (void)op_ici_attr_set_int64(*ici, "next_addr", static_cast<std::int64_t>(kIciNextHop));
            (void)op_pk_ici_set(sdu, std::move(*ici));
        }
        (void)op_pk_send(std::move(sdu), 0);
    }
};

}  // namespace

TEST_CASE("an SDU of no octets at all still costs one whole cell and arrives") {
    // AAL5's trailer has to go somewhere, so the smallest possible CPCS-PDU is one cell and a
    // zero-length SDU is a real thing a higher layer can hand down.
    const Aal5Sizing z = aal5_sizing(0);
    CHECK(z.pdu_octets == 48);
    CHECK(z.pad_octets == 40);
    CHECK(z.cells == 1);

    Tiny t(0, 5);
    (void)t.net.run_until(SimTime::from_seconds(0.5));
    CHECK(t.net.errors().empty());
    const AtmUniProcess* s = uni_process_of(t.net, t.src.module);
    const AtmUniProcess* d = uni_process_of(t.net, t.dst.module);
    REQUIRE(s != nullptr);
    REQUIRE(d != nullptr);
    CHECK(s->sdus_sent() == 5);
    CHECK(s->cells_sent() == 5);  // one cell per SDU
    CHECK(d->cells_received() == 5);
    CHECK(d->sdus_delivered() == 5);
    CHECK(d->reassembly_errors() == 0);
    // And the switch charged a full 424 bits for each of them in both directions.
    const AtmSwitchProcess* p = switch_process_of(t.net, t.sw.module);
    REQUIRE(p != nullptr);
    CHECK(p->fabric().counters(0).bits_rcvd == 5 * kCellBits);
    CHECK(p->fabric().counters(1).bits_sent == 5 * kCellBits);
}

TEST_CASE("an SDU of one octet costs the same one cell") {
    const Aal5Sizing z = aal5_sizing(1);
    CHECK(z.pdu_octets == 48);
    CHECK(z.cells == 1);
    Tiny t(8, 3);
    (void)t.net.run_until(SimTime::from_seconds(0.5));
    CHECK(t.net.errors().empty());
    const AtmUniProcess* d = uni_process_of(t.net, t.dst.module);
    REQUIRE(d != nullptr);
    CHECK(d->sdus_delivered() == 3);
    CHECK(d->cells_received() == 3);
}

TEST_CASE("the largest SDU AAL5 can carry survives a whole round trip") {
    // 65535 octets is the limit of the 16-bit Length field: 1366 cells, and one octet more is
    // refused outright rather than silently truncated into a wrong Length.
    const Aal5Sizing z = aal5_sizing(kAal5MaxSduOctets);
    CHECK(z.pdu_octets == 65568);
    CHECK(z.cells == 1366);
    CHECK(aal5_length_consistent(kAal5MaxSduOctets, 1366));
    CHECK_FALSE(aal5_length_consistent(kAal5MaxSduOctets, 1367));
    CHECK_FALSE(aal5_length_consistent(kAal5MaxSduOctets, 1365));

    Fixture f;
    CHECK_FALSE(aal5_build_pdu(f.ids, f.now, f.pdu_fmt(), f.sdu(kAal5MaxSduOctets + 1), {}).valid());

    Tiny t(kAal5MaxSduOctets * 8, 2);
    (void)t.net.run_until(SimTime::from_seconds(1.0));
    CHECK(t.net.errors().empty());
    const AtmUniProcess* s = uni_process_of(t.net, t.src.module);
    const AtmUniProcess* d = uni_process_of(t.net, t.dst.module);
    REQUIRE(s != nullptr);
    REQUIRE(d != nullptr);
    CHECK(s->sdus_sent() == 2);
    CHECK(s->cells_sent() == 2 * 1366);
    CHECK(d->sdus_delivered() == 2);
    CHECK(d->reassembly_errors() == 0);
    // The reassembler's own cut-off is exactly this PDU, so a legal maximum PDU must not trip
    // it: one more cell in the run would.
    CHECK(d->cells_received() == 2 * 1366);
}

TEST_CASE("a run of no duration carries nothing off the node it started on") {
    Tiny t(4096, 5);
    (void)t.net.run_until(SimTime{});
    CHECK(t.net.errors().empty());
    const AtmUniProcess* s = uni_process_of(t.net, t.src.module);
    const AtmSwitchProcess* p = switch_process_of(t.net, t.sw.module);
    REQUIRE(s != nullptr);
    REQUIRE(p != nullptr);
    // Time zero is a real instant, so the processes initialise and the source's first SDU is
    // generated and segmented. What cannot happen is anything that takes time: no cell has
    // finished being clocked out, so nothing has left the host and nothing has reached the
    // switch.
    CHECK(s->sdus_sent() == 1);
    CHECK(s->cells_sent() == 0);
    CHECK(p->fabric().counters(0).cells_rcvd == 0);
    // The one statistic a switch writes at time zero is its buffer occupancy, and it is empty.
    const auto* buf = t.net.local_stat(t.sw.module, std::string(stat::sw_buffer_usage_pkts), 0);
    REQUIRE(buf != nullptr);
    for (const process::Sample& v : *buf) CHECK(v.value == 0.0);
}

TEST_CASE("a host with nothing attached to its line keeps its cells instead of losing count") {
    // A node with no links is a configuration mistake, not a protocol event. The AAL still
    // segments, the port still serialises, and the cells go nowhere - but the counters have to
    // stay honest about it.
    process::Network net({.seed = 1, .partitions = 1, .threads = 1});
    process::models::register_std_models(net.models());
    AtmBuilder b(net);
    HostOptions ho;
    ho.thresholds.clp0_epd = 1.1;
    ho.thresholds.clp1_epd = 1.1;
    ho.thresholds.clp0_ppd = 1.1;
    ho.thresholds.clp1_ppd = 1.1;
    HostNode h = b.add_host("lonely", ho);
    process::ModuleAttrs sa;
    sa.process_model = "simple_source";
    const process::ObjId gen = *net.add_module(h.node, "gen", process::ModuleKind::Processor, sa);
    net.set_attr(gen, "Packet Interarrival Time", process::AttrValue{std::string("constant (0.01)")});
    net.set_attr(gen, "Packet Size", process::AttrValue{std::string("constant (4096)")});
    net.set_attr(gen, "Start Time", process::AttrValue{0.0});
    net.set_attr(gen, "Stop Time", process::AttrValue{0.045});
    (void)net.add_stream(gen, h.module, process::StreamAttrs{.src_index = 0, .dest_index = h.higher_in_strm});
    REQUIRE(b.add_host_connection(h, 1, 100, ServiceCategory::Ubr) > 0);
    b.commit();

    (void)net.run_until(SimTime::from_seconds(0.2));
    const AtmUniProcess* p = uni_process_of(net, h.module);
    REQUIRE(p != nullptr);
    CHECK(p->sdus_sent() == 5);
    CHECK(p->cells_sent() == 5 * 11);  // 512 octets -> 528 -> 11 cells
    CHECK(p->sdus_delivered() == 0);
    CHECK(p->cells_received() == 0);
    clear_atm_setups_for(net);
}

TEST_CASE("an SDU too large for any CPCS-PDU is counted when it is dropped, not dropped quietly") {
    // The CPCS-PDU Length field is 16 bits, so 65535 octets is the ceiling and a 65536-octet SDU
    // cannot be carried. The AAL has to drop it - but the first version returned without counting
    // anything, which is how a scenario comes to show throughput that quietly went missing.
    Tiny t(65536 * 8, 3);
    (void)t.net.run_until(SimTime::from_seconds(0.2));
    const AtmUniProcess* s = uni_process_of(t.net, t.src.module);
    const AtmUniProcess* d = uni_process_of(t.net, t.dst.module);
    REQUIRE(s != nullptr);
    REQUIRE(d != nullptr);
    CHECK(s->sdus_oversized() == 3);
    CHECK(s->sdus_sent() == 0);
    CHECK(s->cells_sent() == 0);
    CHECK(s->sdus_unroutable() == 0);  // it was routable; it was too big
    CHECK(d->sdus_delivered() == 0);
    // And one octet less is carried, so the ceiling is where it is meant to be.
    Tiny ok(65535 * 8, 1);
    (void)ok.net.run_until(SimTime::from_seconds(0.2));
    const AtmUniProcess* s2 = uni_process_of(ok.net, ok.src.module);
    REQUIRE(s2 != nullptr);
    CHECK(s2->sdus_oversized() == 0);
    CHECK(s2->sdus_sent() == 1);
    CHECK(s2->cells_sent() == 1366);
}

TEST_CASE("a port with no rate and a queue with no room are refusals, not divisions by zero") {
    SECTION("a zero rate clocks a cell out in no time rather than for ever") {
        AtmSwitch sw;
        SwitchPortConfig c;
        c.rate_bps = 0.0;
        const PortId p = sw.add_port(c);
        CHECK(sw.cell_transmit_time(p) == SimTime{});
        SwitchPortConfig n;
        n.rate_bps = -1.0;
        CHECK(sw.cell_transmit_time(sw.add_port(n)) == SimTime{});
    }
    SECTION("a queue with no capacity reports itself full and takes nothing") {
        Fixture f;
        PortQueueConfig cfg;
        cfg.capacity_cells = 0;
        PortQueues q(cfg);
        (void)q.add_vc(7, ServiceCategory::Ubr);
        CHECK(q.occupancy() == 1.0);
        CellHeader h;
        h.vpi = 1;
        h.vci = 100;
        h.pt = kPtUserDataLast;
        const EnqueueResult r = q.enqueue(7, make_cell(f.ids, f.now, f.cell_fmt(), h, {}), f.now);
        CHECK(r.outcome != EnqueueOutcome::Queued);
        CHECK(q.used_cells() == 0);
        CHECK(q.dequeue(f.now) == std::nullopt);
    }
}

TEST_CASE("a switch with no ports initialises, registers nothing per port and drops what it gets") {
    process::Network net({.seed = 1, .partitions = 1, .threads = 1});
    process::models::register_std_models(net.models());
    AtmBuilder b(net);
    SwitchNode sw = b.add_switch("empty", 0);
    b.commit();
    (void)net.run_until(SimTime::from_seconds(0.01));
    CHECK(net.errors().empty());
    const AtmSwitchProcess* p = switch_process_of(net, sw.module);
    REQUIRE(p != nullptr);
    CHECK(p->fabric().port_count() == 0);
    CHECK(p->cells_in_flight() == 0);
    CHECK(p->cells_in_lookup() == 0);
    clear_atm_setups_for(net);
}

TEST_CASE("a cell that is not a cell is refused by the fabric without being counted as carried") {
    Fixture f;
    AtmSwitch sw;
    SwitchPortConfig c;
    const PortId p = sw.add_port(c);
    ConnEntry e;
    e.in_port = p;
    e.in_vpi = 1;
    e.in_vci = 100;
    e.out_port = p;
    e.out_vpi = 1;
    e.out_vci = 100;
    e.conn_ref = 1;
    REQUIRE(sw.add_connection(e, SimTime{}));

    // An abstract packet with no format at all, which is what a misconfigured stream delivers.
    const ArrivalResult r = sw.arrive(p, packet::Packet::abstract(f.ids, f.now, 424), SimTime{});
    CHECK(r.action == CellAction::DroppedUnknownVc);
    CHECK(sw.counters(p).cells_rcvd == 0);
    CHECK(sw.counters(p).cells_dropped == 1);
    // Pinned, not endorsed: this is the one path where a port's counters do not reconcile,
    // because the packet is counted as dropped without first being counted as received, and
    // 424 bits are charged to `bits_dropped` for a packet whose size nobody read. It cannot
    // happen in a scenario this module builds - a stream has to be wired by hand to produce it -
    // and the reference has no answer for it, so the behaviour is recorded rather than changed.
    // See atm.md open item 27.
    CHECK(sw.counters(p).bits_dropped == kCellBits);
    CHECK(sw.counters(p).bits_rcvd == 0);
    // No class was charged, because no connection was ever resolved.
    for (std::size_t i = 0; i < kServiceCategoryCount; ++i) {
        CHECK(sw.clr().offered_count(static_cast<ServiceCategory>(i)) == 0);
        CHECK(sw.clr().discarded_count(static_cast<ServiceCategory>(i)) == 0);
    }
    // An out-of-range port is refused the same way.
    const ArrivalResult bad = sw.arrive(9, make_cell(f.ids, f.now, f.cell_fmt(), CellHeader{}, {}), SimTime{});
    CHECK(bad.action == CellAction::DroppedUnknownVc);
}

TEST_CASE("the connection table refuses the keys a cell header cannot carry") {
    ConnTable t;
    auto entry = [](std::uint32_t in_vpi, std::uint32_t in_vci, std::uint32_t out_vpi, std::uint32_t out_vci) {
        ConnEntry e;
        e.in_port = 0;
        e.in_vpi = in_vpi;
        e.in_vci = in_vci;
        e.out_port = 1;
        e.out_vpi = out_vpi;
        e.out_vci = out_vci;
        return e;
    };
    // The widest legal keys are accepted.
    CHECK(t.add(entry(kMaxVpi, kMaxVci, kMaxVpi, kMaxVci)));
    // One past either width is not.
    CHECK_FALSE(t.add(entry(kMaxVpi + 1, 100, 1, 100)));
    CHECK_FALSE(t.add(entry(1, kMaxVci + 1, 1, 100)));
    CHECK_FALSE(t.add(entry(1, 100, kMaxVpi + 1, 100)));
    CHECK_FALSE(t.add(entry(1, 100, 1, kMaxVci + 1)));
    // A reserved VCI needs saying so explicitly, on either side.
    CHECK_FALSE(t.add(entry(1, kVciSignalling, 1, 100)));
    CHECK_FALSE(t.add(entry(1, 100, 1, kVciSignalling)));
    CHECK(t.add(entry(1, kVciSignalling, 1, kVciSignalling), true));
    CHECK(t.size() == 2);
    // And the same ingress key twice is one connection too many.
    CHECK_FALSE(t.add(entry(kMaxVpi, kMaxVci, 1, 100)));
}

TEST_CASE("the scenario parser refuses a value that is finite but too large for its destination") {
    // Refusing a negative, an infinity and a NaN is not the whole of it: a FINITE value too
    // large for the integer it is going into is the same undefined behaviour. `ports=1e20` used
    // to be narrowed to a 32-bit port count out of range - undefined - and the switch then tried
    // to build whatever number came out of it: a run of this test allocated 21 TB of address
    // space and 11 GB of resident memory before it was killed. Every one of these is now a
    // refusal with the line it is on.
    struct Case {
        std::string text;
        int line;
        std::string message;
    };
    const Case cases[] = {
        {"switch a ports=1e20\n", 1, "ports=\"1e20\" is too large to be a non-negative number"},
        {"switch a ports=5000000000\n", 1, "ports=\"5000000000\" is too large to be a non-negative number"},
        {"switch a ports=2000\n", 1, "a switch may have at most 1024 ports"},
        {"switch a ports=2 buffer=1e30\n", 1, "buffer=\"1e30\" is too large to be a number of cells"},
        {"duration 1e30\nswitch a ports=2\n", 1, "duration must be at most 86400 seconds"},
        {"partitions 1e10\nswitch a ports=2\n", 1, "partitions must be at most 1024"},
        {"threads 1e10\nswitch a ports=2\n", 1, "threads must be at most 1024"},
        {"switch a ports=2\nswitch b ports=2\nlink a:0 b:0 delay=1e30s\n", 3,
         "delay=\"1e30s\" is not a time"},
        {"switch a ports=2\nhost h\nvc v host=h vpi=1 vci=40 mbs=1e20\n", 3,
         "mbs=\"1e20\" is too large to be a number of cells"},
        {"switch a ports=2\nhost h\nvc v host=h vpi=1e20 vci=40\n", 3,
         "vpi=\"1e20\" is too large to be a non-negative number"},
        {"switch a ports=2\nhost h\nvc v host=h vpi=1 vci=40 weight=1e20\n", 3,
         "weight=\"1e20\" is too large to be a number"},
        {"switch a ports=2\nhost h\nvc v host=h vpi=1 vci=40\nsource h vc=v interarrival=0.1 size=1e20\n", 4,
         "size=\"1e20\" is too large to be a non-negative number"},
    };
    for (const Case& c : cases) {
        clear_atm_setups();
        INFO("scenario:\n" << c.text);
        auto r = Scenario::parse(c.text);
        REQUIRE_FALSE(r.has_value());
        CHECK(r.error().line == c.line);
        CHECK(r.error().message == c.message);
    }

    // The bounds are not so tight that a real scenario trips over them: a day of simulated time
    // and a 1024-port switch are both still accepted.
    clear_atm_setups();
    auto big = Scenario::parse("duration 86400\nswitch a ports=1024\n");
    if (!big) INFO("unexpected error: " << big.error().str());
    CHECK(big.has_value());
    clear_atm_setups();
}

TEST_CASE("a next hop that arrives on an ICI rather than in the SDU still chooses the VC") {
    // The ip module writes the chosen next hop into the datagram AND onto the ICI it hands down,
    // and the ICI attribute is a signed 64-bit value. The first version of this module read the
    // ICI with the unsigned accessor, which fails on a signed field, and only looked at the ICI
    // at all for an SDU with no format - so the branch could never fire and an SDU whose hop was
    // only on the ICI went out on whichever VC was the default. Two PVCs to two different hosts
    // make the wrong choice visible.
    process::Network net({.seed = 1, .partitions = 1, .threads = 1});
    process::models::register_std_models(net.models());
    REQUIRE(net.models().add<IciSource>("ici_source"));
    packet::FormatDef fd;
    fd.name = std::string(kIciFormat);
    fd.fields = {packet::FieldDef::int_("next_addr", 64)};
    REQUIRE(net.formats().add(fd));

    AtmBuilder b{net};
    HostOptions ho;
    ho.rate_bps = kRateOc3;
    ho.buffer_cells = 1000;
    ho.thresholds.efci = 1.0;
    ho.thresholds.clp0_epd = 1.1;
    ho.thresholds.clp1_epd = 1.1;
    ho.thresholds.clp0_ppd = 1.1;
    ho.thresholds.clp1_ppd = 1.1;
    SwitchOptions so;
    so.buffer_cells = 5000;
    SwitchNode sw = b.add_switch("sw", 3, so);
    HostNode src = b.add_host("src", ho);
    HostNode first = b.add_host("first", ho);
    HostNode second = b.add_host("second", ho);
    REQUIRE(b.connect(src.port, sw.ports[0], SimTime::from_us(10)));
    REQUIRE(b.connect(first.port, sw.ports[1], SimTime::from_us(10)));
    REQUIRE(b.connect(second.port, sw.ports[2], SimTime::from_us(10)));

    process::ModuleAttrs sa;
    sa.process_model = "ici_source";
    const process::ObjId gen = *net.add_module(src.node, "gen", process::ModuleKind::Processor, sa);
    (void)net.add_stream(gen, src.module,
                         process::StreamAttrs{.src_index = 0, .dest_index = src.higher_in_strm});

    auto add_sink = [&](HostNode& h) {
        process::ModuleAttrs ka;
        ka.process_model = "sink";
        const process::ObjId k = *net.add_module(h.node, "sink", process::ModuleKind::Processor, ka);
        (void)net.add_stream(h.module, k,
                             process::StreamAttrs{.src_index = h.higher_out_strm, .dest_index = 0});
    };
    add_sink(first);
    add_sink(second);

    // The first PVC is made the host's default, so a wrong read of the hop lands on it rather
    // than on the one the ICI names.
    PvcHop h1;
    h1.sw = &sw;
    h1.in_port = 0;
    h1.out_port = 1;
    h1.in_vpi = 1;
    h1.in_vci = 100;
    h1.out_vpi = 1;
    h1.out_vci = 100;
    REQUIRE(b.add_pvc(src, first, {h1}, ServiceCategory::Ubr));
    PvcHop h2;
    h2.sw = &sw;
    h2.in_port = 0;
    h2.out_port = 2;
    h2.in_vpi = 2;
    h2.in_vci = 200;
    h2.out_vpi = 2;
    h2.out_vci = 200;
    REQUIRE(b.add_pvc(src, second, {h2}, ServiceCategory::Ubr));
    REQUIRE(b.set_host_connection_next_hop(src, 0, netaddr::Ipv4Address(0x0A000101u)));
    REQUIRE(b.set_host_connection_next_hop(src, 1, netaddr::Ipv4Address(kIciNextHop)));
    REQUIRE(b.set_host_connection_default(src, 0));
    b.commit();

    (void)net.run_until(SimTime::from_ms(20));
    CHECK(net.errors().empty());

    const AtmUniProcess* s = uni_process_of(net, src.module);
    const AtmUniProcess* a = uni_process_of(net, first.module);
    const AtmUniProcess* c = uni_process_of(net, second.module);
    REQUIRE(s != nullptr);
    REQUIRE(a != nullptr);
    REQUIRE(c != nullptr);
    CHECK(s->sdus_sent() == 1);
    CHECK(s->sdus_unroutable() == 0);
    CHECK(c->sdus_delivered() == 1);  // the host the ICI named
    CHECK(a->sdus_delivered() == 0);  // not the host that happens to be the default
    clear_atm_setups_for(net);
}
