#pragma once
// What every process-editor test needs: a document with a machine in it, a frame host, a window
// with the editor in it, and a way to send the pointer and the keyboard somewhere.
//
// Gestures are REAL Qt events, sent through `QApplication::sendEvent` to the widget that would
// receive them - the diagram's viewport for the pointer, because that is where a
// `QAbstractScrollArea` gets its mouse events. Calling the editor's slots directly would test
// the slots and skip the thing most likely to be wrong: which pixel the event carries, whether
// the widget was enabled, and whether the connection was ever made.
#include <QApplication>
#include <QCheckBox>
#include <QGroupBox>
#include <QComboBox>
#include <QKeyEvent>
#include <QLineEdit>
#include <QListWidget>
#include <QMouseEvent>
#include <QPoint>
#include <QPointF>
#include <QPushButton>
#include <QWheelEvent>
#include <QWidget>
#include <catch2/catch_test_macros.hpp>
#include <string>
#include <vector>

#include "netlab/model/model.hpp"
#include "netlab/ui/fsm_codec.hpp"
#include "netlab/ui/frame/host.hpp"
#include "netlab/ui/frame/main_window.hpp"
#include "netlab/ui/process/process_editor.hpp"

namespace netlab::ui::proc::test {

namespace frame = netlab::ui::frame;

// The machine every test starts from, and the shape of it is deliberate:
//
//   init (forced)  --- ""            --> idle    transition 0  (unconditional: always holds)
//   idle           --- packet_ready  --> send    transition 1  (tried 1st out of idle)
//   idle           --- default       --> idle    transition 2  (the fallback: no position)
//   send (forced)  --- ""            --> idle    transition 3
//
// One forced and one unforced state, one unconditional transition, one named condition, one
// fallback, and one self-loop.
inline process::FsmDef machine() {
    process::FsmDef def;
    def.model = "src_proc";
    def.initial = "init";
    def.states = {
        process::StateDef{"init", true, "enter_init", "", ""},
        process::StateDef{"idle", false, "enter_idle", "exit_idle", ""},
        process::StateDef{"send", true, "", "", ""},
    };
    def.transitions = {
        process::TransitionDef{"init", "idle", "", "", "tr_0"},
        process::TransitionDef{"idle", "send", "packet_ready", "count_it", "tr_1"},
        process::TransitionDef{"idle", "idle", "default", "", ""},
        process::TransitionDef{"send", "idle", "", "", "tr_3"},
    };
    return def;
}

// A document with two process models: `src_proc` carries the machine above and `sink_proc` is
// empty, which is what a freshly created process model holds and must open as a blank sheet.
inline model::Model sample_document() {
    model::Model m;
    m.name = "process_sample";
    model::ProcessModel src;
    src.name = "src_proc";
    src.state_table = ui::encode_fsm(machine());
    model::ProcessModel sink;
    sink.name = "sink_proc";  // state_table defaults to an EMPTY compound
    m.process_models = {src, sink};
    return m;
}

class Fixture {
public:
    explicit Fixture(model::Model m = sample_document())
        : host_(ui::Document{std::move(m)}), window_(host_) {
        editor_ = new ProcessEditor(host_);
        window_.add_editor(editor_);
        window_.resize(1200, 800);
        window_.show();
        QApplication::processEvents();
    }

    frame::FrameHost& host() { return host_; }
    frame::MainWindow& window() { return window_; }
    ProcessEditor* editor() const { return editor_; }
    FsmDiagram* diagram() const { return editor_->diagram(); }
    QWidget* sheet() const { return editor_->diagram()->viewport(); }
    const model::Model& model() const { return host_.model(); }
    const ui::Document& document() const { return host_.document(); }

    // The machine as the DOCUMENT holds it, decoded afresh - not as the diagram is showing it.
    process::FsmDef stored(const std::string& pm = "src_proc") const {
        for (const model::ProcessModel& p : host_.model().process_models) {
            if (p.name != pm) continue;
            const auto def = ui::decode_fsm(p);
            REQUIRE(def.has_value());
            return *def;
        }
        REQUIRE(false);
        return {};
    }

