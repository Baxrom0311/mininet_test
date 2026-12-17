// An adversarial cost review of the process editor: the dimensions section 8 of
// sim/docs/ui-process.md does NOT grow, and what one keystroke costs the user.
//
// `test_process_cost.cpp` grows ONE dimension - the number of states, with four transitions out of
// each - and reports the cost per state. That shape cannot see:
//
//   * a cost that grows with the NUMBER OF WARNINGS, because its machines have none at all: every
//     condition is named, so nothing is dead, and every state has a transition out, so nothing is
//     reported. One repaint was states-on-screen times warnings, and both of those grow with the
//     document;
//   * a cost that grows with the LENGTH OF ONE STRING in the document, because its conditions are
//     "c1" to "c4". Nothing in the model format bounds a `String`, and a 2 MB condition made one
//     repaint cost 423 ms;
//   * a cost that grows with the FAN-OUT OF ONE STATE, because its states have four transitions
//     out of each. A protocol's idle state has one per interrupt it can receive.
//
// It also asks the two questions a figure cannot answer: what a key the widgets do not handle
// reaches, and what this editor's own shortcut does while its tab is not the current one.
//
// Everything here prints with the build it was measured on. The cases that assert assert a SHAPE
// over a range, or a document that still holds what the user typed - never a number of
// milliseconds.
#include <QAction>
#include <QApplication>
#include <QImage>
#include <QLineEdit>
#include <QListWidget>
#include <QPainter>
#include <unistd.h>

#include <cstdlib>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <system_error>
#include <vector>

#include "netlab/ui/fsm_commands.hpp"
#include "process_fixture.hpp"

using namespace netlab;
using namespace netlab::ui::proc::test;

namespace {

#if defined(__SANITIZE_ADDRESS__)
constexpr const char* kBuild = "development (unoptimised, ASan+UBSan)";
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
constexpr const char* kBuild = "development (unoptimised, ASan+UBSan)";
#else
constexpr const char* kBuild = "no sanitizer";
#endif
#else
constexpr const char* kBuild = "no sanitizer";
#endif

long rss_kib() {
    long size = 0, resident = 0;
    std::FILE* f = std::fopen("/proc/self/statm", "r");
    if (f == nullptr) return 0;
    if (std::fscanf(f, "%ld %ld", &size, &resident) != 2) resident = 0;
    std::fclose(f);
    return resident * 4;  // pages of 4 KiB
}

double median_ms(int rounds, const std::function<void()>& fn) {
    std::vector<double> times;
    for (int i = 0; i < rounds; ++i) {
        const auto start = std::chrono::steady_clock::now();
        fn();
        times.push_back(
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
                .count());
    }
    std::sort(times.begin(), times.end());
    return times[times.size() / 2];
}

void repaint(QWidget* w) {
    QImage image(w->size(), QImage::Format_ARGB32_Premultiplied);
    QPainter painter(&image);
    w->render(&painter, QPoint(), QRegion(), QWidget::DrawChildren);
}

// A HUB: one state with `leaves` transitions out of it, and `leaves` leaf states. Not a contrived
// shape - it is what the idle state of a protocol process model looks like, one transition per
// interrupt it can receive - and the leaves all land in ONE breadth-first layer, so the picture is
// a compact grid rather than a thousand columns.
//
// `leaves_loop` decides whether a leaf has a transition out of it, and so whether it is a
// `NoTransitionOut` warning. `broken` appends transitions that name a state which is not there:
// each is one `EndpointUnknown` warning and is NOT DRAWN, so it adds a warning and changes no
// pixel - which is how the number of warnings can be grown with the picture held still.
model::Model star_of(std::size_t leaves, bool leaves_loop, std::size_t broken = 0) {
    process::FsmDef def;
    def.model = "big";
    def.initial = "hub";
    def.states.push_back(process::StateDef{"hub", false, "", "", ""});
    for (std::size_t i = 0; i < leaves; ++i) {
        def.states.push_back(process::StateDef{"leaf_" + std::to_string(i), false, "", "", ""});
    }
    for (std::size_t i = 0; i < leaves; ++i) {
        const std::string leaf = "leaf_" + std::to_string(i);
        def.transitions.push_back(process::TransitionDef{"hub", leaf, "c" + std::to_string(i), "",
                                                         ""});
        if (leaves_loop) {
            def.transitions.push_back(process::TransitionDef{leaf, leaf, "back", "", ""});
        }
    }
    for (std::size_t i = 0; i < broken; ++i) {
        def.transitions.push_back(process::TransitionDef{"hub", "nowhere", "c", "", ""});
    }
    model::Model m = sample_document();
    m.process_models.front().state_table = ui::encode_fsm(def);
    return m;
}

// Two states and one transition whose condition is `bytes` long. A `String` in the state table is
// checked for valid UTF-8 and for nothing else, so this is a document `netlab pack` accepts.
model::Model long_condition(std::size_t bytes) {
    process::FsmDef def;
    def.model = "big";
    def.states.push_back(process::StateDef{"a", false, "", "", ""});
    def.states.push_back(process::StateDef{"b", false, "", "", ""});
    def.transitions.push_back(process::TransitionDef{"a", "b", std::string(bytes, 'x'), "", ""});
    def.transitions.push_back(process::TransitionDef{"b", "a", "c", "", ""});
    model::Model m = sample_document();
    m.process_models.front().state_table = ui::encode_fsm(def);
    return m;
}

// An editor that does nothing, so that the process editor can be given a tab that is not the
// current one.
class Bystander final : public frame::Editor {
public:
    explicit Bystander(frame::DocumentHost& host) : frame::Editor(host) {}
    QString tab_title() const override { return QStringLiteral("bystander"); }
    QString menu_title() const override { return QStringLiteral("Bystander"); }
    void document_changed(frame::ChangeScope) override {}
};

}  // namespace

