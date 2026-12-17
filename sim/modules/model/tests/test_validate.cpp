#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <algorithm>
#include <functional>
#include <limits>

#include "test_helpers.hpp"

using namespace netlab::model;

namespace {

// Applies `mutate` to a fresh sample model and expects validation to fail at `path` with a message
// containing `needle`.
void expect_invalid(const std::function<void(Model&)>& mutate, const std::string& path, const std::string& needle,
                    ErrorCode code = ErrorCode::Invalid) {
    Model m = nlmtest::make_sample_model();
    mutate(m);
    auto r = validate(m);
    INFO("expected path '" << path << "' containing '" << needle << "'");
    REQUIRE_FALSE(r.has_value());
    INFO("got " << r.error().to_string());
    CHECK(r.error().path == path);
    CHECK(r.error().message.find(needle) != std::string::npos);
    CHECK(r.error().code == code);
    // The writer must refuse it too.
    CHECK_FALSE(write(m).has_value());
}

}  // namespace

TEST_CASE("sample model is valid", "[model][validate]") {
    CHECK(validate(nlmtest::make_sample_model()).has_value());
}

TEST_CASE("reference errors carry precise paths", "[model][validate]") {
    expect_invalid([](Model& m) { m.nodes[1].node_model = "nope"; }, "nodes[1].node_model", "unknown node model");
    expect_invalid([](Model& m) { m.nodes[2].subnet = "nope"; }, "nodes[2].subnet", "unknown subnet");
    expect_invalid([](Model& m) { m.links[1].b = "ghost"; }, "links[1].b", "unknown node");
    expect_invalid([](Model& m) { m.links[0].link_model = "x"; }, "links[0].link_model", "unknown link model");
    expect_invalid([](Model& m) { m.links[0].b = m.links[0].a; }, "links[0]", "endpoints must differ");
    expect_invalid([](Model& m) { m.links[0].a_module = "gen"; }, "links[0].a_module", "not a transmitter or receiver");
    expect_invalid([](Model& m) { m.links[0].a_module = "zzz"; }, "links[0].a_module", "no module");
    expect_invalid([](Model& m) { m.node_models[0].modules[0].process_model = "zzz"; },
                   "node_models[0].modules[0].process_model", "unknown process model");
    expect_invalid([](Model& m) { m.process_models[0].packet_formats = {"zzz"}; }, "process_models[0].packet_formats[0]",
                   "unknown packet format");
    expect_invalid([](Model& m) { m.scenarios[0].overrides[0].target = "zzz"; }, "scenarios[0].overrides[0].target", "unknown node");
    expect_invalid([](Model& m) { m.scenarios[0].overrides[1].target = "zzz"; }, "scenarios[0].overrides[1].target", "unknown link");
}

TEST_CASE("names must be unique and well formed", "[model][validate]") {
    expect_invalid([](Model& m) { m.nodes[1].name = "h1"; }, "nodes[1].name", "duplicate name");
    expect_invalid([](Model& m) { m.nodes[0].name = ""; }, "nodes[0].name", "must not be empty");
    expect_invalid([](Model& m) { m.nodes[0].name = "a\nb"; }, "nodes[0].name", "control character");
    expect_invalid([](Model& m) { m.nodes[0].name = std::string("a\xff"); }, "nodes[0].name", "UTF-8");
    expect_invalid([](Model& m) { m.nodes[0].name = std::string(300, 'a'); }, "nodes[0].name", "longer than");
    expect_invalid([](Model& m) { m.node_models[0].modules[1].name = "gen"; }, "node_models[0].modules[1].name", "duplicate");
    // A module's position is held to exactly the rule a node's and a subnet's are: finite, and
    // nothing more. Checked whether or not the module says it is placed, because the writer
    // writes both coordinates either way.
    expect_invalid([](Model& m) { m.node_models[0].modules[0].has_position = true; m.node_models[0].modules[0].x = std::nan(""); },
                   "node_models[0].modules[0]", "coordinates must be finite");
    expect_invalid([](Model& m) { m.node_models[0].modules[2].y = std::numeric_limits<double>::infinity(); },
                   "node_models[0].modules[2]", "coordinates must be finite");
    expect_invalid([](Model& m) { m.name = ""; }, "name", "empty");
    expect_invalid([](Model& m) { m.description = "bad\xc0\xaf"; }, "description", "UTF-8");
}

