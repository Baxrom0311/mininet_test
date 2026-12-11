// The attribute inspector, driven the way a user drives it: find the widget for an attribute,
// change it, and check which command came out and what the model holds afterwards.
//
// The host here is eleven lines of test code, which is the point of `DocumentHost` being three
// functions wide and Qt-free: the sheet can be exercised with no window, no tabs and no menus.
#include <QCheckBox>
#include <QComboBox>
#include <QLineEdit>
#include <QToolButton>
#include <catch2/catch_test_macros.hpp>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "qt_strings.hpp"

#include "netlab/ui/commands.hpp"
#include "netlab/ui/frame/host.hpp"
#include "netlab/ui/frame/inspector.hpp"

using namespace netlab;
using netlab::ui::frame::AttributeInspector;
using netlab::ui::frame::Selection;

namespace {

class RecordingHost final : public ui::frame::DocumentHost {
public:
    explicit RecordingHost(model::Model m) : doc_(std::move(m)) {}

    const model::Model& model() const override { return doc_.model(); }
    const ui::Validity& validity() const override { return doc_.validity(); }
    ui::EditError submit(ui::CommandPtr c) override {
        log.push_back(c->describe());
        const ui::EditError e = doc_.run(std::move(c));
        // What the frame's window does after every accepted edit.
        if (e == ui::EditError::Ok && after) after();
        return e;
    }

    ui::Document doc_;
    std::vector<std::string> log;
    std::function<void()> after;
};

model::AttrDef attr(std::string name, model::ValueKind kind) {
    model::AttrDef d;
    d.name = std::move(name);
    d.kind = kind;
    d.promoted = true;
    return d;
}

// A node model whose attribute interface covers every `ValueKind`, plus the two kinds of
// read-only attribute the validator refuses an instance assignment for.
model::Model sheet_model() {
    model::Model m;
    m.name = "sheet";

    model::NodeModel nm;
    nm.name = "station";
    nm.attributes.push_back(attr("enabled", model::ValueKind::Bool));
    {
        model::AttrDef d = attr("mtu", model::ValueKind::Int);
        d.has_range = true;
        d.min = 0;
        d.max = 9000;
        nm.attributes.push_back(d);
    }
    {
        model::AttrDef d = attr("rate", model::ValueKind::Double);
        d.units = "bit/s";
        nm.attributes.push_back(d);
    }
    nm.attributes.push_back(attr("label", model::ValueKind::String));
    {
        model::AttrDef d = attr("mode", model::ValueKind::Enum);
        d.enum_values = {"half", "full"};
        nm.attributes.push_back(d);
    }
    {
        model::AttrDef d = attr("window", model::ValueKind::Compound);
        d.fields.push_back(attr("size", model::ValueKind::Int));
        d.fields.push_back(attr("scale", model::ValueKind::Bool));
        nm.attributes.push_back(d);
    }
    {
        // A list of compounds: the nesting that makes the sheet a tree.
        model::AttrDef d = attr("routes", model::ValueKind::List);
        d.element_kind = model::ValueKind::Compound;
        d.fields.push_back(attr("dest", model::ValueKind::String));
        d.fields.push_back(attr("metric", model::ValueKind::Int));
        nm.attributes.push_back(d);
    }
    {
        model::AttrDef d = attr("hops", model::ValueKind::List);
        d.element_kind = model::ValueKind::Int;
        nm.attributes.push_back(d);
    }
    {
        model::AttrDef d = attr("computed", model::ValueKind::Double);
        d.promoted = false;  // a derived attribute cannot be promoted
        d.derived = "mtu * 2";
        nm.attributes.push_back(d);
    }
    {
        model::AttrDef d = attr("fixed", model::ValueKind::Int);
        d.promoted = false;
        nm.attributes.push_back(d);
    }
    m.node_models.push_back(nm);

    // A link model with its own interface: a link's attributes come from a different place in
    // the model than a node's, and the command carries a different target.
    model::LinkModel lm;
    lm.name = "10baseT";
    lm.rate_bps = 1e7;
    {
        model::AttrDef d = attr("cost", model::ValueKind::Int);
        d.has_range = true;
        d.min = 1;
        d.max = 65535;
        lm.attributes.push_back(d);
    }
    lm.attributes.push_back(attr("up", model::ValueKind::Bool));
    m.link_models.push_back(lm);

    model::Node n;
    n.name = "n1";
    n.node_model = "station";
    n.attrs.push_back(model::NamedValue{"mtu", model::Value::integer(1500)});
    n.attrs.push_back(model::NamedValue{
        "routes", model::Value::list({model::Value::compound(
                      {model::NamedValue{"dest", model::Value::string("10.0.0.0")},
                       model::NamedValue{"metric", model::Value::integer(1)}})})});
    m.nodes.push_back(n);

    model::Node far;
    far.name = "n2";
    far.node_model = "station";
    m.nodes.push_back(far);

    model::Link l;
    l.name = "l1";
    l.link_model = "10baseT";
    l.a = "n1";
    l.b = "n2";
    l.attrs.push_back(model::NamedValue{"cost", model::Value::integer(10)});
    m.links.push_back(l);
    return m;
}

Selection link(const char* name) {
    Selection s;
    s.kind = Selection::Kind::Link;
    s.object = name;
    return s;
}

const model::Value* link_assigned(const model::Model& m, const char* attr_name) {
    for (const model::NamedValue& nv : m.links.at(0).attrs) {
        if (nv.name == attr_name) return &nv.value;
    }
    return nullptr;
}

Selection node(const char* name) {
    Selection s;
    s.kind = Selection::Kind::Node;
    s.object = name;
    return s;
}

const model::Value* assigned(const model::Model& m, const char* attr_name) {
    for (const model::NamedValue& nv : m.nodes.at(0).attrs) {
        if (nv.name == attr_name) return &nv.value;
    }
    return nullptr;
}

}  // namespace

