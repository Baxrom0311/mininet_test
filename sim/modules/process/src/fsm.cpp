#include "netlab/process/fsm.hpp"

#include <string>

namespace netlab::process {

namespace {
void json_escape(std::string& out, std::string_view s) {
    out.push_back('"');
    for (char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\t': out += "\\t"; break;
            case '\r': out += "\\r"; break;
            default:
                if (static_cast<unsigned char>(c) < 0x20) {
                    static const char hex[] = "0123456789abcdef";
                    out += "\\u00";
                    out.push_back(hex[(static_cast<unsigned char>(c) >> 4) & 0xF]);
                    out.push_back(hex[static_cast<unsigned char>(c) & 0xF]);
                } else {
                    out.push_back(c);
                }
        }
    }
    out.push_back('"');
}
}  // namespace

std::optional<std::size_t> FsmTable::state_index(std::string_view name) const {
    for (std::size_t i = 0; i < states_.size(); ++i)
        if (states_[i].name == name) return i;
    return std::nullopt;
}

std::size_t FsmTable::add_state(StateDef s) {
    states_.push_back(std::move(s));
    out_.emplace_back();
    return states_.size() - 1;
}

std::size_t FsmTable::add_transition(TransitionDef t) {
    transitions_.push_back(std::move(t));
    const std::size_t idx = transitions_.size() - 1;
    const std::size_t from = transitions_[idx].from;
    if (from < out_.size()) out_[from].push_back(idx);
    return idx;
}

Status FsmTable::validate() const {
    if (states_.empty()) return fail(Errc::invalid_argument, model_ + ": no states");
    if (initial_ >= states_.size()) return fail(Errc::invalid_argument, model_ + ": initial state out of range");
    for (std::size_t i = 0; i < states_.size(); ++i) {
        for (std::size_t j = 0; j < i; ++j)
            if (states_[i].name == states_[j].name)
                return fail(Errc::invalid_argument, model_ + ": duplicate state " + states_[i].name);
    }
    std::vector<int> defaults(states_.size(), 0);
    for (const auto& t : transitions_) {
        if (t.from >= states_.size() || t.to >= states_.size())
            return fail(Errc::invalid_argument, model_ + ": transition " + t.name + " has an unknown endpoint");
        if (t.is_default && ++defaults[t.from] > 1)
            return fail(Errc::invalid_argument, model_ + ": state " + states_[t.from].name + " has two default transitions");
    }
    return {};
}

std::string FsmTable::to_json() const {
    std::string o;
    o += "{\"model\":";
    json_escape(o, model_);
    o += ",\"initial\":" + std::to_string(initial_);
    o += ",\"states\":[";
    for (std::size_t i = 0; i < states_.size(); ++i) {
        const auto& s = states_[i];
        if (i) o.push_back(',');
        o += "{\"index\":" + std::to_string(i) + ",\"name\":";
        json_escape(o, s.name);
        o += std::string(",\"forced\":") + (s.forced ? "true" : "false");
        o += ",\"enter\":";
        json_escape(o, s.enter_name);
        o += ",\"exit\":";
        json_escape(o, s.exit_name);
        o.push_back('}');
    }
    o += "],\"transitions\":[";
    for (std::size_t i = 0; i < transitions_.size(); ++i) {
        const auto& t = transitions_[i];
        if (i) o.push_back(',');
        o += "{\"name\":";
        json_escape(o, t.name);
        o += ",\"from\":" + std::to_string(t.from) + ",\"to\":" + std::to_string(t.to);
        o += ",\"condition\":";
        json_escape(o, t.cond_name);
        o += ",\"executive\":";
        json_escape(o, t.exec_name);
        o += std::string(",\"default\":") + (t.is_default ? "true" : "false");
        o.push_back('}');
    }
    o += "]}";
    return o;
}

}  // namespace netlab::process
