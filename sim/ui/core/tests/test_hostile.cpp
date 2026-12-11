// A document does not have to be well formed to be open.
//
// A `.nlm` can come from elsewhere: an older build, another tool, a half-written file, a
// deliberately broken one. The loader refuses what it can (that is the model module's job and it
// has its own tests), but a document can ALSO be broken while it is being edited: a link is
// drawn before its second node exists, a subnet is reparented in two steps, a node names a
// subnet a moment before the subnet is added. Every function in this layer therefore has to
// survive a model that the validator complains about, without crashing, hanging, or changing
// anything it was not asked to change.
//
// ASan and UBSan are on in this build, so a crash here is a defect and not a test failure.
#include <catch2/catch_test_macros.hpp>

#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#include "netlab/model/io.hpp"
#include "netlab/ui/commands.hpp"
#include "netlab/ui/document.hpp"
#include "netlab/ui/fsm_codec.hpp"
#include "netlab/ui/fsm_commands.hpp"
#include "netlab/ui/packet_commands.hpp"
#include "netlab/ui/palette.hpp"
#include "netlab/ui/run_driver.hpp"
#include "netlab/ui/selection.hpp"
#include "sample.hpp"

namespace netlab::ui::test {
namespace {

// Per process, like the run driver's tests: two builds of this suite can be running at once on
// a shared machine, and two of them truncating the same file is a test that fails for a reason
// that is not in the code.
std::string scratch(const char* leaf) {
    const std::filesystem::path dir =
        std::filesystem::temp_directory_path() /
        ("netlab_ui_core_hostile_" + std::to_string(static_cast<long long>(::getpid())));
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    return (dir / leaf).string();
}

void write_bytes(const std::string& path, const std::string& bytes) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
}

// A model nothing in it is right about: a node in a subnet that is not there, a link to a node
// that is not there, a subnet whose parent is itself, and two subnets that are each other's
// parent. Every one of these is a state an editor can hold between two commands, and all of
// them are states the loader would refuse in a file.
model::Model broken() {
    model::Model m = sample();
    model::Node lost;
    lost.name = "lost";
    lost.node_model = "station";
    lost.subnet = "no_such_subnet";
    lost.x = 1.0;
    lost.y = 1.0;
    m.nodes.push_back(lost);

    model::Link dangling;
    dangling.name = "dangling";
    dangling.link_model = "ptp";
    dangling.a = "a";
    dangling.b = "gone";
    m.links.push_back(dangling);

    model::Subnet self;
    self.name = "self";
    self.parent = "self";
    m.subnets.push_back(self);
    model::Subnet ping;
    ping.name = "ping";
    ping.parent = "pong";
    model::Subnet pong;
    pong.name = "pong";
    pong.parent = "ping";
    m.subnets.push_back(ping);
    m.subnets.push_back(pong);
    return m;
}

}  // namespace

TEST_CASE("a file that is not a model is reported, not opened") {
    CHECK_FALSE(Document::open(scratch("does_not_exist.nlm")).has_value());

    write_bytes(scratch("empty.nlm"), "");
    CHECK_FALSE(Document::open(scratch("empty.nlm")).has_value());

    std::string noise;
    for (int i = 0; i < 4096; ++i) noise.push_back(static_cast<char>((i * 37 + 11) & 0xff));
    write_bytes(scratch("noise.nlm"), noise);
    CHECK_FALSE(Document::open(scratch("noise.nlm")).has_value());

    // A real model, cut in half: the header is right and the rest is missing.
    const std::string whole = scratch("whole.nlm");
    REQUIRE(model::write_file(sample(), whole).has_value());
    std::string bytes;
    {
        std::ifstream in(whole, std::ios::binary);
        bytes.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }
    REQUIRE(bytes.size() > 32);
    for (std::size_t cut : {bytes.size() / 2, bytes.size() - 1, std::size_t{16}}) {
        write_bytes(scratch("cut.nlm"), bytes.substr(0, cut));
        // Either refused, or opened into a document whose own verdict matches the validator's.
        // (The last bytes of a `.nlm` are alignment padding the loader never reads, so cutting
        // one or two off the end legitimately still loads - the loader's tests own that rule;
        // what this one holds is that the DOCUMENT never disagrees with it.)
        auto d = Document::open(scratch("cut.nlm"));
        if (d.has_value()) {
            CHECK(d->validity().valid == model::validate(d->model()).has_value());
            CHECK(d->run(std::make_unique<AddNode>("probe", "station", 1.0, 1.0)) ==
                  EditError::Ok);
        }
    }

    // A directory where a file was expected.
    std::filesystem::create_directories(scratch("adir.nlm"));
    CHECK_FALSE(Document::open(scratch("adir.nlm")).has_value());

    // Saving a document that has never been saved must not pretend it has.
    Document fresh(sample());
    CHECK_FALSE(fresh.save().has_value());
    CHECK(fresh.path().empty());
}

