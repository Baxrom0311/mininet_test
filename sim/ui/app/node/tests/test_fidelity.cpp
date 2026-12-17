// Does what the user SEES match what the document HOLDS, and does what the editor SUBMITS mean
// what the user actually DID?
//
// Every case here is one of those two questions asked of a place where the answer was no. They
// are separated from `test_robustness.cpp` because they are not about surviving a bad document:
// each one is a widget that was showing a value the document does not have, or a button that
// submitted an edit nobody asked for.
#include <QAction>
#include <QComboBox>
#include <QLabel>
#include <QSpinBox>
#include <QLineEdit>
#include <QTableWidget>
#include <catch2/catch_test_macros.hpp>
#include <string>
#include <functional>
#include <vector>

#include "netlab/model/io.hpp"
#include "node_fixture.hpp"
#include "qt_events.hpp"

using namespace netlab;
using namespace netlab::ui::node;
using namespace netlab::ui::node::test;

namespace {

// The row of the attribute table that holds `name`, or -1.
int attr_row(QTableWidget* t, const QString& name) {
    for (int r = 0; r < t->rowCount(); ++r) {
        if (t->item(r, 0) != nullptr && t->item(r, 0)->text() == name) return r;
    }
    return -1;
}

// The two captions, read off the real widgets by the object names they are built with, so a
// test reads what is on screen rather than a second copy of the same string.
QString caption_of(QWidget* editor, const char* object_name) {
    auto* label = editor->findChild<QLabel*>(QString::fromLatin1(object_name));
    REQUIRE(label != nullptr);
    return label->text();
}

}  // namespace

// --- the packet editor's "carries format" combo ---------------------------------------------

TEST_CASE("a field carrying a format that is not there does not show another format's name",
          "[fidelity]") {
    // The document names a format that is not in it, which `model::validate` refuses and a file
    // can carry. The stack says "no such format" - and the FORM beside it must not quietly
    // name a format the field does not carry, because `Apply to field` submits what the form
    // says.
    model::Model m = project();
    model::PacketFormat pf;
    pf.name = "orphan";
    pf.fields = {packet_field("inner", "gone")};
    m.packet_formats.push_back(pf);
    Fixture f(std::move(m));
    auto* box = f.packet()->format_box();
    box->setCurrentIndex(box->findText(QStringLiteral("orphan")));
    pump();
    f.stack()->select("inner");
    pump();

    REQUIRE(f.packet()->ref_box() != nullptr);
    CHECK(f.packet()->ref_box()->currentText() != QStringLiteral("eth_frame"));
    CHECK(f.packet()->ref_box()->currentText() != QStringLiteral("ip_datagram"));
}

TEST_CASE("Apply on a field whose carried format is missing does not retype it silently",
          "[fidelity]") {
    model::Model m = project();
    model::PacketFormat pf;
    pf.name = "orphan";
    pf.fields = {packet_field("inner", "gone")};
    m.packet_formats.push_back(pf);
    Fixture f(std::move(m));
    auto* box = f.packet()->format_box();
    box->setCurrentIndex(box->findText(QStringLiteral("orphan")));
    pump();
    f.stack()->select("inner");
    pump();

    const model::Model before = f.model();
    f.packet()->action_apply()->trigger();
    pump();
    // The user pressed Apply having changed nothing. Whatever the form was showing, the field
    // must not have been pointed at a different format.
    const model::PacketFormat* after = format_of(f.model(), "orphan");
    REQUIRE(after != nullptr);
    REQUIRE(after->fields.size() == 1);
    CHECK(after->fields[0].format_ref == std::string("gone"));
    CHECK(f.model() == before);
}

// --- the node editor's process-model combo --------------------------------------------------

TEST_CASE("a module running a process model the document has lost does not read as (none)",
          "[fidelity]") {
    model::Model m = project();
    // The process model is gone; the module still names it. `SetProcessModel` cannot create
    // this - it refuses an unknown name - so it comes from a file, which is exactly where a
    // document that another tool wrote comes from.
    m.node_models[0].modules[2].process_model = "gone_proc";
    Fixture f(std::move(m));
    click_point(f.diagram()->viewport(), f.pixel_of("mac"));
    pump();
    REQUIRE(f.node()->process_box() != nullptr);
    QComboBox* pb = f.node()->process_box();
    REQUIRE(pb != nullptr);
    CHECK(pb->currentText() != QStringLiteral("(none)"));
}

// --- an enum module attribute ---------------------------------------------------------------

