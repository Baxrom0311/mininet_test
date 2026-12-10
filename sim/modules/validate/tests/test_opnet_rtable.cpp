// The OT routing-table channel: the staging-file provenance block, the XML scanner, and the
// mapping from a parsed table onto a case's derived routing-table statistics.
//
// The fixtures below are OUR OWN text in the reference converter's measured layout: the element
// and column names are facts about the converter (nesting of `di` levels, the `Rows` array, the
// `DestAddr` / `RouteMetric` / `InsertTime` cells - sim/docs/validation.md section 14), the
// node names and every number are ours. No file of the reference simulator is reproduced here.
#include <catch2/catch_test_macros.hpp>

#include <string>

#include "netlab/validate/case.hpp"
#include "netlab/validate/opnet_rtable.hpp"

using namespace netlab;
using namespace netlab::validate;

namespace {

// Two routers, three prefixes between them, in the shape op_res_to_xml produces: the object path
// is a chain of `di` levels separated by `ObjectElements`, the table sits under
// TableCategoryElements / TableNameElements / TableTagElements, and a row carries one `<s>` cell
// per column plus a nested `di` HOTLINK that must NOT be read as a cell.
std::string header(const std::string& snapshot, const std::string& seed) {
    return "#!netlab-opnet-rtable 1\n"
           "#@tool      op_res_to_xml\n"
           "#@case      rip-convergence\n"
           "#@snapshot  " + snapshot + "\n"
           "#@net_name  NLRIP5\n"
           "#@seed      " + seed + "\n"
           "#@duration  50\n"
           "#@date      2026-12-10T00:00:00Z\n"
           "#@command   op_res_to_xml -res NLRIP5-DES-1.ot -xml out.xml\n";
}

std::string row(const std::string& dest, const std::string& metric, const std::string& proto,
                const std::string& next_hop, const std::string& ifc, const std::string& insert) {
    return
        "           <di>\n"
        "            <s n=\"AdminDist\">" + std::string(proto == "Direct" ? "0" : "120") + "</s>\n"
        "            <s n=\"DestAddr\">" + dest + "</s>\n"
        "            <s n=\"InsertTime\">" + insert + "</s>\n"
        "            <s n=\"NextHopAddr\">" + next_hop + "</s>\n"
        "            <s n=\"NextHopNode\">net.r1</s>\n"
        "            <di n=\"NextHopNode.HOTLINK\">\n"
        "             <ar n=\"Object\" l=\"2\">\n"
        "              <t>net</t>\n"
        "              <t>r1</t>\n"
        "             </ar>\n"
        "            </di>\n"
        "            <s n=\"OutgoingIfc\">" + ifc + "</s>\n"
        "            <s n=\"RouteMetric\">" + metric + "</s>\n"
        "            <s n=\"SrcProto\">" + proto + "</s>\n"
        "           </di>\n";
}

std::string table(const std::string& node, const std::string& rows, std::size_t count) {
    return
        "   <di n=\"" + node + "\">\n"
        "    <di n=\"TableCategoryElements\">\n"
        "     <di n=\"Performance\">\n"
        "      <di n=\"TableNameElements\">\n"
        "       <di n=\"IP Forwarding Table at End of Simulation\">\n"
        "        <di n=\"TableTagElements\">\n"
        "         <di n=\"none\">\n"
        "          <t n=\"ObjectType\">Site</t>\n"
        "          <ar n=\"Rows\" l=\"" + std::to_string(count) + "\">\n"
        + rows +
        "          </ar>\n"
        "         </di>\n"
        "        </di>\n"
        "       </di>\n"
        "      </di>\n"
        "     </di>\n"
        "    </di>\n"
        "   </di>\n";
}

std::string document(const std::string& snapshot, const std::string& seed, const std::string& r0_rows,
                     std::size_t r0_count, const std::string& r1_rows, std::size_t r1_count) {
    return header(snapshot, seed) +
           "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
           "<opnet-resource source=\"NLRIP5-DES-1.ot\">\n"
           "<di n=\"ObjectElements\">\n"
           " <di n=\"net\">\n"
           "  <di n=\"ObjectElements\">\n"
           + table("r0", r0_rows, r0_count) + table("r1", r1_rows, r1_count) +
           "  </di>\n"
           " </di>\n"
           "</di>\n"
           "</opnet-resource>\n";
}

// r0 is connected to 192.0.1.0/24 and learns 192.0.2.0/24 at metric 1; it has no route at all to
// 192.0.3.0/24. r1 is connected to both of the first two.
std::string two_router_doc(const std::string& snapshot = "pre-break", const std::string& seed = "1001") {
    const std::string r0 = row("192.0.1.0/24", "0", "Direct", "192.0.1.1", "IF1", "0.000") +
                           row("192.0.2.0/24", "1", "RIP", "192.0.1.2", "IF1", "8.412");
    const std::string r1 = row("192.0.1.0/24", "0", "Direct", "192.0.1.2", "IF0", "0.000") +
                           row("192.0.2.0/24", "0", "Direct", "192.0.2.1", "IF1", "0.000");
    return document(snapshot, seed, r0, 2, r1, 2);
}

// A case shaped like rip-convergence's routing-table half: two routers, three prefixes, both
// snapshots, nothing else.
ValidationCase table_case() {
    ValidationCase c;
    c.id = "rip-convergence";
    c.title = "fixture";
    c.description = "fixture";
    c.model.builder = "rip-convergence";
    c.seeds = {1001, 1002};
    c.duration_s = 100;
    c.warmup_s = 10;
    for (const char* snap : {"pre-break", "post-break"})
        for (const char* node : {"r0", "r1"})
            for (int k = 1; k <= 3; ++k) {
                StatTarget t;
                t.key = StatKey{std::string(node) + ".ip",
                                "Harness.FIB metric 192.0." + std::to_string(k) + ".0/24 (" + snap + ")",
                                Reduction::Last};
                t.title = "m";
                t.unit = "hops";
                t.band = EquivalenceBand{.absolute = 1e-9};
                t.derived = true;
                t.comment = "fixture";
                c.stats.push_back(t);
            }
    return c;
}

}  // namespace