    // Where a state is on screen. The state has to EXIST - a typo in a test is a test that
    // clicks nothing - but the pixel is allowed to be outside the viewport: after a zoom and a
    // pan it legitimately is, and the hit test works there just the same.
    QPoint pixel_of(const std::string& state) const {
        REQUIRE(diagram()->layout().state(state) != nullptr);
        return diagram()->pixel_of_state(state);
    }
    QPoint pixel_on(std::size_t transition, double u = 0.5) const {
        return diagram()->pixel_on_transition(transition, u);
    }

private:
    frame::FrameHost host_;
    frame::MainWindow window_;
    ProcessEditor* editor_ = nullptr;
};

// --- real events -------------------------------------------------------------------------

inline void send(QWidget* w, QEvent::Type type, QPoint at, Qt::MouseButton button,
                 Qt::MouseButtons buttons, Qt::KeyboardModifiers mods) {
    const QPointF local(at);
    QMouseEvent event(type, local, local, w->mapToGlobal(local), button, buttons, mods);
    QApplication::sendEvent(w, &event);
}

inline void press(QWidget* w, QPoint at, Qt::KeyboardModifiers mods = Qt::NoModifier,
                  Qt::MouseButton button = Qt::LeftButton) {
    send(w, QEvent::MouseButtonPress, at, button, button, mods);
}

inline void move_to(QWidget* w, QPoint at, Qt::MouseButtons held = Qt::LeftButton) {
    send(w, QEvent::MouseMove, at, Qt::NoButton, held, Qt::NoModifier);
}

inline void release(QWidget* w, QPoint at, Qt::MouseButton button = Qt::LeftButton) {
    send(w, QEvent::MouseButtonRelease, at, button, Qt::NoButton, Qt::NoModifier);
}

inline void click(QWidget* w, QPoint at, Qt::KeyboardModifiers mods = Qt::NoModifier) {
    press(w, at, mods);
    release(w, at);
}

inline void double_click(QWidget* w, QPoint at) {
    press(w, at);
    release(w, at);
    send(w, QEvent::MouseButtonDblClick, at, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    release(w, at);
}

// A drag: press, a run of moves, release. `steps` is how many mouse-move events it emits.
//
// `mods` are the modifiers held AT THE PRESS, because that is where the view decides what the
// gesture is: a plain drag of a state moves it, and Shift held draws a transition.
inline void drag(QWidget* w, QPoint from, QPoint to, int steps = 8,
                 Qt::MouseButton button = Qt::LeftButton,
                 Qt::KeyboardModifiers mods = Qt::NoModifier) {
    press(w, from, mods, button);
    for (int i = 1; i <= steps; ++i) {
        const QPoint at(from.x() + (to.x() - from.x()) * i / steps,
                        from.y() + (to.y() - from.y()) * i / steps);
        move_to(w, at, button);
    }
    release(w, to, button);
}

// The drag that draws a transition, spelled out so a test says which gesture it is making.
inline void connect_drag(QWidget* w, QPoint from, QPoint to, int steps = 8) {
    drag(w, from, to, steps, Qt::LeftButton, Qt::ShiftModifier);
}

inline void wheel(QWidget* w, QPoint at, int notches, Qt::KeyboardModifiers mods) {
    const QPointF local(at);
    QWheelEvent event(local, w->mapToGlobal(local), QPoint(0, 0), QPoint(0, notches * 120),
                      Qt::NoButton, mods, Qt::NoScrollPhase, false);
    QApplication::sendEvent(w, &event);
}

inline void press_key(QWidget* w, Qt::Key key, Qt::KeyboardModifiers mods = Qt::NoModifier,
                      const QString& text = QString()) {
    QKeyEvent down(QEvent::KeyPress, key, mods, text);
    QKeyEvent up(QEvent::KeyRelease, key, mods, text);
    QApplication::sendEvent(w, &down);
    QApplication::sendEvent(w, &up);
}

// Clicks a button the way a user would, and refuses one a user could not click.
//
// The `processEvents` first is not politeness. A panel that has just been shown has not been laid
// out yet, so its buttons are still zero pixels wide - and a press at the centre of an empty
// rectangle is outside it, which `QAbstractButton::hitButton` quietly ignores. The test then
// passes every assertion about the widget and none about the document, which is exactly the kind
// of test that proves nothing. Hence the size check as well.
inline void click_button(QAbstractButton* b) {
    REQUIRE(b != nullptr);
    QApplication::processEvents();
    REQUIRE(b->isEnabled());
    REQUIRE(b->isVisible());
    REQUIRE(b->rect().width() > 0);
    REQUIRE(b->rect().height() > 0);
    const QPointF local = QRectF(b->rect()).center();
    QMouseEvent down(QEvent::MouseButtonPress, local, b->mapToGlobal(local), Qt::LeftButton,
                     Qt::LeftButton, Qt::NoModifier);
    QMouseEvent up(QEvent::MouseButtonRelease, local, b->mapToGlobal(local), Qt::LeftButton,
                   Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(b, &down);
    QApplication::sendEvent(b, &up);
    QApplication::processEvents();
}

// Types into a line edit and finishes with Return, which is what makes `editingFinished` fire -
// the only route to the commit path a user reaches.
inline void type_into(QLineEdit* field, const QString& text) {
    REQUIRE(field != nullptr);
    REQUIRE(field->isEnabled());
    field->setFocus();
    press_key(field, Qt::Key_End);
    for (int i = 0, n = static_cast<int>(field->text().size()); i < n; ++i) {
        press_key(field, Qt::Key_Backspace);
    }
    for (const QChar c : text) {
        press_key(field, static_cast<Qt::Key>(c.unicode()), Qt::NoModifier, QString(c));
    }
    REQUIRE(field->text() == text);
    press_key(field, Qt::Key_Return);
}

// Types into a code box and commits it with Ctrl+Return, which is the gesture the widget offers
// besides losing the focus.
inline void type_code(CodeEdit* field, const QString& text) {
    REQUIRE(field != nullptr);
    REQUIRE(field->isEnabled());
    field->setFocus();
    field->selectAll();
    press_key(field, Qt::Key_Delete);
    for (const QChar c : text) {
        if (c == QLatin1Char('\n')) {
            press_key(field, Qt::Key_Return, Qt::NoModifier, QStringLiteral("\n"));
            continue;
        }
        press_key(field, static_cast<Qt::Key>(c.unicode()), Qt::NoModifier, QString(c));
    }
    REQUIRE(field->toPlainText() == text);
    press_key(field, Qt::Key_Return, Qt::ControlModifier);
    QApplication::processEvents();
}

// Types into a code box with real keys and does NOT commit it: the state a user is in while they
// are still typing. What happens to that text when something else edits the document is the
// question `test_process_review_cost.cpp` asks.
inline void type_code_no_commit(CodeEdit* field, const QString& text) {
    REQUIRE(field != nullptr);
    REQUIRE(field->isEnabled());
    field->setFocus();
    QApplication::processEvents();
    REQUIRE(field->hasFocus());
    field->selectAll();
    press_key(field, Qt::Key_Delete);
    for (const QChar c : text) {
        press_key(field, static_cast<Qt::Key>(c.unicode()), Qt::NoModifier, QString(c));
    }
    REQUIRE(field->toPlainText() == text);
}

// A click on a row of a list, where the row really is. `setCurrentRow` would move the current
// item without ever delivering the signal a user's click delivers.
inline void click_at_row(QListWidget* list, int row) {
    REQUIRE(list != nullptr);
    QApplication::processEvents();  // an un-laid-out row is zero pixels tall; see click_button
    REQUIRE(row >= 0);
    REQUIRE(row < list->count());
    const QRect rect = list->visualItemRect(list->item(row));
    REQUIRE(rect.height() > 0);
    const QPointF local = QRectF(rect).center();
    QMouseEvent down(QEvent::MouseButtonPress, local, list->viewport()->mapToGlobal(local),
                     Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QMouseEvent up(QEvent::MouseButtonRelease, local, list->viewport()->mapToGlobal(local),
                   Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(list->viewport(), &down);
    QApplication::sendEvent(list->viewport(), &up);
    QApplication::processEvents();
}

inline std::vector<std::string> rows(const QListWidget* list) {
    std::vector<std::string> out;
    for (int i = 0; i < list->count(); ++i) out.push_back(list->item(i)->text().toStdString());
    return out;
}

inline bool any_row_contains(const QListWidget* list, const std::string& text) {
    for (const std::string& row : rows(list)) {
        if (row.find(text) != std::string::npos) return true;
    }
    return false;
}

}  // namespace netlab::ui::proc::test