TEST_CASE("the sheet is the schema, in schema order, nested where the schema nests", "[ui][inspector]") {
    RecordingHost host(sheet_model());
    REQUIRE(host.validity().valid);
    AttributeInspector sheet(host);
    sheet.set_target(node("n1"));

    const QStringList expected{
        "enabled",     "mtu",           "rate",            "label",  "mode",
        "window",      "window.size",   "window.scale",    "routes", "routes[0]",
        "routes[0].dest", "routes[0].metric", "hops",       "computed", "fixed"};
    CHECK(sheet.rows() == expected);

    // A compound and a list are containers: their children carry the values.
    CHECK(sheet.editor_for("window") == nullptr);
    CHECK(sheet.editor_for("routes") == nullptr);
    CHECK(sheet.editor_for("routes[0]") == nullptr);
    // `model::validate` refuses an assignment to a derived or unpromoted attribute, so the sheet
    // does not offer one.
    CHECK(sheet.editor_for("computed") == nullptr);
    CHECK(sheet.editor_for("fixed") == nullptr);
    // An attribute the object does not assign still shows: the schema's value is what the user
    // is looking at.
    CHECK(sheet.editor_for("enabled") != nullptr);
    CHECK(sheet.editor_for("rate") != nullptr);
}

TEST_CASE("an edit of each attribute type produces one SetAttr on the root attribute", "[ui][inspector]") {
    RecordingHost host(sheet_model());
    AttributeInspector sheet(host);
    host.after = [&sheet] { sheet.refresh(); };
    sheet.set_target(node("n1"));

    SECTION("bool") {
        auto* box = qobject_cast<QCheckBox*>(sheet.editor_for("enabled"));
        REQUIRE(box != nullptr);
        CHECK_FALSE(box->isChecked());
        box->setChecked(true);
        REQUIRE(host.log == std::vector<std::string>{"set enabled on n1"});
        const model::Value* v = assigned(host.model(), "enabled");
        REQUIRE(v != nullptr);
        CHECK(v->kind == model::ValueKind::Bool);
        CHECK(v->b);
    }

    SECTION("int") {
        auto* line = qobject_cast<QLineEdit*>(sheet.editor_for("mtu"));
        REQUIRE(line != nullptr);
        CHECK(line->text() == "1500");
        line->setText("1492");
        line->editingFinished();
        REQUIRE(host.log == std::vector<std::string>{"set mtu on n1"});
        REQUIRE(assigned(host.model(), "mtu") != nullptr);
        CHECK(assigned(host.model(), "mtu")->i == 1492);
    }

    SECTION("int outside the declared range is clamped to it, not left to fail validation") {
        auto* line = qobject_cast<QLineEdit*>(sheet.editor_for("mtu"));
        REQUIRE(line != nullptr);
        line->setText("40000");
        line->editingFinished();
        REQUIRE(assigned(host.model(), "mtu") != nullptr);
        CHECK(assigned(host.model(), "mtu")->i == 9000);
        CHECK(host.validity().valid);
        // And the widget is put back to what the model now holds.
        CHECK(line->text() == "9000");
    }

    SECTION("text that is not a number of the attribute's type is not an edit") {
        auto* line = qobject_cast<QLineEdit*>(sheet.editor_for("mtu"));
        REQUIRE(line != nullptr);
        line->setText("twelve");
        line->editingFinished();
        CHECK(host.log.empty());
        CHECK(assigned(host.model(), "mtu")->i == 1500);
        CHECK(line->text() == "1500");  // restored, without a dialog
    }

    SECTION("double, including an exponent, which is why this is not a spin box") {
        auto* line = qobject_cast<QLineEdit*>(sheet.editor_for("rate"));
        REQUIRE(line != nullptr);
        line->setText("1.5e9");
        line->editingFinished();
        REQUIRE(host.log == std::vector<std::string>{"set rate on n1"});
        REQUIRE(assigned(host.model(), "rate") != nullptr);
        CHECK(assigned(host.model(), "rate")->d == 1.5e9);
    }

    SECTION("string") {
        auto* line = qobject_cast<QLineEdit*>(sheet.editor_for("label"));
        REQUIRE(line != nullptr);
        line->setText("edge router");
        line->editingFinished();
        REQUIRE(host.log == std::vector<std::string>{"set label on n1"});
        CHECK(assigned(host.model(), "label")->s == "edge router");
    }

    SECTION("enum offers exactly the symbol list and nothing else") {
        auto* combo = qobject_cast<QComboBox*>(sheet.editor_for("mode"));
        REQUIRE(combo != nullptr);
        REQUIRE(combo->count() == 2);
        CHECK(combo->itemText(0) == "half");
        CHECK(combo->itemText(1) == "full");
        combo->setCurrentIndex(1);
        REQUIRE(host.log == std::vector<std::string>{"set mode on n1"});
        const model::Value* v = assigned(host.model(), "mode");
        REQUIRE(v != nullptr);
        CHECK(v->kind == model::ValueKind::Enum);
        CHECK(v->s == "full");
    }

    SECTION("a compound field edits through its root, and the sibling fields survive") {
        auto* line = qobject_cast<QLineEdit*>(sheet.editor_for("window.size"));
        REQUIRE(line != nullptr);
        line->setText("64");
        line->editingFinished();
        // ONE command, on the ROOT attribute: there is no command for a nested field, and there
        // does not need to be.
        REQUIRE(host.log == std::vector<std::string>{"set window on n1"});
        const model::Value* v = assigned(host.model(), "window");
        REQUIRE(v != nullptr);
        REQUIRE(v->kind == model::ValueKind::Compound);
        REQUIRE(v->fields.size() == 2);
        CHECK(v->fields[0].name == "size");
        CHECK(v->fields[0].value.i == 64);
        CHECK(v->fields[1].name == "scale");
        CHECK(v->fields[1].value.kind == model::ValueKind::Bool);
        // The whole attribute still conforms, which is the thing a half-written compound breaks.
        CHECK(host.validity().valid);
    }

    SECTION("a field of a list element") {
        auto* line = qobject_cast<QLineEdit*>(sheet.editor_for("routes[0].metric"));
        REQUIRE(line != nullptr);
        CHECK(line->text() == "1");
        line->setText("7");
        line->editingFinished();
        REQUIRE(host.log == std::vector<std::string>{"set routes on n1"});
        const model::Value* v = assigned(host.model(), "routes");
        REQUIRE(v != nullptr);
        REQUIRE(v->items.size() == 1);
        REQUIRE(v->items[0].fields.size() == 2);
        CHECK(v->items[0].fields[0].value.s == "10.0.0.0");  // untouched
        CHECK(v->items[0].fields[1].value.i == 7);
        CHECK(host.validity().valid);
    }
}

