// The generator (sim/docs/model-authoring.md section 3.2). A pure function from an authored
// model to one C++ translation unit; see generate.hpp for what it emits and why.
#include "netlab/process/generate.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>

namespace netlab::process {
namespace {

// The keywords an author's state or transition name could collide with. A name that sanitises to
// one of these gains a trailing '_' - the alternative, refusing the name, would mean an author
// cannot call a state `switch`, which is a perfectly reasonable thing to call a state in a model
// of a switch.
constexpr auto kKeywords = std::to_array<std::string_view>({
    "alignas", "alignof", "and", "and_eq", "asm", "auto", "bitand", "bitor", "bool", "break",
    "case", "catch", "char", "char16_t", "char32_t", "char8_t", "class", "co_await", "co_return",
    "co_yield", "compl", "concept", "const", "const_cast", "consteval", "constexpr", "constinit",
    "continue", "decltype", "default", "delete", "do", "double", "dynamic_cast", "else", "enum",
    "explicit", "export", "extern", "false", "float", "for", "friend", "goto", "if", "inline",
    "int", "long", "mutable", "namespace", "new", "noexcept", "not", "not_eq", "nullptr",
    "operator", "or", "or_eq", "private", "protected", "public", "register",
    "reinterpret_cast", "requires", "return", "short", "signed", "sizeof", "static",
    "static_assert", "static_cast", "struct", "switch", "template", "this", "thread_local",
    "throw", "true", "try", "typedef", "typeid", "typename", "union", "unsigned", "using",
    "virtual", "void", "volatile", "wchar_t", "while", "xor", "xor_eq",
    // Not keywords, but ours: a generated member with one of these names would hide or clash
    // with something `Process` already has.
    "fsm", "bind", "table", "self", "engine", "rng", "reset_temporaries",
    // ... and the three the generator emits into the very scopes a model name lands in. A model
    // called `diagnostic` would declare `struct diagnostic { void diagnostic(); }`, a model
    // called `process` would clash with the `namespace process =` alias emitted beside it.
    "diagnostic", "terminate", "process"});

bool ident_start(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}
bool ident_body(char c) { return ident_start(c) || (c >= '0' && c <= '9'); }

// Escapes a string so that it can be emitted as a C++ string literal. Every byte outside the
// printable ASCII range goes out as \xNN followed by "" - the empty-string-literal trick, without
// which `"\xff" "9"` would be read as one hex escape `\xff9` and silently change the byte.
std::string quote(std::string_view s) {
    std::string out = "\"";
    for (unsigned char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20 || c >= 0x7f) {
                    char buf[16];
                    std::snprintf(buf, sizeof buf, "\\x%02x\"\"", c);
                    out += buf;
                } else {
                    out += static_cast<char>(c);
                }
        }
    }
    out += '"';
    return out;
}

// Counts the lines a block of author text occupies when emitted. A block is emitted with exactly
// one newline per line and a final newline, so a text with no trailing newline still occupies the
// number of lines it has.
std::size_t line_count(std::string_view s) {
    if (s.empty()) return 0;
    std::size_t n = 1;
    for (char c : s) {
        if (c == '\n') ++n;
    }
    // A trailing newline does not open a further line.
    if (s.back() == '\n') --n;
    return n == 0 ? 1 : n;
}

// Builds the unit while keeping the 1-based line number of the next line to be written, which is
// what makes the LineMap exact rather than estimated.
class Emitter {
public:
    void line(std::string_view text) {
        out_ += text;
        out_ += '\n';
        ++next_;
    }
    void blank() { line(""); }