TEST_CASE("an OT routing-table export parses into tables, rows and named cells",
          "[validate][rtable]") {
    auto r = parse_rtable_export(two_router_doc());
    REQUIRE(r.has_value());
    CHECK(r->header.tool == "op_res_to_xml");
    CHECK(r->header.case_id == "rip-convergence");
    CHECK(r->header.snapshot == "pre-break");
    CHECK(r->header.seed == 1001);
    CHECK(r->header.has_seed);
    CHECK(r->header.duration == 50.0);
    REQUIRE(r->tables.size() == 2);

    // The object path keeps the subnet the node was put in, and a case may name the node alone.
    CHECK(r->tables[0].node == "net.r0");
    CHECK(r->tables[0].category == "Performance");
    CHECK(r->tables[0].name == "IP Forwarding Table at End of Simulation");
    CHECK(r->tables[0].is_node("r0"));
    CHECK_FALSE(r->tables[0].is_node("r1"));
    CHECK_FALSE(r->tables[0].is_node("0"));  // a suffix that is not a whole name component

    REQUIRE(r->tables[0].rows.size() == 2);
    const RtableRow& first = r->tables[0].rows[0];
    REQUIRE(first.cell("DestAddr") != nullptr);
    CHECK(*first.cell("DestAddr") == "192.0.1.0/24");
    CHECK(*first.cell("RouteMetric") == "0");
    CHECK(*first.cell("SrcProto") == "Direct");
    CHECK(*first.cell("OutgoingIfc") == "IF1");
    CHECK(*first.cell("InsertTime") == "0.000");
    // The nested HOTLINK element is not a cell of the row, and its leaves are not either.
    CHECK(first.cell("NextHopNode.HOTLINK") == nullptr);
    CHECK(first.cell("Object") == nullptr);
    CHECK(*r->tables[0].rows[1].cell("InsertTime") == "8.412");

    auto t = r->table_of("r1", "IP Forwarding Table");
    REQUIRE(t.has_value());
    CHECK((*t)->node == "net.r1");
    CHECK_FALSE(r->table_of("r2", "IP Forwarding Table").has_value());
}

