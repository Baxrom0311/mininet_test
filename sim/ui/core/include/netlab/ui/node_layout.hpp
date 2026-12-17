// Where the inside of a node model is DRAWN, and how wide a packet field is on screen.
//
// WHY THIS IS HERE AND NOT IN THE EDITOR. Computing geometry in the widget would put the one
// part of these editors that can be checked arithmetically behind a `paintEvent`, which is the
// mistake `sim/docs/ui-canvas.md` 3.3 records fixing for `position_of`. It is computed here, over
// the model, with no Qt in sight, so a headless test can ask "which module is at (130, 92) in the
// node model `station`?" and get an answer.
//
// WHERE A MODULE'S POSITION COMES FROM, SINCE 2026-12-17. `model::Module` now carries one -
// `x`, `y` and `has_position`, the centre of its box in these same layout units - and
// `sim/docs/model-authoring.md` 4a is the decision and the reason. This function is therefore no
// longer the only answer; it is the STARTING arrangement:
//
//   * a module the model has placed is drawn where the model says;
//   * a module the model has NOT placed is laid out here, exactly as every module was before -
//     band by kind, column by position in `NodeModel::modules`;
//   * when nothing in the node model is placed, the result is the one this function has always
//     produced, byte for byte, which is what a model read out of a document written before
//     positions existed gets and what `ui::computed_module_positions` hands to an `Arrange`;
//   * when SOME are placed, the block of unplaced ones is translated to sit below the placed
//     ones. A module added to a node model somebody arranged by hand therefore appears in a
//     block of its own under the arrangement - visible, never on top of a neighbour, and in a
//     place a test can name - rather than wherever its column index in a 200-module list falls.
//
// So there is never a module being drawn whose geometry is unknown, which is the invariant 4a
// asks for, and it holds per MODULE and not merely per model.
//
// A PACKET FIELD still has no position: its order in the list IS its position, and half of this
// header could not have had stored geometry without inventing a second, contradictory notion of
// where a field is.
//
// The layout is still a pure function of the model: same model, same boxes, every time, on every
// machine, whatever order the edits were made in. Dragging changes the MODEL (`ui::MoveModule`),
// not a view's private copy of where things are.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "netlab/model/model.hpp"
#include "netlab/ui/packet_commands.hpp"  // FormatWidth
#include "netlab/ui/selection.hpp"        // Point, Rect