TEST_CASE("an enum module attribute cannot be typed into a value the file cannot carry",
          "[fidelity]") {
    // `model::check_value` requires an Enum's symbol to be a NAME: not empty, no control
    // character, at most 256 bytes. A module's attributes have no schema, so this editor's own
    // list is the only thing between the keyboard and the document - and a document holding an
    // empty enum symbol cannot be SAVED, which is the same defect the frame's `nan` rule exists
    // to prevent.
    model::Model m = project();
    m.node_models[0].modules[3].attrs.push_back(
        model::NamedValue{"mode", model::Value::enumerated("fifo")});
    REQUIRE(model::validate(m).has_value());  // the document starts valid
    Fixture f(std::move(m));
    click_point(f.diagram()->viewport(), f.pixel_of("queue"));
    pump();
    QTableWidget* t = f.node()->attribute_table();
    const int row = attr_row(t, QStringLiteral("mode"));
    REQUIRE(row >= 0);

    SECTION("empty") {
        t->item(row, 2)->setText(QString());
        pump();
        CHECK(model::validate(f.model()).has_value());
    }
    SECTION("a control character") {
        t->item(row, 2)->setText(QStringLiteral("fi\x01fo"));
        pump();
        CHECK(model::validate(f.model()).has_value());
    }
    SECTION("longer than the format can carry") {
        t->item(row, 2)->setText(QString(300, QLatin1Char('x')));
        pump();
        CHECK(model::validate(f.model()).has_value());
    }
}

// --- two objects of one name, where a command can only address the first --------------------

TEST_CASE("a field whose name is not unique says that only the first can be edited",
          "[fidelity]") {
    // `DeleteField`, `SetFieldType` and `SetFieldWidth` all search BY NAME, so with two fields
    // of one name they address the first of them - which is also the row the stack selects when
    // the second is clicked. The gesture and the edit therefore agree with each other; what the
    // user was pointing at is the thing neither of them is. Saying so is the whole fix available
    // without a position-addressed command in `sim/ui/core`.
    model::Model m = project();
    model::PacketFormat pf;
    pf.name = "twins";
    pf.fields = {int_field("a", 8), int_field("dup", 16), int_field("dup", 32), int_field("z", 8)};
    m.packet_formats.push_back(pf);
    Fixture f(std::move(m));
    auto* box = f.packet()->format_box();
    box->setCurrentIndex(box->findText(QStringLiteral("twins")));
    pump();
    REQUIRE(f.stack()->layout().fields.size() == 4);

    // Click the third row: the second `dup`.
    click_at(f.stack()->viewport(), QPoint(40, 2 * FieldStack::kRowHeight + 15));
    pump();
    // The stack selects the first namesake, which is what the by-name commands will edit - and
    // the caption says both which one that is and that there is more than one.
    REQUIRE(f.stack()->selected_position().has_value());
    CHECK(*f.stack()->selected_position() == 1u);
    const QString caption = caption_of(f.packet(), "packet.field_name");
    CHECK(caption.contains(QStringLiteral("field 2 of 4")));
    CHECK(caption.contains(QStringLiteral("'dup'")));
    CHECK(caption.contains(QStringLiteral("only the first")));

    // And what it then does is what the caption said: the first `dup`, the 16-bit one, moves.
    f.packet()->action_move_up()->trigger();
    pump();
    const model::PacketFormat* after = format_of(f.model(), "twins");
    REQUIRE(after != nullptr);
    REQUIRE(after->fields.size() == 4);
    CHECK(after->fields[0].bits == 16u);
    CHECK(after->fields[2].bits == 32u);
}

TEST_CASE("disconnecting a connection whose name is not unique says which one went",
          "[fidelity]") {
    model::Model m = project();
    // A second connection called `mac_tx`: a shape `model::validate` refuses and the file
    // format can carry, so `ui::Document` can be holding it.
    m.node_models[0].connections.push_back(stream("mac_tx", "queue", 7, "tx", 3));
    Fixture f(std::move(m));
    QTableWidget* t = f.node()->connection_table();
    REQUIRE(t->rowCount() == 7);

    t->selectRow(6);  // the duplicate
    pump();
    // The table follows the diagram's pick, which is a NAME, so the highlight moves to the row
    // the editor can actually address. That is the honest state: it is about to edit that one.
    CHECK(t->currentRow() == 0);

    f.node()->action_disconnect()->trigger();
    pump();
    const model::NodeModel* nm = node_model_of(f.model(), "station");
    REQUIRE(nm != nullptr);
    CHECK(nm->connections.size() == 6);
    // The status does not merely say "Disconnected mac_tx", which would be true of either.
    const QString said = f.node()->status_text();
    CHECK(said.contains(QStringLiteral("'mac_tx'")));
    CHECK(said.contains(QStringLiteral("FIRST")));
}

// --- one gesture, one undo entry, and the document EXACTLY back -----------------------------

