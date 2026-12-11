// The palette: what a user can place, where it came from, and what happens when two libraries
// offer the same name.
#include <catch2/catch_test_macros.hpp>

#include <unistd.h>

#include <filesystem>
#include <string>
#include <system_error>
#include <vector>

#include "netlab/model/io.hpp"
#include "netlab/ui/palette.hpp"
#include "sample.hpp"

using namespace netlab;
using netlab::ui::EditError;
using netlab::ui::Palette;
using netlab::ui::PaletteEntry;
using netlab::ui::PaletteKind;
using netlab::ui::test::apply_revert_equal;
using netlab::ui::test::module_of;
using netlab::ui::test::refused;
using netlab::ui::test::sample;

namespace {

// A library offering one model the document already has under that name and one it does not.
model::Model library() {
    model::Model lib;
    lib.name = "vendor";
    model::NodeModel station;  // the same NAME as the document's, a different thing
    station.name = "station";
    station.description = "the vendor's station";
    model::NodeModel router;
    router.name = "router";
    router.description = "a router";
    lib.node_models = {station, router};

    model::LinkModel ptp;
    ptp.name = "ptp";
    ptp.rate_bps = 1e9;
    model::LinkModel bus;
    bus.name = "bus";
    bus.kind = model::LinkKind::Bus;
    lib.link_models = {ptp, bus};
    return lib;
}

std::vector<std::string> names(const std::vector<PaletteEntry>& entries) {
    std::vector<std::string> out;
    for (const PaletteEntry& e : entries) out.push_back(e.name);
    return out;
}

class TempDir {
public:
    TempDir() {
        std::error_code ec;
        path_ = std::filesystem::temp_directory_path() /
                ("netlab_ui_core_" + std::to_string(static_cast<long long>(::getpid())));
        std::filesystem::remove_all(path_, ec);
        std::filesystem::create_directories(path_, ec);
    }
    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path_, ec);
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
    std::string file(const std::string& name) const { return (path_ / name).string(); }

private:
    std::filesystem::path path_;
};

}  // namespace

TEST_CASE("the palette starts as what the document holds") {
    const Palette p = Palette::from_document(sample());
    REQUIRE(p.entries().size() == 2);
    CHECK(p.entries()[0].kind == PaletteKind::NodeModel);
    CHECK(p.entries()[0].name == "station");
    CHECK(p.entries()[0].description == "a station");
    CHECK(p.entries()[0].source.empty());  // the document itself
    CHECK_FALSE(p.entries()[0].shadowed);
    CHECK(p.entries()[1].kind == PaletteKind::LinkModel);
    CHECK(p.entries()[1].name == "ptp");
    CHECK(p.entries()[1].link_kind == model::LinkKind::PointToPoint);
}

TEST_CASE("a library adds what it offers, and the document wins a name clash") {
    Palette p = Palette::from_document(sample());
    CHECK(p.add_library(library(), "vendor.nlm") == 4);

    // Ordered by kind, then name, then the order the sources were added - so a shadowed entry
    // sits directly after the one that shadows it.
    CHECK(names(p.entries()) ==
          std::vector<std::string>{"router", "station", "station", "bus", "ptp", "ptp"});

    const PaletteEntry* station = p.find(PaletteKind::NodeModel, "station");
    REQUIRE(station != nullptr);
    CHECK(station->source.empty());  // the document's, not the vendor's
    CHECK(station->description == "a station");

    // The loser is still in the list, named, so the palette can say so.
    CHECK(p.entries()[2].name == "station");
    CHECK(p.entries()[2].source == "vendor.nlm");
    CHECK(p.entries()[2].shadowed);
    CHECK(names(p.visible()) == std::vector<std::string>{"router", "station", "bus", "ptp"});

    // And a link model from the library is placeable, with its kind, because a palette groups
    // bus links away from point-to-point ones.
    const PaletteEntry* bus = p.find(PaletteKind::LinkModel, "bus");
    REQUIRE(bus != nullptr);
    CHECK(bus->link_kind == model::LinkKind::Bus);
    CHECK(bus->source == "vendor.nlm");
}

TEST_CASE("among libraries, the one added first wins") {
    Palette p = Palette::from_document(model::Model{});
    model::Model first = library();
    first.node_models[1].description = "the first router";
    model::Model second = library();
    second.node_models[1].description = "the second router";
    p.add_library(first, "first.nlm");
    p.add_library(second, "second.nlm");

    const PaletteEntry* router = p.find(PaletteKind::NodeModel, "router");
    REQUIRE(router != nullptr);
    CHECK(router->source == "first.nlm");
    CHECK(router->description == "the first router");
    CHECK(p.visible().size() == 4);
    CHECK(p.entries().size() == 8);
}

