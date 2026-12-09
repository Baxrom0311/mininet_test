#include "netlab/process/json.hpp"

#include <cmath>
#include <cstdio>

#include "netlab/process/attributes.hpp"

namespace netlab::process {

std::string JsonWriter::escape(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 2);
    out.push_back('"');
    for (char ch : s) {
        const auto c = static_cast<unsigned char>(ch);
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof buf, "\\u%04x", static_cast<unsigned>(c));
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(c));
                }
        }
    }
    out.push_back('"');
    return out;
}

void JsonWriter::sep() {
    if (after_key_) {
        after_key_ = false;
        return;
    }
    if (first_.empty()) return;
    if (first_.back()) {
        first_.back() = false;
    } else {
        out_.push_back(',');
    }
}

JsonWriter& JsonWriter::begin_object() {
    sep();
    out_.push_back('{');
    first_.push_back(true);
    return *this;
}
JsonWriter& JsonWriter::end_object() {
    out_.push_back('}');
    if (!first_.empty()) first_.pop_back();
    return *this;
}
JsonWriter& JsonWriter::begin_array() {
    sep();
    out_.push_back('[');
    first_.push_back(true);
    return *this;
}
JsonWriter& JsonWriter::end_array() {
    out_.push_back(']');
    if (!first_.empty()) first_.pop_back();
    return *this;
}
JsonWriter& JsonWriter::key(std::string_view k) {
    sep();
    out_ += escape(k);
    out_.push_back(':');
    after_key_ = true;
    return *this;
}
JsonWriter& JsonWriter::value(std::string_view s) {
    sep();
    out_ += escape(s);
    return *this;
}
JsonWriter& JsonWriter::value(bool b) {
    sep();
    out_ += b ? "true" : "false";
    return *this;
}
JsonWriter& JsonWriter::value(std::int64_t i) {
    sep();
    out_ += std::to_string(i);
    return *this;
}
JsonWriter& JsonWriter::value(std::uint64_t u) {
    sep();
    out_ += std::to_string(u);
    return *this;
}
JsonWriter& JsonWriter::value(double d) {
    sep();
    if (!std::isfinite(d)) {
        out_ += "null";
        return *this;
    }
    char buf[64];
    std::snprintf(buf, sizeof buf, "%.17g", d);
    out_ += buf;
    return *this;
}
JsonWriter& JsonWriter::null() {
    sep();
    out_ += "null";
    return *this;
}

namespace {
void write_attr_value(JsonWriter& w, const AttrValue& v) {
    switch (v.index()) {
        case 0: w.value(std::get<0>(v)); break;
        case 1: w.value(std::get<1>(v)); break;
        case 2: w.value(std::get<2>(v)); break;
        case 3: w.value(static_cast<std::uint64_t>(std::get<3>(v))); break;
    }
}
}  // namespace

std::string fsm_to_json(const FsmDef& def) {
    JsonWriter w;
    w.begin_object();
    w.kv("model", def.model);
    w.kv("initial", def.initial.empty() && !def.states.empty() ? std::string_view(def.states.front().name)
                                                                : std::string_view(def.initial));
    w.key("states").begin_array();
    for (const auto& s : def.states) {
        w.begin_object();
        w.kv("name", s.name);
        w.kv("forced", s.forced);
        w.kv("enter", s.enter_exec);
        w.kv("exit", s.exit_exec);
        w.kv("doc", s.doc);
        w.end_object();
    }
    w.end_array();
    w.key("transitions").begin_array();
    for (const auto& t : def.transitions) {
        w.begin_object();
        w.kv("from", t.from);
        w.kv("to", t.to);
        w.kv("condition", t.condition);
        w.kv("executive", t.executive);
        w.kv("name", t.name);
        w.end_object();
    }
    w.end_array();
    w.key("attributes").begin_array();
    for (const auto& a : def.attributes) {
        w.begin_object();
        w.kv("name", a.name);
        w.key("default");
        write_attr_value(w, a.default_value);
        w.kv("units", a.units);
        w.kv("doc", a.doc);
        w.end_object();
    }
    w.end_array();
    w.key("state_vars").begin_array();
    for (const auto& s : def.state_vars) w.value(s);
    w.end_array();
    w.key("temp_vars").begin_array();
    for (const auto& s : def.temp_vars) w.value(s);
    w.end_array();
    w.key("interrupts").begin_object();
    w.kv("begsim", def.intrpts.begsim);
    w.kv("endsim", def.intrpts.endsim);
    w.kv("failure", std::string(to_string(def.intrpts.failure)));
    w.kv("recovery", std::string(to_string(def.intrpts.recovery)));
    w.kv("interval_ps", def.intrpts.interval.ps());
    w.kv("priority", static_cast<std::int64_t>(def.intrpts.priority));
    w.kv("super_priority", def.intrpts.super_priority);
    w.end_object();
    w.kv("subqueue_count", static_cast<std::uint64_t>(def.subqueue_count));
    w.kv("doc", def.doc);
    w.end_object();
    return w.take();
}

}  // namespace netlab::process
