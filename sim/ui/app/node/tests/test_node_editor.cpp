// The node model editor, driven the way a user drives it: real mouse events at the diagram,
// real key events in the fields, and the combo boxes' own signals.
//
// Nothing here calls a slot of the editor directly. The difference is not pedantry: a slot
// called by hand skips the widget's own state machine, so a disabled button still "works" and a
// connection that was never made passes every assertion.
#include <QAction>
#include <QComboBox>
#include <QImage>
#include <QLineEdit>
#include <QPainter>
#include <QSpinBox>
#include <QTableWidget>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <cstddef>
#include <optional>
#include <string>

#include "node_fixture.hpp"
#include "qt_events.hpp"

using namespace netlab;
using namespace netlab::ui::node::test;

namespace {

void paint_once(QWidget* w) {
    REQUIRE(w != nullptr);
    QImage image(w->size().isEmpty() ? QSize(400, 300) : w->size(), QImage::Format_ARGB32);
    QPainter p(&image);
    w->render(&p, QPoint(), QRegion(), QWidget::DrawChildren);
}

// The frame's own Undo, found by the objectName `sim/docs/ui-frame.md` 5.1 promises is stable.
void undo(Fixture& f) {
    auto* action = f.window().findChild<QAction*>(QStringLiteral("edit.undo"));
    REQUIRE(action != nullptr);
    REQUIRE(action->isEnabled());
    action->trigger();
    pump();
}

void choose(QComboBox* box, const QString& text) {
    REQUIRE(box != nullptr);
    REQUIRE(box->isEnabled());
    const int at = box->findText(text);
    REQUIRE(at >= 0);
    box->setCurrentIndex(at);
    pump();
}

}  // namespace

TEST_CASE("the editor opens a node model and draws every module of it", "[node]") {
    Fixture f;
    CHECK(f.node()->node_model() == "station");
    CHECK(f.node()->tab_title() == QStringLiteral("Node"));
    const ui::NodeLayout& l = f.diagram()->layout();
    CHECK_FALSE(l.missing);
    CHECK(l.modules.size() == 6);
    CHECK(l.wires.size() == 6);
    // The node model combo lists what the document holds, and the other node model is reachable.
    CHECK(f.node()->node_model_box()->count() == 2);
    choose(f.node()->node_model_box(), QStringLiteral("router"));
    CHECK(f.node()->node_model() == "router");
    CHECK(f.diagram()->layout().modules.size() == 3);
}

TEST_CASE("clicking a module selects it, and the selection reaches the frame", "[node]") {
    Fixture f;
    click_point(f.diagram()->viewport(), f.pixel_of("mac"));
    CHECK(f.diagram()->pick().kind == netlab::ui::node::PickKind::Module);
    CHECK(f.diagram()->pick().name == "mac");
    CHECK(f.node()->selection().kind == netlab::ui::frame::Selection::Kind::Module);
    CHECK(f.node()->selection().object == "mac");
    CHECK(f.node()->selection().container == "station");
    // The panel followed: the kind and the process model are the ones the document holds.
    CHECK(f.node()->kind_box()->currentText() == QStringLiteral("processor"));
    CHECK(f.node()->process_box()->currentText() == QStringLiteral("eth_mac"));
    // And the module's attributes are listed. A queue has four of them in this document.
    click_point(f.diagram()->viewport(), f.pixel_of("queue"));
    CHECK(f.node()->attribute_table()->rowCount() == 4);
    CHECK(f.node()->attribute_table()->item(0, 0)->text() == QStringLiteral("capacity"));
    // Clicking nothing deselects.
    click_point(f.diagram()->viewport(), QPoint(2, 2));
    CHECK(f.diagram()->pick().empty());
    CHECK(f.node()->attribute_table()->rowCount() == 0);
}