TEST_CASE("geometry over a model whose references are broken") {
    const model::Model m = broken();
    REQUIRE_FALSE(model::validate(m).has_value());  // the validator does complain about it

    // Nothing here may hang on the subnet cycles or read through a name that is not there.
    for (const char* scope : {"", "campus", "floor1", "no_such_subnet", "self", "ping", "pong"}) {
        const auto objs = objects_of_scope(m, scope);
        for (const ObjectRef& r : objs) CHECK(position_of(m, r).has_value());
        (void)hit_test_all(m, scope, Point{5.0, 5.0});
        (void)hit_test(m, scope, Point{0.0, 0.0});
        (void)objects_in(m, scope, Rect{-1e9, -1e9, 1e9, 1e9});
    }
    CHECK_FALSE(representative_in(m, "", "lost").has_value());
    CHECK_FALSE(representative_in(m, "", "gone").has_value());
    CHECK_FALSE(position_of(m, ObjectRef{ObjectKind::Link, "dangling"}).has_value());
    CHECK_FALSE(position_of(m, ObjectRef{ObjectKind::Node, "gone"}).has_value());

    // A selection of things that are not there prunes to nothing.
    Selection sel;
    sel.add(ObjectRef{ObjectKind::Node, "gone"});
    sel.add(ObjectRef{ObjectKind::Link, "nope"});
    sel.add(ObjectRef{ObjectKind::Subnet, "ping"});
    CHECK(sel.prune(m) == 2);
    CHECK(sel.size() == 1);
}

TEST_CASE("saving a document the validator complains about is refused, not written") {
    // Ctrl+S on a half-built model has to end in a complaint. Writing the file anyway would
    // leave a `.nlm` the loader refuses - an afternoon's work in a file nothing can open - and
    // reporting success without writing would be worse still.
    Document doc(sample());
    const std::string path = scratch("save_invalid.nlm");
    REQUIRE(doc.save_as(path).has_value());
    CHECK_FALSE(doc.modified());

    REQUIRE(doc.run(std::make_unique<AddNode>("later", "no_such_node_model", 1.0, 1.0)) ==
            EditError::Ok);
    CHECK_FALSE(doc.validity().valid);
    const auto saved = doc.save();
    CHECK_FALSE(saved.has_value());
    CHECK_FALSE(saved.error().message.empty());
    CHECK(doc.modified());  // it did NOT become clean
    // And what is on disk is still the last thing that was valid.
    auto back = Document::open(path);
    REQUIRE(back.has_value());
    CHECK(back->model() == sample());

    // Undoing back to a valid document makes the save work.
    REQUIRE(doc.undo());
    CHECK(doc.save().has_value());
    CHECK_FALSE(doc.modified());
}

TEST_CASE("the two answers to 'what is a node drawn as' agree") {
    // `representative_in` walks the parent chain for one node; the scope queries resolve every
    // node through an index instead, because doing it per link was nodes x links. Two paths to
    // one rule is two chances to be wrong, so they are checked against each other - on the
    // sample, and on a model with a missing subnet, a self-parented subnet and a two-subnet
    // cycle in it.
    for (const model::Model& m : {sample(), broken()}) {
        std::vector<std::string> scopes{""};
        for (const model::Subnet& s : m.subnets) scopes.push_back(s.name);
        scopes.push_back("no_such_subnet");
        for (const std::string& scope : scopes) {
            const std::vector<ObjectRef> drawn = objects_of_scope(m, scope);
            for (const model::Node& n : m.nodes) {
                const auto rep = representative_in(m, scope, n.name);
                // A node is in the scope's list under its own name exactly when it is drawn as
                // itself there.
                const bool as_itself =
                    std::find(drawn.begin(), drawn.end(), ObjectRef{ObjectKind::Node, n.name}) !=
                    drawn.end();
                CHECK(as_itself == (rep.has_value() && rep->kind == ObjectKind::Node));
                if (rep && rep->kind == ObjectKind::Subnet) {
                    CHECK(std::find(drawn.begin(), drawn.end(), *rep) != drawn.end());
                }
            }
            // And a link is drawn here exactly when its two ends are different objects of it.
            for (const model::Link& l : m.links) {
                const auto a = representative_in(m, scope, l.a);
                const auto b = representative_in(m, scope, l.b);
                const bool want = a.has_value() && b.has_value() && *a != *b;
                const bool has =
                    std::find(drawn.begin(), drawn.end(), ObjectRef{ObjectKind::Link, l.name}) !=
                    drawn.end();
                CHECK(has == want);
            }
        }
    }
}

