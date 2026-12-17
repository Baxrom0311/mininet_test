#include "netlab/ui/node_layout.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <optional>
#include <string_view>
#include <utility>

#include "edit_detail.hpp"

namespace netlab::ui {
namespace {

using model::Model;

// The point on `box`'s boundary along the ray from its centre towards `towards`. A wire drawn
// between two box CENTRES runs across both boxes; this is what moves its ends out to the edges.
Point on_boundary(const Rect& box, Point towards) {
    const Point c{(box.x0 + box.x1) / 2.0, (box.y0 + box.y1) / 2.0};
    const double dx = towards.x - c.x;
    const double dy = towards.y - c.y;
    const double hx = (box.x1 - box.x0) / 2.0;
    const double hy = (box.y1 - box.y0) / 2.0;
    if (std::abs(dx) < 1e-12 && std::abs(dy) < 1e-12) return c;
    // The ray leaves through whichever side it reaches first.
    double scale = 0.0;
    if (std::abs(dx) < 1e-12) {
        scale = hy / std::abs(dy);
    } else if (std::abs(dy) < 1e-12) {
        scale = hx / std::abs(dx);
    } else {
        scale = std::min(hx / std::abs(dx), hy / std::abs(dy));
    }
    return Point{c.x + dx * scale, c.y + dy * scale};
}

// The unordered pair of module names a connection is drawn between, so that A->B and B->A share
// one lane and their offsets separate them instead of overlapping.
//
// Views, not strings: this is the key of a map with an entry per connection, and a node model
// with a thousand connections in it would otherwise copy two thousand strings per repaint. The
// views point into the node model's own connection list, which nothing in this function changes.
using Lane = std::pair<std::string_view, std::string_view>;

Lane lane_of(const model::Connection& c) {
    return c.src_module <= c.dst_module ? Lane{c.src_module, c.dst_module}
                                        : Lane{c.dst_module, c.src_module};
}

std::string stream_label(const model::Connection& c) {
    // The indices, which `sim/docs/spec-ui.md` 4.2 asks for by name: getting a stream index
    // wrong is the most common way to build a node model that compiles and does nothing, so it
    // is on the wire and not only in a table.
    return std::to_string(c.src_index) + " \xe2\x86\x92 " + std::to_string(c.dst_index);
}

std::string stat_label(const model::Connection& c) {
    return c.src_stat + " \xe2\x86\x92 " + c.dst_stat;
}

void grow(Rect* r, Point p) {
    r->x0 = std::min(r->x0, p.x);
    r->y0 = std::min(r->y0, p.y);
    r->x1 = std::max(r->x1, p.x);
    r->y1 = std::max(r->y1, p.y);
}

}  // namespace

const char* describe(model::ModuleKind k) {
    switch (k) {
        case model::ModuleKind::Processor: return "processor";
        case model::ModuleKind::Queue: return "queue";
        case model::ModuleKind::Transmitter: return "transmitter";
        case model::ModuleKind::Receiver: return "receiver";
        case model::ModuleKind::Generator: return "generator";
        case model::ModuleKind::Sink: return "sink";
        case model::ModuleKind::Other: return "other";
    }
    return "unknown";  // a kind no enumerator names: a document the validator refuses
}

const char* describe(model::FieldType t) {
    switch (t) {
        case model::FieldType::Integer: return "integer";
        case model::FieldType::Float: return "float";
        case model::FieldType::Bytes: return "bytes";
        case model::FieldType::Packet: return "packet";
    }
    return "unknown";
}

const char* describe(model::ConnKind k) {
    switch (k) {
        case model::ConnKind::Stream: return "packet stream";
        case model::ConnKind::StatWire: return "statistic wire";
    }
    return "unknown";
}

int band_of(model::ModuleKind k) {
    switch (k) {
        case model::ModuleKind::Transmitter: return 0;
        case model::ModuleKind::Generator: return 1;
        case model::ModuleKind::Processor:
        case model::ModuleKind::Queue:
        case model::ModuleKind::Other: return 2;
        case model::ModuleKind::Sink: return 3;
        case model::ModuleKind::Receiver: return 4;
    }
    return 2;  // an unknown kind goes in the middle rather than nowhere
}

const char* describe_band(int band) {
    switch (band) {
        case 0: return "transmitters";
        case 1: return "generators";
        case 2: return "processors and queues";
        case 3: return "sinks";
        case 4: return "receivers";
        default: return "";
    }
}

NodeLayout layout_of_node_model(const Model& m, const std::string& node_model,
                                const NodeLayoutParams& params, LayoutMode mode) {
    NodeLayout out;
    const model::NodeModel* nm = detail::find_by_name(m.node_models, node_model);
    if (nm == nullptr) {
        out.missing = true;
        out.bounds = Rect{0.0, 0.0, params.box_width, params.box_height};
        return out;
    }

    // --- the boxes -----------------------------------------------------------------------
    //
    // Two passes, and the first is the arrangement this function has always produced: band by
    // kind, column by position in `NodeModel::modules`. Bands are LEFT-ALIGNED rather than
    // centred, and that is a choice for stability over prettiness: a centred band moves every
    // box in it when a module is added, and a user who adds a twelfth processor does not expect
    // the other eleven to slide.
    //
    // The column counter advances for EVERY module, placed or not, so that the computed
    // arrangement a module would get does not change when a neighbour is dragged. Without that,
    // dragging one box would slide every unplaced box in its band - a view that rearranges
    // itself in answer to an edit somewhere else is exactly what stored positions are for.
    int next_column[kBandCount] = {};
    out.modules.reserve(nm->modules.size());
    for (const model::Module& mod : nm->modules) {
        const int band = band_of(mod.kind);
        const int column = next_column[band]++;
        ModuleBox b;
        b.name = mod.name;
        b.kind = mod.kind;
        b.band = band;
        b.column = column;
        b.box.x0 = static_cast<double>(column) * (params.box_width + params.column_gap);
        b.box.y0 = static_cast<double>(band) * (params.box_height + params.band_gap);
        b.box.x1 = b.box.x0 + params.box_width;
        b.box.y1 = b.box.y0 + params.box_height;
        // GUARD ONE, of the three `sim/docs/ui-canvas.md` 3.9 records. A coordinate out of a
        // document can be NaN or an infinity; such a module is treated as UNPLACED and laid out
        // by the engine, so it is still drawn, still selectable and still something the user can
        // place properly. Culling it - the canvas's answer for a node - is not available here:
        // the diagram is the only handle a module has, so a module that cannot be clicked is a
        // module that cannot be renamed or deleted either.
        b.placed = mode == LayoutMode::Stored && mod.has_position &&
                   std::isfinite(mod.x) && std::isfinite(mod.y);
        out.modules.push_back(std::move(b));
        if (out.modules.back().placed) {
            ++out.placed;
        } else {
            ++out.unplaced;
        }
    }

    // The second pass only happens when something is placed, so a node model nobody has arranged
    // comes out of here EXACTLY as it did before positions existed - which is what a document
    // written by an older build is given, and what `Arrange` writes back.
    if (out.placed > 0) {
        // Where the placed boxes are, and where the computed block of unplaced ones would be.
        Rect placed_bounds{0.0, 0.0, 0.0, 0.0};
        Rect block{0.0, 0.0, 0.0, 0.0};
        bool have_placed = false, have_block = false;
        for (std::size_t i = 0; i < out.modules.size(); ++i) {
            ModuleBox& b = out.modules[i];
            if (b.placed) {
                const model::Module& mod = nm->modules[i];
                const double hx = params.box_width / 2.0;
                const double hy = params.box_height / 2.0;
                // GUARD TWO. A finite coordinate a very long way out is the worse of the two,
                // because such a document is VALID - the validator asks a coordinate to be
                // finite and nothing else - and one module at 1e300 would put the diagram's
                // bounds, and so the view's scroll range and its origin, out where nothing else
                // on the sheet can be reached. It is CLAMPED rather than dropped, so the module
                // is drawn at the far edge of what a pointer can reach and can be dragged back.
                const double cx = std::clamp(mod.x, -kLayoutCoordLimit, kLayoutCoordLimit);
                const double cy = std::clamp(mod.y, -kLayoutCoordLimit, kLayoutCoordLimit);
                b.box = Rect{cx - hx, cy - hy, cx + hx, cy + hy};
                if (!have_placed) {
                    placed_bounds = b.box;
                    have_placed = true;
                } else {
                    grow(&placed_bounds, Point{b.box.x0, b.box.y0});
                    grow(&placed_bounds, Point{b.box.x1, b.box.y1});
                }
            } else if (!have_block) {
                block = b.box;
                have_block = true;
            } else {
                grow(&block, Point{b.box.x0, b.box.y0});
                grow(&block, Point{b.box.x1, b.box.y1});
            }
        }
        // The unplaced block goes BELOW the arrangement, keeping its own internal layout. A
        // module nobody has placed yet reads as exactly that: it is in the engine's bands, in a
        // block of its own, under the part of the diagram the author built.
        if (have_block && have_placed) {
            const double dx = placed_bounds.x0 - block.x0;
            const double dy = placed_bounds.y1 + params.band_gap * 2.0 - block.y0;
            for (ModuleBox& b : out.modules) {
                if (b.placed) continue;
                b.box.x0 += dx;
                b.box.x1 += dx;
                b.box.y0 += dy;
                b.box.y1 += dy;
            }
        }
    }

    // --- the wires -----------------------------------------------------------------------
    //
    // Indexed, not searched: resolving both ends of every connection with a linear scan is
    // modules x connections.
    const detail::ByName<ModuleBox> boxes(out.modules);
    std::map<Lane, int> lane_total;
    for (const model::Connection& c : nm->connections) ++lane_total[lane_of(c)];
    std::map<Lane, int> lane_next;

    out.wires.reserve(nm->connections.size());
    for (const model::Connection& c : nm->connections) {
        WireRoute w;
        w.name = c.name;
        w.kind = c.kind;
        w.label = c.kind == model::ConnKind::Stream ? stream_label(c) : stat_label(c);
        const ModuleBox* src = boxes.get(c.src_module);
        const ModuleBox* dst = boxes.get(c.dst_module);
        if (src == nullptr || dst == nullptr) {
            w.resolved = false;
            out.wires.push_back(std::move(w));
            continue;
        }
        const auto lane = lane_of(c);
        const int ordinal = lane_next[lane]++;
        const int total = lane_total[lane];

        if (src == dst) {
            // A module streaming into itself. The arc leaves the right-hand side and comes
            // back, one step further out for each extra loop on the same module.
            w.shape = WireShape::Loop;
            const double reach = params.loop_extent * static_cast<double>(ordinal + 1);
            const double y_top = src->box.y0 + (src->box.y1 - src->box.y0) * 0.25;
            const double y_bottom = src->box.y0 + (src->box.y1 - src->box.y0) * 0.75;
            w.a = Point{src->box.x1, y_top};
            w.b = Point{src->box.x1, y_bottom};
            w.via = Point{src->box.x1 + reach, (y_top + y_bottom) / 2.0};
            out.wires.push_back(std::move(w));
            continue;
        }

        const Point c1 = src->centre();
        const Point c2 = dst->centre();
        // The offset is measured along the perpendicular of the LANE's own direction - the
        // ordered pair `lane_of` produced - and not of this connection's src->dst. Otherwise a
        // wire drawn the other way round gets its perpendicular negated as well as its offset,
        // the two cancel, and it lands exactly on top of a wire it was meant to be beside. That
        // happened: a queue->transmitter stream and a transmitter->queue statistic wire in a
        // three-wire lane came out at the same place.
        const bool forward = c.src_module == lane.first;
        const double dx = forward ? c2.x - c1.x : c1.x - c2.x;
        const double dy = forward ? c2.y - c1.y : c1.y - c2.y;
        const double len = std::sqrt(dx * dx + dy * dy);
        // Centred on the lane: with one wire the offset is zero and the line is straight.
        const double offset =
            (static_cast<double>(ordinal) - static_cast<double>(total - 1) / 2.0) *
            params.wire_spacing;
        Point mid{(c1.x + c2.x) / 2.0, (c1.y + c2.y) / 2.0};
        if (len > 1e-12) {
            mid.x += (-dy / len) * offset;
            mid.y += (dx / len) * offset;
        }
        w.via = mid;
        w.a = on_boundary(src->box, mid);
        w.b = on_boundary(dst->box, mid);
        out.wires.push_back(std::move(w));
    }

    // --- the bounds ----------------------------------------------------------------------

    if (out.modules.empty()) {
        out.bounds = Rect{0.0, 0.0, params.box_width, params.box_height};
    } else {
        out.bounds = out.modules.front().box;
        for (const ModuleBox& b : out.modules) {
            grow(&out.bounds, Point{b.box.x0, b.box.y0});
            grow(&out.bounds, Point{b.box.x1, b.box.y1});
        }
        for (const WireRoute& w : out.wires) {
            if (!w.resolved) continue;
            grow(&out.bounds, w.a);
            grow(&out.bounds, w.b);
            grow(&out.bounds, w.via);
        }
    }
    out.bounds.x0 -= params.padding;
    out.bounds.y0 -= params.padding;
    out.bounds.x1 += params.padding;
    out.bounds.y1 += params.padding;
    return out;
}

std::vector<Point> computed_module_positions(const Model& m, const std::string& node_model,
                                             const NodeLayoutParams& params) {
    const NodeLayout l = layout_of_node_model(m, node_model, params, LayoutMode::Computed);
    std::vector<Point> out;
    if (l.missing) return out;
    out.reserve(l.modules.size());
    for (const ModuleBox& b : l.modules) out.push_back(b.centre());
    return out;
}

std::optional<std::string> module_at(const NodeLayout& l, Point p) {
    for (const ModuleBox& b : l.modules) {
        if (b.box.contains(p)) return b.name;
    }
    return std::nullopt;
}

std::optional<std::string> wire_at(const NodeLayout& l, Point p, double tolerance) {
    // Squared distances throughout: `distance_to_segment` returns one, and a square root per
    // wire per click buys nothing when all that is wanted is the nearest.
    const double limit = tolerance * tolerance;
    double best = 0.0;
    std::optional<std::string> found;
    for (const WireRoute& w : l.wires) {
        if (!w.resolved) continue;
        const double d = std::min(distance_to_segment(p, w.a, w.via),
                                  distance_to_segment(p, w.via, w.b));
        if (d > limit) continue;
        // Strictly nearer, so the FIRST of two coincident wires wins rather than the last -
        // which keeps the answer independent of where in the list an undo put them back.
        if (!found.has_value() || d < best) {
            best = d;
            found = w.name;
        }
    }
    return found;
}

FormatLayout layout_of_packet_format(const Model& m, const std::string& packet_format) {
    FormatLayout out;
    const model::PacketFormat* pf = detail::find_by_name(m.packet_formats, packet_format);
    if (pf == nullptr) {
        out.missing = true;
        return out;
    }
    // Every format's width, worked out once for the whole document rather than once per field:
    // `format_width` walks the format graph, so a header of 500 carried formats would walk it
    // 500 times.
    //
    // It is SKIPPED outright for a format that carries nothing, and that is not a micro-saving:
    // both `format_widths` and the index below are passes over every format in the document,
    // and most headers carry no sub-format at all. Measured on a document of 2000 formats in
    // the development build, dropping the two of them took one notification of this editor from
    // 10.5 ms to 3.6 ms (`sim/docs/ui-node.md` 7.2).
    bool carries = false;
    for (const model::PacketField& f : pf->fields) {
        if (f.type == model::FieldType::Packet) {
            carries = true;
            break;
        }
    }
    std::vector<FormatWidth> all;
    std::optional<detail::ByName<model::PacketFormat>> index;
    if (carries) {
        all = format_widths(m);
        index.emplace(m.packet_formats);
        // This format's own width comes OUT of that walk, and TWO independent reviews of this
        // file arrived at that one line for two different reasons - both of them kept here,
        // because either one alone makes the fix look smaller than it is.
        //
        // CORRECTNESS: two calls are two walks, and two walks of a format graph that has a CYCLE
        // in it are two answers - the one on the ruler and the ones in the boxes - which is a
        // diagram contradicting itself. `format_width` seeds the shared memo from the format
        // asked for and `format_widths` from the first format of the document; inside a cycle the
        // seeding order decides which member accumulates the other's bits, because a back edge
        // contributes nothing while a `Done` child contributes everything.
        // COST: it was the same walk over the same graph a second time, with its own index - on a
        // document holding a chain of 20000 formats, 153 ms of the layout's 282
        // (`sim/docs/ui-node.md` 7.4).
        //
        // One pass, one answer, and the rule is still spelt once, in `walk_from`.
        out.total = all[index->index_of(packet_format)];
    } else {
        // No `Packet` field, so nothing is carried and no graph is walked: the width is the sum
        // of this format's own fields, which `format_width` does without building an index.
        out.total = format_width(m, packet_format);
    }

    out.fields.reserve(pf->fields.size());
    std::uint64_t widest = 0;
    for (const model::PacketField& f : pf->fields) {
        FieldBox b;
        b.name = f.name;
        b.type = f.type;
        if (f.type == model::FieldType::Packet) {
            const std::size_t j = index->index_of(f.format_ref);
            if (j == m.packet_formats.size()) {
                b.unresolved = true;
            } else {
                b.bits = all[j].bits;
                b.variable = all[j].variable;
                b.cyclic = all[j].cyclic;
            }
        } else if (f.type == model::FieldType::Bytes && f.bits == 0) {
            b.variable = true;  // the rest of the packet, whatever it turns out to be
        } else {
            b.bits = f.bits;
        }
        widest = std::max(widest, b.bits);
        out.fields.push_back(std::move(b));
    }
    // The share is against the WIDEST field, not against the total: a 48-bit address beside a
    // 1-bit flag is the comparison the drawing is for, and dividing by the total would make
    // every field of a long header a sliver.
    for (FieldBox& b : out.fields) {
        if (widest == 0) {
            b.share = 1.0;  // nothing has any width: all the boxes are the same
        } else {
            b.share = static_cast<double>(b.bits) / static_cast<double>(widest);
        }
    }
    return out;
}

}  // namespace netlab::ui