TEST_CASE("a module is added, and one edit is one undo entry", "[node]") {
    Fixture f;
    const model::Model before = f.model();
    type_into(f.node()->new_name_field(), QStringLiteral("shaper"));
    choose(f.node()->new_kind_box(), QStringLiteral("queue"));
    f.node()->action_add_module()->trigger();
    pump();
    REQUIRE(module_in(f.model(), "station", "shaper") != nullptr);
    CHECK(module_in(f.model(), "station", "shaper")->kind == model::ModuleKind::Queue);
    CHECK(f.node()->status_text().contains(QStringLiteral("Added shaper")));
    // The new module is selected, which is what the user is about to configure.
    CHECK(f.diagram()->pick().name == "shaper");
    // Exactly one entry: after one undo the model is back and there is nothing left to undo.
    CHECK(f.document().undo_text() == "add module shaper");
    undo(f);
    CHECK(f.model() == before);
    CHECK_FALSE(f.document().can_undo());
}

TEST_CASE("a module with no name gets one that is free", "[node]") {
    Fixture f;
    choose(f.node()->new_kind_box(), QStringLiteral("other"));
    f.node()->action_add_module()->trigger();
    pump();
    CHECK(module_in(f.model(), "station", "module_1") != nullptr);
    f.node()->action_add_module()->trigger();
    pump();
    CHECK(module_in(f.model(), "station", "module_2") != nullptr);
}

TEST_CASE("a processor with no process model is refused, in words, and nothing is added",
          "[node]") {
    Fixture f;
    const model::Model before = f.model();
    type_into(f.node()->new_name_field(), QStringLiteral("brain"));
    choose(f.node()->new_kind_box(), QStringLiteral("processor"));
    choose(f.node()->new_process_box(), QStringLiteral("(none)"));
    f.node()->action_add_module()->trigger();
    pump();
    CHECK(f.model() == before);
    CHECK_FALSE(f.document().can_undo());
    CHECK(f.node()->status_text().contains(QStringLiteral("must run a process model")));
}

TEST_CASE("a module's kind is changed through the combo box", "[node]") {
    Fixture f;
    click_point(f.diagram()->viewport(), f.pixel_of("drain"));
    // A sink to a queue: a stream arrives at `drain` and a queue can take one, so the command
    // allows it. (A sink to an `other` is refused, because `other` can neither source nor sink
    // a stream - the engine's own is_source/is_sink rule, not a preference. The next case.)
    choose(f.node()->kind_box(), QStringLiteral("queue"));
    REQUIRE(module_in(f.model(), "station", "drain") != nullptr);
    CHECK(module_in(f.model(), "station", "drain")->kind == model::ModuleKind::Queue);
    CHECK(f.node()->status_text().contains(QStringLiteral("drain is now a queue")));
    // The band it is drawn in moved with it: a queue is a middle-band kind and a sink is not.
    const ui::NodeLayout& l = f.diagram()->layout();
    bool seen = false;
    for (const ui::ModuleBox& b : l.modules) {
        if (b.name == "drain") {
            CHECK(b.band == 2);
            seen = true;
        }
    }
    CHECK(seen);
}

TEST_CASE("a kind that can neither source nor sink a stream is refused where one is wired",
          "[node]") {
    Fixture f;
    const model::Model before = f.model();
    click_point(f.diagram()->viewport(), f.pixel_of("drain"));
    choose(f.node()->kind_box(), QStringLiteral("other"));
    CHECK(f.model() == before);
    CHECK(f.node()->kind_box()->currentText() == QStringLiteral("sink"));
    CHECK(f.node()->status_text().contains(QStringLiteral("mac_drain")));
    CHECK(f.node()->status_text().contains(QStringLiteral("no input stream")));
}

TEST_CASE("a kind change that a LINK refuses is reported and the combo box is put back",
          "[node]") {
    // The trap: `SetModuleKind` refuses a kind that would leave a link endpoint pointing at a
    // module that can no longer be a port, `submit` announces nothing when it refuses, and the
    // combo box is therefore still showing a kind the document does not hold.
    Fixture f;
    const model::Model before = f.model();
    click_point(f.diagram()->viewport(), f.pixel_of("tx"));
    REQUIRE(f.node()->kind_box()->currentText() == QStringLiteral("transmitter"));
    // A queue, deliberately: it CAN sink the stream that arrives at `tx`, and it may hold a
    // process model, so the only thing left standing in the way is the link - which is the
    // refusal this case is about. A processor would be refused one step earlier, for having no
    // process model, and would never reach the link check.
    choose(f.node()->kind_box(), QStringLiteral("queue"));

    CHECK(f.model() == before);
    CHECK_FALSE(f.document().can_undo());
    // The widget shows what the document holds, not what the user asked for.
    CHECK(f.node()->kind_box()->currentText() == QStringLiteral("transmitter"));
    // And the reason names the link and the node it is at, because the link is in another
    // editor and "KindInvalid" is not something a user can act on.
    const QString said = f.node()->status_text();
    CHECK(said.contains(QStringLiteral("l1")));
    CHECK(said.contains(QStringLiteral("n1")));
    CHECK(said.contains(QStringLiteral("transmitter or a receiver")));
}

