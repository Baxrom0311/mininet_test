// The packet format editor: the field stack, the ruler, and the three things the ruler has to
// say. Driven by real events, like everything else in this directory.
#include <QAction>
#include <QComboBox>
#include <QLineEdit>
#include <catch2/catch_test_macros.hpp>
#include <string>
#include <vector>

#include "node_fixture.hpp"
#include "qt_events.hpp"

using namespace netlab;
using namespace netlab::ui::node::test;

namespace {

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

// The centre of the row a field is drawn on, in the stack's viewport coordinates. The ROW is
// the target, not the coloured box: a 1-bit field is twelve pixels wide.
QPoint row_centre(Fixture& f, std::size_t position) {
    const QRect box = f.stack()->box_of(position);
    REQUIRE(box.isValid());
    return QPoint(4, box.center().y());
}

}  // namespace

TEST_CASE("the editor opens a format and draws a box per field", "[packet]") {
    Fixture f;
    CHECK(f.packet()->packet_format() == "eth_frame");
    CHECK(f.packet()->tab_title() == QStringLiteral("Packet"));
    const ui::FormatLayout& l = f.stack()->layout();
    REQUIRE(l.fields.size() == 4);
    CHECK(l.fields[0].name == "dst");
    CHECK(l.fields[0].bits == 48);
    CHECK(l.fields[3].bits == 368);
    CHECK(f.packet()->format_box()->count() == 3);
}

TEST_CASE("a field's box is as wide as the field is, which is the point of drawing it",
          "[packet]") {
    Fixture f;
    // 48 bits against 368: the payload box is the widest and the 16-bit type field is the
    // narrowest, and the ratios are the bit ratios rather than anything the view invented.
    const int dst = f.stack()->box_of(0).width();
    const int type = f.stack()->box_of(2).width();
    const int payload = f.stack()->box_of(3).width();
    CHECK(payload > dst);
    CHECK(dst > type);
    // Proportional: twice the bits, about twice the box. 48/368 and 16/368 of one width.
    CHECK(static_cast<double>(dst) / static_cast<double>(payload) > 0.11);
    CHECK(static_cast<double>(dst) / static_cast<double>(payload) < 0.15);
    // And nothing is narrower than a target a pointer can hit.
    for (std::size_t i = 0; i < f.stack()->layout().fields.size(); ++i) {
        CHECK(f.stack()->box_of(i).width() >= netlab::ui::node::FieldStack::kMinBoxWidth);
    }
}

TEST_CASE("a one-bit field beside a long one is still clickable", "[packet]") {
    model::Model m = project();
    m.packet_formats.front().fields.insert(m.packet_formats.front().fields.begin(),
                                           int_field("flag", 1));
    Fixture f(std::move(m));
    CHECK(f.stack()->box_of(0).width() == netlab::ui::node::FieldStack::kMinBoxWidth);
    click_point(f.stack()->viewport(), row_centre(f, 0));
    CHECK(f.stack()->selected() == "flag");
}

TEST_CASE("the ruler says all three things, always", "[packet]") {
    Fixture f;
    // A fixed header: the bits and, because it is a whole number of them, the bytes.
    CHECK(f.packet()->total_text().contains(QStringLiteral("480 bits")));
    CHECK(f.packet()->total_text().contains(QStringLiteral("60 bytes")));
    CHECK_FALSE(f.packet()->total_text().contains(QStringLiteral("VARIABLE")));
    CHECK_FALSE(f.packet()->total_text().contains(QStringLiteral("CONTAINS ITSELF")));

    // A variable-length one: the number is the FIXED part and the read-out says so.
    choose(f.packet()->format_box(), QStringLiteral("ip_datagram"));
    CHECK(f.packet()->total_text().contains(QStringLiteral("24 bits")));
    CHECK(f.packet()->total_text().contains(QStringLiteral("VARIABLE LENGTH")));
    CHECK(f.packet()->total_text().contains(QStringLiteral("fixed part only")));
    CHECK(f.stack()->layout().total.variable);

    // One that carries another format: its width is the carried format's width.
    choose(f.packet()->format_box(), QStringLiteral("tunnel"));
    CHECK(f.packet()->total_text().contains(QStringLiteral("488 bits")));
    CHECK(f.stack()->layout().fields[1].bits == 480);
}