TEST_CASE("attribute assignment rules", "[model][validate]") {
    expect_invalid([](Model& m) { m.nodes[0].attrs[2].value = Value::integer(1); }, "nodes[0].attrs[2].value", "expected double");
    expect_invalid([](Model& m) { m.nodes[0].attrs[2].value = Value::real(-1); }, "nodes[0].attrs[2].value", "outside range");
    expect_invalid([](Model& m) { m.nodes[0].attrs[1].value = Value::enumerated("medium"); }, "nodes[0].attrs[1].value", "not a member");
    expect_invalid([](Model& m) { m.nodes[0].attrs[2].name = "ghost"; }, "nodes[0].attrs[2].name", "not an attribute");
    expect_invalid([](Model& m) { m.nodes[0].attrs[2].name = "capacity"; }, "nodes[0].attrs[2].name", "derived");
    expect_invalid([](Model& m) { m.nodes[0].attrs[2].name = "fixed"; m.nodes[0].attrs[2].value = Value::boolean(false); },
                   "nodes[0].attrs[2].name", "not promoted");
    expect_invalid([](Model& m) { m.nodes[0].attrs[0].value = Value::compound({{"zz", Value::integer(1)}}); },
                   "nodes[0].attrs[0].value.fields[0].name", "unknown compound field");
    expect_invalid([](Model& m) { m.nodes[0].attrs[0].value = Value::compound({{"a", Value::string("s")}}); },
                   "nodes[0].attrs[0].value.fields[0].value", "expected int");
    expect_invalid([](Model& m) { m.nodes[0].attrs[2].name = "mode"; }, "nodes[0].attrs[2].name", "duplicate");
    expect_invalid([](Model& m) { m.nodes[0].attrs[2].value = Value::real(std::nan("")); }, "nodes[0].attrs[2].value", "finite");
    expect_invalid([](Model& m) { m.links[0].attrs[0].value = Value::string("far"); }, "links[0].attrs[0].value", "expected double");
    expect_invalid([](Model& m) { m.scenarios[0].overrides[0].value = Value::real(-5); },
                   "scenarios[0].overrides[0].value", "outside range");
    expect_invalid([](Model& m) { m.scenarios[0].overrides[2] = m.scenarios[0].overrides[2]; m.scenarios[0].overrides.push_back(m.scenarios[0].overrides[2]); },
                   "scenarios[0].overrides[3]", "duplicate override");
}

TEST_CASE("list attribute values are checked per element", "[model][validate]") {
    Model m = nlmtest::make_sample_model();
    m.nodes[2].attrs.push_back({"ports", Value::list({Value::integer(1), Value::real(2.0)})});
    auto r = validate(m);
    REQUIRE_FALSE(r.has_value());
    CHECK(r.error().path == "nodes[2].attrs[0].value.items[1]");
}

