// Driving widgets the way a user does: by posting real Qt events at them.
//
// Every test in this directory goes through these helpers rather than calling the editor's own
// slots. The difference is not pedantry - a slot called directly skips the widget's own state
// machine, so a button that is DISABLED still "works", a line edit never emits
// `editingFinished`, and a connection that was never made passes every assertion. `click()`
// therefore refuses a widget that a user could not click, which has caught more than one test
// that was testing nothing.
//
// Qt Test (`QTest::mouseClick`) would be the obvious tool and is deliberately not used: this
// project's one Qt dependency is Qt 6 WIDGETS (sim/CONTRACT.md), and adding a second Qt module
// for the tests' convenience is a dependency decision that is not a test's to make. Everything
// here is QtGui's own event types, which come with Widgets.
#pragma once

#include <QApplication>
#include <QElapsedTimer>
#include <QEvent>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPoint>
#include <QPointF>
#include <QString>
#include <QThread>
#include <QWidget>
#include <catch2/catch_test_macros.hpp>
#include <functional>

namespace netlab::ui::node::test {

inline void pump() { QCoreApplication::processEvents(QEventLoop::AllEvents, 20); }

// Spins the event loop for about `ms`, so that a QTimer (the run controller's, at 100 ms) really
// fires. `QTest::qWait` in one function.
inline void pump_for(int ms) {
    QElapsedTimer clock;
    clock.start();
    while (clock.elapsed() < ms) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        QThread::msleep(1);
    }
}

// Spins the event loop until `done()` or `timeout_ms` has gone by. Returns what `done()` said
// last, so a test asserts on it rather than on having waited.
inline bool pump_until(const std::function<bool()>& done, int timeout_ms) {
    QElapsedTimer clock;
    clock.start();
    while (!done() && clock.elapsed() < timeout_ms) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        QThread::msleep(1);
    }
    return done();
}

// A press and a release at the centre of the widget, as a mouse would deliver them.
inline void click(QWidget* widget) {
    REQUIRE(widget != nullptr);
    // A user cannot click what is disabled or hidden, so neither can a test.
    REQUIRE(widget->isEnabled());
    REQUIRE(widget->isVisible());
    const QPointF local = QRectF(widget->rect()).center();
    const QPointF global = widget->mapToGlobal(local);
    QMouseEvent press(QEvent::MouseButtonPress, local, global, Qt::LeftButton, Qt::LeftButton,
                      Qt::NoModifier);
    QMouseEvent release(QEvent::MouseButtonRelease, local, global, Qt::LeftButton, Qt::NoButton,
                        Qt::NoModifier);
    QApplication::sendEvent(widget, &press);
    QApplication::sendEvent(widget, &release);
    pump();
}

// A press and a release at a point inside the widget, in its own coordinates. For the items of a
// view, whose rows are not the widget's centre.
inline void click_at(QWidget* widget, const QPoint& local) {
    REQUIRE(widget != nullptr);
    REQUIRE(widget->isEnabled());
    const QPointF point(local);
    const QPointF global = widget->mapToGlobal(point);
    QMouseEvent press(QEvent::MouseButtonPress, point, global, Qt::LeftButton, Qt::LeftButton,
                      Qt::NoModifier);
    QMouseEvent release(QEvent::MouseButtonRelease, point, global, Qt::LeftButton, Qt::NoButton,
                        Qt::NoModifier);
    QApplication::sendEvent(widget, &press);
    QApplication::sendEvent(widget, &release);
    pump();
}

inline void press_key(QWidget* widget, Qt::Key key, const QString& text = QString()) {
    REQUIRE(widget != nullptr);
    QKeyEvent press(QEvent::KeyPress, key, Qt::NoModifier, text);
    QKeyEvent release(QEvent::KeyRelease, key, Qt::NoModifier, text);
    QApplication::sendEvent(widget, &press);
    QApplication::sendEvent(widget, &release);
    pump();
}

// Clears a line edit with backspaces, types `text` one key at a time, and finishes with Return -
// which is what makes `editingFinished` fire, and so the only way a test reaches the commit path
// the user reaches.
inline void type_into(QLineEdit* field, const QString& text) {
    REQUIRE(field != nullptr);
    REQUIRE(field->isEnabled());
    field->setFocus();
    press_key(field, Qt::Key_End);
    for (int i = 0, n = static_cast<int>(field->text().size()); i < n; ++i) {
        press_key(field, Qt::Key_Backspace);
    }
    REQUIRE(field->text().isEmpty());
    for (const QChar c : text) {
        press_key(field, static_cast<Qt::Key>(c.unicode()), QString(c));
    }
    REQUIRE(field->text() == text);
    press_key(field, Qt::Key_Return);
}

}  // namespace netlab::ui::node::test