TEST_CASE("a header that is not a whole number of bytes says so", "[packet]") {
    Fixture f;
    // The reason the ruler exists: a user who can see that their header is 37 bits will not
    // ship a header that is 37 bits.
    type_into(f.packet()->new_name_field(), QStringLiteral("odd"));
    choose(f.packet()->new_type_box(), QStringLiteral("integer"));
    type_into(f.packet()->new_bits_field(), QStringLiteral("5"));
    f.packet()->action_add_field()->trigger();
    pump();
    CHECK(f.packet()->total_text().contains(QStringLiteral("485 bits")));
    CHECK(f.packet()->total_text().contains(QStringLiteral("not a whole number of bytes")));
}

TEST_CASE("a format that contains itself is drawn and reported rather than hung on",
          "[packet]") {
    // The state the editor can be HOLDING: `SetFieldType` refuses to create it, but a file can
    // already be like this, and `ui::format_width` reports it instead of recursing for ever.
    model::Model m = project();
    model::PacketFormat a;
    a.name = "loop_a";
    a.fields = {int_field("tag", 8), packet_field("inner", "loop_b")};
    model::PacketFormat b;
    b.name = "loop_b";
    b.fields = {packet_field("back", "loop_a")};
    m.packet_formats.push_back(a);
    m.packet_formats.push_back(b);
    Fixture f(std::move(m));
    choose(f.packet()->format_box(), QStringLiteral("loop_a"));
    CHECK(f.stack()->layout().total.cyclic);
    CHECK(f.packet()->total_text().contains(QStringLiteral("CONTAINS ITSELF")));
    CHECK(f.packet()->total_text().contains(QStringLiteral("cannot be saved")));
    // The document is invalid, which the frame's status area says - and the editor keeps going.
    CHECK_FALSE(f.document().validity().valid);
    CHECK(f.stack()->layout().fields.size() == 2);
}

TEST_CASE("a field is added at the END of the header, and that is said", "[packet]") {
    Fixture f;
    const model::Model before = f.model();
    type_into(f.packet()->new_name_field(), QStringLiteral("vlan"));
    choose(f.packet()->new_type_box(), QStringLiteral("integer"));
    type_into(f.packet()->new_bits_field(), QStringLiteral("12"));
    f.packet()->action_add_field()->trigger();
    pump();
    const std::vector<std::string> names = field_names(f.model(), "eth_frame");
    REQUIRE(names.size() == 5);
    CHECK(names.back() == "vlan");
    CHECK(f.packet()->status_text().contains(QStringLiteral("end of the header")));
    CHECK(f.stack()->selected() == "vlan");
    undo(f);
    CHECK(f.model() == before);
    CHECK_FALSE(f.document().can_undo());
}

TEST_CASE("a width the type cannot have is refused in words, per type", "[packet]") {
    Fixture f;
    const model::Model before = f.model();
    type_into(f.packet()->new_name_field(), QStringLiteral("wide"));
    choose(f.packet()->new_type_box(), QStringLiteral("integer"));
    type_into(f.packet()->new_bits_field(), QStringLiteral("65"));
    f.packet()->action_add_field()->trigger();
    pump();
    CHECK(f.model() == before);
    CHECK(f.packet()->status_text().contains(QStringLiteral("1 to 64 bits")));

    choose(f.packet()->new_type_box(), QStringLiteral("float"));
    type_into(f.packet()->new_bits_field(), QStringLiteral("37"));
    f.packet()->action_add_field()->trigger();
    pump();
    CHECK(f.model() == before);
    CHECK(f.packet()->status_text().contains(QStringLiteral("32 or 64 bits")));

    choose(f.packet()->new_type_box(), QStringLiteral("bytes"));
    type_into(f.packet()->new_bits_field(), QStringLiteral("12"));
    f.packet()->action_add_field()->trigger();
    pump();
    CHECK(f.model() == before);
    CHECK(f.packet()->status_text().contains(QStringLiteral("multiple of 8")));

    // Not a number at all.
    type_into(f.packet()->new_bits_field(), QStringLiteral("wide"));
    f.packet()->action_add_field()->trigger();
    pump();
    CHECK(f.model() == before);
    CHECK_FALSE(f.document().can_undo());
}