TEST_CASE("a kind change that a wired STREAM refuses names the stream", "[node]") {
    Fixture f;
    click_point(f.diagram()->viewport(), f.pixel_of("queue"));
    // Streams both leave and arrive at the queue, and a transmitter has no output stream.
    choose(f.node()->kind_box(), QStringLiteral("transmitter"));
    CHECK(module_in(f.model(), "station", "queue")->kind == model::ModuleKind::Queue);
    CHECK(f.node()->kind_box()->currentText() == QStringLiteral("queue"));
    CHECK(f.node()->status_text().contains(QStringLiteral("queue_mac")));
    CHECK(f.node()->status_text().contains(QStringLiteral("no output stream")));
}

TEST_CASE("a kind change that the module's own process model refuses says which", "[node]") {
    Fixture f;
    click_point(f.diagram()->viewport(), f.pixel_of("gen"));
    choose(f.node()->kind_box(), QStringLiteral("sink"));
    CHECK(module_in(f.model(), "station", "gen")->kind == model::ModuleKind::Generator);
    CHECK(f.node()->status_text().contains(QStringLiteral("ip_rte")));
    CHECK(f.node()->kind_box()->currentText() == QStringLiteral("generator"));
}

TEST_CASE("a process model is chosen from what the document holds, never typed", "[node]") {
    Fixture f;
    click_point(f.diagram()->viewport(), f.pixel_of("queue"));
    // The combo offers exactly the document's process models, plus "(none)".
    REQUIRE(f.node()->process_box()->count() == 3);
    CHECK(f.node()->process_box()->itemText(0) == QStringLiteral("(none)"));
    choose(f.node()->process_box(), QStringLiteral("eth_mac"));
    CHECK(module_in(f.model(), "station", "queue")->process_model == "eth_mac");
    // And it can be cleared again, because a queue's is optional.
    choose(f.node()->process_box(), QStringLiteral("(none)"));
    CHECK(module_in(f.model(), "station", "queue")->process_model.empty());
}

TEST_CASE("clearing a processor's process model is refused and the combo box is put back",
          "[node]") {
    Fixture f;
    click_point(f.diagram()->viewport(), f.pixel_of("mac"));
    const model::Model before = f.model();
    choose(f.node()->process_box(), QStringLiteral("(none)"));
    CHECK(f.model() == before);
    CHECK(f.node()->process_box()->currentText() == QStringLiteral("eth_mac"));
    CHECK(f.node()->status_text().contains(QStringLiteral("processor must run a process model")));
}

TEST_CASE("a module a kind cannot hold a process model for is offered no combo", "[node]") {
    Fixture f;
    click_point(f.diagram()->viewport(), f.pixel_of("tx"));
    // A transmitter may not have one; the command refuses it, so the widget does not offer it.
    CHECK_FALSE(f.node()->process_box()->isEnabled());
    click_point(f.diagram()->viewport(), f.pixel_of("queue"));
    CHECK(f.node()->process_box()->isEnabled());
}

TEST_CASE("deleting a module says what it cost, and the undo puts all of it back", "[node]") {
    Fixture f;
    const model::Model before = f.model();
    click_point(f.diagram()->viewport(), f.pixel_of("tx"));
    f.node()->action_delete_module()->trigger();
    pump();
    CHECK(module_in(f.model(), "station", "tx") == nullptr);
    // The stream that ended on it went too, and the link's port reference was cleared.
    CHECK(connection_in(f.model(), "station", "mac_tx") == nullptr);
    CHECK(f.model().links.front().a_module.empty());
    const QString said = f.node()->status_text();
    CHECK(said.contains(QStringLiteral("1 connection")));
    CHECK(said.contains(QStringLiteral("1 link port")));
    // The pick is gone with the module: a name that is not there cannot stay selected.
    CHECK(f.diagram()->pick().empty());
    undo(f);
    CHECK(f.model() == before);
}