// =============================================================================================
// 1. ONE REPAINT AGAINST THE NUMBER OF WARNINGS, WITH THE PICTURE HELD STILL
// =============================================================================================
TEST_CASE("one repaint does not grow with the number of warnings", "[process][review]") {
    // The two machines draw THE SAME PICTURE: the same 201 states in the same places, the same
    // 200 curves, the same zoom. The second one has eight thousand more transitions that name a
    // state which is not there, every one of which is a warning and none of which is drawn. So
    // any difference in the repaint is the cost of ASKING, per painted state, whether that state
    // has a warning - which was a scan of the warning list.
    double clean = 0.0;
    double warned = 0.0;
    std::size_t warnings = 0;
    for (const std::size_t broken : {std::size_t{0}, std::size_t{8000}}) {
        Fixture f(star_of(200, true, broken));
        f.diagram()->zoom_to_fit();
        QApplication::processEvents();
        const double ms = median_ms(7, [&f] { repaint(f.diagram()->viewport()); });
        if (broken == 0) {
            clean = ms;
        } else {
            warned = ms;
            warnings = f.diagram()->warnings().size();
        }
    }
    std::printf("\n[process review, %s] one repaint of the same 201-state picture:"
                "\n  with no warning       %8.2f ms"
                "\n  with %zu warnings  %8.2f ms  (x%.2f)\n",
                kBuild, clean, warnings, warned, clean > 0.0 ? warned / clean : 0.0);
    REQUIRE(warnings >= 8000);
    // The shape, not the milliseconds: before `FsmDiagram` kept the warned names in a set, this
    // ratio was 4.0 in the development build (41 ms -> 125 ms) and it grows with the product of
    // the warning count and the states on screen, both of which grow with the document.
    //
    // The assertion bites in the DEVELOPMENT build, which is the one `ctest` runs. Optimised, the
    // same scan was x1.14 (13.0 ms -> 14.8 ms) at this size: the comparison is cheap enough there
    // that a thousand-fold machine would be needed to make a ratio hold in both builds, and a
    // cost test that takes a minute to run is a cost test nobody runs. Section 8.6 prints both.
    CHECK(warned < 2.0 * clean);
}