TEST_CASE("every gesture either editor offers is one undo entry that puts the model back exactly",
          "[fidelity]") {
    // The existing round-trip test drives one gesture a hundred times. This drives every
    // gesture once and compares the WHOLE model - which is the part that matters for the ones
    // that move a list: `model::Model::operator==` compares `modules`, `connections` and
    // `fields` in the order they stand in, so a revert that puts a field back at the wrong
    // index fails here and nowhere else. The gestures are driven through the editors' own
    // actions and widgets, so each one also proves it is ONE entry and not several.
    Fixture f;
    auto* undo_action = f.window().findChild<QAction*>(QStringLiteral("edit.undo"));
    REQUIRE(undo_action != nullptr);

    struct Gesture {
        const char* what;
        std::function<void()> go;
    };

    NodeEditor* ne = f.node();
    PacketFormatEditor* pe = f.packet();
    FieldStack* stack = f.stack();
    NodeDiagram* diagram = f.diagram();

    const std::vector<Gesture> gestures = {
        {"add a module",
         [&] {
             ne->new_name_field()->setText(QStringLiteral("extra"));
             ne->new_kind_box()->setCurrentIndex(
                 ne->new_kind_box()->findText(QStringLiteral("other")));
             ne->action_add_module()->trigger();
         }},
        {"delete a module that carries connections and a link port",
         [&] {
             click_point(diagram->viewport(), f.pixel_of("tx"));
             ne->action_delete_module()->trigger();
         }},
        {"delete a module in the middle of the list",
         [&] {
             click_point(diagram->viewport(), f.pixel_of("queue"));
             ne->action_delete_module()->trigger();
         }},
        {"rename a module the connections and a link name",
         [&] {
             click_point(diagram->viewport(), f.pixel_of("tx"));
             ne->set_name_prompt([](const QString&) { return QStringLiteral("radio"); });
             ne->action_rename_module()->trigger();
         }},
        {"change a module's kind",
         [&] {
             // `mac` streams in and out and runs a process model, so a queue is the one other
             // kind it may become: `SetModuleKind` refuses every kind that cannot do what the
             // module is already doing, and a refused edit is not an undo entry at all.
             click_point(diagram->viewport(), f.pixel_of("mac"));
             ne->kind_box()->setCurrentIndex(ne->kind_box()->findText(QStringLiteral("queue")));
         }},
        {"clear a module's process model",
         [&] {
             click_point(diagram->viewport(), f.pixel_of("gen"));
             ne->process_box()->setCurrentIndex(0);
         }},
        {"set a module attribute",
         [&] {
             click_point(diagram->viewport(), f.pixel_of("queue"));
             ne->attr_name_field()->setText(QStringLiteral("capacity"));
             ne->attr_type_box()->setCurrentIndex(
                 ne->attr_type_box()->findText(QStringLiteral("integer")));
             ne->attr_value_field()->setText(QStringLiteral("7"));
             ne->action_add_attr()->trigger();
         }},
        {"clear a module attribute from the middle of the list",
         [&] {
             click_point(diagram->viewport(), f.pixel_of("queue"));
             ne->attribute_table()->selectRow(1);
             ne->action_clear_attr()->trigger();
         }},
        {"connect two modules by shift-dragging",
         [&] {
             ne->src_index_box()->setValue(5);
             ne->dst_index_box()->setValue(4);
             connect_drag(diagram->viewport(), f.pixel_of("gen"), f.pixel_of("drain"), 10);
         }},
        {"move a module by dragging it",
         [&] {
             drag(diagram->viewport(), f.pixel_of("queue"),
                  f.pixel_of("queue") + QPoint(60, 40), 10);
         }},
        {"arrange the node model automatically",
         [&] { ne->action_arrange()->trigger(); }},
        {"disconnect a connection in the middle of the list",
         [&] {
             ne->connection_table()->selectRow(2);
             ne->action_disconnect()->trigger();
         }},
        {"add a field",
         [&] {
             pe->new_name_field()->setText(QStringLiteral("crc"));
             pe->new_type_box()->setCurrentIndex(
                 pe->new_type_box()->findText(QStringLiteral("integer")));
             pe->new_bits_field()->setText(QStringLiteral("32"));
             pe->action_add_field()->trigger();
         }},
        {"delete a field from the middle of the header",
         [&] {
             stack->select("src");
             pe->action_delete_field()->trigger();
         }},
        {"change a field's width",
         [&] {
             stack->select("type");
             pe->bits_field()->setText(QStringLiteral("24"));
             pe->action_apply()->trigger();
         }},
        {"change a field's type",
         [&] {
             stack->select("type");
             pe->type_box()->setCurrentIndex(pe->type_box()->findText(QStringLiteral("bytes")));
             pe->bits_field()->setText(QStringLiteral("24"));
             pe->action_apply()->trigger();
         }},
        {"move a field up one",
         [&] {
             stack->select("type");
             pe->action_move_up()->trigger();
         }},
        {"move a field down one",
         [&] {
             stack->select("src");
             pe->action_move_down()->trigger();
         }},
        {"drag the first field to the end of the header",
         [&] {
             stack->select("dst");
             drag(stack->viewport(), QPoint(40, 15),
                  QPoint(40, 3 * FieldStack::kRowHeight + 15), 12);
         }},
        {"drag the last field to the front of the header",
         [&] {
             stack->select("payload");
             drag(stack->viewport(), QPoint(40, 3 * FieldStack::kRowHeight + 15),
                  QPoint(40, 15), 12);
         }},
    };

    for (const Gesture& g : gestures) {
        // Each gesture starts from the untouched document, so one failing case cannot be the
        // reason the next one fails.
        Fixture fresh;
        ne = fresh.node();
        pe = fresh.packet();
        stack = fresh.stack();
        diagram = fresh.diagram();
        auto* undo = fresh.window().findChild<QAction*>(QStringLiteral("edit.undo"));
        REQUIRE(undo != nullptr);
        const model::Model before = fresh.model();
        REQUIRE_FALSE(fresh.document().can_undo());

        g.go();
        pump();
        INFO("gesture: " << g.what);
        // It really happened, and it is ONE entry.
        REQUIRE(fresh.document().can_undo());
        CHECK(fresh.model() != before);
        undo->trigger();
        pump();
        CHECK(fresh.model() == before);
        CHECK_FALSE(fresh.document().can_undo());  // one gesture, one entry, nothing left over
    }
}

