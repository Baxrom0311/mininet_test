// The 56 bits a point-to-point interface adds to a datagram (spec 10.3), pinned where they are
// observable: as a SIZE on the wire.
//
// Why this file exists. The validation case `ip-forward-chain` compares an end-to-end delay in
// which the PPP framing is worth 224 us, and the case notes used to present our
// `LowerLayer::Ppp` declaration as the thing that produced it. It is not: that case has no
// transmitter module, so it folds the per-hop serialisation into a constant stream delay the case
// itself computes from `kPppHeaderBits`. Declaring the interfaces PPP or leaving them
// `Unspecified` gives bit-identical numbers for all seven compared statistics - MEASURED
// 2026-12-10, the whole run-stats output of the case is byte-identical either way. So no
// validation case guards the add/strip path, and `tests/test_frag.cpp` only checks the fragment
// count and the delivered payload, neither of which moves with the 56 bits.
//
// What is checked here, on the model itself: the size our IP layer puts on the wire out of a PPP
// interface, and the size a router puts on the wire when it received the datagram on one. The four
// combinations of (incoming interface PPP?, outgoing interface PPP?) separate the add path from
// the strip path, so neither can go missing without a failure here.
#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "ipnet.hpp"
#include "netlab/ip/types.hpp"

using namespace netlab::ip;
using namespace netlab::ip::testing;

namespace {

// What the tap saw, in the order it saw it.
struct WireLog {
    std::vector<std::uint64_t> bits;
};

// A module that is not an IP module, wired to an IP interface stream in place of a peer: it
// records the total size of every packet handed to it and destroys it. This is the only way to see
// the framed size from a test, because the receiving IP module strips the header again and the
// packet that reaches an application has neither header on it.
class WireTap final : public Process {
public:
    explicit WireTap(std::shared_ptr<WireLog> log) : log_(std::move(log)) {
        def_.model = "ip_test_wire_tap";
        def_.initial = "init";
        def_.states = {{"init", true, "", "", "nothing to set up: the tap only receives"},
                       {"wait", false, "", "wake", "records the size of every packet on the wire"}};
        def_.transitions = {{"init", "wait", "default", "", "tr_0"}, {"wait", "wait", "", "", "tr_1"}};
        def_.intrpts.begsim = true;
        def_.doc = "Wire tap (test instrument): records the size of every packet an IP interface sends it.";
    }
    const FsmDef& fsm() const override { return def_; }
    void bind(Binder& b) override { b.exec("wake", &WireTap::wake); }

private:
    void wake() {
        using namespace kp;
        if (op_intrpt_type().value_or(IntrptType::Invalid) != IntrptType::Stream) return;
        auto pk = op_pk_get(op_intrpt_strm().value_or(-1));
        if (!pk) return;
        log_->bits.push_back(pk->size_bits());
        (void)op_pk_destroy(*pk);
    }

    FsmDef def_;
    std::shared_ptr<WireLog> log_;
};

// h1 --- [r] --- tap: one host, optionally one router, and a tap in place of the next node's IP
// module. `in_lower` is the lower layer of every interface the datagram ARRIVES on, `out_lower`
// that of the interface it leaves by, so the two paths can be exercised one at a time.
struct TappedLink {
    Topology topo;
    std::shared_ptr<WireLog> log = std::make_shared<WireLog>();

    // `queued`: give the tapped interface a FIFO output queue, so the datagram leaves through
    // `ip_output_iface` instead of straight out of the forwarding core. That is a SECOND place
    // where the header is added, and the ip-forward-chain case reaches neither.
    TappedLink(bool with_router, LowerLayer in_lower, LowerLayer out_lower, bool queued = false)
        : queued_(queued) {
        if (with_router) {
            // h1's interface is the far end of the link the router RECEIVES on, so it takes
            // `in_lower` too: the datagram then arrives at the router carrying a PPP header
            // exactly when `in_lower` is Ppp, which is what lets the strip be tested on its own.
            topo.add("h1", host({iface("10.0.1.1", "255.255.255.0", 1500, in_lower)}, "10.0.1.2"));
            NodeIpConfig r = router({iface("10.0.1.2", "255.255.255.0", 1500, in_lower),
                                     iface("10.0.2.1", "255.255.255.0", 1500, out_lower)});
            r.static_routes = {StaticRouteConfig{"10.0.9.0", "255.255.255.0", "10.0.2.2", 1}};
            if (queued) {
                r.interfaces[1].qos_scheme = QueueScheme::Fifo;
                r.interfaces[1].qos_profile = "FIFO Profile";
                r.interfaces[1].reserved_bandwidth_type = BandwidthType::Absolute;
                r.interfaces[1].max_reserved_bandwidth = 1e6;
                r.interfaces[1].buffer_size = 1000000;
            }
            topo.add("r1", r);
            topo.connect("h1", 0, "r1", 0, SimTime::from_ms(1));
            tap_to("r1", 1);
        } else {
            topo.add("h1", host({iface("10.0.1.1", "255.255.255.0", 1500, out_lower)}, "10.0.1.2"));
            tap_to("h1", 0);
        }
    }