TEST_CASE("choosing a type moves the form to a width that type can have", "[packet]") {
    Fixture f;
    choose(f.packet()->new_type_box(), QStringLiteral("float"));
    CHECK(f.packet()->new_bits_field()->text() == QStringLiteral("32"));
    choose(f.packet()->new_type_box(), QStringLiteral("packet"));
    // A packet field has no width of its own, so the field is switched off and the format it
    // carries is chosen from what the document holds.
    CHECK_FALSE(f.packet()->new_bits_field()->isEnabled());
    CHECK(f.packet()->new_ref_box()->isEnabled());
    CHECK(f.packet()->new_ref_box()->count() == 3);
}

TEST_CASE("a field that carries a format is added, and a cycle is refused in words", "[packet]") {
    Fixture f;
    type_into(f.packet()->new_name_field(), QStringLiteral("carried"));
    choose(f.packet()->new_type_box(), QStringLiteral("packet"));
    choose(f.packet()->new_ref_box(), QStringLiteral("ip_datagram"));
    f.packet()->action_add_field()->trigger();
    pump();
    const model::PacketFormat* pf = format_of(f.model(), "eth_frame");
    REQUIRE(pf != nullptr);
    CHECK(pf->fields.back().type == model::FieldType::Packet);
    CHECK(pf->fields.back().format_ref == "ip_datagram");
    // The whole format is now variable length, because the one it carries is.
    CHECK(f.stack()->layout().total.variable);

    // A format cannot carry itself, directly or through another.
    const model::Model before = f.model();
    type_into(f.packet()->new_name_field(), QStringLiteral("self"));
    choose(f.packet()->new_ref_box(), QStringLiteral("eth_frame"));
    f.packet()->action_add_field()->trigger();
    pump();
    CHECK(f.model() == before);
    CHECK(f.packet()->status_text().contains(QStringLiteral("contain itself")));
}

TEST_CASE("a field's width is changed through SetFieldWidth and its type through SetFieldType",
          "[packet]") {
    Fixture f;
    click_point(f.stack()->viewport(), row_centre(f, 2));  // "type", 16 bits
    REQUIRE(f.stack()->selected() == "type");
    CHECK(f.packet()->type_box()->currentText() == QStringLiteral("integer"));
    CHECK(f.packet()->bits_field()->text() == QStringLiteral("16"));

    type_into(f.packet()->bits_field(), QStringLiteral("24"));
    f.packet()->action_apply()->trigger();
    pump();
    CHECK(format_of(f.model(), "eth_frame")->fields[2].bits == 24);
    // A width change alone is `SetFieldWidth`, and the undo menu says what the user did.
    CHECK(f.document().undo_text() == "set type to 24 bits");

    // A type change carries a width with it, which is why the form moves the width too.
    choose(f.packet()->type_box(), QStringLiteral("float"));
    CHECK(f.packet()->bits_field()->text() == QStringLiteral("32"));
    f.packet()->action_apply()->trigger();
    pump();
    CHECK(format_of(f.model(), "eth_frame")->fields[2].type == model::FieldType::Float);
    CHECK(format_of(f.model(), "eth_frame")->fields[2].bits == 32);
    CHECK(f.document().undo_text() == "change the type of type");
}

TEST_CASE("applying what the field already is submits nothing", "[packet]") {
    Fixture f;
    click_point(f.stack()->viewport(), row_centre(f, 0));
    const model::Model before = f.model();
    f.packet()->action_apply()->trigger();
    pump();
    CHECK(f.model() == before);
    CHECK_FALSE(f.document().can_undo());
    CHECK(f.packet()->status_text().contains(QStringLiteral("already a integer of 48 bits")));
}

