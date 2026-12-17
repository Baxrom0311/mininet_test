#include "netlab/ui/code_block.hpp"

#include <memory>
#include <utility>

#include "edit_detail.hpp"
#include "netlab/ui/fsm_codec.hpp"
#include "netlab/ui/fsm_commands.hpp"

namespace netlab::ui {
namespace {

using detail::find_by_name;

// A name from the document in a sentence a person reads. Quoted, so that an empty name - which
// the format carries and `check_name` will not make - reads as '' rather than as a gap.
std::string named(const std::string& s) { return "'" + s + "'"; }

// The process model, decoded, or the refusal that explains why not.
std::expected<process::FsmDef, CodeBlockError> machine_of(const model::Model& m,
                                                          const CodeBlockRef& ref) {
    const model::ProcessModel* pm = find_by_name(m.process_models, ref.process_model);
    if (pm == nullptr) {
        return std::unexpected(CodeBlockError{
            EditError::NoSuchObject,
            "the process model " + named(ref.process_model) + " is no longer in this document"});
    }
    auto def = decode_fsm(*pm);
    if (!def) {
        return std::unexpected(CodeBlockError{
            EditError::ValueInvalid,
            "this process model's state table cannot be read: " + def.error().path + ": " +
                def.error().message});
    }
    return *std::move(def);
}

}  // namespace

std::string_view to_string(CodeBlock b) {
    switch (b) {
        case CodeBlock::StateEnter: return "enter";
        case CodeBlock::StateExit: return "exit";
        case CodeBlock::TransitionCondition: return "condition";
        case CodeBlock::TransitionExecutive: return "executive";
        case CodeBlock::Header: return "header";
        case CodeBlock::StateVars: return "state variables";
        case CodeBlock::TempVars: return "temporary variables";
        case CodeBlock::Function: return "function";
        case CodeBlock::Diagnostic: return "diagnostic";
        case CodeBlock::Termination: return "termination";
    }
    return "?";
}

bool is_state_block(CodeBlock b) {
    return b == CodeBlock::StateEnter || b == CodeBlock::StateExit;
}

bool is_transition_block(CodeBlock b) {
    return b == CodeBlock::TransitionCondition || b == CodeBlock::TransitionExecutive;
}

bool is_model_block(CodeBlock b) { return !is_state_block(b) && !is_transition_block(b); }

process::BlockKind kind_of(CodeBlock b) {
    switch (b) {
        case CodeBlock::StateEnter: return process::BlockKind::StateEnter;
        case CodeBlock::StateExit: return process::BlockKind::StateExit;
        case CodeBlock::TransitionCondition: return process::BlockKind::TransitionCondition;
        case CodeBlock::TransitionExecutive: return process::BlockKind::TransitionExecutive;
        case CodeBlock::Header: return process::BlockKind::Header;
        case CodeBlock::StateVars: return process::BlockKind::StateVars;
        case CodeBlock::TempVars: return process::BlockKind::TempVars;
        case CodeBlock::Function: return process::BlockKind::Function;
        case CodeBlock::Diagnostic: return process::BlockKind::Diagnostic;
        case CodeBlock::Termination: return process::BlockKind::Termination;
    }
    return process::BlockKind::Header;
}

CodeBlock block_of(process::BlockKind k) {
    switch (k) {
        case process::BlockKind::StateEnter: return CodeBlock::StateEnter;
        case process::BlockKind::StateExit: return CodeBlock::StateExit;
        case process::BlockKind::TransitionCondition: return CodeBlock::TransitionCondition;
        case process::BlockKind::TransitionExecutive: return CodeBlock::TransitionExecutive;
        case process::BlockKind::Header: return CodeBlock::Header;
        case process::BlockKind::StateVars: return CodeBlock::StateVars;
        case process::BlockKind::TempVars: return CodeBlock::TempVars;
        case process::BlockKind::Function: return CodeBlock::Function;
        case process::BlockKind::Diagnostic: return CodeBlock::Diagnostic;
        case process::BlockKind::Termination: return CodeBlock::Termination;
    }
    return CodeBlock::Header;
}

std::string transition_fingerprint(const process::TransitionDef& t) {
    return t.from + "\x1f" + t.to + "\x1f" + t.condition + "\x1f" + t.executive;
}

std::string transition_arrow(const process::TransitionDef& t) {
    return t.from + "\x1f" + t.to;
}

std::string arrow_of_fingerprint(std::string_view fingerprint) {
    // The first two fields of `transition_fingerprint`, which is where it puts the endpoints.
    std::size_t at = fingerprint.find('\x1f');
    if (at == std::string_view::npos) return std::string(fingerprint);
    at = fingerprint.find('\x1f', at + 1);
    return std::string(fingerprint.substr(0, at));
}

std::string code_block_title(const CodeBlockRef& ref) {
    std::string title = ref.process_model;
    if (is_state_block(ref.block)) {
        title += " / " + ref.state;
    } else if (is_transition_block(ref.block)) {
        title += " / transition " + std::to_string(ref.transition + 1);
    }
    title += " / ";
    title += to_string(ref.block);
    return title;
}

// --- reading ---------------------------------------------------------------------------------

namespace {

// The block's text out of a decoded machine. The lookups and their refusals are shared by the
// read and the commit so that the two can never disagree about whether the block is there.
std::expected<std::string, CodeBlockError> block_text(const process::FsmDef& def,
                                                      const CodeBlockRef& ref) {
    if (is_state_block(ref.block)) {
        const process::StateDef* s = find_by_name(def.states, ref.state);
        if (s == nullptr) {
            return std::unexpected(CodeBlockError{
                EditError::NoSuchObject,
                "the state " + named(ref.state) + " is no longer in this process model"});
        }
        return ref.block == CodeBlock::StateEnter ? s->enter_code : s->exit_code;
    }
    if (is_transition_block(ref.block)) {
        if (ref.transition >= def.transitions.size()) {
            return std::unexpected(CodeBlockError{
                EditError::IndexOutOfRange,
                "transition " + std::to_string(ref.transition + 1) +
                    " is no longer in this process model"});
        }
        const process::TransitionDef& t = def.transitions[ref.transition];
        if (!ref.fingerprint.empty() && transition_fingerprint(t) != ref.fingerprint) {
            return std::unexpected(CodeBlockError{
                EditError::NoSuchObject,
                "the transition this window was opened on is no longer at position " +
                    std::to_string(ref.transition + 1)});
        }
        return ref.block == CodeBlock::TransitionCondition ? t.condition_code : t.executive_code;
    }
    switch (ref.block) {
        case CodeBlock::Header: return def.header_block;
        case CodeBlock::Function: return def.function_block;
        case CodeBlock::Diagnostic: return def.diagnostic_block;
        case CodeBlock::Termination: return def.termination_block;
        case CodeBlock::StateVars:
        case CodeBlock::TempVars: {
            const std::vector<std::string>& lines =
                ref.block == CodeBlock::StateVars ? def.state_vars : def.temp_vars;
            std::string out;
            for (std::size_t i = 0; i < lines.size(); ++i) {
                if (i != 0) out += '\n';
                out += lines[i];
            }
            return out;
        }
        default: break;
    }
    return std::unexpected(CodeBlockError{EditError::KindInvalid, "no such block"});
}

}  // namespace

std::expected<std::string, CodeBlockError> read_code_block(const model::Model& m,
                                                           const CodeBlockRef& ref) {
    auto def = machine_of(m, ref);
    if (!def) return std::unexpected(def.error());
    return block_text(*def, ref);
}

// --- committing ------------------------------------------------------------------------------

std::expected<CommandPtr, CodeBlockError> commit_code_block(const model::Model& m,
                                                            const CodeBlockRef& ref,
                                                            const std::string& text) {
    auto def = machine_of(m, ref);
    if (!def) return std::unexpected(def.error());
    // The same lookup the read does, for its refusals: a commit into a hole is refused HERE,
    // where the state can be named, rather than by the command, whose `NoSuchObject` cannot say
    // which name it did not find.
    if (auto existing = block_text(*def, ref); !existing) {
        return std::unexpected(existing.error());
    }

    if (is_state_block(ref.block)) {
        return std::make_unique<SetStateCode>(ref.process_model, ref.state, ref.block, text);
    }
    if (is_transition_block(ref.block)) {
        return std::make_unique<SetTransitionCode>(ref.process_model, ref.transition, ref.block,
                                                   text);
    }
    return std::make_unique<SetModelBlock>(ref.process_model, ref.block, text);
}

// --- when a block is committed -----------------------------------------------------------------

std::string_view to_string(CommitTrigger t) {
    switch (t) {
        case CommitTrigger::Apply: return "apply";
        case CommitTrigger::FocusLost: return "focus lost";
        case CommitTrigger::WindowClosing: return "window closing";
    }
    return "?";
}

bool commits_on(CommitTrigger t) {
    switch (t) {
        case CommitTrigger::Apply:
        case CommitTrigger::FocusLost:
        case CommitTrigger::WindowClosing:
            return true;
    }
    return false;
}

bool proceeds_after_refusal(CommitTrigger t) {
    (void)t;
    return false;
}

}  // namespace netlab::ui