TEST_CASE("a rename moves the name, and everything holding it is looked up again", "[node]") {
    Fixture f;
    f.node()->set_name_prompt([](const QString&) { return QStringLiteral("phy_tx"); });
    double_click(f.diagram()->viewport(), f.pixel_of("tx"));
    pump();
    CHECK(module_in(f.model(), "station", "phy_tx") != nullptr);
    CHECK(module_in(f.model(), "station", "tx") == nullptr);
    // It followed into the connection and into the link's port, and the editor says so.
    CHECK(connection_in(f.model(), "station", "mac_tx")->dst_module == "phy_tx");
    CHECK(f.model().links.front().a_module == "phy_tx");
    CHECK(f.node()->status_text().contains(QStringLiteral("link port")));
    // The selection survived the move rather than being dropped.
    CHECK(f.diagram()->pick().name == "phy_tx");
    CHECK(f.node()->selection().object == "phy_tx");
}

TEST_CASE("a rename the user cancels is not an edit at all", "[node]") {
    Fixture f;
    const model::Model before = f.model();
    f.node()->set_name_prompt([](const QString&) { return std::nullopt; });
    double_click(f.diagram()->viewport(), f.pixel_of("tx"));
    pump();
    CHECK(f.model() == before);
    CHECK_FALSE(f.document().can_undo());
}

TEST_CASE("a rename to a name already taken is refused in words", "[node]") {
    Fixture f;
    const model::Model before = f.model();
    f.node()->set_name_prompt([](const QString&) { return QStringLiteral("mac"); });
    double_click(f.diagram()->viewport(), f.pixel_of("tx"));
    pump();
    CHECK(f.model() == before);
    CHECK(f.node()->status_text().contains(QStringLiteral("already has a module called 'mac'")));
}

TEST_CASE("a shift-drag from one module to another is one connection and one undo entry",
          "[node]") {
    Fixture f;
    const model::Model before = f.model();
    f.node()->src_index_box()->setValue(3);
    f.node()->dst_index_box()->setValue(4);
    connect_drag(f.diagram()->viewport(), f.pixel_of("rx"), f.pixel_of("queue"), 12);
    pump();
    const model::Connection* made = connection_in(f.model(), "station", "conn_1");
    REQUIRE(made != nullptr);
    CHECK(made->kind == model::ConnKind::Stream);
    CHECK(made->src_module == "rx");
    CHECK(made->dst_module == "queue");
    CHECK(made->src_index == 3);
    CHECK(made->dst_index == 4);
    // Twelve mouse-move events, ONE undo entry.
    undo(f);
    CHECK(f.model() == before);
    CHECK_FALSE(f.document().can_undo());
}

TEST_CASE("a connect drag that lands on nothing changes nothing and leaves no undo entry",
          "[node]") {
    Fixture f;
    const model::Model before = f.model();
    connect_drag(f.diagram()->viewport(), f.pixel_of("rx"), QPoint(3, 3), 6);
    pump();
    CHECK(f.model() == before);
    CHECK_FALSE(f.document().can_undo());
    CHECK(f.node()->status_text().contains(QStringLiteral("Drop a connection on a module")));
}

TEST_CASE("a connect drag that ends where it started is a selection and not a self-connection",
          "[node]") {
    Fixture f;
    const model::Model before = f.model();
    const QPoint at = f.pixel_of("mac");
    connect_drag(f.diagram()->viewport(), at, at + QPoint(4, 4), 4);
    pump();
    CHECK(f.model() == before);
    CHECK_FALSE(f.document().can_undo());
    CHECK(f.diagram()->pick().name == "mac");
}

