#include "netlab/ui/fsm_commands.hpp"

#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

#include "netlab/ui/fsm_layout.hpp"  // computed_state_positions, kLayoutCoordLimit

#include "edit_detail.hpp"

namespace netlab::ui {
namespace {

using detail::check_name;
using detail::find_by_name;

// The engine's spelling of the one condition that is not evaluated with the others: the
// transition taken when no other condition out of the state was true.
constexpr const char* kDefaultCondition = "default";

const process::StateDef* find_state(const process::FsmDef& def, const std::string& name) {
    for (const process::StateDef& s : def.states) {
        if (s.name == name) return &s;
    }
    return nullptr;
}

// The state a machine starts in: the one `initial` names, or the first one declared when it
// names nothing. The engine resolves it the same way (`FsmEngine::compile`).
std::string initial_state(const process::FsmDef& def) {
    if (!def.initial.empty()) return def.initial;
    return def.states.empty() ? std::string() : def.states.front().name;
}

bool has_default_out_of(const process::FsmDef& def, const std::string& from, std::size_t ignore) {
    for (std::size_t i = 0; i < def.transitions.size(); ++i) {
        if (i == ignore) continue;
        if (def.transitions[i].from == from && def.transitions[i].condition == kDefaultCondition) {
            return true;
        }
    }
    return false;
}

}  // namespace

// --- FsmCommand --------------------------------------------------------------------------

EditError FsmCommand::apply(model::Model& m) {
    model::ProcessModel* pm = find_by_name(m.process_models, pm_);
    if (pm == nullptr) return EditError::NoSuchObject;
    auto def = decode_fsm(*pm);
    if (!def) {
        codec_error_ = def.error();
        return EditError::ValueInvalid;
    }
    if (EditError e = edit(*def); e != EditError::Ok) return e;
    old_table_ = pm->state_table;
    pm->state_table = encode_fsm(*def);
    return EditError::Ok;
}

namespace {

// What a value tree costs: its own nodes, the strings in them, and the vectors they hold. The
// walk is bounded by the nesting the loader allows (32), and a table this layer encoded is four
// deep.
std::size_t value_bytes(const model::Value& v) {
    std::size_t total = sizeof(model::Value) + v.s.capacity();
    for (const model::Value& item : v.items) total += value_bytes(item);
    for (const model::NamedValue& nv : v.fields) {
        total += sizeof(model::NamedValue) + nv.name.capacity() + value_bytes(nv.value);
    }
    return total;
}

}  // namespace

std::size_t FsmCommand::footprint() const { return 256 + value_bytes(old_table_); }

void FsmCommand::revert(model::Model& m) {
    if (model::ProcessModel* pm = find_by_name(m.process_models, pm_); pm != nullptr) {
        pm->state_table = old_table_;
    }
}

// --- AddState ----------------------------------------------------------------------------

AddState::AddState(std::string process_model, process::StateDef state)
    : FsmCommand(std::move(process_model)), state_(std::move(state)) {}

AddState::AddState(std::string process_model, std::string name, bool forced)
    : FsmCommand(std::move(process_model)) {
    state_.name = std::move(name);
    state_.forced = forced;
}

std::string AddState::describe() const { return "add state " + state_.name; }

EditError AddState::edit(process::FsmDef& def) {
    if (EditError e = check_name(state_.name); e != EditError::Ok) return e;
    if (find_state(def, state_.name) != nullptr) return EditError::NameInUse;
    def.states.push_back(state_);
    return EditError::Ok;
}

// --- DeleteState -------------------------------------------------------------------------

DeleteState::DeleteState(std::string process_model, std::string name)
    : FsmCommand(std::move(process_model)), name_(std::move(name)) {}

std::string DeleteState::describe() const { return "delete state " + name_; }

EditError DeleteState::edit(process::FsmDef& def) {
    auto it = std::find_if(def.states.begin(), def.states.end(),
                           [&](const process::StateDef& s) { return s.name == name_; });
    if (it == def.states.end()) return EditError::NoSuchObject;
    if (def.states.size() > 1 && initial_state(def) == name_) return EditError::InUse;

    def.states.erase(it);
    const auto before = def.transitions.size();
    std::erase_if(def.transitions, [&](const process::TransitionDef& t) {
        return t.from == name_ || t.to == name_;
    });
    transitions_removed_ = before - def.transitions.size();
    // The machine named this state as its initial one only if it was the last state left, which
    // the check above allowed; leaving a dangling name there would be a table the engine
    // refuses to compile.
    if (def.initial == name_) def.initial.clear();
    return EditError::Ok;
}

// --- RenameState -------------------------------------------------------------------------

RenameState::RenameState(std::string process_model, std::string from, std::string to)
    : FsmCommand(std::move(process_model)), from_(std::move(from)), to_(std::move(to)) {}

std::string RenameState::describe() const { return "rename state " + from_ + " to " + to_; }

EditError RenameState::edit(process::FsmDef& def) {
    if (EditError e = check_name(to_); e != EditError::Ok) return e;
    auto it = std::find_if(def.states.begin(), def.states.end(),
                           [&](const process::StateDef& s) { return s.name == from_; });
    if (it == def.states.end()) return EditError::NoSuchObject;
    if (to_ != from_ && find_state(def, to_) != nullptr) return EditError::NameInUse;

    rewritten_ = 0;
    it->name = to_;
    for (process::TransitionDef& t : def.transitions) {
        if (t.from == from_) { t.from = to_; ++rewritten_; }
        if (t.to == from_) { t.to = to_; ++rewritten_; }
    }
    if (def.initial == from_) def.initial = to_;
    return EditError::Ok;
}

// --- SetStateForced ----------------------------------------------------------------------

SetStateForced::SetStateForced(std::string process_model, std::string name, bool forced)
    : FsmCommand(std::move(process_model)), name_(std::move(name)), forced_(forced) {}

std::string SetStateForced::describe() const {
    return "make " + name_ + (forced_ ? " forced" : " unforced");
}

EditError SetStateForced::edit(process::FsmDef& def) {
    auto it = std::find_if(def.states.begin(), def.states.end(),
                           [&](const process::StateDef& s) { return s.name == name_; });
    if (it == def.states.end()) return EditError::NoSuchObject;
    it->forced = forced_;
    return EditError::Ok;
}

// --- SetInitialState ---------------------------------------------------------------------

SetInitialState::SetInitialState(std::string process_model, std::string name)
    : FsmCommand(std::move(process_model)), name_(std::move(name)) {}

std::string SetInitialState::describe() const {
    return name_.empty() ? "start in the first state" : "start in " + name_;
}

EditError SetInitialState::edit(process::FsmDef& def) {
    if (!name_.empty() && find_state(def, name_) == nullptr) return EditError::NoSuchObject;
    def.initial = name_;
    return EditError::Ok;
}

// --- SetStateEnterExec / SetStateExitExec ------------------------------------------------

SetStateEnterExec::SetStateEnterExec(std::string process_model, std::string state,
                                     std::string code)
    : FsmCommand(std::move(process_model)), state_(std::move(state)), code_(std::move(code)) {}

std::string SetStateEnterExec::describe() const {
    return "set the enter executive of " + state_;
}

EditError SetStateEnterExec::edit(process::FsmDef& def) {
    auto it = std::find_if(def.states.begin(), def.states.end(),
                           [&](const process::StateDef& s) { return s.name == state_; });
    if (it == def.states.end()) return EditError::NoSuchObject;
    if (it->enter_exec == code_) return EditError::NothingToDo;
    it->enter_exec = code_;
    return EditError::Ok;
}

SetStateExitExec::SetStateExitExec(std::string process_model, std::string state, std::string code)
    : FsmCommand(std::move(process_model)), state_(std::move(state)), code_(std::move(code)) {}

std::string SetStateExitExec::describe() const { return "set the exit executive of " + state_; }

EditError SetStateExitExec::edit(process::FsmDef& def) {
    auto it = std::find_if(def.states.begin(), def.states.end(),
                           [&](const process::StateDef& s) { return s.name == state_; });
    if (it == def.states.end()) return EditError::NoSuchObject;
    if (it->exit_exec == code_) return EditError::NothingToDo;
    it->exit_exec = code_;
    return EditError::Ok;
}

// --- MoveState ---------------------------------------------------------------------------

MoveState::MoveState(std::string process_model, std::string state, double x, double y)
    : FsmCommand(std::move(process_model)), state_(std::move(state)), x_(x), y_(y) {}

std::string MoveState::describe() const { return "move state " + state_; }

EditError MoveState::edit(process::FsmDef& def) {
    process::StateDef* s = nullptr;
    for (process::StateDef& candidate : def.states) {
        if (candidate.name == state_) {
            s = &candidate;
            break;
        }
    }
    if (s == nullptr) return EditError::NoSuchObject;
    if (!std::isfinite(x_) || !std::isfinite(y_)) return EditError::ValueInvalid;
    x_ = std::clamp(x_, -kLayoutCoordLimit, kLayoutCoordLimit);
    y_ = std::clamp(y_, -kLayoutCoordLimit, kLayoutCoordLimit);
    // A press and a release at one place is a move to where the state already is. The state must
    // already BE placed for that to hold: placing one for the first time at the coordinates it
    // happened to carry while unplaced is a real edit, because `has_position` changes.
    if (s->has_position && s->x == x_ && s->y == y_) return EditError::NothingToDo;
    s->x = x_;
    s->y = y_;
    s->has_position = true;
    return EditError::Ok;
}

bool MoveState::absorb(const Command& next) {
    const MoveState* m = dynamic_cast<const MoveState*>(&next);
    return m != nullptr && merge(*m);
}

bool MoveState::merge(const MoveState& next) {
    if (next.pm_ != pm_ || next.state_ != state_) return false;
    // The table this command is holding stays the one from BEFORE the drag, so one undo goes
    // back to where the drag started - including back to "not placed at all".
    x_ = next.x_;
    y_ = next.y_;
    return true;
}

// --- ArrangeFsm --------------------------------------------------------------------------

ArrangeFsm::ArrangeFsm(std::string process_model) : FsmCommand(std::move(process_model)) {}

std::string ArrangeFsm::describe() const { return "arrange " + pm_; }

EditError ArrangeFsm::edit(process::FsmDef& def) {
    // Computed with nothing stored taken into account, which is what makes this the arrangement
    // the machine is GIVEN rather than a rearrangement of the one it has.
    const std::vector<Point> want = computed_state_positions(def);
    if (want.size() != def.states.size()) return EditError::NoSuchObject;
    arranged_ = 0;
    bool changes = false;
    for (std::size_t i = 0; i < want.size(); ++i) {
        const process::StateDef& s = def.states[i];
        if (!s.has_position || s.x != want[i].x || s.y != want[i].y) {
            changes = true;
            break;
        }
    }
    if (!changes) return EditError::NothingToDo;
    for (std::size_t i = 0; i < def.states.size(); ++i) {
        def.states[i].x = want[i].x;
        def.states[i].y = want[i].y;
        def.states[i].has_position = true;
    }
    arranged_ = def.states.size();
    return EditError::Ok;
}

// --- AddTransition -----------------------------------------------------------------------

AddTransition::AddTransition(std::string process_model, process::TransitionDef transition)
    : FsmCommand(std::move(process_model)), t_(std::move(transition)) {}

AddTransition::AddTransition(std::string process_model, std::string from, std::string to,
                             std::string condition)
    : FsmCommand(std::move(process_model)) {
    t_.from = std::move(from);
    t_.to = std::move(to);
    t_.condition = std::move(condition);
}

std::string AddTransition::describe() const { return "connect " + t_.from + " to " + t_.to; }

EditError AddTransition::edit(process::FsmDef& def) {
    if (find_state(def, t_.from) == nullptr || find_state(def, t_.to) == nullptr) {
        return EditError::NoSuchObject;
    }
    if (t_.condition == kDefaultCondition &&
        has_default_out_of(def, t_.from, def.transitions.size())) {
        return EditError::DuplicateDefault;
    }
    def.transitions.push_back(t_);
    return EditError::Ok;
}

// --- DeleteTransition --------------------------------------------------------------------

DeleteTransition::DeleteTransition(std::string process_model, std::size_t index)
    : FsmCommand(std::move(process_model)), index_(index) {}

std::string DeleteTransition::describe() const {
    return "delete transition " + std::to_string(index_ + 1);
}

EditError DeleteTransition::edit(process::FsmDef& def) {
    if (index_ >= def.transitions.size()) return EditError::IndexOutOfRange;
    def.transitions.erase(def.transitions.begin() + static_cast<std::ptrdiff_t>(index_));
    return EditError::Ok;
}

// --- SetTransitionCondition / SetTransitionExecutive -------------------------------------

SetTransitionCondition::SetTransitionCondition(std::string process_model, std::size_t index,
                                               std::string condition)
    : FsmCommand(std::move(process_model)), index_(index), condition_(std::move(condition)) {}

std::string SetTransitionCondition::describe() const {
    return "set the condition of transition " + std::to_string(index_ + 1);
}

EditError SetTransitionCondition::edit(process::FsmDef& def) {
    if (index_ >= def.transitions.size()) return EditError::IndexOutOfRange;
    if (condition_ == kDefaultCondition &&
        has_default_out_of(def, def.transitions[index_].from, index_)) {
        return EditError::DuplicateDefault;
    }
    def.transitions[index_].condition = condition_;
    return EditError::Ok;
}

SetTransitionExecutive::SetTransitionExecutive(std::string process_model, std::size_t index,
                                               std::string executive)
    : FsmCommand(std::move(process_model)), index_(index), executive_(std::move(executive)) {}

std::string SetTransitionExecutive::describe() const {
    return "set the executive of transition " + std::to_string(index_ + 1);
}

EditError SetTransitionExecutive::edit(process::FsmDef& def) {
    if (index_ >= def.transitions.size()) return EditError::IndexOutOfRange;
    def.transitions[index_].executive = executive_;
    return EditError::Ok;
}

// --- ReorderTransition -------------------------------------------------------------------

ReorderTransition::ReorderTransition(std::string process_model, std::size_t from, std::size_t to)
    : FsmCommand(std::move(process_model)), from_(from), to_(to) {}

std::string ReorderTransition::describe() const {
    return "move transition " + std::to_string(from_ + 1) + " to position " +
           std::to_string(to_ + 1);
}

EditError ReorderTransition::edit(process::FsmDef& def) {
    if (from_ >= def.transitions.size() || to_ >= def.transitions.size()) {
        return EditError::IndexOutOfRange;
    }
    if (from_ == to_) return EditError::Ok;
    process::TransitionDef moved = def.transitions[from_];
    def.transitions.erase(def.transitions.begin() + static_cast<std::ptrdiff_t>(from_));
    def.transitions.insert(def.transitions.begin() + static_cast<std::ptrdiff_t>(to_),
                           std::move(moved));
    return EditError::Ok;
}

// --- the author's own code ---------------------------------------------------------------

SetStateCode::SetStateCode(std::string process_model, std::string state, CodeBlock block,
                           std::string code)
    : FsmCommand(std::move(process_model)),
      state_(std::move(state)),
      block_(block),
      code_(std::move(code)) {}

std::string SetStateCode::describe() const {
    return "edit the " + std::string(to_string(block_)) + " block of state " + state_;
}

EditError SetStateCode::edit(process::FsmDef& def) {
    if (!is_state_block(block_)) return EditError::KindInvalid;
    auto it = std::find_if(def.states.begin(), def.states.end(),
                           [&](const process::StateDef& s) { return s.name == state_; });
    if (it == def.states.end()) return EditError::NoSuchObject;
    std::string& target = block_ == CodeBlock::StateEnter ? it->enter_code : it->exit_code;
    if (target == code_) return EditError::NothingToDo;
    target = code_;
    return EditError::Ok;
}

SetTransitionCode::SetTransitionCode(std::string process_model, std::size_t index, CodeBlock block,
                                     std::string code)
    : FsmCommand(std::move(process_model)), index_(index), block_(block), code_(std::move(code)) {}

std::string SetTransitionCode::describe() const {
    return "edit the " + std::string(to_string(block_)) + " block of transition " +
           std::to_string(index_ + 1);
}

EditError SetTransitionCode::edit(process::FsmDef& def) {
    if (!is_transition_block(block_)) return EditError::KindInvalid;
    if (index_ >= def.transitions.size()) return EditError::IndexOutOfRange;
    process::TransitionDef& t = def.transitions[index_];
    std::string& target =
        block_ == CodeBlock::TransitionCondition ? t.condition_code : t.executive_code;
    if (target == code_) return EditError::NothingToDo;
    target = code_;
    return EditError::Ok;
}

SetModelBlock::SetModelBlock(std::string process_model, CodeBlock block, std::string code)
    : FsmCommand(std::move(process_model)), block_(block), code_(std::move(code)) {}

std::string SetModelBlock::describe() const {
    return "edit the " + std::string(to_string(block_)) + " block";
}

namespace {

// The lines of `text`, with the ones holding nothing but whitespace dropped. See the header for
// why an empty declaration is not something an author can mean.
std::vector<std::string> declaration_lines(const std::string& text) {
    std::vector<std::string> out;
    std::size_t at = 0;
    while (at <= text.size()) {
        const std::size_t nl = text.find('\n', at);
        const std::size_t end = nl == std::string::npos ? text.size() : nl;
        std::string line = text.substr(at, end - at);
        const bool blank = line.find_first_not_of(" \t\r") == std::string::npos;
        if (!blank) out.push_back(std::move(line));
        if (nl == std::string::npos) break;
        at = nl + 1;
    }
    return out;
}

std::string join_lines(const std::vector<std::string>& lines) {
    std::string out;
    for (std::size_t i = 0; i < lines.size(); ++i) {
        if (i != 0) out += '\n';
        out += lines[i];
    }
    return out;
}

}  // namespace

std::string SetModelBlock::normalised(CodeBlock block, const std::string& code) {
    if (block != CodeBlock::StateVars && block != CodeBlock::TempVars) return code;
    return join_lines(declaration_lines(code));
}

EditError SetModelBlock::edit(process::FsmDef& def) {
    switch (block_) {
        case CodeBlock::Header:
            if (def.header_block == code_) return EditError::NothingToDo;
            def.header_block = code_;
            return EditError::Ok;
        case CodeBlock::Function:
            if (def.function_block == code_) return EditError::NothingToDo;
            def.function_block = code_;
            return EditError::Ok;
        case CodeBlock::Diagnostic:
            if (def.diagnostic_block == code_) return EditError::NothingToDo;
            def.diagnostic_block = code_;
            return EditError::Ok;
        case CodeBlock::Termination:
            if (def.termination_block == code_) return EditError::NothingToDo;
            def.termination_block = code_;
            return EditError::Ok;
        case CodeBlock::StateVars:
        case CodeBlock::TempVars: {
            std::vector<std::string>& target =
                block_ == CodeBlock::StateVars ? def.state_vars : def.temp_vars;
            std::vector<std::string> lines = declaration_lines(code_);
            if (target == lines) return EditError::NothingToDo;
            target = std::move(lines);
            return EditError::Ok;
        }
        case CodeBlock::StateEnter:
        case CodeBlock::StateExit:
        case CodeBlock::TransitionCondition:
        case CodeBlock::TransitionExecutive:
            break;
    }
    return EditError::KindInvalid;
}

}  // namespace netlab::ui