    // Emits an author block verbatim and records where it landed. Returns the span so the caller
    // can push it; an empty block emits nothing and reports line_count 0.
    BlockSpan author(BlockKind kind, std::string owner, std::string_view text,
                     const GenOptions& opt, std::string tag) {
        BlockSpan span{kind, std::move(owner), 0, 0, std::move(tag)};
        if (text.empty()) return span;
        if (opt.line_directives) {
            // The file name is the BLOCK, not the model. Every block would otherwise open at
            // `#line 1` of one file, so a diagnostic reported as `my_mac.nlm:1:16` could not be
            // attributed to any of them - and `LineMap`, which is keyed on the GENERATED line,
            // cannot help either, because the directive is exactly what stops the compiler
            // reporting generated lines. With the tag in the name, the compiler itself says
            // which block, and the line it quotes is already the author's own.
            line("#line 1 " + quote(span.tag));
        }
        span.first_line = next_;
        span.line_count = line_count(text);
        out_ += text;
        if (text.back() != '\n') out_ += '\n';
        next_ += span.line_count;
        if (opt.line_directives) {
            // Hand the compiler back our own file and line, or every diagnostic after this block
            // would be reported against the author's file at an absurd line.
            line("#line " + std::to_string(next_ + 1) + " \"<generated>\"");
        }
        return span;
    }

    std::size_t next_line() const { return next_; }
    std::string take() { return std::move(out_); }

private:
    std::string out_;
    std::size_t next_ = 1;
};

// `-9223372036854775808` is not a literal: it is unary minus applied to a constant too large
// for any signed type, which GCC makes an error under -Werror. Every other value is itself.
std::string int_literal(std::int64_t v) {
    if (v == INT64_MIN) return "-9223372036854775807LL - 1";
    return std::to_string(v);
}

std::string double_literal(double v) {
    if (std::isnan(v)) return "std::numeric_limits<double>::quiet_NaN()";
    if (std::isinf(v)) {
        return v < 0 ? "-std::numeric_limits<double>::infinity()"
                     : "std::numeric_limits<double>::infinity()";
    }
    char buf[48];
    // 17 significant digits round-trips every double, which is what a model's default has to
    // do: an attribute that came back a bit different from the one the author typed would be
    // a fidelity bug that only shows up in the twelfth decimal of a result.
    std::snprintf(buf, sizeof buf, "%.17g", v);
    std::string out(buf);
    // An integer-valued double formats without a point or exponent (e.g. "1" or "-0"), which in
    // `AttrValue` would select `std::int64_t` rather than `double` and would turn `-0.0` into `+0`.
    if (out.find_first_of(".eE") == std::string::npos) out += ".0";
    return out;
}

std::string attr_value(const AttrValue& v) {
    if (const auto* i = std::get_if<std::int64_t>(&v)) {
        return "process::AttrValue{static_cast<std::int64_t>(" + int_literal(*i) + ")}";
    }
    if (const auto* d = std::get_if<double>(&v)) {
        return "process::AttrValue{" + double_literal(*d) + "}";
    }
    if (const auto* s = std::get_if<std::string>(&v)) {
        return "process::AttrValue{std::string(" + quote(*s) + ")}";
    }
    const auto* o = std::get_if<ObjId>(&v);
    return "process::AttrValue{static_cast<process::ObjId>(" +
           std::to_string(static_cast<std::int64_t>(*o)) + ")}";
}

// Appends `;` to a variable declaration only when it does not already end with one (so an
// author writing `int seen;` does not get `;;` and fail `-Wpedantic -Werror`), and preserves a
// single blank line for an empty entry so LineMap stays 1:1.
void append_var_decl(std::string& out, std::string_view raw) {
    std::string_view trimmed = raw;
    while (!trimmed.empty() && (trimmed.back() == ' ' || trimmed.back() == '\t' || trimmed.back() == '\r')) {
        trimmed.remove_suffix(1);
    }
    if (trimmed.empty()) {
        out += '\n';
        return;
    }
    out += "    ";
    out += trimmed;
    if (trimmed.back() != ';') out += ';';
    out += '\n';
}