TEST_CASE("a second stream out of one output index is refused in words", "[node]") {
    Fixture f;
    const model::Model before = f.model();
    f.node()->src_index_box()->setValue(0);  // `mac_tx` already leaves mac at output 0
    f.node()->dst_index_box()->setValue(9);
    connect_drag(f.diagram()->viewport(), f.pixel_of("mac"), f.pixel_of("queue"), 6);
    pump();
    CHECK(f.model() == before);
    const QString said = f.node()->status_text();
    CHECK(said.contains(QStringLiteral("already connected")));
    CHECK(said.contains(QStringLiteral("one input stream")));
}

TEST_CASE("a stream out of a transmitter is refused in words", "[node]") {
    Fixture f;
    const model::Model before = f.model();
    f.node()->src_index_box()->setValue(5);
    connect_drag(f.diagram()->viewport(), f.pixel_of("tx"), f.pixel_of("queue"), 6);
    pump();
    CHECK(f.model() == before);
    CHECK(f.node()->status_text().contains(QStringLiteral("no output stream")));
}

TEST_CASE("a statistic wire needs both statistic names and carries no index", "[node]") {
    Fixture f;
    const model::Model before = f.model();
    choose(f.node()->conn_kind_box(), QStringLiteral("statistic wire"));
    // The index fields are switched off, because a statwire has no index at all.
    CHECK_FALSE(f.node()->src_index_box()->isEnabled());
    CHECK(f.node()->src_stat_field()->isEnabled());
    connect_drag(f.diagram()->viewport(), f.pixel_of("mac"), f.pixel_of("drain"), 6);
    pump();
    CHECK(f.model() == before);
    CHECK(f.node()->status_text().contains(QStringLiteral("both statistic names")));

    type_into(f.node()->src_stat_field(), QStringLiteral("bits sent"));
    type_into(f.node()->dst_stat_field(), QStringLiteral("load"));
    connect_drag(f.diagram()->viewport(), f.pixel_of("mac"), f.pixel_of("drain"), 6);
    pump();
    const model::Connection* made = connection_in(f.model(), "station", "conn_1");
    REQUIRE(made != nullptr);
    CHECK(made->kind == model::ConnKind::StatWire);
    CHECK(made->src_stat == "bits sent");
    CHECK(made->dst_stat == "load");
    CHECK(made->src_index == 0);
    // Drawn as a statistic wire and labelled with the names rather than with indices.
    for (const ui::WireRoute& w : f.diagram()->layout().wires) {
        if (w.name == "conn_1") {
            CHECK(w.kind == model::ConnKind::StatWire);
            CHECK(w.label == "bits sent \xe2\x86\x92 load");
        }
    }
}

TEST_CASE("the Connect button connects the two modules the form names", "[node]") {
    Fixture f;
    choose(f.node()->conn_src_box(), QStringLiteral("queue"));
    choose(f.node()->conn_dst_box(), QStringLiteral("queue"));
    f.node()->src_index_box()->setValue(7);
    f.node()->dst_index_box()->setValue(7);
    f.node()->action_connect()->trigger();
    pump();
    // A module may stream into itself: the engine allows it, and the form is how it is made,
    // because a drag that starts and ends in one box is a wobbled click far more often.
    const model::Connection* made = connection_in(f.model(), "station", "conn_1");
    REQUIRE(made != nullptr);
    CHECK(made->src_module == "queue");
    CHECK(made->dst_module == "queue");
    for (const ui::WireRoute& w : f.diagram()->layout().wires) {
        if (w.name == "conn_1") CHECK(w.shape == ui::WireShape::Loop);
    }
}

TEST_CASE("a connection is picked from the diagram or from the table, and disconnected",
          "[node]") {
    Fixture f;
    const model::Model before = f.model();
    REQUIRE(f.node()->connection_table()->rowCount() == 6);
    // Click the wire where the layout says it runs.
    std::optional<ui::Point> via;
    for (const ui::WireRoute& w : f.diagram()->layout().wires) {
        if (w.name == "queue_mac") via = w.via;
    }
    REQUIRE(via.has_value());
    click_point(f.diagram()->viewport(), f.diagram()->to_pixel(*via).toPoint());
    REQUIRE(f.diagram()->pick().kind == netlab::ui::node::PickKind::Wire);
    CHECK(f.diagram()->pick().name == "queue_mac");
    // The table row followed the diagram.
    CHECK(f.node()->connection_table()->currentRow() >= 0);
    CHECK(f.node()
              ->connection_table()
              ->item(f.node()->connection_table()->currentRow(), 0)
              ->text() == QStringLiteral("queue_mac"));
    f.node()->action_disconnect()->trigger();
    pump();
    CHECK(connection_in(f.model(), "station", "queue_mac") == nullptr);
    undo(f);
    CHECK(f.model() == before);
}

