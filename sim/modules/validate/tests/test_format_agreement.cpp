// Every packet and ICI format that more than one module declares must be declared identically.
//
// Why this test exists. A format is registered by name. Several modules of one stack declare the
// same format -- a transport and the network layer both declare the ICIs between them, because
// neither may depend on the other -- and until 2026-12-17 each of them yielded to whatever was
// registered first without looking at it. Where two declarations disagreed, the module that
// registered second wrote fields the registered format did not have; `set_*` returned an error
// that the call site discarded, and the reader then read a field that had never been set. A
// destination address lost that way cannot be told from one never written, and nothing in the
// suite noticed. `inet_encap_req` was wrong in exactly this way in both registration orders.
//
// So: the disagreements are pinned here by name, and the pin is exact in both directions. A new
// one fails this test. Fixing one also fails this test, which is the point -- the fix comes with
// the removal of its line, and the list can only shrink.
#include <map>
#include <set>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "netlab/apps/common.hpp"
#include "netlab/apps/tpal.hpp"
#include "netlab/arp/formats.hpp"
#include "netlab/atm/formats.hpp"
#include "netlab/bgp/formats.hpp"
#include "netlab/eigrp/message.hpp"
#include "netlab/ethernet/formats.hpp"
#include "netlab/framerelay/formats.hpp"
#include "netlab/ip/formats.hpp"
#include "netlab/ip/forwarding.hpp"
#include "netlab/isis/formats.hpp"
#include "netlab/mpls/ldp.hpp"
#include "netlab/mpls/processes.hpp"
#include "netlab/mpls/rsvp.hpp"
#include "netlab/multicast/formats.hpp"
#include "netlab/netaddr/formats.hpp"
#include "netlab/ospf/formats.hpp"
#include "netlab/process/module.hpp"
#include "netlab/rtesupport/registry.hpp"
#include "netlab/tcp/formats.hpp"
#include "netlab/udp/formats.hpp"
#include "netlab/wireless/frames.hpp"

#include <type_traits>

using namespace netlab;

namespace {

const char* kind_name(packet::FieldKind k) {
    switch (k) {
        case packet::FieldKind::UInt: return "uint";
        case packet::FieldKind::Int: return "int";
        case packet::FieldKind::Double: return "dbl";
        case packet::FieldKind::String: return "str";
        case packet::FieldKind::Bytes: return "bytes";
        case packet::FieldKind::Packet: return "pk";
    }
    return "?";
}

// Everything that makes two formats of the same name the same format: the fields, their kinds,
// widths and declared defaults, in order. Order counts -- two formats listing the same fields in a
// different order pack to different bytes.
//
// The default joined the signature on 2026-12-18 with finding K1. Three modules declare the encap
// ICIs, and before that day the defaults lived in one of them as a hand-written table applied at
// create time; a module that declared the format and forgot the table sent datagrams with a TTL of
// zero. A default is now part of what the format IS, so a disagreement about one is a disagreement
// about the format, and this test is what says so.
std::string default_text(const packet::FieldDef& fd) {
    if (!fd.initial) return "-";
    return std::visit(
        []<class T>(const T& v) -> std::string {
            if constexpr (std::is_same_v<T, std::string>) return '"' + v + '"';
            else return std::to_string(v);
        },
        *fd.initial);
}

std::string signature(const packet::Format& f) {
    std::string s;
    for (const auto& fd : f.fields()) {
        s += fd.name;
        s += ':';
        s += kind_name(fd.kind);
        s += '(' + std::to_string(fd.bits) + ")=" + default_text(fd);
        // The declared initial set state is part of the agreement too (finding K3): two modules
        // declaring the same field with different `set`/`unset` tokens would make a receiver's
        // `op_pk_nfd_is_set` depend on which of them registered the format first.
        s += fd.initially_set ? "/set " : "/unset ";
    }
    return s;
}

// name -> signature -> the modules that declared it that way.
using Census = std::map<std::string, std::map<std::string, std::vector<std::string>>>;

Census take_census() {
    Census seen;
    const auto take = [&seen](const char* who, auto&& fn) {
        packet::FormatRegistry reg;
        fn(reg);
        for (const auto& f : reg.all()) seen[f->name()][signature(*f)].push_back(who);
    };

    take("apps", [](packet::FormatRegistry& r) { apps::register_formats(r); });
    take("apps::tpal", [](packet::FormatRegistry& r) { apps::tpal::register_formats(r); });
    take("arp", [](packet::FormatRegistry& r) { arp::register_arp_formats(r); });
    take("atm", [](packet::FormatRegistry& r) { atm::register_formats(r); });
    take("bgp", [](packet::FormatRegistry& r) { (void)bgp::register_formats(r); });
    take("eigrp", [](packet::FormatRegistry& r) { eigrp::register_formats(r); });
    take("ethernet", [](packet::FormatRegistry& r) { ethernet::register_formats(r); });
    take("framerelay", [](packet::FormatRegistry& r) { framerelay::register_formats(r); });
    take("ip", [](packet::FormatRegistry& r) { ip::register_formats(r); });
    take("ip(segment)", [](packet::FormatRegistry& r) { ip::fwd::register_segment_format(r); });
    take("isis", [](packet::FormatRegistry& r) { isis::register_formats(r); });
    take("mpls::ldp", [](packet::FormatRegistry& r) { mpls::register_formats(r); });
    take("mpls", [](packet::FormatRegistry& r) { mpls::register_all_formats(r); });
    take("mpls::rsvp", [](packet::FormatRegistry& r) { mpls::rsvp::register_formats(r); });
    take("multicast", [](packet::FormatRegistry& r) { multicast::register_formats(r); });
    take("netaddr", [](packet::FormatRegistry& r) { (void)netaddr::formats::register_all(r); });
    take("ospf", [](packet::FormatRegistry& r) { ospf::register_formats(r); });
    take("rtesupport", [](packet::FormatRegistry& r) { rtesupport::register_formats(r); });
    take("udp", [](packet::FormatRegistry& r) { (void)udp::formats::register_all(r); });
    take("wireless", [](packet::FormatRegistry& r) { wireless::register_formats(r); });
    {  // tcp registers through a Network rather than a bare registry.
        process::Network net({.seed = 1, .partitions = 1, .threads = 1});
        tcp::register_tcp_formats(net);
        for (const auto& f : net.formats().all()) seen[f->name()][signature(*f)].push_back("tcp");
    }
    return seen;
}

// The formats two modules still declare differently, each a defect with a home in a module
// document. Remove a line here in the change that makes the two declarations agree.
const std::set<std::string>& known_disagreements() {
    static const std::set<std::string> s = {
    };
    return s;
}

}  // namespace