std::string fail_mode(FailMode m) {
    switch (m) {
        case FailMode::LocalOnly: return "process::FailMode::LocalOnly";
        case FailMode::NetworkWide: return "process::FailMode::NetworkWide";
        case FailMode::Disabled: break;
    }
    return "process::FailMode::Disabled";
}

// The short name a block carries inside its `#line` file name. Kept separate from `to_string`,
// which is prose for a person; this one is matched on by the diagnostics mapping of 3.4.
std::string_view slug_of(BlockKind k) {
    switch (k) {
        case BlockKind::Header: return "header";
        case BlockKind::StateVars: return "state_vars";
        case BlockKind::TempVars: return "temp_vars";
        case BlockKind::Function: return "function";
        case BlockKind::Diagnostic: return "diagnostic";
        case BlockKind::Termination: return "termination";
        case BlockKind::StateEnter: return "enter";
        case BlockKind::StateExit: return "exit";
        case BlockKind::TransitionCondition: return "cond";
        case BlockKind::TransitionExecutive: return "exec";
    }
    return "?";
}

}  // namespace

std::string_view to_string(BlockKind k) {
    switch (k) {
        case BlockKind::Header: return "header block";
        case BlockKind::StateVars: return "state variables";
        case BlockKind::TempVars: return "temporary variables";
        case BlockKind::Function: return "function block";
        case BlockKind::Diagnostic: return "diagnostic block";
        case BlockKind::Termination: return "termination block";
        case BlockKind::StateEnter: return "enter executives";
        case BlockKind::StateExit: return "exit executives";
        case BlockKind::TransitionCondition: return "transition condition";
        case BlockKind::TransitionExecutive: return "transition executive";
    }
    return "?";
}

std::string_view to_string(GenErrc e) {
    switch (e) {
        case GenErrc::EmptyModelName: return "the model has no name";
        case GenErrc::BadModelName: return "the model's name cannot become an identifier";
        case GenErrc::NameCollision: return "two names generate the same method";
        case GenErrc::EmptyStateName: return "a state has no name";
        case GenErrc::UnnamedCodeOwner: return "a transition carries code but has no name";
    }
    return "?";
}

std::string identifier_of(std::string_view name) {
    std::string id;
    id.reserve(name.size() + 1);
    for (std::size_t i = 0; i < name.size(); ++i) {
        const char c = name[i];
        if (i == 0 && !ident_start(c)) {
            // A leading digit is legal in a name and not in an identifier, so it is kept and
            // pushed along; anything else that cannot start one becomes '_' like the rest.
            id += '_';
            id += ident_body(c) ? c : '_';
            continue;
        }
        id += ident_body(c) ? c : '_';
    }
    if (id.empty()) return "_";
    if (std::find(kKeywords.begin(), kKeywords.end(), id) != kKeywords.end()) id += '_';
    return id;
}

const BlockSpan* LineMap::at(std::size_t line) const {
    for (const BlockSpan& s : spans) {
        if (s.line_count != 0 && line >= s.first_line && line < s.first_line + s.line_count) {
            return &s;
        }
    }
    return nullptr;
}

const BlockSpan* LineMap::by_tag(std::string_view tag) const {
    for (const BlockSpan& s : spans) {
        if (s.tag == tag) return &s;
    }
    return nullptr;
}

std::size_t LineMap::author_line(std::size_t line) const {
    const BlockSpan* s = at(line);
    return s == nullptr ? 0 : line - s->first_line + 1;
}