TEST_CASE("attribute definition errors", "[model][validate]") {
    expect_invalid([](Model& m) { m.node_models[0].attributes[1].enum_values.clear(); },
                   "node_models[0].attributes[1].enum_values", "at least one");
    expect_invalid([](Model& m) { m.node_models[0].attributes[1].default_value = Value::enumerated("zz"); },
                   "node_models[0].attributes[1].default_value", "not a member");
    expect_invalid([](Model& m) { m.node_models[0].attributes[0].default_value = Value::real(2e6); },
                   "node_models[0].attributes[0].default_value", "outside range");
    expect_invalid([](Model& m) { m.node_models[0].attributes[3].element_kind = ValueKind::List; },
                   "node_models[0].attributes[3].element_kind", "list of list");
    expect_invalid([](Model& m) { m.node_models[0].attributes[2].element_kind = ValueKind::Int; },
                   "node_models[0].attributes[2].element_kind", "unused");
    expect_invalid([](Model& m) { m.node_models[0].attributes[5].promoted = true; },
                   "node_models[0].attributes[5].derived", "both promoted and derived");
    expect_invalid([](Model& m) { m.node_models[0].attributes[0].min = 5; m.node_models[0].attributes[0].max = 1; },
                   "node_models[0].attributes[0].min", "invalid range");
    expect_invalid([](Model& m) { m.node_models[0].attributes[2].has_range = true; },
                   "node_models[0].attributes[2].has_range", "numeric");
    expect_invalid([](Model& m) { m.node_models[0].attributes[4].fields.clear(); },
                   "node_models[0].attributes[4].fields", "at least one field");
    expect_invalid([](Model& m) { m.node_models[0].attributes[4].fields[1].name = "a"; },
                   "node_models[0].attributes[4].fields[1].name", "duplicate");
}

TEST_CASE("attribute schema nesting is bounded", "[model][validate]") {
    Model m = nlmtest::make_sample_model();
    AttrDef leaf = AttrDef::make("x", ValueKind::Int, Value::integer(0));
    AttrDef cur = leaf;
    for (int i = 0; i < 40; ++i) {
        AttrDef outer;
        outer.name = "c";
        outer.kind = ValueKind::Compound;
        outer.fields.push_back(cur);
        cur = outer;
    }
    m.node_models[0].attributes.push_back(cur);
    auto r = validate(m);
    REQUIRE_FALSE(r.has_value());
    CHECK(r.error().code == ErrorCode::LimitExceeded);
}

TEST_CASE("value nesting is bounded", "[model][validate]") {
    Model m = nlmtest::make_sample_model();
    Value v = Value::integer(1);
    for (int i = 0; i < 100; ++i) v = Value::list({v});
    m.extensions.push_back({"deep", v});
    auto r = validate(m);
    REQUIRE_FALSE(r.has_value());
    CHECK(r.error().code == ErrorCode::LimitExceeded);
    CHECK(r.error().path.rfind("extensions[1].value", 0) == 0);
}

TEST_CASE("stray value members are rejected", "[model][validate]") {
    Model m = nlmtest::make_sample_model();
    Value v = Value::integer(1);
    v.s = "junk";
    m.extensions.push_back({"junk", v});
    auto r = validate(m);
    REQUIRE_FALSE(r.has_value());
    CHECK(r.error().path == "extensions[1].value");
}

TEST_CASE("module and connection rules", "[model][validate]") {
    expect_invalid([](Model& m) { m.node_models[0].modules[0].process_model.clear(); },
                   "node_models[0].modules[0].process_model", "requires a process model");
    expect_invalid([](Model& m) { m.node_models[0].modules[1].process_model = "gen_proc"; },
                   "node_models[0].modules[1].process_model", "cannot have");
    expect_invalid([](Model& m) { m.node_models[0].connections[0].src_module = "tx"; },
                   "node_models[0].connections[0].src_module", "cannot be a stream source");
    expect_invalid([](Model& m) { m.node_models[0].connections[0].dst_module = "rx"; },
                   "node_models[0].connections[0].dst_module", "cannot be a stream destination");
    expect_invalid([](Model& m) { m.node_models[0].connections[0].dst_module = "zz"; },
                   "node_models[0].connections[0].dst_module", "unknown module");
    expect_invalid([](Model& m) { m.node_models[0].connections[0].src_index = -1; },
                   "node_models[0].connections[0].src_index", "out of range");
    expect_invalid([](Model& m) { m.node_models[0].connections[2].src_stat.clear(); },
                   "node_models[0].connections[2].src_stat", "source statistic");
}