    // Replaces the peer of interface `index` with the tap module. The outgoing stream carries the
    // `ip addr index` attribute, which is how our dispatch finds the stream of an interface row
    // (spec 3.1) - the same tagging `Topology::connect` does between two IP modules.
    void tap_to(const std::string& node, std::int32_t index) {
        Network& net = topo.net();
        auto shared = log;
        (void)net.models().add("ip_test_wire_tap",
                               [shared] { return std::unique_ptr<Process>(std::make_unique<WireTap>(shared)); });
        const ObjId tap_node = net.add_node("tap", 0).value_or(kInvalidObjId);
        REQUIRE(tap_node != kInvalidObjId);
        ModuleAttrs attrs;
        attrs.process_model = "ip_test_wire_tap";
        const ObjId tap = net.add_module(tap_node, "wire", ModuleKind::Processor, attrs).value_or(kInvalidObjId);
        REQUIRE(tap != kInvalidObjId);
        auto s = net.add_stream(topo.node(node).ip, tap,
                                StreamAttrs{index + 1, 0, SimTime::from_ms(1), IntrptMethod::Scheduled});
        REQUIRE(s.has_value());
        net.set_attr(*s, "ip addr index", AttrValue{static_cast<std::int64_t>(index)});
    }

    // Sends one datagram of `payload_bits` towards an address that is off-link on every node, so
    // it leaves by the tapped interface, and returns the size it had on the wire.
    std::uint64_t wire_size(std::uint64_t payload_bits) {
        SendSpec s;
        s.at = 1.0;
        s.dest = "10.0.9.9";
        s.payload_bits = payload_bits;
        topo.node("h1").hooks->sends = {s};
        REQUIRE(topo.run(sec(3)).has_value());
        REQUIRE(log->bits.size() == 1);
        return log->bits.front();
    }

    bool queued_ = false;
};

// The datagram of the `ip-forward-chain` case: 500 bytes of payload and the 160-bit IPv4 header.
constexpr std::uint64_t kPayloadBits = 4000;
constexpr std::uint64_t kDgramBits = kPayloadBits + kIpv4HeaderBits;

}  // namespace

TEST_CASE("the header is seven bytes") {
    // The value itself, stated once: 56 bits = 7 bytes. MEASURED on the reference simulator in the
    // `ip-forward-chain` capture (4 * 56 bits at 1 Mbit/s = 224 us of its end-to-end delay) and
    // independently in the tcp-transfer work.
    CHECK(kPppHeaderBits == 56);
    CHECK(kPppHeaderBits == 8 * 7);
    CHECK(kDgramBits == 4160);
}

TEST_CASE("a datagram leaving a PPP interface is 56 bits bigger on the wire") {
    TappedLink ppp(false, LowerLayer::Unspecified, LowerLayer::Ppp);
    CHECK(ppp.wire_size(kPayloadBits) == kDgramBits + kPppHeaderBits);  // 4216

    SECTION("and exactly the datagram when the interface is not a point-to-point one") {
        TappedLink plain(false, LowerLayer::Unspecified, LowerLayer::Unspecified);
        CHECK(plain.wire_size(kPayloadBits) == kDgramBits);  // 4160
    }
    SECTION("the difference between the two is the header and nothing else") {
        TappedLink a(false, LowerLayer::Unspecified, LowerLayer::Ppp);
        TappedLink b(false, LowerLayer::Unspecified, LowerLayer::Unspecified);
        CHECK(a.wire_size(kPayloadBits) - b.wire_size(kPayloadBits) == kPppHeaderBits);
    }
    SECTION("the framing does not depend on the datagram's size") {
        TappedLink small(false, LowerLayer::Unspecified, LowerLayer::Ppp);
        CHECK(small.wire_size(800) == 800 + kIpv4HeaderBits + kPppHeaderBits);
    }
}

TEST_CASE("a router strips the header it received before adding its own") {
    // In PPP, out PPP: one header on the wire, not two. A missing strip would read 4272.
    TappedLink both(true, LowerLayer::Ppp, LowerLayer::Ppp);
    CHECK(both.wire_size(kPayloadBits) == kDgramBits + kPppHeaderBits);  // 4216, not 4272

    SECTION("in PPP, out plain: the strip is the only thing that happens") {
        // This isolates the strip: if the incoming header were left on the datagram, the wire size
        // out of a non-PPP interface would be 4216 instead of 4160.
        TappedLink strip_only(true, LowerLayer::Ppp, LowerLayer::Unspecified);
        CHECK(strip_only.wire_size(kPayloadBits) == kDgramBits);  // 4160
    }
    SECTION("in plain, out PPP: the add is the only thing that happens") {
        TappedLink add_only(true, LowerLayer::Unspecified, LowerLayer::Ppp);
        CHECK(add_only.wire_size(kPayloadBits) == kDgramBits + kPppHeaderBits);  // 4216
    }
    SECTION("neither end point-to-point: the datagram crosses the router unchanged") {
        TappedLink plain(true, LowerLayer::Unspecified, LowerLayer::Unspecified);
        CHECK(plain.wire_size(kPayloadBits) == kDgramBits);  // 4160
    }
}

TEST_CASE("the output-interface path frames the datagram too") {
    // `ip_output_iface` adds the header at its own send site, which the forwarding core's path
    // above never reaches. Both have to be pinned, because the ip-forward-chain case reaches
    // neither: at `qos_scheme = None` no output process is spawned at all. (This test is about
    // the SIZE only. What that output queue serialises - whether its service time counts the
    // framing - is a separate question, paced in tests/test_acceptance.cpp and not yet compared
    // with the reference simulator on a PPP interface.)
    TappedLink queued(true, LowerLayer::Ppp, LowerLayer::Ppp, true);
    CHECK(queued.wire_size(kPayloadBits) == kDgramBits + kPppHeaderBits);  // 4216

    SECTION("without the point-to-point lower layer the same queue sends the bare datagram") {
        TappedLink plain(true, LowerLayer::Unspecified, LowerLayer::Unspecified, true);
        CHECK(plain.wire_size(kPayloadBits) == kDgramBits);  // 4160
    }
}
