#pragma once
// What every canvas test needs: a document with some shape to it, a frame host, a window with
// the canvas in it, and a way to send the pointer somewhere.
//
// The gestures are driven by REAL Qt events, sent to the view's viewport through
// `QApplication::sendEvent`, which is where a `QAbstractScrollArea` receives them: the event
// filter the scroll area installs on its viewport is what forwards them to its own
// `mousePressEvent` and friends. Calling those handlers directly would test the handlers and not
// the editor, and would skip the thing most likely to be wrong - which pixel the event carries.
#include <QApplication>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPoint>
#include <QPointF>
#include <QWheelEvent>
#include <QWidget>
#include <catch2/catch_test_macros.hpp>
#include <string>
#include <vector>

#include "netlab/model/model.hpp"
#include "netlab/ui/canvas/canvas_editor.hpp"
#include "netlab/ui/frame/host.hpp"
#include "netlab/ui/frame/main_window.hpp"

namespace netlab::ui::canvas::test {

// So that a test can name the frame's own types without spelling the whole path each time.
namespace frame = netlab::ui::frame;

// A project with the shape that catches mistakes: two nodes and a link at the top level, a subnet
// with a node in it, a subnet inside that with two nodes and a link between them, and a link that
// CROSSES out of the top level - which is the one a canvas has to draw to a subnet icon.
//
//   top level:  a (0,0)   b (200,0)   campus (400,200)
//               a-b       b-c  (b at the top level, c inside campus)
//   campus:     c (40,40)  floor1 (120,120)
//   floor1:     d (10,10)  e (60,10)   d-e
inline model::Model project() {
    model::Model m;
    m.name = "canvas_sample";

    model::NodeModel station;
    station.name = "station";
    model::AttrDef mtu;
    mtu.name = "mtu";
    mtu.kind = model::ValueKind::Int;
    mtu.promoted = true;
    mtu.default_value = model::Value::integer(1500);
    mtu.has_default = true;
    station.attributes.push_back(mtu);
    m.node_models.push_back(station);
    model::NodeModel router;
    router.name = "router";
    m.node_models.push_back(router);

    model::LinkModel ptp;
    ptp.name = "ptp";
    ptp.rate_bps = 1e8;
    m.link_models.push_back(ptp);

    model::Subnet campus;
    campus.name = "campus";
    campus.x = 400.0;
    campus.y = 200.0;
    m.subnets.push_back(campus);
    model::Subnet floor1;
    floor1.name = "floor1";
    floor1.parent = "campus";
    floor1.x = 120.0;
    floor1.y = 120.0;
    m.subnets.push_back(floor1);

    const struct {
        const char* name;
        const char* subnet;
        double x, y;
    } nodes[] = {{"a", "", 0.0, 0.0},
                 {"b", "", 200.0, 0.0},
                 {"c", "campus", 40.0, 40.0},
                 {"d", "floor1", 10.0, 10.0},
                 {"e", "floor1", 60.0, 10.0}};
    for (const auto& n : nodes) {
        model::Node node;
        node.name = n.name;
        node.subnet = n.subnet;
        node.node_model = "station";
        node.x = n.x;
        node.y = n.y;
        m.nodes.push_back(node);
    }

    const struct {
        const char* name;
        const char* a;
        const char* b;
    } links[] = {{"a_b", "a", "b"}, {"b_c", "b", "c"}, {"d_e", "d", "e"}};
    for (const auto& l : links) {
        model::Link link;
        link.name = l.name;
        link.link_model = "ptp";
        link.a = l.a;
        link.b = l.b;
        m.links.push_back(link);
    }
    return m;
}

// A library a node can be placed from, with definitions the document does not have.
inline model::Model library() {
    model::Model m;
    m.name = "library";
    model::ProcessModel pm;
    pm.name = "lib_proc";
    m.process_models.push_back(pm);
    model::NodeModel nm;
    nm.name = "lib_station";
    model::Module mod;
    mod.name = "proc";
    mod.kind = model::ModuleKind::Processor;
    mod.process_model = "lib_proc";
    nm.modules.push_back(mod);
    m.node_models.push_back(nm);
    model::LinkModel lm;
    lm.name = "lib_bus";
    lm.kind = model::LinkKind::Bus;
    lm.rate_bps = 1e7;
    m.link_models.push_back(lm);
    return m;
}

// The host, the window and the editor, in the order `sim/docs/ui-frame.md` 3.2 requires: the host
// is constructed first and outlives the window, so a widget destructor can never run against a
// host that has gone.
class Fixture {
public:
    explicit Fixture(model::Model m = project())
        : host_(ui::Document{std::move(m)}), window_(host_) {
        editor_ = new CanvasEditor(host_);
        window_.add_editor(editor_);
        // A size that is not the default, so that pixel arithmetic in the tests is not arithmetic
        // over zero, and shown so that layouts settle.
        window_.resize(1000, 700);
        window_.show();
        QApplication::processEvents();
    }

