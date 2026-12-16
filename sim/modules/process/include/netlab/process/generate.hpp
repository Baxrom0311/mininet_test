#pragma once
// The generator: an authored process model (an `FsmDef` carrying the bodies its author wrote)
// becomes one C++ translation unit. Phase 2 of sim/docs/model-authoring.md.
//
// It is a PURE FUNCTION from model to text. Nothing here opens a file, runs a compiler or looks
// at a clock, and that is the point: the generator can be tested completely without a toolchain,
// by asserting the unit it emits for a given model. The compile-and-load step (3.3) is separate
// and is not in this header.
//
// What it emits, for a model named `m`:
//
//   - the header block, verbatim, at file scope, before anything of ours that could shadow it;
//   - a class deriving from `process::Process` whose `fsm()` returns a static table built from
//     the model, and whose `bind()` registers one callable per executive NAME in that table;
//   - the state variables and the temporary variables, each as a private BASE of the class, both
//     value-initialised by a generated constructor (so a declaration with no initialiser starts
//     at zero rather than at whatever was there), and the temporaries assigned a fresh value by a
//     `reset_temporaries()` override that `ProcessorModule::run_process` calls before every
//     invocation - which is what makes a temporary genuinely not survive one while a state
//     variable does. Bases and not members because the author writes `scratch = 1;` and not
//     `tmp_.scratch = 1;`, and a base's names are in scope unqualified;
//   - the function block as member functions;
//   - one method per state entry and exit, one `bool` method per transition condition and one
//     `void` method per transition executive, with the author's body inside;
//   - `diagnostic()` and `terminate()`, the two blocks the kernel calls rather than the machine,
//     as overrides of the virtuals `Process` declares for them, and only where the author wrote
//     one: `Network` runs every live process's termination block at the end of the run, and
//     `Network::diagnose` runs a diagnostic block when something asks for it;
//   - a registration function, so that loading the unit makes the model available by name.
//
// Every one of the author's bodies is emitted behind a `#line` directive, so a compiler
// diagnostic names THE AUTHOR'S OWN LINE IN THE AUTHOR'S OWN BLOCK and not a line of scaffolding
// they never wrote. `LineMap` is how 3.4 turns that back into a place in the editor.
#include <cstddef>
#include <expected>
#include <string>
#include <string_view>
#include <vector>

#include "netlab/process/fsm.hpp"

namespace netlab::process {

// Which block of the model a generated line came from.
enum class BlockKind {
    Header,
    StateVars,
    TempVars,
    Function,
    Diagnostic,
    Termination,
    StateEnter,
    StateExit,
    TransitionCondition,
    TransitionExecutive,
};
std::string_view to_string(BlockKind k);

// One author block, and where its first line landed in the emitted unit. `owner` is the state or
// transition name for the per-item kinds and empty for the model-wide ones.
//
// The mapping is deliberately coarse - block, not line. A generated line L belongs to the entry
// whose [first_line, first_line + line_count) contains it, and the author's line is then
// L - first_line + 1. That arithmetic is only correct because the body is emitted as one
// contiguous run with nothing of ours interleaved, which `generate` guarantees and
// `test_generate.cpp` asserts.
struct BlockSpan {
    BlockKind kind = BlockKind::Header;
    std::string owner;
    std::size_t first_line = 0;  // 1-based line in the emitted unit
    std::size_t line_count = 0;  // lines of the author's text, 0 for an empty block (not emitted)
    // The file name this block's `#line` directive gives the compiler: `<origin>/<owner>.<slug>`,
    // or `<origin>/<slug>` for a model-wide block. It is per BLOCK and not per model on purpose -
    // a compiler quotes this name back in its diagnostic, so the diagnostic itself says which
    // block it is about, and the line it quotes is already the author's own line within it.
    // `LineMap` cannot answer that question when the directives are on, because the directive is
    // exactly what stops the compiler reporting generated line numbers.
    std::string tag;
};

struct LineMap {
    std::vector<BlockSpan> spans;
    // The block a compiler's quoted file name refers to, or nullptr for a name we did not emit.
    // This is the lookup 3.4 uses when `line_directives` is on; `at` is the one for when it is off.
    const BlockSpan* by_tag(std::string_view tag) const;
    // The block containing 1-based `line` of the emitted unit, or nullptr for a line of ours.
    const BlockSpan* at(std::size_t line) const;
    // The author's 1-based line within that block. 0 when `line` belongs to no block.
    std::size_t author_line(std::size_t line) const;
};

struct GeneratedUnit {
    std::string source;
    std::string class_name;      // the C++ class the unit declares
    std::string register_name;   // the extern "C" entry point that registers the model
    LineMap map;
};

enum class GenErrc {
    EmptyModelName,     // a model must have a name: it is the registry key and the class name
    BadModelName,       // no character of it can start a C++ identifier
    NameCollision,      // two states (or two transitions) produce the same generated method name
    EmptyStateName,
    UnnamedCodeOwner,   // a transition carries code but no name, so no method can be named for it
};
std::string_view to_string(GenErrc e);

struct GenError {
    GenErrc code;
    std::string message;
    std::string owner;  // the state or transition at fault, where there is one
};

struct GenOptions {
    // Namespace the class is emitted into. Authored models are kept out of `netlab::` proper so
    // that an author's own name can never collide with ours.
    std::string name_space = "netlab::authored";
    // The stem of the `#line` file name for every author block - the editor's own path for the
    // model. Each block appends its own owner and kind to it, so a compiler's diagnostic names
    // the block and not just the model. Empty = the model's own name.
    std::string origin;
    // `#line` directives are what make a diagnostic point at the author's line. Off only for a
    // test that wants to read the emitted text without them.
    bool line_directives = true;
};

// Emit the unit. Fails only on the five structural problems above - it does NOT check that the
// author's code is valid C++, because that is the compiler's job and doing it here would mean
// writing a second C++ front end that disagrees with the first one.
std::expected<GeneratedUnit, GenError> generate(const FsmDef& def, const GenOptions& opt = {});

// The C++ identifier a model, state or transition name becomes. Exposed because the editor needs
// it to show the author what their method will be called, and because a test asserts it directly.
// Every character that cannot appear in an identifier becomes '_', a leading digit is prefixed
// with '_', and a name that is a C++ keyword gains a trailing '_'.
std::string identifier_of(std::string_view name);

}  // namespace netlab::process