TEST_CASE("a format name declared by more than one module is declared the same way", "[formats]") {
    const auto census = take_census();

    std::set<std::string> disagreeing;
    for (const auto& [name, by_sig] : census) {
        std::size_t declarers = 0;
        for (const auto& [sig, who] : by_sig) declarers += who.size();
        if (declarers > 1 && by_sig.size() > 1) disagreeing.insert(name);
    }

    // Report the new ones one at a time, with the disagreement spelled out, so the failure says
    // what to fix rather than only that a count moved.
    for (const auto& name : disagreeing) {
        if (known_disagreements().contains(name)) continue;
        std::string detail = name + " is declared differently by:";
        for (const auto& [sig, who] : census.at(name)) {
            detail += "\n  [";
            for (std::size_t i = 0; i < who.size(); ++i) detail += (i ? ", " : "") + who[i];
            detail += "]\n    " + sig;
        }
        INFO(detail);
        FAIL_CHECK("a new format-definition disagreement");
    }

    // And the other direction: a name that no longer disagrees must leave the list, or the list
    // stops describing the code.
    for (const auto& name : known_disagreements()) {
        INFO(name << " is pinned as a known disagreement but the declarations now agree (or the "
                     "name is gone); remove it from known_disagreements()");
        CHECK(disagreeing.contains(name));
    }

    CHECK(disagreeing == known_disagreements());
}

TEST_CASE("the two ICIs between a transport and ip_encap are the reference's", "[formats]") {
    // Thirteen fields each, in the reference's order, read off ip/inet_encap_req.ic.m and
    // ip/inet_encap_ind.ic.m. Both transports declare them, and in either registration order a
    // destination address written by one is readable by ip_encap.
    for (const bool udp_first : {true, false}) {
        process::Network net({.seed = 1, .partitions = 1, .threads = 1});
        if (udp_first) {
            REQUIRE(udp::formats::register_all(net.formats()).has_value());
            tcp::register_tcp_formats(net);
        } else {
            tcp::register_tcp_formats(net);
            REQUIRE(udp::formats::register_all(net.formats()).has_value());
        }

        auto req = net.formats().find("inet_encap_req");
        REQUIRE(req);
        REQUIRE(req->fields().size() == 13);
        CHECK(req->fields()[1].name == "dest_addr");
        CHECK(req->fields()[1].kind == packet::FieldKind::String);
        CHECK(req->fields()[5].name == "RSVP Packet Route Info");

        auto ind = net.formats().find("inet_encap_ind");
        REQUIRE(ind);
        REQUIRE(ind->fields().size() == 13);
        CHECK(ind->fields()[10].name == "dest_addr");  // after congestion_experienced, as in the file

        // The round trip the old pair of definitions dropped.
        packet::PacketIdGenerator ids;
        auto ici = packet::Packet::create(ids, SimTime{}, req);
        REQUIRE(ici.set_string("dest_addr", "192.168.0.1").has_value());
        auto back = ici.get_string("dest_addr");
        REQUIRE(back);
        CHECK(*back == "192.168.0.1");
    }
}

