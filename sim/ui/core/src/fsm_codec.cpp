#include "netlab/ui/fsm_codec.hpp"

#include <limits>
#include <optional>
#include <utility>
#include <variant>
#include <vector>

namespace netlab::ui {
namespace {

using model::NamedValue;
using model::Value;
using model::ValueKind;

// --- paths, for a complaint a view can point at ------------------------------------------

std::string join(const std::string& base, const char* f) {
    return base.empty() ? std::string(f) : base + "." + f;
}
std::string element(const std::string& base, std::size_t i) {
    return base + "[" + std::to_string(i) + "]";
}

std::optional<FsmCodecError> missing(const std::string& path, ValueKind want) {
    static constexpr const char* kNames[] = {"bool", "int",  "double",  "string",
                                             "enum", "list", "compound"};
    return FsmCodecError{path, std::string("expected a ") + kNames[static_cast<std::size_t>(want)] +
                                   " field here"};
}

const Value* field(const Value& c, const char* name) {
    for (const NamedValue& nv : c.fields) {
        if (nv.name == name) return &nv.value;
    }
    return nullptr;
}

// One getter per kind. Each returns the codec's complaint rather than a value, so a decoder
// reads as a list of requirements and stops at the first one the document does not meet.
std::optional<FsmCodecError> get(const Value& c, const char* name, const std::string& base,
                                 ValueKind want, const Value** out) {
    const Value* v = field(c, name);
    if (v == nullptr || v->kind != want) return missing(join(base, name), want);
    *out = v;
    return std::nullopt;
}

std::optional<FsmCodecError> get_string(const Value& c, const char* name, const std::string& base,
                                        std::string* out) {
    const Value* v = nullptr;
    if (auto e = get(c, name, base, ValueKind::String, &v)) return e;
    *out = v->s;
    return std::nullopt;
}
std::optional<FsmCodecError> get_bool(const Value& c, const char* name, const std::string& base,
                                      bool* out) {
    const Value* v = nullptr;
    if (auto e = get(c, name, base, ValueKind::Bool, &v)) return e;
    *out = v->b;
    return std::nullopt;
}
std::optional<FsmCodecError> get_int(const Value& c, const char* name, const std::string& base,
                                     std::int64_t* out) {
    const Value* v = nullptr;
    if (auto e = get(c, name, base, ValueKind::Int, &v)) return e;
    *out = v->i;
    return std::nullopt;
}
std::optional<FsmCodecError> get_double(const Value& c, const char* name, const std::string& base,
                                        double* out) {
    const Value* v = nullptr;
    if (auto e = get(c, name, base, ValueKind::Double, &v)) return e;
    *out = v->d;
    return std::nullopt;
}

// --- the engine's two small enumerations --------------------------------------------------

Value encode_fail_mode(process::FailMode m) {
    return Value::string(std::string(process::to_string(m)));
}

// --- encoding ------------------------------------------------------------------------------

Value encode_state(const process::StateDef& s) {
    return Value::compound({
        {"name", Value::string(s.name)},
        {"forced", Value::boolean(s.forced)},
        {"enter_exec", Value::string(s.enter_exec)},
        {"exit_exec", Value::string(s.exit_exec)},
        {"enter_code", Value::string(s.enter_code)},
        {"exit_code", Value::string(s.exit_code)},
        {"doc", Value::string(s.doc)},
        {"x", Value::real(s.x)},
        {"y", Value::real(s.y)},
        {"has_position", Value::boolean(s.has_position)},
    });
}

Value encode_transition(const process::TransitionDef& t) {
    return Value::compound({
        {"from", Value::string(t.from)},
        {"to", Value::string(t.to)},
        {"condition", Value::string(t.condition)},
        {"executive", Value::string(t.executive)},
        {"name", Value::string(t.name)},
        {"condition_code", Value::string(t.condition_code)},
        {"executive_code", Value::string(t.executive_code)},
    });
}

Value encode_attr(const process::AttrDef& a) {
    std::string kind = "int";
    std::int64_t i = 0;
    double d = 0.0;
    std::string s;
    if (const auto* as_int = std::get_if<std::int64_t>(&a.default_value)) {
        i = *as_int;
    } else if (const auto* as_double = std::get_if<double>(&a.default_value)) {
        kind = "double";
        d = *as_double;
    } else if (const auto* as_string = std::get_if<std::string>(&a.default_value)) {
        kind = "string";
        s = *as_string;
    } else {
        // An ObjId default points at a compound attribute object the engine made; it is carried
        // so the round trip is exact, not because an editor can type one.
        kind = "objid";
        i = static_cast<std::int64_t>(std::get<process::ObjId>(a.default_value));
    }
    std::vector<Value> symbols;
    symbols.reserve(a.symbols.size());
    for (const auto& [sym, value] : a.symbols) {
        symbols.push_back(Value::compound({{"name", Value::string(sym)},
                                           {"value", Value::real(value)}}));
    }
    return Value::compound({
        {"name", Value::string(a.name)},
        {"kind", Value::string(kind)},
        {"int", Value::integer(i)},
        {"double", Value::real(d)},
        {"string", Value::string(s)},
        {"units", Value::string(a.units)},
        {"doc", Value::string(a.doc)},
        {"symbols", Value::list(std::move(symbols))},
    });
}

Value encode_intrpts(const process::InterruptSettings& s) {
    return Value::compound({
        {"begsim", Value::boolean(s.begsim)},
        {"endsim", Value::boolean(s.endsim)},
        {"failure", encode_fail_mode(s.failure)},
        {"recovery", encode_fail_mode(s.recovery)},
        {"interval_ps", Value::integer(s.interval.ps())},
        {"priority", Value::integer(s.priority)},
        {"super_priority", Value::boolean(s.super_priority)},
    });
}

std::vector<Value> encode_strings(const std::vector<std::string>& v) {
    std::vector<Value> out;
    out.reserve(v.size());
    for (const std::string& s : v) out.push_back(Value::string(s));
    return out;
}

// --- decoding ------------------------------------------------------------------------------

std::optional<FsmCodecError> decode_fail_mode(const Value& c, const char* name,
                                              const std::string& base, process::FailMode* out) {
    std::string text;
    if (auto e = get_string(c, name, base, &text)) return e;
    const auto m = process::fail_mode_from(text);
    if (!m) return FsmCodecError{join(base, name), "'" + text + "' is not an interrupt mode"};
    *out = *m;
    return std::nullopt;
}

std::optional<FsmCodecError> decode_states(const Value& table, const std::string& base,
                                           std::int64_t version,
                                           std::vector<process::StateDef>* out) {
    const Value* list = nullptr;
    if (auto e = get(table, "states", base, ValueKind::List, &list)) return e;
    const std::string lp = join(base, "states");
    out->reserve(list->items.size());
    for (std::size_t i = 0; i < list->items.size(); ++i) {
        const Value& it = list->items[i];
        const std::string p = element(lp, i);
        if (it.kind != ValueKind::Compound) return missing(p, ValueKind::Compound);
        process::StateDef s;
        if (auto e = get_string(it, "name", p, &s.name)) return e;
        if (auto e = get_bool(it, "forced", p, &s.forced)) return e;
        if (auto e = get_string(it, "enter_exec", p, &s.enter_exec)) return e;
        if (auto e = get_string(it, "exit_exec", p, &s.exit_exec)) return e;
        // Version 1 predates authoring: its states carry no code, and empty is what that means.
        if (version >= 2) {
            if (auto e = get_string(it, "enter_code", p, &s.enter_code)) return e;
            if (auto e = get_string(it, "exit_code", p, &s.exit_code)) return e;
        }
        if (auto e = get_string(it, "doc", p, &s.doc)) return e;
        // Version 3 is where a state learnt where it is drawn. Below it every state is unplaced,
        // which is what an older document means and what `ui::layout_fsm` answers for.
        if (version >= kFsmStatePositionVersion) {
            if (auto e = get_double(it, "x", p, &s.x)) return e;
            if (auto e = get_double(it, "y", p, &s.y)) return e;
            if (auto e = get_bool(it, "has_position", p, &s.has_position)) return e;
        }
        out->push_back(std::move(s));
    }
    return std::nullopt;
}

std::optional<FsmCodecError> decode_transitions(const Value& table, const std::string& base,
                                                std::int64_t version,
                                                std::vector<process::TransitionDef>* out) {
    const Value* list = nullptr;
    if (auto e = get(table, "transitions", base, ValueKind::List, &list)) return e;
    const std::string lp = join(base, "transitions");
    out->reserve(list->items.size());
    for (std::size_t i = 0; i < list->items.size(); ++i) {
        const Value& it = list->items[i];
        const std::string p = element(lp, i);
        if (it.kind != ValueKind::Compound) return missing(p, ValueKind::Compound);
        process::TransitionDef t;
        if (auto e = get_string(it, "from", p, &t.from)) return e;
        if (auto e = get_string(it, "to", p, &t.to)) return e;
        if (auto e = get_string(it, "condition", p, &t.condition)) return e;
        if (auto e = get_string(it, "executive", p, &t.executive)) return e;
        if (auto e = get_string(it, "name", p, &t.name)) return e;
        if (version >= 2) {
            if (auto e = get_string(it, "condition_code", p, &t.condition_code)) return e;
            if (auto e = get_string(it, "executive_code", p, &t.executive_code)) return e;
        }
        out->push_back(std::move(t));
    }
    return std::nullopt;
}

std::optional<FsmCodecError> decode_attrs(const Value& table, const std::string& base,
                                          std::vector<process::AttrDef>* out) {
    const Value* list = nullptr;
    if (auto e = get(table, "attributes", base, ValueKind::List, &list)) return e;
    const std::string lp = join(base, "attributes");
    out->reserve(list->items.size());
    for (std::size_t i = 0; i < list->items.size(); ++i) {
        const Value& it = list->items[i];
        const std::string p = element(lp, i);
        if (it.kind != ValueKind::Compound) return missing(p, ValueKind::Compound);
        process::AttrDef a;
        std::string kind, s;
        std::int64_t ival = 0;
        double dval = 0.0;
        if (auto e = get_string(it, "name", p, &a.name)) return e;
        if (auto e = get_string(it, "kind", p, &kind)) return e;
        if (auto e = get_int(it, "int", p, &ival)) return e;
        if (auto e = get_double(it, "double", p, &dval)) return e;
        if (auto e = get_string(it, "string", p, &s)) return e;
        if (auto e = get_string(it, "units", p, &a.units)) return e;
        if (auto e = get_string(it, "doc", p, &a.doc)) return e;
        if (kind == "int") {
            a.default_value = ival;
        } else if (kind == "double") {
            a.default_value = dval;
        } else if (kind == "string") {
            a.default_value = s;
        } else if (kind == "objid") {
            a.default_value = static_cast<process::ObjId>(ival);
        } else {
            return FsmCodecError{join(p, "kind"), "'" + kind + "' is not an attribute kind"};
        }
        const Value* symbols = nullptr;
        if (auto e = get(it, "symbols", p, ValueKind::List, &symbols)) return e;
        const std::string sp = join(p, "symbols");
        for (std::size_t j = 0; j < symbols->items.size(); ++j) {
            const Value& sym = symbols->items[j];
            const std::string ep = element(sp, j);
            if (sym.kind != ValueKind::Compound) return missing(ep, ValueKind::Compound);
            std::string sym_name;
            double sym_value = 0.0;
            if (auto e = get_string(sym, "name", ep, &sym_name)) return e;
            if (auto e = get_double(sym, "value", ep, &sym_value)) return e;
            a.symbols.emplace_back(std::move(sym_name), sym_value);
        }
        out->push_back(std::move(a));
    }
    return std::nullopt;
}

std::optional<FsmCodecError> decode_strings(const Value& table, const char* name,
                                            const std::string& base,
                                            std::vector<std::string>* out) {
    const Value* list = nullptr;
    if (auto e = get(table, name, base, ValueKind::List, &list)) return e;
    const std::string lp = join(base, name);
    out->reserve(list->items.size());
    for (std::size_t i = 0; i < list->items.size(); ++i) {
        if (list->items[i].kind != ValueKind::String) {
            return missing(element(lp, i), ValueKind::String);
        }
        out->push_back(list->items[i].s);
    }
    return std::nullopt;
}

std::optional<FsmCodecError> decode_intrpts(const Value& table, const std::string& base,
                                            process::InterruptSettings* out) {
    const Value* c = nullptr;
    if (auto e = get(table, "intrpts", base, ValueKind::Compound, &c)) return e;
    const std::string p = join(base, "intrpts");
    std::int64_t interval = 0, priority = 0;
    if (auto e = get_bool(*c, "begsim", p, &out->begsim)) return e;
    if (auto e = get_bool(*c, "endsim", p, &out->endsim)) return e;
    if (auto e = decode_fail_mode(*c, "failure", p, &out->failure)) return e;
    if (auto e = decode_fail_mode(*c, "recovery", p, &out->recovery)) return e;
    if (auto e = get_int(*c, "interval_ps", p, &interval)) return e;
    if (auto e = get_int(*c, "priority", p, &priority)) return e;
    if (auto e = get_bool(*c, "super_priority", p, &out->super_priority)) return e;
    if (interval < 0) return FsmCodecError{join(p, "interval_ps"), "an interval cannot be negative"};
    if (priority < std::numeric_limits<std::int32_t>::min() ||
        priority > std::numeric_limits<std::int32_t>::max()) {
        return FsmCodecError{join(p, "priority"), "priority does not fit in 32 bits"};
    }
    out->interval = SimTime::from_ps(interval);
    out->priority = static_cast<std::int32_t>(priority);
    return std::nullopt;
}

}  // namespace

std::string FsmCodecError::to_string() const {
    return path.empty() ? message : path + ": " + message;
}

model::Value encode_fsm(const process::FsmDef& def) {
    std::vector<Value> states;
    states.reserve(def.states.size());
    for (const process::StateDef& s : def.states) states.push_back(encode_state(s));
    std::vector<Value> transitions;
    transitions.reserve(def.transitions.size());
    for (const process::TransitionDef& t : def.transitions) transitions.push_back(encode_transition(t));
    std::vector<Value> attributes;
    attributes.reserve(def.attributes.size());
    for (const process::AttrDef& a : def.attributes) attributes.push_back(encode_attr(a));

    return Value::compound({
        {"fsm_version", Value::integer(kFsmEncodingVersion)},
        {"model", Value::string(def.model)},
        {"initial", Value::string(def.initial)},
        {"doc", Value::string(def.doc)},
        {"subqueue_count", Value::integer(static_cast<std::int64_t>(def.subqueue_count))},
        {"states", Value::list(std::move(states))},
        {"transitions", Value::list(std::move(transitions))},
        {"attributes", Value::list(std::move(attributes))},
        {"state_vars", Value::list(encode_strings(def.state_vars))},
        {"temp_vars", Value::list(encode_strings(def.temp_vars))},
        {"header_block", Value::string(def.header_block)},
        {"function_block", Value::string(def.function_block)},
        {"diagnostic_block", Value::string(def.diagnostic_block)},
        {"termination_block", Value::string(def.termination_block)},
        {"intrpts", encode_intrpts(def.intrpts)},
    });
}

std::expected<process::FsmDef, FsmCodecError> decode_fsm(const model::Value& table) {
    process::FsmDef def;
    if (table.kind != ValueKind::Compound) {
        return std::unexpected(FsmCodecError{"", "a state table must be a compound value"});
    }
    // A process model with no machine drawn yet holds `Value::compound({})`. That is an empty
    // machine, not a corrupt one.
    if (table.fields.empty()) return def;

    const std::string base;
    std::int64_t version = 0;
    if (auto e = get_int(table, "fsm_version", base, &version)) return std::unexpected(*e);
    if (version < kFsmEncodingVersionMin || version > kFsmEncodingVersion) {
        return std::unexpected(FsmCodecError{
            "fsm_version", "this build reads state-table versions " +
                               std::to_string(kFsmEncodingVersionMin) + " to " +
                               std::to_string(kFsmEncodingVersion) + ", the document says " +
                               std::to_string(version)});
    }
    std::int64_t subqueues = 0;
    if (auto e = get_string(table, "model", base, &def.model)) return std::unexpected(*e);
    if (auto e = get_string(table, "initial", base, &def.initial)) return std::unexpected(*e);
    if (auto e = get_string(table, "doc", base, &def.doc)) return std::unexpected(*e);
    if (auto e = get_int(table, "subqueue_count", base, &subqueues)) return std::unexpected(*e);
    if (subqueues < 0 || subqueues > std::numeric_limits<std::uint32_t>::max()) {
        return std::unexpected(FsmCodecError{"subqueue_count", "a subqueue count outside 0..2^32-1"});
    }
    def.subqueue_count = static_cast<std::uint32_t>(subqueues);
    if (auto e = decode_states(table, base, version, &def.states)) return std::unexpected(*e);
    if (auto e = decode_transitions(table, base, version, &def.transitions)) return std::unexpected(*e);
    if (auto e = decode_attrs(table, base, &def.attributes)) return std::unexpected(*e);
    if (auto e = decode_strings(table, "state_vars", base, &def.state_vars)) return std::unexpected(*e);
    if (auto e = decode_strings(table, "temp_vars", base, &def.temp_vars)) return std::unexpected(*e);
    if (version >= 2) {
        if (auto e = get_string(table, "header_block", base, &def.header_block)) return std::unexpected(*e);
        if (auto e = get_string(table, "function_block", base, &def.function_block)) return std::unexpected(*e);
        if (auto e = get_string(table, "diagnostic_block", base, &def.diagnostic_block)) return std::unexpected(*e);
        if (auto e = get_string(table, "termination_block", base, &def.termination_block)) return std::unexpected(*e);
    }
    if (auto e = decode_intrpts(table, base, &def.intrpts)) return std::unexpected(*e);
    return def;
}

std::expected<process::FsmDef, FsmCodecError> decode_fsm(const model::ProcessModel& pm) {
    return decode_fsm(pm.state_table);
}

bool retarget_fsm_model(model::Value& table, const std::string& from, const std::string& to) {
    if (table.kind != ValueKind::Compound) return false;
    for (model::NamedValue& nv : table.fields) {
        if (nv.name != "model") continue;
        if (nv.value.kind != ValueKind::String || nv.value.s != from) return false;
        nv.value.s = to;
        return true;
    }
    return false;
}

}  // namespace netlab::ui