namespace netlab::ui {

// The names of the kinds and types, for a combo box and for a diagram's label. They are here
// rather than in the app layer because a view is not the only thing that needs to say "queue":
// a status line reporting a refused edit does too, and two spellings of one kind is a bug a
// test cannot see.
const char* describe(model::ModuleKind k);
const char* describe(model::FieldType t);
const char* describe(model::ConnKind k);

// --- the node diagram ----------------------------------------------------------------------

// How big the boxes are and how far apart, in LAYOUT units. A view scales these; nothing here
// knows about pixels or zoom.
struct NodeLayoutParams {
    double box_width = 132.0;
    double box_height = 46.0;
    double column_gap = 34.0;
    double band_gap = 54.0;
    // How far apart two wires between the SAME pair of modules are drawn. Without it a second
    // stream from a queue to a transmitter is painted exactly on top of the first, and the user
    // cannot see that there are two - which is the whole reason the stream indices are on
    // screen.
    double wire_spacing = 9.0;
    // How far out of the box a self-connection's arc reaches. A module may stream into itself;
    // the engine allows it and the loader does not refuse it.
    double loop_extent = 30.0;
    double padding = 24.0;  // around everything, so `bounds` is never a box with no margin
    bool operator==(const NodeLayoutParams&) const = default;
};

// The five horizontal bands, top to bottom. `sim/docs/spec-ui.md` 4.2 fixes the two ends -
// "receivers at the bottom, transmitters at the top is a convention, not a rule" - and the three
// in between follow the packet's path through the node: a generator feeds the stack that ends at
// a transmitter, a sink consumes what arrived through a receiver, and a processor or a queue can
// be in either path, so it goes in the middle.
inline constexpr int kBandCount = 5;
int band_of(model::ModuleKind k);
const char* describe_band(int band);

// `ui::LayoutMode`, which both editors' layouts take, is in `selection.hpp` beside `Point`.

// One module's box.
struct ModuleBox {
    std::string name;
    model::ModuleKind kind = model::ModuleKind::Processor;
    int band = 0;    // 0 is the top band, by kind. Meaningful whether or not the module is placed.
    // The column the layout engine gave it, 0 being the leftmost of that band. It is where the
    // box actually IS only when `placed` is false; a placed module keeps it so that a view can
    // still say which column the engine would have used.
    int column = 0;
    Rect box;
    // True when `box` came from `Module::x`/`Module::y` rather than from the band layout.
    bool placed = false;
    Point centre() const { return Point{(box.x0 + box.x1) / 2.0, (box.y0 + box.y1) / 2.0}; }
    bool operator==(const ModuleBox&) const = default;
};

// A connection, as a line to draw. `Segment` is two straight pieces a->via->b, which is one
// straight line when `via` is their midpoint; `Loop` is an arc out of the right-hand side of one
// box and back into it.
enum class WireShape : std::uint8_t { Segment = 0, Loop };

struct WireRoute {
    std::string name;
    model::ConnKind kind = model::ConnKind::Stream;
    WireShape shape = WireShape::Segment;
    // The ends, ON THE BOUNDARIES of the two boxes rather than at their centres, so a wire does
    // not run across the box it starts in.
    Point a;
    Point b;
    Point via;
    // What is written on it: `0 -> 1` for a stream, `bits sent -> load` for a statistic wire.
    // The two are deliberately different text as well as different ink: a stream index and a
    // statistic name are not the same kind of thing, and a diagram that drew them alike would
    // be hiding the distinction the format makes.
    std::string label;
    // False when one of the two ends names no module of this node model - which the validator
    // refuses, and which an editor holds for the moment between two commands. Such a wire has
    // no position at all (`a`, `b` and `via` are left at the origin) and a view must not draw
    // it; it is still in this list, because a connection the user cannot see is a connection
    // they cannot delete.
    bool resolved = true;
    bool operator==(const WireRoute&) const = default;
};

struct NodeLayout {
    // In `NodeModel::modules` order, which is the order the file holds and the writer preserves:
    // `sim/modules/model/src/writer.cpp` sorts only `NamedValue` lists, so a save and a reload
    // do not move a box.
    std::vector<ModuleBox> modules;
    // In `NodeModel::connections` order.
    std::vector<WireRoute> wires;
    // Everything, padded. Never empty, so a view can divide by its width.
    Rect bounds;
    // The node model named is not in the document at all. The layout is then empty and a view
    // shows nothing rather than guessing.
    bool missing = false;
    // How many boxes came from the model's own coordinates and how many from the band layout.
    // They sum to `modules.size()`. A view reads `placed == 0` as "this diagram is entirely the
    // computed arrangement", which is the only state in which the band guides mean anything -
    // five horizontal bands drawn across a hand-arranged diagram would be furniture describing
    // a layout that is not on screen.
    std::size_t placed = 0;
    std::size_t unplaced = 0;
    bool operator==(const NodeLayout&) const = default;
};

// The whole diagram in ONE pass over the node model, with one index over its modules.
//
// The per-wire alternative is nodes x links all over again: resolving both ends of every
// connection with a linear search is modules x connections, which on a node model with a
// thousand of each is a million string compares per repaint. See `sim/docs/ui-node.md` 7 for
// what it measured at.
NodeLayout layout_of_node_model(const model::Model& m, const std::string& node_model,
                                const NodeLayoutParams& params = {},
                                LayoutMode mode = LayoutMode::Stored);

// Where the layout engine would put every module of `node_model` if nothing were placed, as the
// CENTRE of each box, in `NodeModel::modules` order. Empty when there is no such node model.
//
// This is the one function that turns the computed arrangement into something that can be
// STORED, and it is deliberately separate from the mutation: nothing in `sim/ui/core` hands an
// editor a non-const `model::Model`, so a caller that wants these written into the document
// either runs `ui::ArrangeNodeModel` or is `ui::Document` giving a freshly read model the
// arrangement it has none of.
std::vector<Point> computed_module_positions(const model::Model& m, const std::string& node_model,
                                             const NodeLayoutParams& params = {});

// The module whose box contains `p`, if any. First in list order, which is also the only one:
// every module gets a column of its own, so the boxes do not overlap.
std::optional<std::string> module_at(const NodeLayout& l, Point p);

// The connection whose line passes within `tolerance` of `p`, nearest first. A box beats a wire,
// which is the project canvas's rule (`ui::hit_test_all`) and for the same reason: a line that
// merely passes nearby is not what the user was aiming at.
std::optional<std::string> wire_at(const NodeLayout& l, Point p, double tolerance);

// --- the packet format ---------------------------------------------------------------------

// One field's box in the stack. `bits` is what the field contributes to the header, which for a
// `Packet` field is the width of the format it carries and not the field's own `bits` (which the
// format fixes at zero).
struct FieldBox {
    std::string name;
    model::FieldType type = model::FieldType::Integer;
    std::uint64_t bits = 0;
    // A variable-length `Bytes` field, or a carried format that holds one: `bits` is then the
    // FIXED part and the field is as long as the packet turns out to be.
    bool variable = false;
    // The carried format contains itself. The validator refuses such a document; an editor holds
    // one between the two commands that make and break it, and must draw it rather than hang.
    bool cyclic = false;
    // The carried format is not in the document. It contributes no width, which is what
    // `format_width` does with it too.
    bool unresolved = false;
    // The fraction of the widest field in the format this field's width is, in (0, 1]. It is a
    // RATIO and not a pixel count because the widest field decides the scale, and a view that
    // worked in pixels would have to be told the window size to compute it.
    double share = 0.0;
    bool operator==(const FieldBox&) const = default;
};

struct FormatLayout {
    std::vector<FieldBox> fields;  // in `PacketFormat::fields` order, which is header order
    // The whole format, exactly as `ui::format_width` reports it: the fixed width in bits,
    // whether it is variable length (so `bits` is the fixed part only) and whether it contains
    // itself.
    FormatWidth total;
    bool missing = false;  // no such format in the document
    bool operator==(const FormatLayout&) const = default;
};

// The field stack of one packet format, with every carried format's width worked out ONCE.
//
// `format_width` is a walk over the whole format graph, so calling it per field is that walk per
// field: a header of 500 `Packet` fields in a document of 500 formats is 250 000 format visits
// for one repaint. The widths of the formats this one carries are computed here in one pass and
// shared between the fields that carry them.
FormatLayout layout_of_packet_format(const model::Model& m, const std::string& packet_format);

}  // namespace netlab::ui