// =============================================================================================
// 2. ONE REPAINT AND ONE SELECTION AGAINST THE LENGTH OF ONE STRING
// =============================================================================================
TEST_CASE("one repaint does not grow with the length of a condition", "[process][review]") {
    struct Point {
        std::size_t bytes;
        double paint;
        double select;
        int row_chars;
    };
    std::vector<Point> curve;
    for (const std::size_t bytes : {std::size_t{100}, std::size_t{50000}, std::size_t{500000},
                                    std::size_t{2000000}}) {
        Fixture f(long_condition(bytes));
        QApplication::processEvents();
        const double paint = median_ms(5, [&f] { repaint(f.diagram()->viewport()); });
        const double select = median_ms(3, [&f] {
            f.diagram()->clear_selection();
            f.diagram()->select_transition(0);
            QApplication::processEvents();
        });
        f.diagram()->select_transition(0);
        QApplication::processEvents();
        REQUIRE(f.editor()->order_list()->count() >= 1);
        curve.push_back(Point{bytes, paint, select,
                              static_cast<int>(f.editor()->order_list()->item(0)->text().size())});
    }
    std::printf("\n[process review, %s] one transition whose condition is N bytes:\n", kBuild);
    for (const Point& p : curve) {
        std::printf("  %8zu bytes: repaint %8.2f ms, select it %8.2f ms, its order row is %d "
                    "characters\n",
                    p.bytes, p.paint, p.select, p.row_chars);
    }
    // THE REPAINT is the one that matters: it is paid on every scroll, every zoom and every
    // selection, and before `label_of` existed it was 1.1 ms at a hundred bytes and 423 ms at
    // 2 MB, which is a diagram that cannot be scrolled.
    CHECK(curve.back().paint < 5.0 * curve.front().paint);
    // No label built from a document string is as long as the string.
    CHECK(curve.back().row_chars < 400);
    // Selecting the transition still costs what loading 2 MB into a `QPlainTextEdit` costs -
    // that field holds the user's code and may not be truncated, or the truncation would be
    // committed back. It is linear and it is a one-off; section 8.6 says so and section 11 keeps
    // it as an open item.
}

TEST_CASE("a 2 MB condition really is a file this product writes and reads",
          "[process][review]") {
    // The claim the case above rests on, measured rather than argued: nothing in the format
    // bounds a `String`, so a state table with a 2 MB condition in it is a document the validator
    // accepts, the writer writes and the loader brings back. If it were not, the cost would be
    // hypothetical and `label_of` would be defending against nothing.
    const std::filesystem::path dir =
        std::filesystem::temp_directory_path() /
        ("netlab_ui_process_review_" + std::to_string(static_cast<long long>(::getpid())));
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    const std::string path = (dir / "long_condition.nlm").string();
    {
        ui::Document doc{long_condition(2000000)};
        const auto saved = doc.save_as(path);
        REQUIRE(saved.has_value());
    }
    const auto size = std::filesystem::file_size(path, ec);
    REQUIRE(!ec);
    CHECK(size > 2000000);
    auto opened = ui::Document::open(path);
    REQUIRE(opened.has_value());
    frame::FrameHost host(std::move(*opened));
    auto* editor = new netlab::ui::proc::ProcessEditor(host);
    editor->resize(900, 600);
    editor->show();
    QApplication::processEvents();
    CHECK(editor->banner().isEmpty());
    const auto def = ui::decode_fsm(host.model().process_models.front());
    REQUIRE(def.has_value());
    CHECK(def->transitions.front().condition.size() == 2000000);
    std::printf("\n[process review, %s] a state table with a 2 MB condition: the .nlm is %lld "
                "bytes, it opens with no complaint, and the condition comes back whole\n",
                kBuild, static_cast<long long>(size));
    delete editor;
    // NETLAB_KEEP_NLM leaves the file behind, which is how section 8.5's run of the real
    // netlab-studio against a 2 MB-condition model is reproduced: there is no other way in this
    // tree to write one, and a hostile document nobody can regenerate is a claim and not a test.
    if (::getenv("NETLAB_KEEP_NLM") == nullptr) std::filesystem::remove_all(dir, ec);
}