TEST_CASE("the staging block is mandatory and is checked", "[validate][rtable]") {
    SECTION("no magic line at all") {
        CHECK_FALSE(parse_rtable_export("<opnet-resource/>\n").has_value());
    }
    SECTION("the wrong magic") {
        CHECK_FALSE(parse_rtable_export("#!netlab-opnet-export 1\n<x/>\n").has_value());
    }
    SECTION("an unsupported version") {
        CHECK_FALSE(parse_rtable_export("#!netlab-opnet-rtable 2\n<x/>\n").has_value());
    }
    SECTION("a seed that is not a number") {
        std::string doc = two_router_doc();
        const auto at = doc.find("#@seed      1001");
        doc.replace(at, std::string("#@seed      1001").size(), "#@seed      later");
        CHECK_FALSE(parse_rtable_export(doc).has_value());
    }
    SECTION("an export with no table is refused rather than yielding nothing") {
        CHECK_FALSE(parse_rtable_export(header("pre-break", "1") + "<opnet-resource/>\n").has_value());
    }
}

TEST_CASE("a parsed table becomes one reference sample per declared statistic",
          "[validate][rtable]") {
    const ValidationCase c = table_case();
    auto r = parse_rtable_export(two_router_doc());
    REQUIRE(r.has_value());
    ReferenceSet out;
    out.case_id = c.id;
    out.kind = ReferenceKind::Opnet;
    auto n = add_rtable_samples(c, *r, RtableMapping{}, out);
    REQUIRE(n.has_value());
    // Six statistics carry the pre-break tag; the six post-break ones are left alone.
    CHECK(*n == 6);
    CHECK(out.entries.size() == 6);

    const auto value = [&](const char* node, int k) {
        const std::string key = std::string(node) + ".ip|Harness.FIB metric 192.0." +
                                std::to_string(k) + ".0/24 (pre-break)|last";
        const ReferenceEntry* e = out.find(key);
        REQUIRE(e != nullptr);
        REQUIRE(e->samples.size() == 1);
        CHECK(e->samples.front().first == 1001);
        return e->samples.front().second;
    };
    CHECK(value("r0", 1) == 0.0);
    CHECK(value("r0", 2) == 1.0);
    CHECK(value("r0", 3) == -1.0);  // no row for it: "the table holds no route"
    CHECK(value("r1", 1) == 0.0);
    CHECK(value("r1", 2) == 0.0);
    CHECK(value("r1", 3) == -1.0);

    // A second seed adds a second sample per statistic rather than replacing the first.
    auto r2 = parse_rtable_export(two_router_doc("pre-break", "1002"));
    REQUIRE(r2.has_value());
    REQUIRE(add_rtable_samples(c, *r2, RtableMapping{}, out).has_value());
    const ReferenceEntry* e = out.find("r0.ip|Harness.FIB metric 192.0.2.0/24 (pre-break)|last");
    REQUIRE(e != nullptr);
    CHECK(e->samples.size() == 2);
}