TEST_CASE("editing a model whose references are broken") {
    Document doc(broken());
    CHECK_FALSE(doc.validity().valid);
    CHECK_FALSE(doc.validity().message.empty());

    // The node in a subnet that does not exist can still be deleted, moved and renamed.
    REQUIRE(doc.run(std::make_unique<MoveNode>("lost", 5.0, 6.0)) == EditError::Ok);
    REQUIRE(doc.run(std::make_unique<RenameNode>("lost", "found")) == EditError::Ok);
    REQUIRE(doc.run(std::make_unique<DeleteNode>("found")) == EditError::Ok);
    // The link to a node that is not there goes with the node that IS there.
    REQUIRE(doc.run(std::make_unique<DeleteNode>("a")) == EditError::Ok);
    while (doc.can_undo()) REQUIRE(doc.undo());
    CHECK(doc.model() == broken());

    // A subnet in a cycle can be lifted out of it, and the cycle refuses to be deepened.
    REQUIRE(doc.run(std::make_unique<Reparent>(Reparent::Kind::Subnet, "ping", "")) ==
            EditError::Ok);
    REQUIRE(doc.run(std::make_unique<Reparent>(Reparent::Kind::Subnet, "self", "self")) ==
            EditError::WouldCycle);
    while (doc.can_undo()) REQUIRE(doc.undo());
    CHECK(doc.model() == broken());
}

TEST_CASE("names a text field can produce but the format cannot carry") {
    model::Model m = sample();
    const std::string long_name(model::kMaxNameLength, 'x');
    const std::string too_long(model::kMaxNameLength + 1, 'x');

    SECTION("a name of exactly the maximum length is accepted and survives a file") {
        AddNode add(long_name, "station", 1.0, 2.0);
        REQUIRE(add.apply(m) == EditError::Ok);
        REQUIRE(model::validate(m).has_value());
        const std::string path = scratch("longname.nlm");
        REQUIRE(model::write_file(m, path).has_value());
        auto back = model::load_file(path);
        REQUIRE(back.has_value());
        CHECK(*back == m);
    }
    SECTION("one byte longer is refused by every command that takes a name") {
        AddNode add(too_long, "station", 1.0, 2.0);
        refused(m, add, EditError::NameInvalid);
        RenameNode rename("a", too_long);
        refused(m, rename, EditError::NameInvalid);
        AddSubnet subnet(too_long, 0.0, 0.0);
        refused(m, subnet, EditError::NameInvalid);
        AddLink link(too_long, "ptp", "a", "b");
        refused(m, link, EditError::NameInvalid);
        AddState state("src_proc", too_long, false);
        refused(m, state, EditError::NameInvalid);
        AddField field = AddField::integer("frame", too_long, 8);
        refused(m, field, EditError::NameInvalid);
    }
    SECTION("a newline, a tab and a nul in a name are refused") {
        const std::string bad_names[] = {std::string("a\nb"), std::string("a\tb"),
                                         std::string("a\x7f" "b"), std::string(1, '\0')};
        for (const std::string& bad : bad_names) {
            AddNode add(bad, "station", 1.0, 2.0);
            refused(m, add, EditError::NameInvalid);
            RenameNode rename("a", bad);
            refused(m, rename, EditError::NameInvalid);
        }
    }
    SECTION("an empty name is refused") {
        AddNode add("", "station", 1.0, 2.0);
        refused(m, add, EditError::NameInvalid);
    }
}

TEST_CASE("a state table that is not one") {
    model::Model m = sample();
    model::ProcessModel* pm = nullptr;
    for (model::ProcessModel& p : m.process_models) {
        if (p.name == "src_proc") pm = &p;
    }
    REQUIRE(pm != nullptr);

    SECTION("a scalar where a compound belongs") {
        pm->state_table = model::Value::integer(3);
        CHECK_FALSE(decode_fsm(*pm).has_value());
        AddState add("src_proc", "s", false);
        const model::Model before = m;
        CHECK(add.apply(m) == EditError::ValueInvalid);
        CHECK(m == before);
        CHECK_FALSE(add.codec_error().message.empty());
    }
    SECTION("a list where a compound belongs") {
        pm->state_table = model::Value::list({model::Value::integer(1)});
        CHECK_FALSE(decode_fsm(*pm).has_value());
    }
    SECTION("the fields are there but hold the wrong kinds") {
        model::Value t = encode_fsm(sample_fsm());
        for (model::NamedValue& nv : t.fields) {
            if (nv.name == "states") nv.value = model::Value::string("not a list");
        }
        pm->state_table = t;
        auto decoded = decode_fsm(*pm);
        REQUIRE_FALSE(decoded.has_value());
        CHECK(decoded.error().path == "states");
    }
    SECTION("a deeply nested value in place of the table") {
        model::Value v = model::Value::integer(1);
        for (int i = 0; i < 64; ++i) v = model::Value::compound({{"next", v}});
        pm->state_table = v;
        CHECK_FALSE(decode_fsm(*pm).has_value());
    }
}