// =============================================================================================
// 3. WHAT A KEYSTROKE COSTS THE USER: TYPING THEN AN ACTION
// =============================================================================================
TEST_CASE("an edit that did not come from a click keeps what the user typed",
          "[process][review]") {
    // Clicking a button moves the keyboard focus to it, so the code field commits on the way out.
    // A KEYBOARD SHORTCUT AND A MENU ENTRY DO NOT. `Insert` pressed in the middle of typing an
    // executive added a state, which refilled the panel from the document, and `show_text` put
    // the document's value back over the typing: the text was gone, never committed, with nothing
    // said in the status line. `New state` is reachable by one key, so this is one keystroke
    // between a user and their work.
    Fixture f;
    f.diagram()->select_state("idle");
    QApplication::processEvents();
    REQUIRE(f.stored().states[1].name == "idle");
    REQUIRE(f.stored().states[1].enter_exec == "enter_idle");

    type_code_no_commit(f.editor()->enter_field(), QStringLiteral("half_typed"));
    // A real key, through Qt's own shortcut map, to the widget that has the focus.
    press_key(f.editor()->enter_field(), Qt::Key_Insert);
    QApplication::processEvents();

    const process::FsmDef after = f.stored();
    CHECK(after.states.size() == 4);  // the state was added: that is what the key means
    CHECK(after.states[1].enter_exec == "half_typed");  // and the typing was not thrown away

    // Two edits, so two undo entries, and the second undo puts the executive back.
    REQUIRE(f.host().undo());
    CHECK(f.stored().states.size() == 3);
    REQUIRE(f.host().undo());
    CHECK(f.stored().states[1].enter_exec == "enter_idle");

    // The same for the other action-driven paths: a menu entry does not move the focus either.
    f.diagram()->select_state("idle");
    QApplication::processEvents();
    type_code_no_commit(f.editor()->exit_field(), QStringLiteral("typed_then_forced"));
    f.editor()->action(QStringLiteral("process.forced"))->trigger();
    QApplication::processEvents();
    CHECK(f.stored().states[1].exit_exec == "typed_then_forced");
    CHECK(f.stored().states[1].forced);
}

// =============================================================================================
// 4. THE EDITOR'S OWN SHORTCUT WHILE ITS TAB IS NOT THE CURRENT ONE
// =============================================================================================
TEST_CASE("the New state shortcut is silent while another tab is current", "[process][review]") {
    Fixture f;
    auto* bystander = new Bystander(f.host());
    f.window().add_editor(bystander);
    QApplication::processEvents();

    // With the process tab current, the key works - which is what makes the negative half of
    // this test mean something.
    f.window().show_editor(0);
    f.diagram()->setFocus();
    QApplication::processEvents();
    const std::size_t before = f.stored().states.size();
    press_key(f.editor()->diagram(), Qt::Key_Insert);
    QApplication::processEvents();
    REQUIRE(f.stored().states.size() == before + 1);

    // With the other tab current the process editor is hidden, and `Insert` must not reach into a
    // machine the user cannot see. The frame hides the editor's menu
    // (`menuAction()->setVisible(false)`) and Qt will not match a shortcut through a menu whose
    // entry in the menu bar is hidden, which is what makes this hold; the action itself is still
    // enabled, so nothing but that hiding is defending it.
    f.window().show_editor(1);
    bystander->setFocus();
    QApplication::processEvents();
    REQUIRE_FALSE(f.editor()->isVisible());
    const std::size_t held = f.stored().states.size();
    press_key(bystander, Qt::Key_Insert);
    QApplication::processEvents();
    press_key(&f.window(), Qt::Key_Insert);
    QApplication::processEvents();
    CHECK(f.stored().states.size() == held);
    // The same for the keys the diagram handles itself, which are not shortcuts at all: they go
    // to the widget with the focus and that widget is not in this editor.
    f.diagram()->select_state("idle");
    press_key(bystander, Qt::Key_Delete);
    press_key(bystander, Qt::Key_Backspace);
    QApplication::processEvents();
    CHECK(f.stored().states.size() == held);
}