TEST_CASE("the mapping refuses rather than guesses", "[validate][rtable]") {
    const ValidationCase c = table_case();
    ReferenceSet out;

    SECTION("a snapshot tag the case declares nothing for") {
        auto r = parse_rtable_export(two_router_doc("mid-break", "1001"));
        REQUIRE(r.has_value());
        auto n = add_rtable_samples(c, *r, RtableMapping{}, out);
        REQUIRE_FALSE(n.has_value());
        CHECK(n.error().message.find("mid-break") != std::string::npos);
    }
    SECTION("an export captured for another case") {
        std::string doc = two_router_doc();
        const auto at = doc.find("rip-convergence");
        doc.replace(at, std::string("rip-convergence").size(), "ospf-convergence");
        auto r = parse_rtable_export(doc);
        REQUIRE(r.has_value());
        CHECK_FALSE(add_rtable_samples(c, *r, RtableMapping{}, out).has_value());
    }
    SECTION("a router the capture missed") {
        // r1's table is gone, so r1's six statistics have nowhere to come from. Dropping them
        // silently would publish half a comparison as a whole one.
        const std::string r0 = row("192.0.1.0/24", "0", "Direct", "192.0.1.1", "IF1", "0.000");
        auto r = parse_rtable_export(document("pre-break", "1001", r0, 1, "", 0));
        REQUIRE(r.has_value());
        REQUIRE(r->tables.size() == 1);
        auto n = add_rtable_samples(c, *r, RtableMapping{}, out);
        REQUIRE_FALSE(n.has_value());
        CHECK(n.error().message.find("r1") != std::string::npos);
    }
    SECTION("a metric cell that is not a number") {
        std::string doc = two_router_doc();
        const auto at = doc.find("<s n=\"RouteMetric\">1</s>");
        REQUIRE(at != std::string::npos);
        doc.replace(at, std::string("<s n=\"RouteMetric\">1</s>").size(),
                    "<s n=\"RouteMetric\">N/A</s>");
        auto r = parse_rtable_export(doc);
        REQUIRE(r.has_value());
        CHECK_FALSE(add_rtable_samples(c, *r, RtableMapping{}, out).has_value());
    }
    SECTION("two rows for one prefix") {
        const std::string r0 = row("192.0.1.0/24", "0", "Direct", "192.0.1.1", "IF1", "0.000") +
                               row("192.0.1.0/24", "2", "RIP", "192.0.1.2", "IF1", "9.000");
        const std::string r1 = row("192.0.2.0/24", "0", "Direct", "192.0.2.1", "IF1", "0.000");
        auto r = parse_rtable_export(document("pre-break", "1001", r0, 2, r1, 1));
        REQUIRE(r.has_value());
        auto n = add_rtable_samples(c, *r, RtableMapping{}, out);
        REQUIRE_FALSE(n.has_value());
        CHECK(n.error().message.find("two rows") != std::string::npos);
    }
    SECTION("no seed means no replication") {
        std::string doc = two_router_doc();
        const auto at = doc.find("#@seed      1001\n");
        doc.erase(at, std::string("#@seed      1001\n").size());
        auto r = parse_rtable_export(doc);
        REQUIRE(r.has_value());
        CHECK_FALSE(r->header.has_seed);
        CHECK_FALSE(add_rtable_samples(c, *r, RtableMapping{}, out).has_value());
    }
}

// ---- the install-time channel -------------------------------------------------------------------
// The same export, reduced the other way: the latest InsertTime over the rows one protocol owns,
// which is the instant that node's table last changed.
namespace {

// table_case() plus one install-time statistic per node, for the pre-break snapshot only - the
// shape rip-convergence has, and the reason the mapping must tolerate a file whose snapshot it
// declares nothing for.
ValidationCase time_case() {
    ValidationCase c = table_case();
    for (const char* node : {"r0", "r1"}) {
        StatTarget t;
        t.key = StatKey{std::string(node) + ".ip", "Harness.RIP convergence time (pre-break)",
                        Reduction::Last};
        t.title = "converged at";
        t.unit = "s";
        t.band = EquivalenceBand{.absolute = 2.5};
        t.derived = true;
        t.comment = "fixture";
        c.stats.push_back(t);
    }
    return c;
}

// Both routers hold RIP rows, and r0 holds TWO of them at different times, so that a mapping
// which took the last row rather than the latest time would be caught.
std::string two_rip_rows_doc(const std::string& snapshot = "pre-break",
                             const std::string& seed = "1001") {
    const std::string r0 = row("192.0.1.0/24", "0", "Direct", "192.0.1.1", "IF1", "0.000") +
                           row("192.0.2.0/24", "1", "RIP", "192.0.1.2", "IF1", "8.412") +
                           row("192.0.3.0/24", "2", "RIP", "192.0.1.2", "IF1", "6.250");
    const std::string r1 = row("192.0.1.0/24", "0", "Direct", "192.0.1.2", "IF0", "0.000") +
                           row("192.0.3.0/24", "1", "RIP", "192.0.2.2", "IF1", "7.125");
    return document(snapshot, seed, r0, 3, r1, 2);
}

}  // namespace

