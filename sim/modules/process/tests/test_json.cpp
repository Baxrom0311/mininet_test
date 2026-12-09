// JSON writer and FSM table export.
#include <catch2/catch_test_macros.hpp>
#include <cctype>
#include <string>

#include "netlab/process/json.hpp"
#include "netlab/process/models.hpp"

using namespace netlab::process;

namespace {

// Minimal recursive-descent JSON validator (structure only).
struct Parser {
    std::string_view s;
    std::size_t i = 0;
    bool ok = true;
    void ws() {
        while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i]))) ++i;
    }
    bool eat(char c) {
        ws();
        if (i < s.size() && s[i] == c) {
            ++i;
            return true;
        }
        return false;
    }
    void string() {
        if (!eat('"')) {
            ok = false;
            return;
        }
        while (i < s.size() && s[i] != '"') {
            if (s[i] == '\\') ++i;
            ++i;
        }
        if (i >= s.size()) ok = false;
        ++i;
    }
    void value() {
        ws();
        if (i >= s.size()) {
            ok = false;
            return;
        }
        const char c = s[i];
        if (c == '{') {
            ++i;
            if (eat('}')) return;
            do {
                string();
                if (!eat(':')) ok = false;
                value();
            } while (ok && eat(','));
            if (!eat('}')) ok = false;
        } else if (c == '[') {
            ++i;
            if (eat(']')) return;
            do value();
            while (ok && eat(','));
            if (!eat(']')) ok = false;
        } else if (c == '"') {
            string();
        } else if (s.compare(i, 4, "true") == 0) {
            i += 4;
        } else if (s.compare(i, 5, "false") == 0) {
            i += 5;
        } else if (s.compare(i, 4, "null") == 0) {
            i += 4;
        } else {
            const std::size_t start = i;
            while (i < s.size() && (std::isdigit(static_cast<unsigned char>(s[i])) || s[i] == '-' || s[i] == '+' ||
                                    s[i] == '.' || s[i] == 'e' || s[i] == 'E'))
                ++i;
            if (i == start) ok = false;
        }
    }
    bool run() {
        value();
        ws();
        return ok && i == s.size();
    }
};

bool valid_json(std::string_view s) { return Parser{s}.run(); }

}  // namespace

TEST_CASE("JsonWriter produces well-formed, escaped output") {
    JsonWriter w;
    w.begin_object();
    w.kv("s", std::string_view("a\"b\\c\n\t\x01"));
    w.kv("i", std::int64_t{-5});
    w.kv("u", std::uint64_t{18446744073709551615ull});
    w.kv("b", true);
    w.kv("d", 0.5);
    w.key("nan").value(0.0 / 0.0);
    w.key("arr").begin_array().value(1).value("x").null().begin_object().end_object().end_array();
    w.key("empty").begin_object().end_object();
    w.end_object();
    const std::string out = w.str();
    CHECK(out ==
          R"({"s":"a\"b\\c\n\t\u0001","i":-5,"u":18446744073709551615,"b":true,"d":0.5,"nan":null,"arr":[1,"x",null,{}],"empty":{}})");
    CHECK(valid_json(out));
}

TEST_CASE("fsm_to_json exports the whole table and parses") {
    const std::string j = fsm_to_json(models::AcbFifo::table());
    CHECK(valid_json(j));
    CHECK(j.find(R"("model":"acb_fifo")") != std::string::npos);
    CHECK(j.find(R"("initial":"init")") != std::string::npos);
    CHECK(j.find(R"({"name":"idle","forced":false,"enter":"","exit":"","doc":)") != std::string::npos);
    CHECK(j.find(R"({"from":"init","to":"arrival","condition":"ARRIVAL","executive":"","name":"tr_1"})") != std::string::npos);
    CHECK(j.find(R"({"from":"idle","to":"arrival","condition":"ARRIVAL","executive":"","name":"tr_5"})") != std::string::npos);
    CHECK(j.find(R"("failure":"disabled","recovery":"disabled")") != std::string::npos);
    CHECK(j.find(R"({"name":"service_rate","default":9600,"units":"bits/sec")") != std::string::npos);
    CHECK(j.find(R"("subqueue_count":1)") != std::string::npos);
    CHECK(j.find(R"("interrupts":{"begsim":true,"endsim":false)") != std::string::npos);

    // every built-in model exports valid JSON
    for (const FsmDef* d : {&models::SimpleSource::table(), &models::Sink::table(), &models::PcFifo::table()})
        CHECK(valid_json(fsm_to_json(*d)));
}

TEST_CASE("fsm_to_json: implicit initial state and empty tables") {
    FsmDef d;
    d.model = "m";
    d.states = {{"only", false, "", "", "d"}};
    const std::string j = fsm_to_json(d);
    CHECK(valid_json(j));
    CHECK(j.find(R"("initial":"only")") != std::string::npos);
    CHECK(j.find(R"("transitions":[])") != std::string::npos);
    FsmDef e;
    CHECK(valid_json(fsm_to_json(e)));
}