TEST_CASE("a list changes length, which no value editor can express", "[ui][inspector]") {
    RecordingHost host(sheet_model());
    AttributeInspector sheet(host);
    host.after = [&sheet] { sheet.refresh(); };
    sheet.set_target(node("n1"));

    SECTION("appending gives the new element a value the validator accepts") {
        REQUIRE(sheet.append_list_item("routes"));
        const model::Value* v = assigned(host.model(), "routes");
        REQUIRE(v != nullptr);
        REQUIRE(v->items.size() == 2);
        // Both compound fields are filled in; an element missing one is what `conform` rejects.
        REQUIRE(v->items[1].fields.size() == 2);
        CHECK(host.validity().valid);
        // The sheet has grown the row, so the new element can be edited at once.
        CHECK(sheet.rows().contains("routes[1].metric"));
        auto* line = qobject_cast<QLineEdit*>(sheet.editor_for("routes[1].dest"));
        REQUIRE(line != nullptr);
        line->setText("10.1.0.0");
        line->editingFinished();
        CHECK(assigned(host.model(), "routes")->items[1].fields[0].value.s == "10.1.0.0");
    }

    SECTION("a list of a scalar type grows the same way") {
        REQUIRE(sheet.append_list_item("hops"));
        REQUIRE(sheet.append_list_item("hops"));
        const model::Value* v = assigned(host.model(), "hops");
        REQUIRE(v != nullptr);
        CHECK(v->items.size() == 2);
        CHECK(v->items[0].kind == model::ValueKind::Int);
        CHECK(sheet.rows().contains("hops[1]"));
        CHECK(host.validity().valid);
    }

    SECTION("removing takes the element the caller named") {
        REQUIRE(sheet.append_list_item("hops"));
        REQUIRE(sheet.append_list_item("hops"));
        auto* second = qobject_cast<QLineEdit*>(sheet.editor_for("hops[1]"));
        REQUIRE(second != nullptr);
        second->setText("9");
        second->editingFinished();
        REQUIRE(sheet.remove_list_item("hops", 0));
        const model::Value* v = assigned(host.model(), "hops");
        REQUIRE(v != nullptr);
        REQUIRE(v->items.size() == 1);
        CHECK(v->items[0].i == 9);
        CHECK_FALSE(sheet.rows().contains("hops[1]"));
    }

    SECTION("what cannot be done is refused rather than done wrongly") {
        CHECK_FALSE(sheet.append_list_item("mtu"));         // not a list
        CHECK_FALSE(sheet.append_list_item("nonesuch"));    // not an attribute
        CHECK_FALSE(sheet.remove_list_item("hops", 0));     // empty list
        CHECK_FALSE(sheet.remove_list_item("routes", 4));   // past the end
        CHECK(host.log.empty());
    }

    SECTION("the two buttons follow the selected row") {
        // Nothing selected: neither button is live.
        CHECK_FALSE(sheet.add_item_button()->isEnabled());
        CHECK_FALSE(sheet.remove_item_button()->isEnabled());
    }
}