TEST_CASE("ip_encap_req_v4 / ip_encap_ind_v4 are the reference's, in either order", "[formats]") {
    // Read off ip/ip_encap_req_v4.ic.m and ip/ip_encap_ind_v4.ic.m: thirteen attributes each, the
    // request carrying `RSVP Packet Route Info` sixth and the indication carrying `dest_addr`
    // eighth, after `Type of Service`. `ip` owns both names and `udp` declares them too; this
    // holds the two declarations to one shape whichever registers first.
    for (const bool udp_first : {true, false}) {
        process::Network net({.seed = 1, .partitions = 1, .threads = 1});
        if (udp_first) {
            REQUIRE(udp::formats::register_all(net.formats()).has_value());
            ip::register_formats(net.formats());
        } else {
            ip::register_formats(net.formats());
            REQUIRE(udp::formats::register_all(net.formats()).has_value());
        }

        auto req = net.formats().find("ip_encap_req_v4");
        REQUIRE(req);
        // Thirteen of the reference, plus `DF`, which is ours (sim/docs/ip.md, spec 20.29).
        REQUIRE(req->fields().size() == 14);
        CHECK(req->fields()[1].name == "dest_addr");
        CHECK(req->fields()[5].name == "RSVP Packet Route Info");
        CHECK(req->fields()[13].name == "DF");

        auto ind = net.formats().find("ip_encap_ind_v4");
        REQUIRE(ind);
        REQUIRE(ind->fields().size() == 13);
        CHECK(ind->fields()[6].name == "Type of Service");
        CHECK(ind->fields()[7].name == "dest_addr");

        // The write ip/src/forwarding.cpp makes: an IPv4 address held as a positive uint32,
        // widened to int64. A signed 32-bit attribute refuses it and the caller discards the
        // error, so the address is lost; an ICI attribute of the reference has no declared width,
        // and neither has ours.
        for (const auto* field : {"src_addr", "dest_addr"}) {
            for (const auto& fd : ind->fields())
                if (fd.name == field) CHECK(fd.bits == 0u);
        }
        packet::Ici ici{ind};
        const auto addr = static_cast<std::int64_t>(std::uint32_t{0xC0A80001u});  // 192.168.0.1
        REQUIRE(ici.rec_mut().set_int("src_addr", addr).has_value());
        REQUIRE(ici.rec_mut().set_int("dest_addr", addr).has_value());
        CHECK(ici.get_int("src_addr") == addr);
        CHECK(ici.get_int("dest_addr") == addr);
    }
}

TEST_CASE("ip_mac_req carries hsrp_info whichever of arp and ethernet registers first", "[formats]") {
    // ip/ip_mac_req.ic.m declares five attributes: dest_addr, protocol_type, vlan_id, src_mac_addr
    // and the structure hsrp_info. `ethernet` declared only the first four until 2026-12-17, and
    // being the lower layer it registers first in an ordinary node, so arp's write of hsrp_info
    // (arp/src/ip_arp_v4.cpp) was refused and the error discarded.
    for (const bool eth_first : {true, false}) {
        packet::FormatRegistry reg;
        if (eth_first) {
            ethernet::register_formats(reg);
            arp::register_arp_formats(reg);
        } else {
            arp::register_arp_formats(reg);
            ethernet::register_formats(reg);
        }
        auto f = reg.find("ip_mac_req");
        REQUIRE(f);
        REQUIRE(f->fields().size() == 5);
        CHECK(f->fields()[4].name == "hsrp_info");
        CHECK(f->fields()[4].kind == packet::FieldKind::UInt);
        // The four plain integers are width-free, so no range check can refuse a legitimate value.
        for (std::size_t i = 0; i < 4; ++i) CHECK(f->fields()[i].bits == 0u);

        packet::Ici ici{f};
        REQUIRE(ici.rec_mut().set_uint("hsrp_info", 0u).has_value());   // arp/src/ip_arp_v4.cpp
        CHECK(ici.get_uint("hsrp_info") == 0u);
    }
}

