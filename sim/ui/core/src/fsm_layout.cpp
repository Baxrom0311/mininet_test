#include "netlab/ui/fsm_layout.hpp"

#include <algorithm>
#include <cmath>
#include <deque>
#include <map>
#include <utility>
#include <vector>

namespace netlab::ui {
namespace {

constexpr const char* kDefaultCondition = "default";
constexpr std::size_t kNpos = static_cast<std::size_t>(-1);

// The one place that decides what a condition MEANS to the engine, so that the diagram, the
// warnings and the order list cannot disagree about it. `FsmEngine::compile` is the authority:
// "default" is kept out of the state's evaluation list and used as the fallback; an empty
// condition compiles to no predicate at all, which `choose` reads as true.
FsmRole role_of(const std::string& condition) {
    if (condition == kDefaultCondition) return FsmRole::Default;
    if (condition.empty()) return FsmRole::Always;
    return FsmRole::Ordered;
}

struct Vec {
    double x = 0.0, y = 0.0;
};

Vec sub(Point a, Point b) { return Vec{a.x - b.x, a.y - b.y}; }
double length(Vec v) { return std::sqrt(v.x * v.x + v.y * v.y); }

// A unit vector, or (1, 0) when there is no direction to speak of. The fallback is never used by
// a layout this file produces - no two states share a position - but a zero-length normalise is
// a NaN that would spread into every coordinate downstream, and the view casts coordinates to
// pixels.
Vec unit(Vec v) {
    const double len = length(v);
    if (!(len > 1e-9)) return Vec{1.0, 0.0};
    return Vec{v.x / len, v.y / len};
}

Point offset(Point p, Vec v, double by) { return Point{p.x + v.x * by, p.y + v.y * by}; }

using NameIndex = std::map<std::string, std::size_t, std::less<>>;

std::size_t find_state(const NameIndex& names, const std::string& name) {
    const auto it = names.find(name);
    return it == names.end() ? kNpos : it->second;
}

}  // namespace

const char* describe(FsmRole r) {
    switch (r) {
        case FsmRole::Ordered: return "ordered";
        case FsmRole::Always: return "always";
        case FsmRole::Default: return "default";
    }
    return "ordered";
}

const char* describe(FsmWarningKind k) {
    switch (k) {
        case FsmWarningKind::InitialUnknown: return "unknown initial state";
        case FsmWarningKind::DuplicateState: return "duplicate state name";
        case FsmWarningKind::EndpointUnknown: return "unknown transition endpoint";
        case FsmWarningKind::DuplicateDefault: return "two default transitions";
        case FsmWarningKind::UnreachableOrdered: return "unreachable transition";
        case FsmWarningKind::UnreachableDefault: return "unreachable default transition";
        case FsmWarningKind::NoTransitionOut: return "no transition out";
        case FsmWarningKind::ForcedLoop: return "forced states loop";
    }
    return "warning";
}

Point fsm_curve_point(const FsmTransitionItem& t, double u) {
    const double v = 1.0 - u;
    return Point{v * v * t.tail.x + 2.0 * v * u * t.control.x + u * u * t.head.x,
                 v * v * t.tail.y + 2.0 * v * u * t.control.y + u * u * t.head.y};
}

const FsmStateItem* FsmLayout::state(std::string_view name) const {
    for (const FsmStateItem& s : states) {
        if (s.name == name) return &s;
    }
    return nullptr;
}

const FsmStateItem* FsmLayout::state_at(std::size_t index) const {
    return index < states.size() ? &states[index] : nullptr;
}

std::vector<std::size_t> transitions_in_order(const process::FsmDef& def, std::string_view state) {
    std::vector<std::size_t> out;
    for (std::size_t i = 0; i < def.transitions.size(); ++i) {
        const process::TransitionDef& t = def.transitions[i];
        if (t.from != state) continue;
        if (role_of(t.condition) == FsmRole::Default) continue;  // not tried in this order
        out.push_back(i);
    }
    return out;
}

std::optional<std::size_t> reorder_within_state(const process::FsmDef& def, std::size_t which,
                                                int delta) {
    if (which >= def.transitions.size()) return std::nullopt;
    if (delta != -1 && delta != 1) return std::nullopt;
    const std::vector<std::size_t> order = transitions_in_order(def, def.transitions[which].from);
    const auto it = std::find(order.begin(), order.end(), which);
    if (it == order.end()) return std::nullopt;  // a `default` transition has no position
    const auto pos = static_cast<std::ptrdiff_t>(it - order.begin());
    const std::ptrdiff_t target = pos + delta;
    if (target < 0 || target >= static_cast<std::ptrdiff_t>(order.size())) return std::nullopt;
    return order[static_cast<std::size_t>(target)];
}

FsmLayout layout_fsm(const process::FsmDef& def, const FsmLayoutParams& p, LayoutMode mode) {
    FsmLayout out;
    const std::size_t n = def.states.size();

    // --- which name means which state -----------------------------------------------------
    //
    // The FIRST state of a name wins, which is what `FsmEngine::compile` would do if it did not
    // refuse the table outright: a transition naming `idle` can only mean one of them, and the
    // one a reader of the table meets first is the only defensible choice.
    NameIndex names;
    out.states.resize(n);
    for (std::size_t i = 0; i < n; ++i) {
        const process::StateDef& s = def.states[i];
        FsmStateItem& item = out.states[i];
        item.name = s.name;
        item.index = i;
        item.forced = s.forced;
        item.duplicate_name = !names.emplace(s.name, i).second;
        // GUARD ONE of the three `sim/docs/ui-canvas.md` 3.9 names: a coordinate that is not
        // finite leaves the state to the layering, so it is still drawn, still selectable and
        // still something the user can place properly. (`model::validate` refuses a non-finite
        // double inside a `Value`, so this cannot come out of a `.nlm` that loaded at all; it
        // can come out of a table another tool built, and the cost of being sure is one call.)
        item.placed = mode == LayoutMode::Stored && s.has_position && std::isfinite(s.x) &&
                      std::isfinite(s.y);
        if (item.placed) {
            ++out.placed;
        } else {
            ++out.unplaced;
        }
    }

    // --- the state the machine starts in --------------------------------------------------
    if (!def.initial.empty()) {
        const std::size_t idx = find_state(names, def.initial);
        if (idx == kNpos) {
            out.initial_missing = true;
        } else {
            out.initial = def.initial;
            out.states[idx].initial = true;
        }
    } else if (n > 0) {
        // An empty `FsmDef::initial` means "the first state" to the engine, so the mark still
        // has to appear: a fresh machine names nothing and still starts somewhere.
        out.initial = def.states.front().name;
        out.states.front().initial = true;
    }

    // --- the layers of a breadth-first walk -----------------------------------------------
    //
    // Reading order, not alphabetical order: a machine is read from the state it starts in
    // outwards, which is the order its author wrote it in. Transitions are walked in declaration
    // order, so the walk - and therefore the picture - depends on nothing but the table.
    std::vector<std::vector<std::size_t>> adj(n);
    for (const process::TransitionDef& t : def.transitions) {
        const std::size_t a = find_state(names, t.from);
        const std::size_t b = find_state(names, t.to);
        if (a == kNpos || b == kNpos) continue;
        adj[a].push_back(b);
    }

    std::vector<std::vector<std::size_t>> layers;
    std::vector<std::size_t> depth(n, kNpos);
    const auto walk = [&](std::size_t root) {
        if (depth[root] != kNpos) return;
        const std::size_t base = layers.size();
        depth[root] = base;
        layers.emplace_back().push_back(root);
        std::deque<std::size_t> queue{root};
        while (!queue.empty()) {
            const std::size_t u = queue.front();
            queue.pop_front();
            for (const std::size_t v : adj[u]) {
                if (depth[v] != kNpos) continue;
                depth[v] = depth[u] + 1;
                if (depth[v] >= layers.size()) layers.resize(depth[v] + 1);
                layers[depth[v]].push_back(v);
                queue.push_back(v);
            }
        }
    };
    // The initial state first, so that it is the leftmost column; then every state in declaration
    // order, which places a cluster the initial state cannot reach to the right of what can.
    if (!out.initial.empty()) walk(find_state(names, out.initial));
    for (std::size_t i = 0; i < n; ++i) walk(i);

    // --- columns and rows ------------------------------------------------------------------
    const std::size_t per_column = std::max<std::size_t>(1, p.rows_per_column);
    std::size_t column = 0;
    for (const std::vector<std::size_t>& layer : layers) {
        for (std::size_t start = 0; start < layer.size(); start += per_column) {
            const std::size_t count = std::min(per_column, layer.size() - start);
            for (std::size_t r = 0; r < count; ++r) {
                FsmStateItem& item = out.states[layer[start + r]];
                item.at.x = static_cast<double>(column) * p.column_pitch;
                item.at.y = (static_cast<double>(r) - (static_cast<double>(count) - 1.0) / 2.0) *
                            p.row_pitch;
            }
            ++column;
        }
    }

    // --- what the author placed, over the top of the layering --------------------------------
    //
    // Only when something IS placed, so a machine nobody has arranged - which is every model
    // compiled into this build and every state table at version 1 or 2 - comes out of here
    // exactly as it did before positions existed. The transitions below are computed from
    // `states[i].at`, so this has to happen before them and does.
    if (out.placed > 0) {
        Rect placed_bounds{0.0, 0.0, 0.0, 0.0};
        Rect block{0.0, 0.0, 0.0, 0.0};
        bool have_placed = false, have_block = false;
        for (std::size_t i = 0; i < n; ++i) {
            FsmStateItem& item = out.states[i];
            if (item.placed) {
                // GUARD TWO. A finite coordinate a very long way out is the worse of the two,
                // because such a document is VALID. It is clamped rather than dropped, so the
                // state stays at the far edge of what a pointer can reach and can be dragged
                // back - the diagram is the only handle a state has.
                item.at = Point{std::clamp(def.states[i].x, -kLayoutCoordLimit, kLayoutCoordLimit),
                                std::clamp(def.states[i].y, -kLayoutCoordLimit, kLayoutCoordLimit)};
                if (!have_placed) {
                    placed_bounds = Rect{item.at.x, item.at.y, item.at.x, item.at.y};
                    have_placed = true;
                } else {
                    placed_bounds.x0 = std::min(placed_bounds.x0, item.at.x);
                    placed_bounds.y0 = std::min(placed_bounds.y0, item.at.y);
                    placed_bounds.x1 = std::max(placed_bounds.x1, item.at.x);
                    placed_bounds.y1 = std::max(placed_bounds.y1, item.at.y);
                }
            } else if (!have_block) {
                block = Rect{item.at.x, item.at.y, item.at.x, item.at.y};
                have_block = true;
            } else {
                block.x0 = std::min(block.x0, item.at.x);
                block.y0 = std::min(block.y0, item.at.y);
                block.x1 = std::max(block.x1, item.at.x);
                block.y1 = std::max(block.y1, item.at.y);
            }
        }
        if (have_block && have_placed) {
            const double gap = 2.0 * (p.state_radius + p.loop_reach);
            const double dx = placed_bounds.x0 - block.x0;
            const double dy = placed_bounds.y1 + gap - block.y0;
            for (FsmStateItem& item : out.states) {
                if (item.placed) continue;
                item.at.x += dx;
                item.at.y += dy;
            }
        }
    }

    // --- the evaluation order of each state's transitions ----------------------------------
    std::map<std::string, std::size_t, std::less<>> order_total;
    for (const process::TransitionDef& t : def.transitions) {
        if (role_of(t.condition) == FsmRole::Default) continue;
        ++order_total[t.from];
    }
    // The position, per state, of the first unconditional transition out of it - counted in the
    // state's whole evaluation order, not among the unconditional ones. Everything ordered after
    // that position is dead code.
    std::map<std::string, std::size_t, std::less<>> first_always;
    {
        std::map<std::string, std::size_t, std::less<>> position;
        for (const process::TransitionDef& t : def.transitions) {
            const FsmRole role = role_of(t.condition);
            if (role == FsmRole::Default) continue;
            const std::size_t pos = ++position[t.from];
            if (role == FsmRole::Always) first_always.emplace(t.from, pos);
        }
    }
    std::map<std::string, std::size_t, std::less<>> order_seen;

    // --- the transitions -------------------------------------------------------------------
    std::map<std::pair<std::string, std::string>, std::size_t> parallel;
    out.transitions.resize(def.transitions.size());
    for (std::size_t i = 0; i < def.transitions.size(); ++i) {
        const process::TransitionDef& t = def.transitions[i];
        FsmTransitionItem& item = out.transitions[i];
        item.index = i;
        item.from = t.from;
        item.to = t.to;
        item.role = role_of(t.condition);
        if (item.role != FsmRole::Default) {
            item.order = ++order_seen[t.from];
            const auto total = order_total.find(t.from);
            item.order_count = total == order_total.end() ? 0 : total->second;
            const auto always = first_always.find(t.from);
            item.unreachable = always != first_always.end() && item.order > always->second;
        } else {
            // The fallback is not ordered; it is simply never reached when something always is.
            item.unreachable = first_always.find(t.from) != first_always.end();
        }

        const std::size_t a = find_state(names, t.from);
        const std::size_t b = find_state(names, t.to);
        if (a == kNpos || b == kNpos) {
            item.endpoint_missing = true;
            continue;
        }
        const std::size_t k = parallel[{t.from, t.to}]++;
        const Point ca = out.states[a].at;
        const Point cb = out.states[b].at;
        item.self_loop = a == b;
        if (item.self_loop) {
            // A loop above its own state. Two of them out of one state reach further, so a state
            // with several self-transitions shows them all.
            const double reach = p.state_radius + p.loop_reach + static_cast<double>(k) * p.bow_step;
            const Vec left = unit(Vec{-0.6, -0.8});
            const Vec right = unit(Vec{0.6, -0.8});
            item.tail = offset(ca, left, p.state_radius);
            item.head = offset(ca, right, p.state_radius);
            item.control = Point{ca.x, ca.y - 2.0 * reach};
            item.label_at = Point{ca.x, ca.y - reach - 14.0};
            item.badge_at = offset(ca, left, p.state_radius + 13.0);
            continue;
        }
        // Which side the curve bows to has to be a property of the PAIR and the direction, or the
        // two flips cancel: the perpendicular of `b -> a` already points the other way, so
        // choosing the side from `from < to` as well gives `a -> b` and `b -> a` the same control
        // point and the two arrows lie exactly on top of each other. (They did, and the hit test
        // found whichever came last in the table.) So the perpendicular is taken along a
        // CANONICAL direction - the one from the lexicographically smaller name to the larger -
        // and the side is which way round this transition runs along it.
        const bool forward = t.from < t.to;
        const Vec u = unit(forward ? sub(cb, ca) : sub(ca, cb));
        const Vec perp{-u.y, u.x};
        const double side = forward ? 1.0 : -1.0;
        const double bow = side * (p.bow + p.bow_step * static_cast<double>(k));
        const Point mid{(ca.x + cb.x) / 2.0, (ca.y + cb.y) / 2.0};
        item.control = Point{mid.x + perp.x * bow, mid.y + perp.y * bow};
        item.tail = offset(ca, unit(sub(item.control, ca)), p.state_radius);
        item.head = offset(cb, unit(sub(item.control, cb)), p.state_radius);
        const Point apex = fsm_curve_point(item, 0.5);
        item.label_at = Point{apex.x + perp.x * side * 12.0, apex.y + perp.y * side * 12.0};
        item.badge_at = fsm_curve_point(item, 0.17);
    }

    // --- what the sheet spans ---------------------------------------------------------------
    if (out.states.empty()) {
        out.bounds = Rect{-120.0, -90.0, 120.0, 90.0};
        return out;
    }
    const double pad = p.state_radius + p.loop_reach + 30.0;
    Rect box{out.states.front().at.x, out.states.front().at.y, out.states.front().at.x,
             out.states.front().at.y};
    for (const FsmStateItem& s : out.states) {
        box.x0 = std::min(box.x0, s.at.x);
        box.y0 = std::min(box.y0, s.at.y);
        box.x1 = std::max(box.x1, s.at.x);
        box.y1 = std::max(box.y1, s.at.y);
    }
    out.bounds = Rect{box.x0 - pad, box.y0 - pad, box.x1 + pad, box.y1 + pad};
    return out;
}

std::vector<Point> computed_state_positions(const process::FsmDef& def,
                                            const FsmLayoutParams& p) {
    const FsmLayout l = layout_fsm(def, p, LayoutMode::Computed);
    std::vector<Point> out;
    out.reserve(l.states.size());
    for (const FsmStateItem& s : l.states) out.push_back(s.at);
    return out;
}

FsmHit hit_test_fsm(const FsmLayout& l, Point at, const FsmHitParams& h) {
    // A state wins: it is the thing the user is aiming at, and every transition ends on one.
    const FsmStateItem* best_state = nullptr;
    double best_distance = 0.0;
    for (const FsmStateItem& s : l.states) {
        const double distance = length(sub(at, s.at));
        // The rim is part of the circle, and a transition's tail and head sit exactly on it: with
        // a strict comparison a click on the point where an arrow meets a state selected the
        // arrow, which is not what the user was aiming at. The slack is for the arithmetic, not
        // for the pointer - the two normalisations that put that point on the rim cost about
        // 1e-13 of absolute error.
        if (distance > h.state_radius + 1e-9) continue;
        if (best_state == nullptr || distance < best_distance) {
            best_state = &s;
            best_distance = distance;
        }
    }
    if (best_state != nullptr) {
        FsmHit hit;
        hit.kind = FsmHit::Kind::State;
        hit.state = best_state->name;
        return hit;
    }

    // Then the curves, sampled. The same sampling a painter uses would be exact; 24 segments puts
    // the worst-case error well inside the tolerance for every curve this layout produces, and
    // the alternative - solving the cubic for the nearest point on a quadratic - is more
    // arithmetic for an answer no user could tell apart.
    constexpr int kSegments = 24;
    const FsmTransitionItem* best = nullptr;
    double best_d = h.transition_tolerance;
    for (const FsmTransitionItem& t : l.transitions) {
        if (t.endpoint_missing) continue;
        Point prev = t.tail;
        for (int i = 1; i <= kSegments; ++i) {
            const Point next = fsm_curve_point(t, static_cast<double>(i) / kSegments);
            // Distance from `at` to the segment prev..next.
            const Vec seg = sub(next, prev);
            const double len2 = seg.x * seg.x + seg.y * seg.y;
            double u = 0.0;
            if (len2 > 1e-12) {
                u = ((at.x - prev.x) * seg.x + (at.y - prev.y) * seg.y) / len2;
                u = std::clamp(u, 0.0, 1.0);
            }
            const Point on{prev.x + seg.x * u, prev.y + seg.y * u};
            const double d = length(sub(at, on));
            if (d <= best_d) {
                best_d = d;
                best = &t;
            }
            prev = next;
        }
    }
    FsmHit hit;
    if (best != nullptr) {
        hit.kind = FsmHit::Kind::Transition;
        hit.transition = best->index;
    }
    return hit;
}

std::vector<FsmWarning> fsm_warnings(const process::FsmDef& def) {
    return fsm_warnings(def, layout_fsm(def));
}

std::vector<FsmWarning> fsm_warnings(const process::FsmDef& def, const FsmLayout& l) {
    std::vector<FsmWarning> out;
    const auto say = [&](FsmWarningKind kind, std::string text, std::string state,
                         std::size_t transition) {
        out.push_back(FsmWarning{kind, std::move(text), std::move(state), transition});
    };
    const auto number = [](std::size_t i) { return std::to_string(i + 1); };

    if (l.initial_missing) {
        say(FsmWarningKind::InitialUnknown,
            "the machine starts in '" + def.initial + "', which is not a state of it",
            def.initial, FsmWarning::kNone);
    }
    for (const FsmStateItem& s : l.states) {
        if (!s.duplicate_name) continue;
        say(FsmWarningKind::DuplicateState,
            "there is more than one state called '" + s.name + "'", s.name, FsmWarning::kNone);
    }
    // One pass over the states, so that the two loops below are not states-times-transitions.
    // `fsm_warnings` is recomputed after every edit, which is where that shape would be paid.
    std::map<std::string, bool, std::less<>> state_names;  // name -> has a transition out of it
    for (const FsmStateItem& s : l.states) state_names.emplace(s.name, false);
    for (const FsmTransitionItem& t : l.transitions) {
        const auto it = state_names.find(t.from);
        if (it != state_names.end()) it->second = true;
    }
    for (const FsmTransitionItem& t : l.transitions) {
        if (!t.endpoint_missing) continue;
        const bool from_missing = state_names.find(t.from) == state_names.end();
        const std::string& missing = from_missing ? t.from : t.to;
        say(FsmWarningKind::EndpointUnknown,
            "transition " + number(t.index) + " names the state '" + missing +
                "', which is not in this machine",
            missing, t.index);
    }
    // Two `default` transitions out of one state: `FsmEngine::compile` refuses the table, and
    // `ui::AddTransition` refuses to make a second one - but a table another tool wrote can hold
    // one, and then the user has to be able to see which two they are.
    {
        std::map<std::string, std::size_t, std::less<>> first_default;
        for (const FsmTransitionItem& t : l.transitions) {
            if (t.role != FsmRole::Default) continue;
            const auto [it, inserted] = first_default.emplace(t.from, t.index);
            if (inserted) continue;
            say(FsmWarningKind::DuplicateDefault,
                "state '" + t.from + "' has two default transitions (" + number(it->second) +
                    " and " + number(t.index) + "); the engine refuses such a machine",
                t.from, t.index);
        }
    }
    for (const FsmTransitionItem& t : l.transitions) {
        if (!t.unreachable || t.role == FsmRole::Default) continue;
        say(FsmWarningKind::UnreachableOrdered,
            "transition " + number(t.index) + " out of '" + t.from +
                "' is never evaluated: an earlier transition out of that state has no condition, "
                "so it always holds",
            t.from, t.index);
    }
    for (const FsmTransitionItem& t : l.transitions) {
        if (!t.unreachable || t.role != FsmRole::Default) continue;
        say(FsmWarningKind::UnreachableDefault,
            "the default transition out of '" + t.from +
                "' is never taken: a transition out of that state has no condition, so something "
                "always holds first",
            t.from, t.index);
    }
    for (const FsmStateItem& s : l.states) {
        if (s.duplicate_name) continue;  // its transitions belong to the first state of the name
        const auto it = state_names.find(s.name);
        if (it != state_names.end() && it->second) continue;
        say(FsmWarningKind::NoTransitionOut,
            "state '" + s.name +
                "' has no transition out of it: the engine fails when it is asked for one",
            s.name, FsmWarning::kNone);
    }
    // Forced states that lead round to each other with nothing to stop them. A forced state runs
    // and leaves in the same invocation, so a cycle of them that is taken unconditionally never
    // blocks: `FsmEngine` gives up after `kForcedStepLimit` steps with `ForcedLoop`. Only an
    // UNCONDITIONAL first transition makes the step certain - anything else depends on a
    // condition this layer cannot evaluate, so nothing is claimed about it.
    {
        const std::size_t n = l.states.size();
        // The first transition of each state's evaluation order, and which state each name
        // belongs to: both in one pass, so that this is linear in the machine rather than
        // states-times-transitions.
        std::map<std::string, std::size_t, std::less<>> index_of;
        for (const FsmStateItem& s : l.states) index_of.emplace(s.name, s.index);
        std::map<std::string, std::size_t, std::less<>> first_out;
        for (const FsmTransitionItem& t : l.transitions) {
            if (t.role == FsmRole::Default) continue;
            first_out.emplace(t.from, t.index);
        }
        std::vector<std::size_t> next(n, static_cast<std::size_t>(-1));
        for (std::size_t i = 0; i < n; ++i) {
            if (!l.states[i].forced || l.states[i].duplicate_name) continue;
            const auto it = first_out.find(l.states[i].name);
            if (it == first_out.end()) continue;
            const FsmTransitionItem& first = l.transitions[it->second];
            if (first.role != FsmRole::Always || first.endpoint_missing) continue;
            const auto target = index_of.find(first.to);
            if (target == index_of.end() || !l.states[target->second].forced) continue;
            next[i] = target->second;
        }
        // 0 unvisited, 1 on the current path, 2 finished.
        std::vector<std::uint8_t> colour(n, 0);
        for (std::size_t i = 0; i < n; ++i) {
            if (colour[i] != 0) continue;
            std::vector<std::size_t> path;
            std::size_t u = i;
            while (u != static_cast<std::size_t>(-1) && colour[u] == 0) {
                colour[u] = 1;
                path.push_back(u);
                u = next[u];
            }
            if (u != static_cast<std::size_t>(-1) && colour[u] == 1) {
                const auto start = std::find(path.begin(), path.end(), u);
                std::string trail;
                for (auto it = start; it != path.end(); ++it) {
                    trail += l.states[*it].name;
                    trail += " -> ";
                }
                trail += l.states[u].name;
                say(FsmWarningKind::ForcedLoop,
                    "these forced states lead round to each other with no condition to stop them, "
                    "so an invocation never blocks: " + trail,
                    l.states[u].name, FsmWarning::kNone);
            }
            for (const std::size_t v : path) colour[v] = 2;
        }
    }
    return out;
}

}  // namespace netlab::ui