TEST_CASE("the connection table says different things about the two wire kinds", "[node]") {
    Fixture f;
    QTableWidget* t = f.node()->connection_table();
    int stream_row = -1;
    int stat_row = -1;
    for (int row = 0; row < t->rowCount(); ++row) {
        if (t->item(row, 0)->text() == QStringLiteral("mac_tx")) stream_row = row;
        if (t->item(row, 0)->text() == QStringLiteral("queue_load")) stat_row = row;
    }
    REQUIRE(stream_row >= 0);
    REQUIRE(stat_row >= 0);
    CHECK(t->item(stream_row, 1)->text() == QStringLiteral("packet stream"));
    CHECK(t->item(stat_row, 1)->text() == QStringLiteral("statistic wire"));
    // The stream's detail is its two indices; the wire's is its two statistic names.
    CHECK(t->item(stream_row, 4)->text() == QStringLiteral("0 → 0"));
    CHECK(t->item(stat_row, 4)->text() == QStringLiteral("queue size → offered load"));
}

TEST_CASE("a module attribute is edited in place, and bad text is not an edit", "[node]") {
    Fixture f;
    click_point(f.diagram()->viewport(), f.pixel_of("queue"));
    QTableWidget* t = f.node()->attribute_table();
    REQUIRE(t->rowCount() == 4);
    int row = -1;
    for (int i = 0; i < t->rowCount(); ++i) {
        if (t->item(i, 0)->text() == QStringLiteral("capacity")) row = i;
    }
    REQUIRE(row >= 0);
    CHECK(t->item(row, 1)->text() == QStringLiteral("integer"));
    t->item(row, 2)->setText(QStringLiteral("250"));
    pump();
    const model::Module* queue = module_in(f.model(), "station", "queue");
    REQUIRE(queue != nullptr);
    for (const model::NamedValue& nv : queue->attrs) {
        if (nv.name == "capacity") CHECK(nv.value.i == 250);
    }

    // Text that is not an integer: no command, and the widget goes back to what the document
    // holds. The frame's attribute sheet's rule, kept here because a module has no schema.
    const model::Model before = f.model();
    t->item(row, 2)->setText(QStringLiteral("two hundred"));
    pump();
    CHECK(f.model() == before);
    CHECK(t->item(row, 2)->text() == QStringLiteral("250"));
    CHECK(f.node()->status_text().contains(QStringLiteral("is not a integer")));

    // Text that parses to the value already there submits nothing at all.
    t->item(row, 2)->setText(QStringLiteral("0250"));
    pump();
    CHECK(f.model() == before);
    CHECK(t->item(row, 2)->text() == QStringLiteral("250"));
}

TEST_CASE("a NaN typed into a number attribute is not an edit", "[node]") {
    Fixture f;
    click_point(f.diagram()->viewport(), f.pixel_of("queue"));
    QTableWidget* t = f.node()->attribute_table();
    int row = -1;
    for (int i = 0; i < t->rowCount(); ++i) {
        if (t->item(i, 0)->text() == QStringLiteral("service rate")) row = i;
    }
    REQUIRE(row >= 0);
    const model::Model before = f.model();
    t->item(row, 2)->setText(QStringLiteral("nan"));
    pump();
    // `QString::toDouble` parses it; `model::check_value` requires a finite double, so a NaN
    // here would leave the document unsaveable (ui-frame.md 4).
    CHECK(f.model() == before);
    CHECK(f.document().validity().valid);
    t->item(row, 2)->setText(QStringLiteral("inf"));
    pump();
    CHECK(f.model() == before);
}