TEST_CASE("the sheet survives a target that is not there, and one with no interface", "[ui][inspector]") {
    RecordingHost host(sheet_model());
    AttributeInspector sheet(host);

    sheet.set_target(node("no_such_node"));
    CHECK(sheet.rows().isEmpty());
    CHECK(sheet.editor_for("mtu") == nullptr);

    Selection state;
    state.kind = Selection::Kind::State;
    state.container = "rip_router";
    state.object = "idle";
    sheet.set_target(state);
    CHECK(sheet.rows().isEmpty());

    sheet.set_target(Selection{});
    CHECK(sheet.rows().isEmpty());

    // And a node whose model has gone: the document is invalid, and the sheet says so instead of
    // reading an interface that is not there.
    sheet.set_target(node("n1"));
    REQUIRE_FALSE(sheet.rows().isEmpty());
    host.doc_.run(std::make_unique<ui::DeleteNode>("n1"));
    sheet.refresh();
    CHECK(sheet.rows().isEmpty());
}

TEST_CASE("a schema nested past the value depth limit is bounded, not recursed", "[ui][inspector]") {
    // `model::kMaxValueDepth` is 32 and `kMaxAttrDefDepth` is 16, so this document is one the
    // validator rejects - but it is still a document the inspector may be handed, because a
    // document is allowed to be invalid while it is being built, and `Document` holds whatever
    // it is given. An unbounded walk here is a stack overflow, not a complaint.
    model::Model m;
    m.name = "deep";
    model::AttrDef leaf = attr("leaf", model::ValueKind::Int);
    model::AttrDef cur = leaf;
    for (int i = 0; i < 60; ++i) {
        model::AttrDef wrap = attr("nest", model::ValueKind::Compound);
        wrap.fields.push_back(cur);
        cur = wrap;
    }
    cur.name = "deep";
    model::NodeModel nm;
    nm.name = "station";
    nm.attributes.push_back(cur);
    m.node_models.push_back(nm);
    // A link model with its own interface: a link's attributes come from a different place in
    // the model than a node's, and the command carries a different target.
    model::LinkModel lm;
    lm.name = "10baseT";
    lm.rate_bps = 1e7;
    {
        model::AttrDef d = attr("cost", model::ValueKind::Int);
        d.has_range = true;
        d.min = 1;
        d.max = 65535;
        lm.attributes.push_back(d);
    }
    lm.attributes.push_back(attr("up", model::ValueKind::Bool));
    m.link_models.push_back(lm);

    model::Node n;
    n.name = "n1";
    n.node_model = "station";
    m.nodes.push_back(n);

    RecordingHost host(std::move(m));
    CHECK_FALSE(host.validity().valid);  // the validator saw it too
    AttributeInspector sheet(host);
    sheet.set_target(node("n1"));

    // One row per level, up to the limit, and then it stops.
    CHECK(sheet.rows().size() == model::kMaxValueDepth);
    CHECK(sheet.rows().front() == "deep");
    CHECK(sheet.rows().back().count('.') == model::kMaxValueDepth - 1);
}