TEST_CASE("a progress line a model's own printing could produce") {
    RunProgress p;
    // Not progress lines: they must leave the bar where it was.
    for (const char* line : {"", "netlab: 100% done", "warning: dropped 5% of packets",
                             "t=1.0s events=3", "t=1.0s 50% events=", "t=s 1% events=1",
                             "netlab: t=1.0s 50.0% events=12 extra"}) {
        RunProgress before = p;
        const bool took = parse_progress_line(line, &p);
        if (!took) CHECK(p == before);
    }
    // The documented contract: `fraction` is between 0 and 1. A number that is not finite, or is
    // outside the range, must not escape into a progress bar.
    for (const char* line : {"t=1.0s nan% events=1", "t=1.0s inf% events=1",
                             "t=1.0s -inf% events=1", "t=1.0s 1e400% events=1",
                             "t=nans 50% events=1", "t=1.0s 500% events=1",
                             "t=1.0s -40% events=1"}) {
        RunProgress q;
        if (parse_progress_line(line, &q)) {
            CHECK(q.fraction >= 0.0);
            CHECK(q.fraction <= 1.0);
            CHECK(q.fraction == q.fraction);  // not NaN
            CHECK(q.sim_seconds == q.sim_seconds);
        }
    }
}

TEST_CASE("the width of a format graph that shares its sub-formats") {
    // f0 carries f1 twice, f1 carries f2 twice, and so on. There is no cycle and the validator
    // accepts it, so an editor WILL be asked for this ruler. Walking it as a tree costs 2^depth.
    model::Model m;
    m.name = "pf";
    const std::size_t depth = 60;
    for (std::size_t i = 0; i <= depth; ++i) {
        model::PacketFormat pf;
        pf.name = "f" + std::to_string(i);
        if (i < depth) {
            for (int k = 0; k < 2; ++k) {
                model::PacketField f;
                f.name = "p" + std::to_string(k);
                f.type = model::FieldType::Packet;
                f.format_ref = "f" + std::to_string(i + 1);
                pf.fields.push_back(f);
            }
        } else {
            model::PacketField f;
            f.name = "leaf";
            f.type = model::FieldType::Integer;
            f.bits = 1;
            pf.fields.push_back(f);
        }
        m.packet_formats.push_back(std::move(pf));
    }
    REQUIRE(model::validate(m).has_value());
    const FormatWidth w = format_width(m, "f0");
    CHECK_FALSE(w.cyclic);
    CHECK(w.variable == false);
    CHECK(w.bits == (1ull << depth));

    SECTION("and a chain longer than a stack of frames") {
        // The number of formats in a file is bounded only by its size (256 MiB), so a chain of
        // 100 000 of them is a document the loader would accept. One stack frame per format in
        // that chain is megabytes of stack, which is why the walk is iterative and not just
        // memoised.
        model::Model deep;
        deep.name = "deep";
        const std::size_t count = 100000;
        for (std::size_t i = 0; i < count; ++i) {
            model::PacketFormat pf;
            pf.name = "g" + std::to_string(i);
            model::PacketField f;
            if (i + 1 < count) {
                f.name = "next";
                f.type = model::FieldType::Packet;
                f.format_ref = "g" + std::to_string(i + 1);
            } else {
                f.name = "leaf";
                f.type = model::FieldType::Integer;
                f.bits = 1;
            }
            pf.fields.push_back(f);
            deep.packet_formats.push_back(std::move(pf));
        }
        const FormatWidth deep_w = format_width(deep, "g0");
        CHECK(deep_w.bits == 1);
        CHECK_FALSE(deep_w.cyclic);
        // The cycle check behind a field edit walks the same chain.
        model::PacketField tail;
        tail.name = "back";
        tail.type = model::FieldType::Packet;
        tail.format_ref = "g0";
        AddField makes_a_cycle("g" + std::to_string(count - 1), tail);
        CHECK(makes_a_cycle.apply(deep) == EditError::WouldCycle);
    }

    // And the same graph must not make a field edit take exponential time either.
    model::PacketField probe;
    probe.name = "probe";
    probe.type = model::FieldType::Packet;
    probe.format_ref = "f1";
    AddField add("f0", probe);
    CHECK(add.apply(m) == EditError::Ok);
}

}  // namespace netlab::ui::test