// =============================================================================================
// 5. WHAT A KEY THE WIDGETS DO NOT HANDLE REACHES
// =============================================================================================
TEST_CASE("a key the sheet does not handle changes nothing", "[process][review]") {
    Fixture f;
    f.diagram()->select_state("idle");
    QApplication::processEvents();
    const model::Model before = f.model();
    for (const auto key : {Qt::Key_Return, Qt::Key_Enter, Qt::Key_Space, Qt::Key_Tab,
                           Qt::Key_Backtab, Qt::Key_Home, Qt::Key_End, Qt::Key_PageUp,
                           Qt::Key_PageDown, Qt::Key_F1, Qt::Key_F10, Qt::Key_Menu}) {
        press_key(f.sheet(), key);
        QApplication::processEvents();
    }
    CHECK(before == f.model());
    // And `Return` in the state's name field, which in the run dialog was the key that saved the
    // document and started a simulation because a default button ate it. There is no dialog and
    // no default button anywhere in this directory, so it commits the field and nothing else.
    f.diagram()->select_state("idle");
    QApplication::processEvents();
    f.editor()->name_field()->setFocus();
    press_key(f.editor()->name_field(), Qt::Key_Return);
    QApplication::processEvents();
    CHECK(before == f.model());
}

// =============================================================================================
// 6. THE FAN-OUT OF ONE STATE
// =============================================================================================
TEST_CASE("the cost of one notification against the fan-out of one state", "[process][review]") {
    struct Point {
        std::size_t fan;
        double with_selection;
        double without;
    };
    std::vector<Point> curve;
    for (const std::size_t fan : {std::size_t{125}, std::size_t{250}, std::size_t{500},
                                  std::size_t{1000}}) {
        Fixture f(star_of(fan, true));
        REQUIRE(f.diagram()->layout().transitions.size() == 2 * fan);
        f.diagram()->clear_selection();
        const double bare = median_ms(5, [&f] {
            f.editor()->document_changed(frame::ChangeScope::Edited);
        });
        // One of the hub's transitions selected, which is what a user editing that state's
        // program has selected the whole time. The evaluation-order list then has one row per
        // transition out of that state, rebuilt on every notification.
        f.diagram()->select_transition(0);
        QApplication::processEvents();
        // This assertion used to be `count() == fan`, which PINNED THE ABSENCE OF A CAP. The
        // other independent review of this editor then capped the list, because 8000 rows and
        // 1601 ms of layout on a state table another tool wrote is the worse of the two failures
        // (`sim/docs/ui-process.md` 12.1, defect 2). So the assertion now states what the merged
        // tree actually does - a window of at most `kMaxOrderRows` + 1 rows, every row still
        // carrying its true position in the order - and the curve printed below measures the
        // window rather than the fan. That is a STRONGER claim than the original: the order
        // list's contribution to a notification no longer grows with the fan-out at all.
        const int rows = f.editor()->order_list()->count();
        if (fan <= 200) {
            REQUIRE(rows == static_cast<int>(fan));
        } else {
            REQUIRE(rows <= 202);
        }
        // The window is placed around the SELECTED transition, so the row the user is editing is
        // in it. That is the part of the cap that makes it usable, and it is what the cost
        // review's objection (recorded as item 11.12) is about: the window moves with the
        // selection, and the selection is made on the diagram.
        REQUIRE(f.editor()->order_list()->currentRow() >= 0);
        const double loaded = median_ms(5, [&f] {
            f.editor()->document_changed(frame::ChangeScope::Edited);
        });
        curve.push_back(Point{fan, loaded, bare});
    }
    std::printf("\n[process review, %s] one notification, a hub with N transitions out of it:\n",
                kBuild);
    for (const Point& p : curve) {
        std::printf("  fan-out %4zu: %8.2f ms with one of them selected, %8.2f ms with nothing "
                    "selected  (%+7.2f ms for the order list, %.4f ms per row)\n",
                    p.fan, p.with_selection, p.without, p.with_selection - p.without,
                    (p.with_selection - p.without) / static_cast<double>(p.fan));
    }
    // What this measured when it was written: the order list was not capped, on purpose, because
    // the order IS the program and a user has to be able to reach row 1500 to move it; the cost
    // was linear in the rows and was recorded rather than removed.
    //
    // What it measures now: the list is a window of 200 around the selection, so the figures
    // above stop growing past that, and the two reviews' disagreement about whether that is the
    // right trade is written down in `sim/docs/ui-process.md` item 11.12 rather than settled by
    // whoever merged them. The thing both reviews want is a list that loads its rows as the user
    // scrolls - a model, not a cap - and until that exists the rows above 200 are reachable only
    // by selecting a nearby arrow on the diagram.
    REQUIRE(curve.size() == 4);
    const double added_at_250 = curve[1].with_selection - curve[1].without;
    const double added_at_1000 = curve[3].with_selection - curve[3].without;
    // Four times the fan-out, the same window: the order list's share of a notification must not
    // grow with the fan. The bound is deliberately loose (this machine is shared and these are
    // medians of five, not a benchmark), and the claim it defends is structural - the window is a
    // constant - so a regression that re-introduced a row per transition would show as 4x, not as
    // the 1.5x this allows.
    if (added_at_250 > 0.05) {
        REQUIRE(added_at_1000 < added_at_250 * 2.5);
    }
}