TEST_CASE("an install-time statistic is the LATEST install time of the protocol's rows",
          "[validate][rtable]") {
    const ValidationCase c = time_case();
    auto r = parse_rtable_export(two_rip_rows_doc());
    REQUIRE(r.has_value());
    ReferenceSet out;
    out.case_id = c.id;
    out.kind = ReferenceKind::Opnet;
    auto n = add_rtable_time_samples(c, *r, RtableTimeMapping{}, out);
    REQUIRE(n.has_value());
    CHECK(*n == 2);

    const auto value = [&](const char* node) {
        const ReferenceEntry* e =
            out.find(std::string(node) + ".ip|Harness.RIP convergence time (pre-break)|last");
        REQUIRE(e != nullptr);
        REQUIRE(e->samples.size() == 1);
        CHECK(e->samples.front().first == 1001);
        return e->samples.front().second;
    };
    // 8.412 and not 6.250: the latest of r0's two RIP rows, though the 6.250 row is the last one
    // in the table. A Direct row at 0.000 is not RIP and never drags the answer to zero.
    CHECK(value("r0") == 8.412);
    CHECK(value("r1") == 7.125);

    // A second seed appends rather than replaces, as the metric channel does.
    auto r2 = parse_rtable_export(two_rip_rows_doc("pre-break", "1002"));
    REQUIRE(r2.has_value());
    REQUIRE(add_rtable_time_samples(c, *r2, RtableTimeMapping{}, out).has_value());
    const ReferenceEntry* e = out.find("r0.ip|Harness.RIP convergence time (pre-break)|last");
    REQUIRE(e != nullptr);
    CHECK(e->samples.size() == 2);
}

TEST_CASE("the install-time mapping refuses rather than guesses", "[validate][rtable]") {
    const ValidationCase c = time_case();
    ReferenceSet out;

    SECTION("a snapshot the case declares no install time for adds nothing, without an error") {
        // post-break IS a snapshot of this case (the metric statistics name it), but no install
        // time is declared for it. That is not an error: after a partition a router can hold no
        // route of the protocol at all, and the case is entitled to ask for the time from one
        // snapshot only. The driver is what notices a case that never matches anywhere.
        auto r = parse_rtable_export(two_rip_rows_doc("post-break", "1001"));
        REQUIRE(r.has_value());
        auto n = add_rtable_time_samples(c, *r, RtableTimeMapping{}, out);
        REQUIRE(n.has_value());
        CHECK(*n == 0);
        CHECK(out.entries.empty());
    }
    SECTION("a node with no row of the protocol has no install time, and 0 is not the answer") {
        // r1 holds only Direct routes here. Reading that as 0 would put a "converged before the
        // run started" outlier into a timing distribution and pull its mean down.
        auto r = parse_rtable_export(two_router_doc());
        REQUIRE(r.has_value());
        auto n = add_rtable_time_samples(c, *r, RtableTimeMapping{}, out);
        REQUIRE_FALSE(n.has_value());
        CHECK(n.error().message.find("r1") != std::string::npos);
        CHECK(n.error().message.find("no RIP row") != std::string::npos);
    }
    SECTION("an install time that is not a number") {
        std::string doc = two_rip_rows_doc();
        const auto at = doc.find("<s n=\"InsertTime\">8.412</s>");
        REQUIRE(at != std::string::npos);
        doc.replace(at, std::string("<s n=\"InsertTime\">8.412</s>").size(),
                    "<s n=\"InsertTime\">never</s>");
        auto r = parse_rtable_export(doc);
        REQUIRE(r.has_value());
        auto n = add_rtable_time_samples(c, *r, RtableTimeMapping{}, out);
        REQUIRE_FALSE(n.has_value());
        CHECK(n.error().message.find("InsertTime") != std::string::npos);
    }
    SECTION("a router the capture missed") {
        const std::string r0 = row("192.0.2.0/24", "1", "RIP", "192.0.1.2", "IF1", "8.412");
        auto r = parse_rtable_export(document("pre-break", "1001", r0, 1, "", 0));
        REQUIRE(r.has_value());
        auto n = add_rtable_time_samples(c, *r, RtableTimeMapping{}, out);
        REQUIRE_FALSE(n.has_value());
        CHECK(n.error().message.find("r1") != std::string::npos);
    }
    SECTION("an export captured for another case") {
        std::string doc = two_rip_rows_doc();
        const auto at = doc.find("rip-convergence");
        doc.replace(at, std::string("rip-convergence").size(), "ospf-convergence");
        auto r = parse_rtable_export(doc);
        REQUIRE(r.has_value());
        CHECK_FALSE(add_rtable_time_samples(c, *r, RtableTimeMapping{}, out).has_value());
    }
    SECTION("no seed means no replication") {
        std::string doc = two_rip_rows_doc();
        const auto at = doc.find("#@seed      1001\n");
        doc.erase(at, std::string("#@seed      1001\n").size());
        auto r = parse_rtable_export(doc);
        REQUIRE(r.has_value());
        CHECK_FALSE(add_rtable_time_samples(c, *r, RtableTimeMapping{}, out).has_value());
    }
}
