#pragma once
// What every test in this directory needs: a document with the shape that catches mistakes, a
// frame host, a window with both editors in it, and a way to send the pointer somewhere.
//
// The gestures are driven by REAL Qt events, sent to the view's viewport through
// `QApplication::sendEvent`, which is where a `QAbstractScrollArea` receives them - the event
// filter the scroll area installs on its viewport is what forwards them to its own
// `mousePressEvent` and friends. Calling those handlers directly would test the handlers and not
// the editor, and would skip the thing most likely to be wrong: which pixel the event carries.
#include <QApplication>
#include <QMouseEvent>
#include <QPoint>
#include <QPointF>
#include <QWheelEvent>
#include <QTabWidget>
#include <QWidget>
#include <catch2/catch_test_macros.hpp>
#include <string>
#include <vector>

#include "netlab/model/model.hpp"
#include "netlab/ui/frame/host.hpp"
#include "netlab/ui/frame/main_window.hpp"
#include "netlab/ui/node/node_editor.hpp"
#include "netlab/ui/node/packet_format_editor.hpp"

namespace netlab::ui::node::test {

namespace frame = netlab::ui::frame;

inline model::Module module_of(const char* name, model::ModuleKind kind,
                               const char* process_model = "") {
    model::Module m;
    m.name = name;
    m.kind = kind;
    m.process_model = process_model;
    return m;
}

inline model::Connection stream(const char* name, const char* src, std::int32_t si,
                                const char* dst, std::int32_t di) {
    model::Connection c;
    c.name = name;
    c.kind = model::ConnKind::Stream;
    c.src_module = src;
    c.src_index = si;
    c.dst_module = dst;
    c.dst_index = di;
    return c;
}

inline model::Connection stat_wire(const char* name, const char* src, const char* ss,
                                   const char* dst, const char* ds) {
    model::Connection c;
    c.name = name;
    c.kind = model::ConnKind::StatWire;
    c.src_module = src;
    c.dst_module = dst;
    c.src_stat = ss;
    c.dst_stat = ds;
    return c;
}

inline model::PacketField int_field(const char* name, std::uint32_t bits) {
    model::PacketField f;
    f.name = name;
    f.type = model::FieldType::Integer;
    f.bits = bits;
    return f;
}

inline model::PacketField bytes_field(const char* name, std::uint32_t bits) {
    model::PacketField f;
    f.name = name;
    f.type = model::FieldType::Bytes;
    f.bits = bits;
    return f;
}

inline model::PacketField packet_field(const char* name, const char* ref) {
    model::PacketField f;
    f.name = name;
    f.type = model::FieldType::Packet;
    f.bits = 0;
    f.format_ref = ref;
    return f;
}

// A document that is VALID - `model::validate` accepts it, so it can be written as a `.nlm` and
// opened by the real application - and that has one of each trap in it:
//
//   * `station`, a node model with a module in every band, both kinds of wire, and a module
//     (`tx`) that a LINK names as its port, which is what makes `SetModuleKind`'s `InUse`
//     refusal reachable from the interface;
//   * `router`, a second node model with a module of the same name as one of station's (`mac`),
//     so a rename that followed into the wrong instance would be caught;
//   * `eth_frame`, a fixed header; `ip_datagram`, a variable-length one; `tunnel`, one that
//     carries another format.
inline model::Model project() {
    model::Model m;
    m.name = "node_sample";

    model::ProcessModel mac_proc;
    mac_proc.name = "eth_mac";
    m.process_models.push_back(mac_proc);
    model::ProcessModel rte;
    rte.name = "ip_rte";
    m.process_models.push_back(rte);

    model::PacketFormat eth;
    eth.name = "eth_frame";
    eth.fields = {int_field("dst", 48), int_field("src", 48), int_field("type", 16),
                  bytes_field("payload", 8 * 46)};
    m.packet_formats.push_back(eth);
    model::PacketFormat ip;
    ip.name = "ip_datagram";
    ip.fields = {int_field("version", 4), int_field("hlen", 4), int_field("length", 16),
                 bytes_field("payload", 0)};
    m.packet_formats.push_back(ip);
    model::PacketFormat tunnel;
    tunnel.name = "tunnel";
    tunnel.fields = {int_field("tag", 8), packet_field("inner", "eth_frame")};
    m.packet_formats.push_back(tunnel);

    model::NodeModel station;
    station.name = "station";
    station.modules = {module_of("tx", model::ModuleKind::Transmitter),
                       module_of("rx", model::ModuleKind::Receiver),
                       module_of("mac", model::ModuleKind::Processor, "eth_mac"),
                       module_of("queue", model::ModuleKind::Queue),
                       module_of("gen", model::ModuleKind::Generator, "ip_rte"),
                       module_of("drain", model::ModuleKind::Sink)};
    station.modules[3].attrs = {
        model::NamedValue{"capacity", model::Value::integer(100)},
        model::NamedValue{"discipline", model::Value::string("fifo")},
        model::NamedValue{"service rate", model::Value::real(1.0e6)},
        model::NamedValue{"drop tail", model::Value::boolean(true)}};
    station.connections = {stream("mac_tx", "mac", 0, "tx", 0),
                           stream("rx_mac", "rx", 0, "mac", 1),
                           stream("gen_queue", "gen", 0, "queue", 0),
                           stream("queue_mac", "queue", 0, "mac", 2),
                           stream("mac_drain", "mac", 1, "drain", 0),
                           stat_wire("queue_load", "queue", "queue size", "mac", "offered load")};
    m.node_models.push_back(station);

    model::NodeModel router;
    router.name = "router";
    router.modules = {module_of("rx2", model::ModuleKind::Receiver),
                      module_of("tx2", model::ModuleKind::Transmitter),
                      module_of("mac", model::ModuleKind::Processor, "ip_rte")};
    router.connections = {stream("rx2_mac", "rx2", 0, "mac", 0),
                          stream("mac_tx2", "mac", 0, "tx2", 0)};
    m.node_models.push_back(router);

    model::LinkModel ptp;
    ptp.name = "ptp";
    ptp.rate_bps = 1.0e8;
    m.link_models.push_back(ptp);

    model::Node n1;
    n1.name = "n1";
    n1.node_model = "station";
    m.nodes.push_back(n1);
    model::Node n2;
    n2.name = "n2";
    n2.node_model = "router";
    n2.x = 200.0;
    m.nodes.push_back(n2);

    model::Link l;
    l.name = "l1";
    l.link_model = "ptp";
    l.a = "n1";
    l.a_module = "tx";  // a transmitter, which is the only thing a link's port may be
    l.b = "n2";
    l.b_module = "rx2";
    m.links.push_back(l);
    return m;
}

// The host, the window and the editors, in the order `sim/docs/ui-frame.md` 3.2 requires: the
// host is constructed first and outlives the window, so a widget destructor can never run
// against a host that has already gone.
class Fixture {
public:
    explicit Fixture(model::Model m = project())
        : host_(ui::Document{std::move(m)}), window_(host_) {
        node_ = new NodeEditor(host_);
        packet_ = new PacketFormatEditor(host_);
        window_.add_editor(node_);
        window_.add_editor(packet_);
        window_.resize(1200, 800);
        window_.show();
        QApplication::processEvents();
        // Both tabs are brought to the front once, so that both pages get a real geometry. A
        // `QTabWidget` lays a page out when it becomes current, and a page that has never been
        // current is still at its default size - which would make every pixel measurement in
        // these tests arithmetic over a window nobody ever saw.
        show_tab(packet_);
        show_tab(node_);
    }