// =============================================================================================
// 7. THE SIZE OF THE MODEL SCHEMA, AND THE NUMBER OF PROCESS MODELS
// =============================================================================================
TEST_CASE("neither the model schema nor the number of process models is a cost here",
          "[process][review]") {
    // The schema is the dimension that caught the frame's attribute sheet, so it is measured here
    // rather than argued about: this editor reports a selected state to the shared inspector, and
    // if that drove an attribute sheet the cost would arrive with the model library.
    std::printf("\n[process review, %s] a click on a state against the size of the schema:\n",
                kBuild);
    double first = 0.0;
    double last = 0.0;
    for (const std::size_t defs : {std::size_t{0}, std::size_t{500}, std::size_t{5000}}) {
        model::Model m = sample_document();
        model::NodeModel nm;
        nm.name = "big_node";
        for (std::size_t i = 0; i < defs; ++i) {
            model::AttrDef d;
            d.name = "attr_" + std::to_string(i);
            d.kind = model::ValueKind::Int;
            nm.attributes.push_back(d);
        }
        m.node_models.push_back(nm);
        model::Node n;
        n.name = "node_1";
        n.node_model = "big_node";
        m.nodes.push_back(n);
        Fixture f(std::move(m));
        const QPoint at = f.pixel_of("idle");
        const double ms = median_ms(5, [&f, at] {
            f.diagram()->clear_selection();
            click(f.sheet(), at);
            QApplication::processEvents();
        });
        if (defs == 0) first = ms;
        last = ms;
        std::printf("  %5zu attribute definitions: %8.3f ms per click on a state\n", defs, ms);
    }
    CHECK(last < 2.0 * first);

    std::printf("[process review, %s] a document with N process models:\n", kBuild);
    for (const std::size_t count : {std::size_t{50}, std::size_t{800}}) {
        model::Model m;
        m.name = "many";
        for (std::size_t i = 0; i < count; ++i) {
            model::ProcessModel pm;
            pm.name = "pm_" + std::to_string(i);
            process::FsmDef def = machine();
            def.model = pm.name;
            pm.state_table = ui::encode_fsm(def);
            m.process_models.push_back(pm);
        }
        Fixture f(std::move(m));
        REQUIRE(f.editor()->chooser()->count() == static_cast<int>(count));
        const double notify = median_ms(5, [&f] {
            f.editor()->document_changed(frame::ChangeScope::Edited);
        });
        std::size_t next = 0;
        const double switch_ms = median_ms(5, [&f, &next, count] {
            f.editor()->set_process_model("pm_" + std::to_string(next++ % count));
        });
        std::printf("  %4zu process models: %7.3f ms per notification, %7.3f ms to switch\n",
                    count, notify, switch_ms);
    }
}