TEST_CASE("the three TPAL ICIs are the reference's, whichever of udp and apps registers first",
          "[formats]") {
    // Read off tpal/tpal_req.ic.m (fourteen attributes), tpal/tpal_ind.ic.m (eight) and
    // tpal/tpal_serv_reg.ic.m (five, `Protocol` FIRST). `udp` appends one attribute of its own to
    // the request, `Want Indication`, which is attested nowhere in the installation; `apps`
    // declared neither that nor the reference's `RSVP Parameters` until 2026-12-17.
    for (const bool apps_first : {true, false}) {
        packet::FormatRegistry reg;
        if (apps_first) {
            apps::tpal::register_formats(reg);
            REQUIRE(udp::formats::register_all(reg).has_value());
        } else {
            REQUIRE(udp::formats::register_all(reg).has_value());
            apps::tpal::register_formats(reg);
        }

        auto req = reg.find("tpal_req");
        REQUIRE(req);
        REQUIRE(req->fields().size() == 15);  // the reference's 14, plus `Want Indication`
        CHECK(req->fields()[12].name == "RSVP Parameters");
        CHECK(req->fields()[13].name == "Application Type");
        CHECK(req->fields()[14].name == "Want Indication");

        auto ind = reg.find("tpal_ind");
        REQUIRE(ind);
        REQUIRE(ind->fields().size() == 8);
        CHECK(ind->fields()[7].name == "interface received");

        auto serv = reg.find("tpal_serv_reg");
        REQUIRE(serv);
        REQUIRE(serv->fields().size() == 5);
        CHECK(serv->fields()[0].name == "Protocol");   // first in the file, not last
        CHECK(serv->fields()[4].name == "Server Type");

        // The decision the missing attribute changed, not merely a lost value: udp/src/api.cpp
        // writes 0 for an application that asked not to be told when its session opens, and
        // udp/src/tpal_intf_udp.cpp reads the attribute with a default of 1. With the attribute
        // absent the write was refused and the "no" became a "yes".
        packet::Ici ici{req};
        REQUIRE(ici.rec_mut().set_int("Want Indication", 0).has_value());
        REQUIRE(ici.get_int("Want Indication").has_value());
        CHECK(*ici.get_int("Want Indication") == 0);
    }
}

TEST_CASE("ip_arp_req_v4 carries the next hop from ip to arp in either order", "[formats]") {
    // `ip/ip_arp_req_v4.ic.m` declares four attributes and `next_addr` is a `structure` — a pointer
    // to an `InetT_Address` in the reference (`include/ip_addr_v4.h`: a family byte plus a union of
    // an IPv4 address or a pointer to an IPv6 one), read with `op_ici_attr_get_ptr`. A pointer value
    // must not influence results here, so the next hop travels by value in three attributes
    // (sim/docs/spec-ethernet-arp.md 13.8). `ip` declared a single integer `next_addr` until
    // 2026-12-17: no family, no IPv6 address, and a different *kind* for the one name the two
    // modules shared, so neither could read what the other wrote, in either order.
    for (const bool ip_first : {true, false}) {
        packet::FormatRegistry reg;
        if (ip_first) {
            ip::register_formats(reg);
            arp::register_arp_formats(reg);
        } else {
            arp::register_arp_formats(reg);
            ip::register_formats(reg);
        }
        auto f = reg.find("ip_arp_req_v4");
        REQUIRE(f);
        REQUIRE(f->fields().size() == 6);
        CHECK(f->fields()[0].name == "next_addr family");
        CHECK(f->fields()[0].kind == packet::FieldKind::Int);
        CHECK(f->fields()[1].name == "next_addr");
        CHECK(f->fields()[1].kind == packet::FieldKind::UInt);  // ip wrote this as Int until the fix
        CHECK(f->fields()[2].name == "next_addr v6");
        CHECK(f->fields()[2].kind == packet::FieldKind::Bytes);
        CHECK(f->fields()[3].name == "minor_port");
        CHECK(f->fields()[4].name == "src_mac_addr");
        CHECK(f->fields()[5].name == "destroy_after_arping");

        // The handoff itself: what ip/src/forwarding.cpp and ip/src/output_iface.cpp write, read
        // back the way arp/src/ip_arp_v4.cpp reads it.
        packet::Ici ici{f};
        REQUIRE(ici.rec_mut().set_int("next_addr family", 4).has_value());
        REQUIRE(ici.rec_mut().set_uint("next_addr", 0xC0A80001u).has_value());
        auto family = ici.get_int("next_addr family");
        auto addr = ici.get_uint("next_addr");
        REQUIRE(family);
        REQUIRE(addr);
        CHECK(*family == 4);
        CHECK(*addr == 0xC0A80001u);
        // IPv4-only: ip leaves the v6 attribute unset, and reading it yields no bytes.
        auto v6 = ici.get_bytes("next_addr v6");
        CHECK((!v6 || v6->empty()));
    }
}