TEST_CASE("a field is moved by the buttons, one undo entry each", "[packet]") {
    Fixture f;
    const model::Model before = f.model();
    click_point(f.stack()->viewport(), row_centre(f, 2));
    REQUIRE(f.packet()->action_move_up()->isEnabled());
    f.packet()->action_move_up()->trigger();
    pump();
    CHECK(field_names(f.model(), "eth_frame") ==
          std::vector<std::string>{"dst", "type", "src", "payload"});
    CHECK(f.packet()->status_text().contains(QStringLiteral("header on the wire changed")));
    undo(f);
    CHECK(f.model() == before);

    // The first field cannot move up and the last cannot move down: the action is off rather
    // than submitting an edit that `ReorderField` would refuse.
    click_point(f.stack()->viewport(), row_centre(f, 0));
    CHECK_FALSE(f.packet()->action_move_up()->isEnabled());
    CHECK(f.packet()->action_move_down()->isEnabled());
    click_point(f.stack()->viewport(), row_centre(f, 3));
    CHECK_FALSE(f.packet()->action_move_down()->isEnabled());
}

TEST_CASE("a drag in the stack reorders the field, as ONE undo entry", "[packet]") {
    Fixture f;
    const model::Model before = f.model();
    drag(f.stack()->viewport(), row_centre(f, 3), row_centre(f, 0), 10);
    pump();
    CHECK(field_names(f.model(), "eth_frame") ==
          std::vector<std::string>{"payload", "dst", "src", "type"});
    // Ten mouse-move events, one entry.
    undo(f);
    CHECK(f.model() == before);
    CHECK_FALSE(f.document().can_undo());
}

TEST_CASE("a drag that drops a field where it already is leaves no undo entry at all",
          "[packet]") {
    Fixture f;
    const model::Model before = f.model();
    const QPoint at = row_centre(f, 1);
    drag(f.stack()->viewport(), at, at + QPoint(30, 2), 6);
    pump();
    CHECK(f.model() == before);
    CHECK_FALSE(f.document().can_undo());
    // The field is selected, which is what a click does, and nothing else happened.
    CHECK(f.stack()->selected() == "src");
}

TEST_CASE("a drag shows where the field would land while it is in flight", "[packet]") {
    Fixture f;
    press(f.stack()->viewport(), row_centre(f, 0));
    CHECK_FALSE(f.stack()->drag_target().has_value());
    move_to(f.stack()->viewport(), row_centre(f, 2));
    REQUIRE(f.stack()->drag_target().has_value());
    CHECK(*f.stack()->drag_target() == 2);
    // And nothing has been submitted yet: the preview is a preview.
    CHECK_FALSE(f.document().can_undo());
    release(f.stack()->viewport(), row_centre(f, 2));
    pump();
    CHECK(f.document().can_undo());
    CHECK(field_names(f.model(), "eth_frame") ==
          std::vector<std::string>{"src", "type", "dst", "payload"});
}

TEST_CASE("a field is deleted and the rest of the header moves up, which is said", "[packet]") {
    Fixture f;
    const model::Model before = f.model();
    click_point(f.stack()->viewport(), row_centre(f, 1));
    f.packet()->action_delete_field()->trigger();
    pump();
    CHECK(field_names(f.model(), "eth_frame") ==
          std::vector<std::string>{"dst", "type", "payload"});
    CHECK(f.packet()->status_text().contains(QStringLiteral("different header on the wire")));
    // The selection went with the field.
    CHECK(f.stack()->selected().empty());
    undo(f);
    CHECK(f.model() == before);
}

TEST_CASE("the selection reaches the frame as a Field of its format", "[packet]") {
    Fixture f;
    click_point(f.stack()->viewport(), row_centre(f, 1));
    CHECK(f.packet()->selection().kind == netlab::ui::frame::Selection::Kind::Field);
    CHECK(f.packet()->selection().object == "src");
    CHECK(f.packet()->selection().container == "eth_frame");
}

TEST_CASE("File > New drops everything the packet editor was holding", "[packet]") {
    Fixture f;
    click_point(f.stack()->viewport(), row_centre(f, 1));
    REQUIRE_FALSE(f.stack()->selected().empty());
    auto* new_action = f.window().findChild<QAction*>(QStringLiteral("file.new"));
    REQUIRE(new_action != nullptr);
    new_action->trigger();
    pump();
    CHECK(f.packet()->packet_format().empty());
    CHECK(f.stack()->selected().empty());
    CHECK(f.packet()->selection().empty());
    CHECK(f.stack()->layout().fields.empty());
    CHECK_FALSE(f.packet()->action_add_field()->isEnabled());
    CHECK(f.packet()->total_text().contains(QStringLiteral("No packet format")));
}