TEST_CASE("an attribute is added and cleared", "[node]") {
    Fixture f;
    click_point(f.diagram()->viewport(), f.pixel_of("tx"));
    CHECK(f.node()->attribute_table()->rowCount() == 0);
    type_into(f.node()->attr_name_field(), QStringLiteral("data rate"));
    choose(f.node()->attr_type_box(), QStringLiteral("number"));
    type_into(f.node()->attr_value_field(), QStringLiteral("1e8"));
    f.node()->action_add_attr()->trigger();
    pump();
    REQUIRE(f.node()->attribute_table()->rowCount() == 1);
    const model::Module* tx = module_in(f.model(), "station", "tx");
    REQUIRE(tx->attrs.size() == 1);
    CHECK(tx->attrs.front().name == "data rate");
    CHECK(tx->attrs.front().value.d == 1e8);

    f.node()->attribute_table()->selectRow(0);
    pump();
    f.node()->action_clear_attr()->trigger();
    pump();
    CHECK(module_in(f.model(), "station", "tx")->attrs.empty());
    CHECK(f.node()->attribute_table()->rowCount() == 0);
    undo(f);
    CHECK(module_in(f.model(), "station", "tx")->attrs.size() == 1);
}

TEST_CASE("a compound attribute is shown and not offered", "[node]") {
    model::Model m = project();
    m.node_models.front().modules[3].attrs.push_back(model::NamedValue{
        "window", model::Value::compound({model::NamedValue{"size", model::Value::integer(8)}})});
    Fixture f(std::move(m));
    click_point(f.diagram()->viewport(), f.pixel_of("queue"));
    QTableWidget* t = f.node()->attribute_table();
    int row = -1;
    for (int i = 0; i < t->rowCount(); ++i) {
        if (t->item(i, 0)->text() == QStringLiteral("window")) row = i;
    }
    REQUIRE(row >= 0);
    CHECK(t->item(row, 1)->text() == QStringLiteral("compound"));
    CHECK(t->item(row, 2)->text() == QStringLiteral("<1 fields>"));
    CHECK_FALSE((t->item(row, 2)->flags() & Qt::ItemIsEditable) != 0);
}

TEST_CASE("one edit is announced once and answered with no edit of our own", "[node]") {
    Fixture f;
    // The rule that keeps `document_changed` from recursing: this editor submits nothing from
    // its own handler. One user action is exactly one undo entry, whoever is listening.
    type_into(f.node()->new_name_field(), QStringLiteral("extra"));
    choose(f.node()->new_kind_box(), QStringLiteral("other"));
    f.node()->action_add_module()->trigger();
    pump();
    CHECK(f.document().can_undo());
    undo(f);
    CHECK_FALSE(f.document().can_undo());
    CHECK(f.document().can_redo());  // the redo of that same single entry
}

TEST_CASE("File > New drops everything the editor was holding", "[node]") {
    Fixture f;
    click_point(f.diagram()->viewport(), f.pixel_of("mac"));
    REQUIRE_FALSE(f.diagram()->pick().empty());
    auto* new_action = f.window().findChild<QAction*>(QStringLiteral("file.new"));
    REQUIRE(new_action != nullptr);
    new_action->trigger();
    pump();
    // An empty document has no node models at all: the diagram shows nothing and the editor
    // holds no name from the document that is gone.
    CHECK(f.model().node_models.empty());
    CHECK(f.node()->node_model().empty());
    CHECK(f.diagram()->pick().empty());
    CHECK(f.node()->selection().empty());
    CHECK(f.node()->attribute_table()->rowCount() == 0);
    CHECK(f.node()->connection_table()->rowCount() == 0);
    // And it still works: the actions that need an object are off rather than crashing.
    CHECK_FALSE(f.node()->action_delete_module()->isEnabled());
    CHECK_FALSE(f.node()->action_add_module()->isEnabled());
}

TEST_CASE("zoom keeps the diagram's geometry consistent", "[node]") {
    Fixture f;
    const QPoint before = f.pixel_of("mac");
    f.node()->action_zoom_in()->trigger();
    pump();
    CHECK(f.diagram()->scale() > 1.0);
    const QPoint after = f.pixel_of("mac");
    CHECK(before != after);
    // A click still lands on the module it looks like it lands on, at any zoom.
    click_point(f.diagram()->viewport(), after);
    CHECK(f.diagram()->pick().name == "mac");
    f.node()->action_zoom_fit()->trigger();
    pump();
    click_point(f.diagram()->viewport(), f.pixel_of("rx"));
    CHECK(f.diagram()->pick().name == "rx");
}