    // Brings one editor's tab to the front, the way clicking its tab does.
    void show_tab(QWidget* editor) {
        QTabWidget* tabs = window_.findChild<QTabWidget*>();
        REQUIRE(tabs != nullptr);
        tabs->setCurrentWidget(editor);
        QApplication::processEvents();
    }

    frame::FrameHost& host() { return host_; }
    frame::MainWindow& window() { return window_; }
    NodeEditor* node() const { return node_; }
    PacketFormatEditor* packet() const { return packet_; }
    NodeDiagram* diagram() const { return node_->diagram(); }
    FieldStack* stack() const { return packet_->stack(); }
    const model::Model& model() const { return host_.model(); }
    const ui::Document& document() const { return host_.document(); }

    // Where a module's box is on screen, rounded to a pixel.
    QPoint pixel_of(const std::string& module) const {
        const std::optional<QPoint> at = diagram()->pixel_of_module(module);
        REQUIRE(at.has_value());
        return *at;
    }

private:
    frame::FrameHost host_;
    frame::MainWindow window_;
    NodeEditor* node_ = nullptr;
    PacketFormatEditor* packet_ = nullptr;
};

// --- real events -------------------------------------------------------------------------

inline void send(QWidget* w, QEvent::Type type, QPoint at, Qt::MouseButton button,
                 Qt::MouseButtons buttons, Qt::KeyboardModifiers mods) {
    const QPointF local(at);
    QMouseEvent event(type, local, local, w->mapToGlobal(local), button, buttons, mods);
    QApplication::sendEvent(w, &event);
}

inline void press(QWidget* w, QPoint at, Qt::KeyboardModifiers mods = Qt::NoModifier) {
    send(w, QEvent::MouseButtonPress, at, Qt::LeftButton, Qt::LeftButton, mods);
}

inline void move_to(QWidget* w, QPoint at, Qt::MouseButtons held = Qt::LeftButton) {
    send(w, QEvent::MouseMove, at, Qt::NoButton, held, Qt::NoModifier);
}

inline void release(QWidget* w, QPoint at) {
    send(w, QEvent::MouseButtonRelease, at, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
}

inline void click_point(QWidget* w, QPoint at) {
    press(w, at);
    release(w, at);
}

inline void double_click(QWidget* w, QPoint at) {
    press(w, at);
    release(w, at);
    send(w, QEvent::MouseButtonDblClick, at, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    release(w, at);
}

// A drag: press, a run of moves, release. `steps` is how many mouse-move events the gesture
// emits, which is how many undo entries an editor without a one-gesture-one-command rule would
// leave behind.
//
// `mods` are the modifiers held AT THE PRESS, because that is where the view decides what the
// gesture is: a plain drag of a module moves it and Shift held draws a connection.
inline void drag(QWidget* w, QPoint from, QPoint to, int steps = 8,
                 Qt::KeyboardModifiers mods = Qt::NoModifier) {
    press(w, from, mods);
    for (int i = 1; i <= steps; ++i) {
        move_to(w, QPoint(from.x() + (to.x() - from.x()) * i / steps,
                          from.y() + (to.y() - from.y()) * i / steps));
    }
    release(w, to);
}

// The drag that draws a wire, spelled out so that a test says what gesture it is making.
inline void connect_drag(QWidget* w, QPoint from, QPoint to, int steps = 8) {
    drag(w, from, to, steps, Qt::ShiftModifier);
}

inline const model::NodeModel* node_model_of(const model::Model& m, const std::string& name) {
    for (const model::NodeModel& nm : m.node_models) {
        if (nm.name == name) return &nm;
    }
    return nullptr;
}

inline const model::Module* module_in(const model::Model& m, const std::string& nm,
                                      const std::string& module) {
    const model::NodeModel* found = node_model_of(m, nm);
    if (found == nullptr) return nullptr;
    for (const model::Module& mod : found->modules) {
        if (mod.name == module) return &mod;
    }
    return nullptr;
}

inline const model::Connection* connection_in(const model::Model& m, const std::string& nm,
                                              const std::string& name) {
    const model::NodeModel* found = node_model_of(m, nm);
    if (found == nullptr) return nullptr;
    for (const model::Connection& c : found->connections) {
        if (c.name == name) return &c;
    }
    return nullptr;
}

inline const model::PacketFormat* format_of(const model::Model& m, const std::string& name) {
    for (const model::PacketFormat& pf : m.packet_formats) {
        if (pf.name == name) return &pf;
    }
    return nullptr;
}

inline std::vector<std::string> field_names(const model::Model& m, const std::string& format) {
    std::vector<std::string> out;
    if (const model::PacketFormat* pf = format_of(m, format); pf != nullptr) {
        for (const model::PacketField& f : pf->fields) out.push_back(f.name);
    }
    return out;
}

}  // namespace netlab::ui::node::test
