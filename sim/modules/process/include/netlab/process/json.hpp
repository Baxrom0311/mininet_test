#pragma once
// Minimal JSON writer (no dependencies) and the FSM table exporter for a diagram UI.
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "netlab/process/fsm.hpp"

namespace netlab::process {

class JsonWriter {
public:
    JsonWriter& begin_object();
    JsonWriter& end_object();
    JsonWriter& begin_array();
    JsonWriter& end_array();
    JsonWriter& key(std::string_view k);
    JsonWriter& value(std::string_view s);
    JsonWriter& value(const std::string& s) { return value(std::string_view(s)); }
    JsonWriter& value(const char* s) { return value(std::string_view(s)); }
    JsonWriter& value(bool b);
    JsonWriter& value(std::int64_t i);
    JsonWriter& value(std::uint64_t u);
    JsonWriter& value(int i) { return value(static_cast<std::int64_t>(i)); }
    JsonWriter& value(unsigned i) { return value(static_cast<std::uint64_t>(i)); }
    JsonWriter& value(double d);  // non-finite -> null
    JsonWriter& null();

    template <class T>
    JsonWriter& kv(std::string_view k, T&& v) {
        key(k);
        return value(std::forward<T>(v));
    }
    const std::string& str() const { return out_; }
    std::string take() { return std::move(out_); }

    static std::string escape(std::string_view s);

private:
    void sep();
    std::string out_;
    std::vector<bool> first_;  // per nesting level: no element written yet
    bool after_key_ = false;
};

// {"model":..., "initial":..., "states":[{name,forced,enter,exit,doc}], "transitions":[{from,to,
//  condition,executive,name}], "attributes":[{name,default,units,doc}], "state_vars":[...],
//  "temp_vars":[...], "interrupts":{...}, "subqueue_count":n, "doc":...}
std::string fsm_to_json(const FsmDef& def);

}  // namespace netlab::process