    frame::FrameHost& host() { return host_; }
    frame::MainWindow& window() { return window_; }
    CanvasEditor* editor() const { return editor_; }
    CanvasView* view() const { return editor_->view(); }
    const model::Model& model() const { return host_.model(); }
    const ui::Document& document() const { return host_.document(); }

    // Where an object of the current scope is on screen, rounded to a pixel.
    QPoint pixel_of(const ui::ObjectRef& r) const {
        const std::optional<ui::Point> at = view()->item_position(r);
        REQUIRE(at.has_value());
        return view()->to_pixel(*at).toPoint();
    }
    QPoint pixel_of_node(const std::string& name) const {
        return pixel_of(ui::ObjectRef{ui::ObjectKind::Node, name});
    }
    QPoint pixel_of_subnet(const std::string& name) const {
        return pixel_of(ui::ObjectRef{ui::ObjectKind::Subnet, name});
    }

private:
    frame::FrameHost host_;
    frame::MainWindow window_;
    CanvasEditor* editor_ = nullptr;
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

inline void move_to(QWidget* w, QPoint at, Qt::KeyboardModifiers mods = Qt::NoModifier,
                    Qt::MouseButtons held = Qt::LeftButton) {
    send(w, QEvent::MouseMove, at, Qt::NoButton, held, mods);
}

inline void release(QWidget* w, QPoint at, Qt::KeyboardModifiers mods = Qt::NoModifier,
                    Qt::MouseButton button = Qt::LeftButton) {
    send(w, QEvent::MouseButtonRelease, at, button, Qt::NoButton, mods);
}

inline void click(QWidget* w, QPoint at, Qt::KeyboardModifiers mods = Qt::NoModifier) {
    press(w, at, mods);
    release(w, at, mods);
}

inline void double_click(QWidget* w, QPoint at) {
    press(w, at);
    release(w, at);
    send(w, QEvent::MouseButtonDblClick, at, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    release(w, at);
}

// A drag: press, a run of moves, release. `steps` is how many mouse-move events the gesture
// emits, which is the number of commands a canvas without coalescing would put on the undo stack.
inline void drag(QWidget* w, QPoint from, QPoint to, int steps = 8) {
    press(w, from);
    for (int i = 1; i <= steps; ++i) {
        const QPoint at(from.x() + (to.x() - from.x()) * i / steps,
                        from.y() + (to.y() - from.y()) * i / steps);
        move_to(w, at);
    }
    release(w, to);
}

inline void wheel(QWidget* w, QPoint at, int notches, Qt::KeyboardModifiers mods) {
    const QPointF local(at);
    QWheelEvent event(local, w->mapToGlobal(local), QPoint(0, 0), QPoint(0, notches * 120),
                      Qt::NoButton, mods, Qt::NoScrollPhase, false);
    QApplication::sendEvent(w, &event);
}

inline std::vector<std::string> names(const ui::Selection& s) {
    std::vector<std::string> out;
    for (const ui::ObjectRef& r : s.refs()) {
        out.push_back(std::string(ui::describe(r.kind)) + " " + r.name);
    }
    return out;
}

inline const model::Node* node_of(const model::Model& m, const std::string& name) {
    for (const model::Node& n : m.nodes) {
        if (n.name == name) return &n;
    }
    return nullptr;
}

inline const model::Subnet* subnet_of(const model::Model& m, const std::string& name) {
    for (const model::Subnet& s : m.subnets) {
        if (s.name == name) return &s;
    }
    return nullptr;
}

inline const model::Link* link_of(const model::Model& m, const std::string& name) {
    for (const model::Link& l : m.links) {
        if (l.name == name) return &l;
    }
    return nullptr;
}

}  // namespace netlab::ui::canvas::test