TEST_CASE("link model, subnet and scenario rules", "[model][validate]") {
    expect_invalid([](Model& m) { m.link_models[0].rate_bps = 0; }, "link_models[0].rate_bps", "> 0");
    expect_invalid([](Model& m) { m.link_models[0].delay = netlab::SimTime::from_ps(-1); }, "link_models[0].delay_ps", ">= 0");
    expect_invalid([](Model& m) { m.link_models[0].error_rate = 1.5; }, "link_models[0].error_rate", "[0,1]");
    expect_invalid([](Model& m) { m.link_models[0].error_kind = ErrorKind::None; }, "link_models[0].error_rate", "none");
    expect_invalid([](Model& m) { m.subnets[0].parent = "lab"; }, "subnets[0].parent", "cyclic");
    expect_invalid([](Model& m) { m.subnets[0].parent = "campus"; }, "subnets[0].parent", "cyclic");
    expect_invalid([](Model& m) { m.subnets[0].x = std::numeric_limits<double>::infinity(); }, "subnets[0]", "finite");
    expect_invalid([](Model& m) { m.scenarios[0].duration = netlab::SimTime::from_ps(0); }, "scenarios[0].duration_ps", "> 0");
    expect_invalid([](Model& m) { m.scenarios[0].overrides[2].target = "x"; }, "scenarios[0].overrides[2].target", "empty target");
    expect_invalid([](Model& m) { m.scenarios[0].statistics.push_back(m.scenarios[0].statistics[0]); },
                   "scenarios[0].statistics[2]", "duplicate");
}

TEST_CASE("packet format rules", "[model][validate]") {
    expect_invalid([](Model& m) { m.packet_formats[0].fields[0].bits = 0; }, "packet_formats[0].fields[0].bits", "1..64");
    expect_invalid([](Model& m) { m.packet_formats[0].fields[0].default_value = Value::string("x"); },
                   "packet_formats[0].fields[0].default_value", "must be int");
    expect_invalid([](Model& m) { m.packet_formats[1].fields[0].format_ref = "zzz"; }, "packet_formats[1].fields[0].format_ref", "unknown packet format");
    expect_invalid([](Model& m) { m.packet_formats[1].fields[1].bits = 7; }, "packet_formats[1].fields[1].bits", "multiple of 8");
    expect_invalid([](Model& m) { m.packet_formats[0].fields.push_back(PacketField{"self", FieldType::Packet, 0, {}, false, "frame"}); },
                   "packet_formats[0].name", "contains itself");
}

TEST_CASE("builder reports unknown targets and validates on build", "[model][builder]") {
    ModelBuilder b("x");
    b.node_attr("ghost", "a", Value::integer(1));
    auto r = b.build();
    REQUIRE_FALSE(r.has_value());
    CHECK(r.error().path == "node_attr");

    ModelBuilder b2("y");
    b2.node("n", "missing");
    auto r2 = b2.build();
    REQUIRE_FALSE(r2.has_value());
    CHECK(r2.error().path == "nodes[0].node_model");
}

// ---- one definition at a time ----------------------------------------------------------------
// `validate_process_model`, `validate_node_model` and `validate_packet_format` exist so that an
// editor can refuse exactly what a save would refuse, without a second copy of these rules living
// in the editor. The cases below are therefore about two things: that they say the same as
// `validate` about the same definition, and that they say nothing about the rest of the document.

namespace {

// A document the editor's definition is going to join, with the references it can resolve in it.
Model context_model() { return nlmtest::make_sample_model(); }

}  // namespace