TEST_CASE("a library is loaded from a file through the model loader") {
    const TempDir dir;
    const std::string path = dir.file("lib.nlm");
    SECTION("a file the loader accepts") {
        REQUIRE(model::write_file(sample(), path).has_value());
        Palette p = Palette::from_document(model::Model{});
        const auto added = p.add_library(path);
        REQUIRE(added.has_value());
        CHECK(*added == 2);
        CHECK(p.entries()[0].source == path);
        // The whole library is kept, so a placement can import the definition it needs.
        const PaletteEntry* station = p.find(PaletteKind::NodeModel, "station");
        REQUIRE(station != nullptr);
        const model::Model* src = p.source_model(*station);
        REQUIRE(src != nullptr);
        CHECK(src->process_models.size() == 2);
    }
    SECTION("a file that is not there") {
        Palette p = Palette::from_document(model::Model{});
        const auto added = p.add_library(dir.file("nothing.nlm"));
        REQUIRE_FALSE(added.has_value());
        CHECK(added.error().code == model::ErrorCode::Io);
    }
    SECTION("a file that is not a model") {
        const std::string junk = dir.file("junk.nlm");
        REQUIRE(model::write_file(sample(), junk).has_value());
        // Truncate it to something that is no longer a .nlm.
        std::filesystem::resize_file(junk, 8);
        Palette p = Palette::from_document(model::Model{});
        REQUIRE_FALSE(p.add_library(junk).has_value());
    }
}

TEST_CASE("placing from a library brings the definitions it needs with it") {
    const model::Model lib = sample();
    const auto import = netlab::ui::collect_node_model(lib, "station");
    REQUIRE(import.has_value());
    CHECK(import->node_model.name == "station");
    // The process model its processor runs...
    REQUIRE(import->process_models.size() == 1);
    CHECK(import->process_models.front().name == "src_proc");
    // ...and the packet formats that process model names, transitively: `frame` carries `ip_hdr`.
    REQUIRE(import->packet_formats.size() == 2);
    CHECK(import->packet_formats[0].name == "frame");
    CHECK(import->packet_formats[1].name == "ip_hdr");

    SECTION("a node model the library does not have") {
        CHECK_FALSE(netlab::ui::collect_node_model(lib, "nope").has_value());
    }
}

TEST_CASE("an imported model lands in the document and can be taken back out") {
    model::Model m;
    m.name = "empty";
    const auto import = netlab::ui::collect_node_model(sample(), "station");
    REQUIRE(import.has_value());
    ui::ImportNodeModel cmd(*import);
    apply_revert_equal(m, cmd);

    REQUIRE(cmd.apply(m) == EditError::Ok);
    CHECK(cmd.process_models_added() == 1);
    CHECK(cmd.packet_formats_added() == 2);
    REQUIRE(m.node_models.size() == 1);
    CHECK(m.process_models.size() == 1);
    CHECK(m.packet_formats.size() == 2);
    // What was imported is enough to stand on its own: the node model's references resolve.
    model::Model whole = m;
    model::LinkModel lm;
    lm.name = "ptp";
    lm.rate_bps = 1e7;
    whole.link_models.push_back(lm);
    CHECK(model::validate(whole).has_value());
}

TEST_CASE("an import that would change what is already in the document is refused") {
    const auto import = netlab::ui::collect_node_model(sample(), "station");
    REQUIRE(import.has_value());

    SECTION("a node model of that name that is a different thing") {
        model::Model m;
        model::NodeModel mine;
        mine.name = "station";
        mine.description = "mine";
        m.node_models.push_back(mine);
        ui::ImportNodeModel cmd(*import);
        refused(m, cmd, EditError::InUse);
        CHECK(cmd.conflict() == "station");
    }
    SECTION("a process model of that name that is a different thing") {
        model::Model m;
        model::ProcessModel mine;
        mine.name = "src_proc";
        mine.description = "mine";
        m.process_models.push_back(mine);
        ui::ImportNodeModel cmd(*import);
        refused(m, cmd, EditError::InUse);
        CHECK(cmd.conflict() == "src_proc");
    }
    SECTION("a packet format of that name that is a different thing") {
        model::Model m;
        model::PacketFormat mine;
        mine.name = "ip_hdr";
        m.packet_formats.push_back(mine);
        ui::ImportNodeModel cmd(*import);
        refused(m, cmd, EditError::InUse);
        CHECK(cmd.conflict() == "ip_hdr");
    }
    SECTION("the same node model again is simply already there") {
        model::Model m = sample();
        ui::ImportNodeModel cmd(*import);
        refused(m, cmd, EditError::NameInUse);
        CHECK(cmd.conflict().empty());
    }
    SECTION("but an identical process model it needs is not a conflict, and is not duplicated") {
        model::Model m;
        m.process_models.push_back(sample().process_models.front());  // src_proc, identical
        m.packet_formats = sample().packet_formats;
        ui::ImportNodeModel cmd(*import);
        apply_revert_equal(m, cmd);
        REQUIRE(cmd.apply(m) == EditError::Ok);
        CHECK(cmd.process_models_added() == 0);
        CHECK(cmd.packet_formats_added() == 0);
        CHECK(m.process_models.size() == 1);
        CHECK(m.packet_formats.size() == 2);
    }
}

TEST_CASE("a link model is imported too") {
    model::Model m;
    ui::ImportLinkModel cmd(library().link_models.back());  // the bus
    apply_revert_equal(m, cmd);
    REQUIRE(cmd.apply(m) == EditError::Ok);
    CHECK(m.link_models.front().kind == model::LinkKind::Bus);

    ui::ImportLinkModel again(library().link_models.back());
    refused(m, again, EditError::NameInUse);
}