TEST_CASE("a link's attributes come from its link model, and the command says so", "[ui][inspector]") {
    RecordingHost host(sheet_model());
    REQUIRE(host.validity().valid);
    AttributeInspector sheet(host);
    host.after = [&sheet] { sheet.refresh(); };
    sheet.set_target(link("l1"));

    // A different model object entirely: the link model's interface, not the node model's.
    CHECK(sheet.rows() == QStringList{QStringLiteral("cost"), QStringLiteral("up")});

    auto* line = qobject_cast<QLineEdit*>(sheet.editor_for("cost"));
    REQUIRE(line != nullptr);
    CHECK(line->text() == "10");
    line->setText("25");
    line->editingFinished();
    REQUIRE(host.log == std::vector<std::string>{"set cost on l1"});
    REQUIRE(link_assigned(host.model(), "cost") != nullptr);
    CHECK(link_assigned(host.model(), "cost")->i == 25);
    // And the node of the same document was not touched: the command's target matters.
    CHECK(assigned(host.model(), "cost") == nullptr);
    CHECK(host.validity().valid);

    auto* box = qobject_cast<QCheckBox*>(sheet.editor_for("up"));
    REQUIRE(box != nullptr);
    box->setChecked(true);
    REQUIRE(link_assigned(host.model(), "up") != nullptr);
    CHECK(link_assigned(host.model(), "up")->b);
}