TEST_CASE("a gesture that changes nothing leaves no undo entry", "[fidelity]") {
    Fixture f;
    const model::Model before = f.model();

    SECTION("a click on a module") {
        click_point(f.diagram()->viewport(), f.pixel_of("mac"));
        pump();
    }
    SECTION("a drag inside the slop, which is a click that wobbled") {
        const QPoint at = f.pixel_of("mac");
        drag(f.diagram()->viewport(), at, at + QPoint(3, 2), 6);
        pump();
    }
    SECTION("a connect drag that ends in the box it started in") {
        const QPoint at = f.pixel_of("mac");
        connect_drag(f.diagram()->viewport(), at, at + QPoint(3, 2), 6);
        pump();
    }
    SECTION("a connect drag that lands on nothing") {
        connect_drag(f.diagram()->viewport(), f.pixel_of("mac"), QPoint(2, 2), 6);
        pump();
    }
    SECTION("a module dragged away and back to where it started") {
        const QPoint at = f.pixel_of("mac");
        press(f.diagram()->viewport(), at);
        for (int i = 1; i <= 6; ++i) move_to(f.diagram()->viewport(), at + QPoint(i * 7, 0));
        for (int i = 6; i >= 0; --i) move_to(f.diagram()->viewport(), at + QPoint(i * 7, 0));
        release(f.diagram()->viewport(), at);
        pump();
        // One undo entry DOES exist here and it has to come back to exactly where it was, so
        // this section undoes it rather than claiming the model never changed.
        REQUIRE(f.document().can_undo());
        f.host().undo();
        pump();
    }
    SECTION("a field dragged back to where it started") {
        f.stack()->select("src");
        drag(f.stack()->viewport(), QPoint(40, FieldStack::kRowHeight + 15),
             QPoint(40, FieldStack::kRowHeight + 15), 10);
        pump();
    }
    SECTION("a field dragged down and back again") {
        f.stack()->select("src");
        const QPoint from(40, FieldStack::kRowHeight + 15);
        press(f.stack()->viewport(), from);
        for (int i = 0; i < 6; ++i) {
            move_to(f.stack()->viewport(), QPoint(40, FieldStack::kRowHeight + 15 + i * 6));
        }
        for (int i = 6; i >= 0; --i) {
            move_to(f.stack()->viewport(), QPoint(40, FieldStack::kRowHeight + 15 + i * 6));
        }
        release(f.stack()->viewport(), from);
        pump();
    }
    SECTION("Apply with nothing changed") {
        f.stack()->select("type");
        pump();
        f.packet()->action_apply()->trigger();
        pump();
    }
    SECTION("the same kind chosen again") {
        click_point(f.diagram()->viewport(), f.pixel_of("drain"));
        pump();
        f.node()->kind_box()->setCurrentIndex(
            f.node()->kind_box()->findText(QStringLiteral("sink")));
        pump();
    }

    CHECK(f.model() == before);
    CHECK_FALSE(f.document().can_undo());
}