// --- moving a module -------------------------------------------------------------------
//
// A module has a position of its own since 2026-12-17 (`sim/docs/model-authoring.md` 4a), so a
// plain drag of a box moves it, and the move is a command with one undo entry per drag.

TEST_CASE("a plain drag moves a module, and a whole drag is one undo entry", "[node]") {
    Fixture f;
    const model::Model before = f.model();
    const QPoint from = f.pixel_of("queue");
    drag(f.diagram()->viewport(), from, from + QPoint(90, 60), 12);
    pump();
    const model::Module* q = module_in(f.model(), "station", "queue");
    REQUIRE(q != nullptr);
    CHECK(q->has_position);
    // Where it was dragged to, in layout units, which at zoom 1 are the pixels it travelled.
    const std::optional<QPoint> now = f.diagram()->pixel_of_module("queue");
    REQUIRE(now.has_value());
    CHECK(std::abs(now->x() - (from.x() + 90)) <= 2);
    CHECK(std::abs(now->y() - (from.y() + 60)) <= 2);
    // Twelve mouse-move events, ONE undo entry, back to not being placed at all.
    undo(f);
    CHECK(f.model() == before);
    CHECK_FALSE(f.document().can_undo());
    CHECK_FALSE(module_in(f.model(), "station", "queue")->has_position);
}

TEST_CASE("two drags of one module are two undo entries", "[node]") {
    Fixture f;
    const QPoint from = f.pixel_of("queue");
    drag(f.diagram()->viewport(), from, from + QPoint(40, 0), 6);
    pump();
    const QPoint second = f.pixel_of("queue");
    drag(f.diagram()->viewport(), second, second + QPoint(0, 40), 6);
    pump();
    // Two deliberate drags a user made are two edits. `run_coalescing` collapses what is inside
    // ONE gesture and nothing across two, because only the view knows where a gesture began.
    undo(f);
    CHECK(f.document().can_undo());
    undo(f);
    CHECK_FALSE(f.document().can_undo());
}

TEST_CASE("the band guides are drawn only while the diagram is the computed arrangement",
          "[node]") {
    Fixture f;
    // Nothing placed: the layout says so, and the view's guides describe what is on screen.
    CHECK(f.diagram()->layout().placed == 0);
    const QPoint from = f.pixel_of("queue");
    drag(f.diagram()->viewport(), from, from + QPoint(40, 40), 6);
    pump();
    CHECK(f.diagram()->layout().placed == 1);
    CHECK(f.diagram()->layout().unplaced == f.diagram()->layout().modules.size() - 1);
    paint_once(f.diagram()->viewport());  // and it still paints, with no guides
}

TEST_CASE("Arrange automatically replaces the positions and says what it did", "[node]") {
    Fixture f;
    const QPoint from = f.pixel_of("queue");
    drag(f.diagram()->viewport(), from, from + QPoint(300, 200), 8);
    pump();
    REQUIRE(f.diagram()->layout().placed == 1);

    f.node()->action_arrange()->trigger();
    pump();
    const std::size_t count = f.diagram()->layout().modules.size();
    CHECK(f.diagram()->layout().placed == count);
    CHECK(f.node()->status_text().contains(QStringLiteral("Arranged")));
    // It says what takes it back, and the undo really does.
    CHECK(f.node()->status_text().contains(QStringLiteral("Undo")));
    undo(f);
    pump();
    CHECK(f.diagram()->layout().placed == 1);
    const model::Module* q = module_in(f.model(), "station", "queue");
    REQUIRE(q != nullptr);
    CHECK(q->has_position);

    // Asked again when there is nothing to do, it says so rather than leaving an undo entry.
    f.node()->action_arrange()->trigger();
    pump();
    f.node()->action_arrange()->trigger();
    pump();
    CHECK(f.node()->status_text().contains(QStringLiteral("already")));
}