std::expected<GeneratedUnit, GenError> generate(const FsmDef& def, const GenOptions& opt) {
    if (def.model.empty()) {
        return std::unexpected(GenError{GenErrc::EmptyModelName,
                                        "a model's name is its registry key and its class name",
                                        ""});
    }
    // A name made entirely of characters that cannot appear in an identifier would sanitise to a
    // row of underscores: a legal class name that says nothing, and two such models would collide
    // on it. Refuse while the author can still see what they typed.
    if (std::none_of(def.model.begin(), def.model.end(),
                     [](char c) { return ident_body(c) && c != '_'; })) {
        return std::unexpected(GenError{GenErrc::BadModelName,
                                        "no character of \"" + def.model +
                                            "\" can appear in a C++ identifier",
                                        def.model});
    }
    const std::string cls = identifier_of(def.model);

    // Method names first, so that a collision is reported before a line of text is emitted.
    std::unordered_map<std::string, std::string> taken;  // method -> the name that claimed it
    auto claim = [&](const std::string& method,
                     const std::string& owner) -> std::expected<void, GenError> {
        auto [it, fresh] = taken.emplace(method, owner);
        if (!fresh) {
            return std::unexpected(GenError{
                GenErrc::NameCollision,
                "\"" + owner + "\" and \"" + it->second + "\" both generate " + method, owner});
        }
        return {};
    };

    std::vector<std::string> state_id;
    state_id.reserve(def.states.size());
    for (const StateDef& s : def.states) {
        if (s.name.empty()) {
            return std::unexpected(
                GenError{GenErrc::EmptyStateName, "a state with no name has no method", ""});
        }
        const std::string id = identifier_of(s.name);
        state_id.push_back(id);
        if (auto r = claim("st_" + id + "_enter", s.name); !r) return std::unexpected(r.error());
    }
    std::vector<std::string> trans_id;
    trans_id.reserve(def.transitions.size());
    for (const TransitionDef& t : def.transitions) {
        const bool has_code = !t.condition_code.empty() || !t.executive_code.empty();
        if (has_code && t.name.empty()) {
            return std::unexpected(GenError{
                GenErrc::UnnamedCodeOwner,
                "the transition " + t.from + " -> " + t.to +
                    " carries code, so it needs a name for its method to be called after",
                t.from + " -> " + t.to});
        }
        const std::string id = t.name.empty() ? std::string() : identifier_of(t.name);
        trans_id.push_back(id);
        if (has_code && !id.empty()) {
            if (auto r = claim("tr_" + id, t.name); !r) return std::unexpected(r.error());
        }
    }

    GeneratedUnit unit;
    unit.class_name = cls;
    unit.register_name = "netlab_register_" + cls;

    // One name per BLOCK, not per model: see the comment in Emitter::author. An empty `origin`
    // falls back to the model's own name, which is what the header promises.
    const std::string origin = opt.origin.empty() ? def.model : opt.origin;
    auto tag_for = [&origin](BlockKind k, std::string_view owner) {
        std::string s = origin;
        s += '/';
        if (!owner.empty()) {
            s += owner;
            s += '.';
        }
        s += slug_of(k);
        return s;
    };

    Emitter e;
    e.line("// GENERATED from the process model " + quote(def.model) + ". Do not edit: the model");
    e.line("// is the source, this file is a build artefact, and every edit here is lost on the");
    e.line("// next compile. See sim/docs/model-authoring.md.");
    e.line("#include <cstdint>");
    e.line("#include <limits>");
    e.line("#include <memory>");
    e.line("#include <string>");
    e.line("#include <vector>");
    e.line("");
    e.line("#include \"netlab/process/fsm.hpp\"");
    e.line("#include \"netlab/process/kp.hpp\"");
    e.line("#include \"netlab/process/process.hpp\"");
    e.blank();

    e.line("// ---- header block ------------------------------------------------------------");
    unit.map.spans.push_back(e.author(BlockKind::Header, "", def.header_block, opt, tag_for(BlockKind::Header, "")));
    e.blank();

    e.line("namespace " + opt.name_space + " {");
    e.blank();
    e.line("namespace process = ::netlab::process;");
    e.blank();

    // ---- the two variable blocks -------------------------------------------------------------
    // Each is a private BASE of the class rather than a run of members in it, and the shape buys
    // three things that members did not:
    //
    //   - a temporary can be made not to survive an invocation. Resetting one is then a single
    //     assignment of a value-initialised aggregate, which `reset_temporaries()` does and
    //     `ProcessorModule::run_process` calls before every invocation. That is the whole of the
    //     distinction the model file draws between the two blocks, and with both as plain members
    //     there was no way to draw it;
    //   - both start at zero. A generated constructor value-initialises each base, so an author
    //     who wrote `int seen` gets 0 and not whatever the allocator left there. An indeterminate
    //     initial value is the exact opposite of a reproducible run, and a C process model's
    //     author expects zeroed process memory;
    //   - the author still writes `seen = 0;` and not `sv_.seen = 0;`, because the names of a
    //     base are in scope unqualified inside the class's own methods.
    //
    // The two struct names are derived from the class name, so a model called `m_state` and a
    // model called `m` name one type between them. That is not a problem the way a clash inside
    // ONE unit would be: each artefact is opened RTLD_LOCAL and holds exactly one model, so the
    // two never meet in one scope.
    std::string state_text;
    for (const std::string& v : def.state_vars) append_var_decl(state_text, v);
    std::string temp_text;
    for (const std::string& v : def.temp_vars) append_var_decl(temp_text, v);
    const std::string state_cls = cls + "_state";
    const std::string temp_cls = cls + "_temporaries";

    if (!state_text.empty()) {
        e.line("// ---- state variables: these live for the life of one process -----------------");
        e.line("struct " + state_cls + " {");
        unit.map.spans.push_back(
            e.author(BlockKind::StateVars, "", state_text, opt, tag_for(BlockKind::StateVars, "")));
        e.line("};");
        e.blank();
    }
    if (!temp_text.empty()) {
        e.line("// ---- temporary variables: these do not survive one invocation ----------------");
        e.line("struct " + temp_cls + " {");
        unit.map.spans.push_back(
            e.author(BlockKind::TempVars, "", temp_text, opt, tag_for(BlockKind::TempVars, "")));
        e.line("};");
        e.blank();
    }

    std::string bases = "public process::Process";
    if (!state_text.empty()) bases += ", private " + state_cls;
    if (!temp_text.empty()) bases += ", private " + temp_cls;
    e.line("class " + cls + " final : " + bases + " {");
    e.line(" public:");
    if (!state_text.empty() || !temp_text.empty()) {
        std::string init;
        if (!state_text.empty()) init = state_cls + "{}";
        if (!temp_text.empty()) init += (init.empty() ? "" : ", ") + temp_cls + "{}";
        // The braces are what make every declaration without an initialiser start at zero.
        e.line("    " + cls + "() : " + init + " {}");
    }
    e.line("    static const process::FsmDef& table();");
    e.line("    const process::FsmDef& fsm() const override { return table(); }");
    e.line("    void bind(process::Binder& b) override;");
    if (!temp_text.empty()) {
        e.line("    // A temporary variable does not survive an invocation: the module calls this");
        e.line("    // before every one of them (sim/docs/model-authoring.md 3.3).");
        e.line("    void reset_temporaries() override { static_cast<" + temp_cls + "&>(*this) = " +
               temp_cls + "{}; }");
    }
    // The two blocks the kernel calls rather than the state machine, emitted only where the
    // author wrote one - like every other block, and for the same reason: an empty override would
    // be dead code in the artefact. `Process` declares both as virtuals that do nothing.
    if (!def.diagnostic_block.empty()) e.line("    void diagnostic() override;");
    if (!def.termination_block.empty()) e.line("    void terminate() override;");
    e.blank();
    e.line(" private:");
    e.line("    // ---- function block: the helpers the states call ---------------------------");
    unit.map.spans.push_back(e.author(BlockKind::Function, "", def.function_block, opt, tag_for(BlockKind::Function, "")));
    e.blank();

    for (std::size_t i = 0; i < def.states.size(); ++i) {
        // A method is emitted only where there is a body for it. An empty one would be dead
        // code in the artefact, bound to nothing and called by nothing.
        const StateDef& s = def.states[i];
        if (!s.enter_code.empty()) {
            e.line("    void st_" + state_id[i] + "_enter() {");
            unit.map.spans.push_back(e.author(BlockKind::StateEnter, s.name, s.enter_code, opt,
                                      tag_for(BlockKind::StateEnter, s.name)));
            e.line("    }");
        }
        if (!s.exit_code.empty()) {
            e.line("    void st_" + state_id[i] + "_exit() {");
            unit.map.spans.push_back(e.author(BlockKind::StateExit, s.name, s.exit_code, opt,
                                      tag_for(BlockKind::StateExit, s.name)));
            e.line("    }");
        }
    }
    for (std::size_t i = 0; i < def.transitions.size(); ++i) {
        const TransitionDef& t = def.transitions[i];
        if (trans_id[i].empty()) continue;
        if (!t.condition_code.empty()) {
            e.line("    bool tr_" + trans_id[i] + "_cond() {");
            unit.map.spans.push_back(
                e.author(BlockKind::TransitionCondition, t.name, t.condition_code, opt,
                         tag_for(BlockKind::TransitionCondition, t.name)));
            e.line("    }");
        }
        if (!t.executive_code.empty()) {
            e.line("    void tr_" + trans_id[i] + "_exec() {");
            unit.map.spans.push_back(
                e.author(BlockKind::TransitionExecutive, t.name, t.executive_code, opt,
                         tag_for(BlockKind::TransitionExecutive, t.name)));
            e.line("    }");
        }
    }
    e.line("};");
    e.blank();

    if (!def.diagnostic_block.empty()) {
        e.line("void " + cls + "::diagnostic() {");
        unit.map.spans.push_back(e.author(BlockKind::Diagnostic, "", def.diagnostic_block, opt,
                                          tag_for(BlockKind::Diagnostic, "")));
        e.line("}");
        e.blank();
    }
    if (!def.termination_block.empty()) {
        e.line("void " + cls + "::terminate() {");
        unit.map.spans.push_back(e.author(BlockKind::Termination, "", def.termination_block, opt,
                                          tag_for(BlockKind::Termination, "")));
        e.line("}");
        e.blank();
    }

    // ---- the table ---------------------------------------------------------------------------
    // The code fields are NOT emitted here. They are in the method bodies above, and a second
    // copy inside the table would double the artefact for something nothing reads at run time:
    // the engine resolves executives through `Binder` by NAME.
    e.line("const process::FsmDef& " + cls + "::table() {");
    e.line("    static const process::FsmDef def = [] {");
    e.line("        process::FsmDef d;");
    e.line("        d.model = " + quote(def.model) + ";");
    e.line("        d.initial = " + quote(def.initial) + ";");
    for (std::size_t i = 0; i < def.states.size(); ++i) {
        const StateDef& s = def.states[i];
        e.line("        d.states.push_back(process::StateDef{" + quote(s.name) + ", " +
               (s.forced ? "true" : "false") + ", " +
               quote(s.enter_code.empty() ? s.enter_exec : "st_" + state_id[i] + "_enter") + ", " +
               quote(s.exit_code.empty() ? s.exit_exec : "st_" + state_id[i] + "_exit") + ", " +
               quote(s.doc) + "});");
    }
    for (std::size_t i = 0; i < def.transitions.size(); ++i) {
        const TransitionDef& t = def.transitions[i];
        const std::string cond =
            t.condition_code.empty() ? t.condition : "tr_" + trans_id[i] + "_cond";
        const std::string exec =
            t.executive_code.empty() ? t.executive : "tr_" + trans_id[i] + "_exec";
        e.line("        d.transitions.push_back(process::TransitionDef{" + quote(t.from) + ", " +
               quote(t.to) + ", " + quote(cond) + ", " + quote(exec) + ", " + quote(t.name) +
               "});");
    }
    for (const AttrDef& a : def.attributes) {
        e.line("        {");
        e.line("            process::AttrDef a;");
        e.line("            a.name = " + quote(a.name) + ";");
        e.line("            a.default_value = " + attr_value(a.default_value) + ";");
        e.line("            a.units = " + quote(a.units) + ";");
        e.line("            a.doc = " + quote(a.doc) + ";");
        for (const auto& [sym, val] : a.symbols) {
            e.line("            a.symbols.emplace_back(" + quote(sym) + ", " + double_literal(val) + ");");
        }
        e.line("            d.attributes.push_back(std::move(a));");
        e.line("        }");
    }
    for (const std::string& v : def.state_vars) {
        e.line("        d.state_vars.push_back(" + quote(v) + ");");
    }
    for (const std::string& v : def.temp_vars) {
        e.line("        d.temp_vars.push_back(" + quote(v) + ");");
    }
    e.line("        d.intrpts.begsim = " + std::string(def.intrpts.begsim ? "true" : "false") + ";");
    e.line("        d.intrpts.endsim = " + std::string(def.intrpts.endsim ? "true" : "false") + ";");
    e.line("        d.intrpts.failure = " + fail_mode(def.intrpts.failure) + ";");
    e.line("        d.intrpts.recovery = " + fail_mode(def.intrpts.recovery) + ";");
    e.line("        d.intrpts.interval = netlab::SimTime::from_ps(" +
           int_literal(def.intrpts.interval.ps()) + ");");
    e.line("        d.intrpts.priority = " + std::to_string(def.intrpts.priority) + ";");
    e.line("        d.intrpts.super_priority = " +
           std::string(def.intrpts.super_priority ? "true" : "false") + ";");
    e.line("        d.subqueue_count = " + std::to_string(def.subqueue_count) + ";");
    e.line("        d.doc = " + quote(def.doc) + ";");
    e.line("        return d;");
    e.line("    }();");
    e.line("    return def;");
    e.line("}");
    e.blank();

    // ---- bind --------------------------------------------------------------------------------
    e.line("void " + cls + "::bind(process::Binder& b) {");
    bool any_bound = false;
    for (std::size_t i = 0; i < def.states.size(); ++i) {
        const StateDef& s = def.states[i];
        if (!s.enter_code.empty()) {
            e.line("    b.exec(" + quote("st_" + state_id[i] + "_enter") + ", &" + cls +
                   "::st_" + state_id[i] + "_enter);");
            any_bound = true;
        }
        if (!s.exit_code.empty()) {
            e.line("    b.exec(" + quote("st_" + state_id[i] + "_exit") + ", &" + cls + "::st_" +
                   state_id[i] + "_exit);");
            any_bound = true;
        }
    }
    for (std::size_t i = 0; i < def.transitions.size(); ++i) {
        const TransitionDef& t = def.transitions[i];
        if (trans_id[i].empty()) continue;
        if (!t.condition_code.empty()) {
            e.line("    b.cond(" + quote("tr_" + trans_id[i] + "_cond") + ", &" + cls + "::tr_" +
                   trans_id[i] + "_cond);");
            any_bound = true;
        }
        if (!t.executive_code.empty()) {
            e.line("    b.exec(" + quote("tr_" + trans_id[i] + "_exec") + ", &" + cls + "::tr_" +
                   trans_id[i] + "_exec);");
            any_bound = true;
        }
    }
    if (!any_bound) e.line("    (void)b;");
    e.line("}");
    e.blank();

    e.line("}  // namespace " + opt.name_space);
    e.blank();
    e.line("extern \"C\" void " + unit.register_name +
           "(netlab::process::ProcessModelRegistry& reg) {");
    e.line("    reg.add<" + opt.name_space + "::" + cls + ">(" + quote(def.model) + ");");
    e.line("}");

    unit.source = e.take();
    std::erase_if(unit.map.spans, [](const BlockSpan& s) { return s.line_count == 0; });
    return unit;
}

}  // namespace netlab::process