TEST_CASE("one definition is validated against the document it is joining", "[model][validate]") {
    const Model ctx = context_model();

    SECTION("the document's own definitions pass") {
        for (const ProcessModel& pm : ctx.process_models) CHECK(validate_process_model(pm, ctx).has_value());
        for (const NodeModel& nm : ctx.node_models) CHECK(validate_node_model(nm, ctx).has_value());
        for (const PacketFormat& pf : ctx.packet_formats) CHECK(validate_packet_format(pf, ctx).has_value());
    }

    SECTION("a path is relative to the definition, not to a position in a list") {
        ProcessModel pm = ctx.process_models[0];
        pm.packet_formats = {"nope"};
        const auto r = validate_process_model(pm, ctx);
        REQUIRE_FALSE(r.has_value());
        CHECK(r.error().path == "packet_formats[0]");
        CHECK(r.error().message.find("unknown packet format") != std::string::npos);
    }

    SECTION("the same rules as the whole-document validator") {
        ProcessModel pm = ctx.process_models[0];
        pm.attributes[0].has_range = true;
        pm.attributes[0].min = 10.0;
        pm.attributes[0].max = 1.0;
        CHECK_FALSE(validate_process_model(pm, ctx).has_value());

        NodeModel nm = ctx.node_models[0];
        nm.modules[0].process_model = "zzz";
        auto rn = validate_node_model(nm, ctx);
        REQUIRE_FALSE(rn.has_value());
        CHECK(rn.error().path == "modules[0].process_model");

        PacketFormat pf = ctx.packet_formats[0];
        pf.fields[0].bits = 37;
        pf.fields[0].type = FieldType::Float;
        auto rf = validate_packet_format(pf, ctx);
        REQUIRE_FALSE(rf.has_value());
        CHECK(rf.error().path == "fields[0].bits");
    }

    SECTION("a name the format cannot carry is refused wherever it is") {
        ProcessModel pm = ctx.process_models[0];
        pm.name = "";
        CHECK_FALSE(validate_process_model(pm, ctx).has_value());
        NodeModel nm = ctx.node_models[0];
        nm.name = std::string("bad\x01name");
        CHECK_FALSE(validate_node_model(nm, ctx).has_value());
        PacketFormat pf = ctx.packet_formats[0];
        pf.name = std::string("bad\xff");  // not UTF-8
        CHECK_FALSE(validate_packet_format(pf, ctx).has_value());
    }

    SECTION("a format that carries itself has no finite size") {
        PacketFormat pf;
        pf.name = "loop";
        pf.fields.push_back(PacketField{"inner", FieldType::Packet, 0, {}, false, "loop"});
        const auto r = validate_packet_format(pf, ctx);
        REQUIRE_FALSE(r.has_value());
        CHECK(r.error().message.find("contains itself") != std::string::npos);

        // And through another format: `frame` carries `ip_hdr`, so an `ip_hdr` that carries
        // `frame` closes the loop. This is the case an editor reaches by changing a field's type.
        PacketFormat ip = *std::find_if(ctx.packet_formats.begin(), ctx.packet_formats.end(),
                                        [](const PacketFormat& p) { return p.name == "ip_hdr"; });
        ip.fields.push_back(PacketField{"outer", FieldType::Packet, 0, {}, false, "frame"});
        CHECK_FALSE(validate_packet_format(ip, ctx).has_value());
    }

    SECTION("nothing else about the document is validated") {
        // A document under construction is allowed to be invalid elsewhere while one definition
        // is being made: an editor that refused a new packet format because an unrelated node
        // names a node model that is not there yet would be unusable.
        Model broken = ctx;
        broken.name.clear();
        broken.nodes[0].node_model = "nope";
        broken.packet_formats[0].fields[0].bits = 37;
        REQUIRE_FALSE(validate(broken).has_value());
        PacketFormat pf;
        pf.name = "arp_hdr";
        pf.fields.push_back(PacketField{"op", FieldType::Integer, 16, {}, false, {}});
        CHECK(validate_packet_format(pf, broken).has_value());
        CHECK(validate_process_model(broken.process_models[1], broken).has_value());
    }

    SECTION("a dangling reference elsewhere does not stop the cycle walk") {
        // The walk from one format reaches formats whose own references were never checked.
        Model dangling = ctx;
        for (PacketFormat& pf : dangling.packet_formats) {
            for (PacketField& f : pf.fields) {
                if (f.type == FieldType::Packet) f.format_ref = "gone";
            }
        }
        PacketFormat pf;
        pf.name = "arp_hdr";
        pf.fields.push_back(PacketField{"inner", FieldType::Packet, 0, {}, false, "frame"});
        CHECK(validate_packet_format(pf, dangling).has_value());
    }
}