// =============================================================================================
// 8. A HUNDRED SESSIONS, RELOADING INCLUDED
// =============================================================================================
TEST_CASE("a hundred sessions: edit, undo, redo, reload, repaint", "[process][review]") {
    // The editor's own cost test does a hundred rounds of edits; this one replaces the DOCUMENT
    // every round as well, which is what `File > New` and `File > Open` do and is the path that
    // leaked 2.57 GB and eighty thousand combo boxes in the run editor.
    Fixture f(star_of(200, true));
    const int widgets_before = static_cast<int>(f.editor()->findChildren<QWidget*>().size());
    const long before = rss_kib();
    long worst = before;
    for (int round = 0; round < 100; ++round) {
        f.editor()->action(QStringLiteral("process.new_state"))->trigger();
        f.diagram()->select_transition(0);
        QApplication::processEvents();
        REQUIRE(f.host().submit(std::make_unique<ui::SetTransitionExecutive>(
                    "src_proc", 0, "round_" + std::to_string(round))) == ui::EditError::Ok);
        f.host().undo();
        f.host().redo();
        f.host().reset(ui::Document{star_of(200, true)});
        repaint(f.diagram()->viewport());
        QApplication::processEvents();
        worst = std::max(worst, rss_kib());
    }
    const long after = rss_kib();
    const int widgets_after = static_cast<int>(f.editor()->findChildren<QWidget*>().size());
    std::printf("\n[process review, %s] 100 sessions of two edits, an undo, a redo, a RELOAD and "
                "a repaint on a 401-state machine:"
                "\n  RSS %ld KiB -> %ld KiB (%+ld KiB), peak %ld KiB"
                "\n  the editor's child widgets %d -> %d, undo history %zu bytes\n",
                kBuild, before, after, after - before, worst, widgets_before, widgets_after,
                f.document().history_bytes());
    // Nothing in this editor is created per edit, so the widget count is the same number it was.
    CHECK(widgets_after == widgets_before);
    CHECK(f.document().history_bytes() <= f.document().history_budget());
}

// =============================================================================================
// 9. WHAT ONE STEP OF A DRAG COSTS, NOW THAT A DRAG IS AN EDIT
// =============================================================================================
TEST_CASE("one step of a state drag is one edit and not several", "[process][review]") {
    // A drag used to cost a repaint: there was no position to change, so a mouse-move while the
    // button was down redrew a preview line and nothing else. Since
    // `sim/docs/model-authoring.md` 4a a plain drag MOVES a state, so every step of it submits a
    // `ui::MoveState`, and in this editor that is the expensive kind of command: an `FsmCommand`
    // reverts by restoring the whole previous state table, and on a 201-state machine that table
    // is not small. What is measured here is that a step costs ONE edit's worth of that and not
    // three - a step that re-encoded the table twice, or that pushed an entry per mouse event,
    // would show up as a multiple rather than as noise.
    Fixture f(star_of(200, true));
    f.diagram()->select_state("hub");
    QApplication::processEvents();

    const double paint = median_ms(5, [&f] { repaint(f.diagram()->viewport()); });
    int n = 0;
    const double edit = median_ms(5, [&f, &n] {
        REQUIRE(f.host().submit(std::make_unique<ui::MoveState>(
                    "src_proc", "hub", 10.0 * ++n, 0.0)) == ui::EditError::Ok);
    });
    const QPoint at = f.pixel_of("hub");
    press(f.sheet(), at);
    move_to(f.sheet(), at + QPoint(12, 0));  // the first step, which opens the entry
    int k = 0;
    const double step =
        median_ms(5, [&f, at, &k] { move_to(f.sheet(), at + QPoint(14 + ++k, 3)); });
    release(f.sheet(), at + QPoint(30, 3));

    std::printf("\n[process review, %s] a 201-state machine, dragging the hub:"
                "\n  one repaint          %8.2f ms"
                "\n  one MoveState        %8.2f ms"
                "\n  one step of the drag %8.2f ms\n",
                kBuild, paint, edit, step);
    // The bound is the edit, loosely: a step IS an edit now and may not pretend otherwise, but it
    // must not be several. `+ 5.0` so an edit too cheap to time does not make the bound zero.
    CHECK(step < edit * 3.0 + 5.0);
    // And the whole drag is still one entry, however many steps it took.
    CHECK(f.document().can_undo());
    REQUIRE(f.host().undo());
    // Back to the five commands this case submitted by hand, not to one per mouse event.
    CHECK(f.document().history_bytes() <= f.document().history_budget());
}
