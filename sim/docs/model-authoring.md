# Authoring a model: how a user's own code becomes simulation behaviour

Status: **3.1, 3.2, 3.3, 3.4 and 3.6 are built; 3.5 is still design.** An authored model runs:
its author's code becomes a C++ translation unit, a compiler turns that into a shared object, the
simulator loads it and the kernel invokes it — and a person can now open a block in a window of
its own, type in it, commit it as one edit, press Compile and see the compiler's own complaint on
the state whose code it is about. What is left is the commands that create a model from nothing
(3.5). This document was written before any of the code so that the decisions could be argued with
rather than discovered afterwards; each phase keeps that text and adds what was actually built and
measured.

## 1. The gap this closes

A user of this product can today build the inside of a node and the shape of its state machine, and
cannot give either of them any behaviour of its own.

What already works, verified by reading the code rather than by recollection:

| | where |
|---|---|
| add, delete, rename a module; change its kind; wire streams and statistic wires between modules; bind a process model to a module; set and clear its attributes | `sim/ui/core/include/netlab/ui/node_model_commands.hpp`, exposed in the node editor as the `Connect` / `Disconnect` actions and the `Connections` table (`sim/ui/app/node/src/node_editor.cpp`) |
| add, delete, rename a state; set the initial state; mark a state forced; add, delete and reorder transitions; set a transition's condition | `sim/ui/core/include/netlab/ui/fsm_commands.hpp` |
| type text into a state's enter and exit executive and a transition's executive | `CodeEdit` in the process editor |
| add, delete, retype, resize and reorder the fields of a packet format | `sim/ui/core/include/netlab/ui/packet_commands.hpp` |

What does not work, and why:

**1. The text a user types is not code — it is a lookup key.** `StateDef::enter_exec` is documented
in `sim/modules/process/include/netlab/process/fsm.hpp:33` as a "bound executive name". At
instantiation `sim/modules/process/src/fsm.cpp:51` resolves it with `Bindings::find_exec`, and a
name that is not in the registry fails the model with `FsmErrc::UnboundExecutive`. The registry is
filled from C++ only, by `Bindings::exec("name", &Derived::method)` (`fsm.hpp:101`). So a state can
point at behaviour a C++ programmer compiled in, and a user cannot write behaviour at all. The
process editor's own specification already saw this coming and told the first wave not to assume an
executive name is an identifier chosen by a programmer — "once a user types them, they will not be"
(`ui-process.md` section 6).

**2. No model can be created from nothing.** `sim/ui/core` has `AddModule`, `AddState`,
`AddTransition`, `AddField`, `AddNode`, `AddLink`, `AddSubnet`, `AddScenario` — and no
`AddProcessModel`, `AddNodeModel` or `AddPacketFormat`. A model enters a document only by being
placed from a library. The model layer is ready for one (`ui-process.md` section 6 records that an
empty state table "is exactly what a freshly created `ProcessModel` holds"); the command to make it
is missing.

Together these are the difference between an editor of models and a tool for authoring them, and
the second is the point of the product.

## 2. What the reference does, observed

From the study notes outside this repository (`~/netlab-oracles/opnet-study/`), all of it observed
on the installation rather than taken from documentation:

- A process model file holds **declaration blocks**, the FSM's states and transitions with their
  canvas coordinates, **and the user's C code, stored inside the model file, one source line at a
  time**. The model file is the source of truth.
- **There are six code blocks, not the three the file-format note had named.** The process editor's
  toolbar carries one button each, and they are, by their captions: state variables, temporary
  variables, header block, function block, diagnostic block, termination block. The first opens the
  members that persist for the life of one process, the second the ones that do not, the third the
  declarations the unit begins with, the fourth the helpers the states call, and the last two are
  entry points the kernel calls rather than the state machine — one for a debugging hook, one for
  the end of the run. This settles open item 1 below, and it settles it **larger** than the design
  guessed.
- **Compiling is a first-class action in the editor, not a side effect of running.** The process
  editor has its own `Compile` menu beside `FSM` and `Code Blocks`. So the author's loop is edit,
  compile, read diagnostics — which is why section 3.4 is a phase of its own here.
- **The editor shows how much code each state holds.** Under every state in the diagram is a pair
  of numbers, the line counts of its entry and exit blocks (`47 / 16` on one state of the Ethernet
  MAC model, `224 / 270` on another). A state's weight is visible without opening it.
- A separate tool **generates a C translation unit** from that model file. In the shipped library
  there are 353 model files and only 172 generated units, so the generated file is a build artefact
  and not part of the model.
- The generated C is compiled by an **external, ordinary C compiler** — the installation's `PATH`
  carries Visual C++ 8 and `VCINSTALLDIR` beside the product's own `bin`.
- A further tool binds compiled process objects together with the simulation kernel into a
  standalone executable.

So the reference's answer to "how does a user change a protocol" is: **the user writes real code in
the model, a generator turns the model into a compilation unit, and a real compiler builds it.**
Three alternatives were considered and this is the one adopted, for the reason that it is the only
one that makes the 1:1 claim honest.

## 3. The design

The decisive and fortunate fact: **the simulation engine needs no change.** `Bindings` is already a
map from a name to a callable, and `FsmEngine` already resolves state and transition executives
through it. A generated C++ class that registers its own methods under exactly the names the FSM
already carries plugs into the existing interface without the engine knowing where the callable
came from. Everything below is additive.

### 3.1 The model carries code

`StateDef` and `TransitionDef` keep their executive **names** — they are the FSM's own wiring and
the diagram's labels — and gain the **bodies**:

- `StateDef`: `enter_code`, `exit_code`
- `TransitionDef`: `condition_code`, `executive_code`
- `ProcessModel`: **all six blocks, and all six are needed.** A header block (what the unit begins
  with: includes and file-scope declarations), state variables (the members that persist for the
  life of one process), temporary variables (the ones that do not), a function block (the helpers
  the states call), a diagnostic block and a termination block.

### `state_vars` and `temp_vars` carry OUR declarations, never the reference's

Decided 2026-12-17, and it applies to every model compiled into this build.

These two fields describe **what the class actually holds**, in our own identifiers and our own
C++ types. They are never a transliteration of the reference's state-variable block.

The reason is `sim/CONTRACT.md`'s clean-room rule, which is not negotiable. That rule lists what
may be taken from the installation -- state names, transitions, attributes, defaults, statistic
names, packet field layouts, pipeline-stage ordering -- and a **declaration** is not among them. A
state-variable block is C, in the reference's own header types and identifiers; reproducing it is
reproducing expression, not a fact. `sim/docs/framerelay.md` section 7 had raised exactly this
("the one place in the diff where a reference *declaration* rather than a *fact* is reproduced,
and whoever owns that convention should decide whether it stays"); this is that decision.

Two things were wrong, and only the first was the one we went looking for.

Before: twenty-one lists across ten modules named types that **do not exist in this repository** --
`IpT_Interface_Info`, `OspfT_Interface`, `IsisT_System`, `EigrpT_AS_Params`, `BgpT_Conn_Info`,
`RipT_Process_Params`, `ArpT_Vlan_Table_Entry`, `MplsT_Label_Space`, `OmsT_Qm_Info`, `TpalT_Port`,
`EthT_Frame_Bursting_Status`. Each appeared in exactly one place: the string list itself. They
documented the reference's structures, not ours.

And fourteen more lists named nothing at all -- `list app_records`, `double send_time`,
`int num_rx_busy`, `List tcb_list` -- identifiers no class here declares. Those modules had passed
the first check because they named no reference type either, which is not the same as naming ours.

After: every list names a member the class really declares, checked mechanically across all 46
lists. `ip_arp_v4` went from nine entries, three of which (`mac_ici`, `local_intf`, `arp_cache`)
were neither the reference's spelling nor ours, to the twenty-four members `IpArpV4` holds.

What this costs: our process editor's "State variables..." window no longer shows what OPNET's
shows for the same model. That is a deliberate, recorded deviation, and it costs nothing in
behaviour -- these fields are documentation for a compiled-in model; the state lives in the C++
members either way, and the generator only reads them for models authored in the interface.

What to write when adding a model: list the members in declaration order, grouping onto one entry
where the header groups them (`"int intrpt_code_, command_, src_port_"`). Put a value the model
recomputes on every invocation in `temp_vars`, even when the class holds it as a member, because
that is what the field means.

  The last two are the ones the first draft of this design left out, and they are in deliberately.
  They are entry points the **kernel** calls rather than the state machine, and that is exactly why
  no state is a natural home for them: a protocol a user writes has an end-of-run obligation — a
  counter to flush, a queue to account for, a statistic to close — that does not belong to any one
  state, and a model that cannot be asked to describe its own state is a model whose author debugs
  it by rebuilding it. Decided 2026-12-14. This closes open item 1 below.

Serialisation is additive by luck of an earlier decision: `model::ProcessModel::state_table` is an
opaque `Value` compound (`sim/modules/model/include/netlab/model/model.hpp:118`) with a
`fsm_version` the codec checks by name, and there is an `extensions` list beside it. A document
written by this build stays readable by an older one until `fsm_version` is raised, and the codec
already refuses a version it does not know **by name** rather than by crashing.

### 3.2 The generator — BUILT

`netlab::process::generate(const FsmDef&, const GenOptions&)` in
`sim/modules/process/{include/netlab/process/generate.hpp, src/generate.cpp}`.

From (FSM + blocks) it emits one C++ translation unit: the header block at file scope, a class
deriving from `process::Process`, the state and temporary variables as members, the function block
as member functions, one method per state entry and exit that has a body, one `bool` method per
transition condition and one `void` per transition executive, `diagnostic()` and `terminate()`, a
`table()` that rebuilds the `FsmDef`, a `bind(Binder&)` registering each method under the name the
table carries, and an `extern "C"` entry point that registers the model under the author's own name.

Four things it does on purpose:

- **A method is emitted only where there is a body.** An empty one would be dead code in the
  artefact, bound to nothing and called by nothing.
- **The table names the generated method where the author wrote code, and keeps the model's own
  name where they did not.** A model that binds its own hand-written C++ still works; the generator
  does not invent a name that no method answers to.
- **`#line` around every author block, both ways, and named per BLOCK.** Opening it points the
  compiler at the author's own line; closing it hands our own file back, without which every
  diagnostic *after* a block would be reported against the author's file at a line it does not
  have. The file name it gives is `<origin>/<owner>.<kind>` — `my_mac.nlm/idle.enter`,
  `my_mac.nlm/tr_again.cond`, `my_mac.nlm/function` — and **not** the model's name, because every
  block opens at line 1: with one shared name, a diagnostic reported at line 1 could not be
  attributed to any of them. `LineMap` cannot settle it either, since it is keyed on the
  *generated* line number and the directive is exactly what stops the compiler reporting those.
  So the two lookups are for the two cases, and both exist: `by_tag` when the directives are on,
  `at` / `author_line` when they are off.
- **It is a pure function.** Nothing in it opens a file, runs a compiler or reads a clock. That is
  what lets the tests assert the emitted text on a machine with no toolchain, and
  `test_generate.cpp` asserts the purity itself: the same model twice gives the same bytes.

It refuses these structural things and nothing else: a model with no name, a name with no character
that can appear in an identifier, two names that generate one method (**both** are named in the
message), a state with no name, a transition that carries code but has no name to call its method
after, and two names that are simply the same. The identifier a name becomes also avoids the three
words the generator itself emits into those scopes — a model called `diagnostic`, `terminate` or
`process` would collide with a method or with the namespace alias beside it — while the **registry
key stays the author's own name**; only the class is renamed. It does **not** check that the
author's code is valid C++ — that is the compiler's
job, and doing it here would mean writing a second C++ front end that disagrees with the first.

**Two deviations, recorded rather than hidden:**

1. State variables and temporary variables are both emitted as members, so a temporary survives an
   invocation when the model says it should not. Making it so needs a reset the process calls on
   entry, which belongs to 3.3 because only there is there a process to call it.
2. `diagnostic()` and `terminate()` are emitted as ordinary methods. `process::Process` has no
   virtual for either, so nothing calls them yet; 3.3 is where they get wired.

**Verified** on this machine, Debug with ASan and UBSan: 17 cases in
`sim/modules/process/tests/test_generate.cpp`, and the suite passing at 87 cases / 3897 assertions.
Separately and by hand — not as a test, because it needs a toolchain — the unit emitted for a model
with something in all six blocks was compiled by GCC 15.2.0 against the real headers with
`-Wall -Wextra -Werror`, to confirm that the text is not merely as expected but is C++. It compiles
clean.

The `#line` claim was then checked the only way it can be: by breaking the author's code on
purpose. A syntax error introduced into one transition's condition block was reported by the
compiler as

```
my_mac.nlm/tr_again.cond: In member function 'bool …::tr_tr_again_cond()':
my_mac.nlm/tr_again.cond:1:16: error: expected primary-expression before ';' token
```

and a second error, put in a *state's* enter block instead, as

```
my_mac.nlm/idle.enter:1:3: error: 'seen$' was not declared in this scope; did you mean 'seen'?
```

— which block, which line of it, which column. That is the whole of the input 3.4 needs, and it
exists today rather than being hoped for.

### 3.3 Compile and load — BUILT

`netlab::process::{find_toolchain, compile_model, load_model, load_models, lint_determinism}` in
`sim/modules/process/{include/netlab/process/compile.hpp, src/compile.cpp}`, with the three entry
points the module now calls on `process::Process` and the two deviations of 3.2 closed.

The pipeline, and the whole of it:

```
generate(def)    the model becomes text          3.2, a pure function, needs no toolchain
compile_model    the text becomes a shared object a compiler is run, or the cache answers
load_model       the object registers the model   dlopen, then one extern "C" entry point
```

`load_model` ends with the model in the `ProcessModelRegistry` under **the author's own name**, so
a module whose `process model` attribute names it starts as any other module does and the engine
never learns that the callable came from a file compiled ten milliseconds earlier.

**The compiler.** `$NETLAB_MODEL_CXX`, then `$CXX`, then `c++`, `g++`, `clang++` on `$PATH`. The
first that answers `--version` wins, and its first output line is its *identity*, which goes into
the cache key: the same model built by a different compiler is a different artefact.

**The flags are not a matter of taste, and this was measured rather than reasoned.** An artefact is
compiled with the same C++ standard, the same position independence and **the same sanitizers** as
the binary that will load it. The flags are read off the `netlab_warnings` target that the root
`CMakeLists.txt` configures, so `-DNETLAB_SANITIZE=OFF` or `-DNETLAB_TSAN=ON` cannot leave the two
disagreeing. The warning options are deliberately *not* passed on — `-Werror` over an author's own
code would turn a warning in their model into a refusal to run it — and `-Wall` alone is, so that
3.4 has warnings to show. What the mismatch costs, on this machine, GCC 15.2.0:

| host | artefact | result |
|---|---|---|
| ASan+UBSan | ASan+UBSan | loads and runs; the author's code is checked by the same sanitizers as ours |
| ASan+UBSan | neither | loads and runs, and the author's code is the one part of the process nothing checks |
| neither | ASan+UBSan | **refuses to load**: `ASan runtime does not come first in initial library list` |

The third row is why this is machinery and not a default. The second row is why matching is
preferred even where mismatching works: the author's code is exactly the code that most needs a
sanitizer, and libstdc++'s container annotations are only consistent when both sides agree.

**A binary that loads authored models must export its own symbols.** The artefact calls back into
`Process`, `Binder` and the KP layer, which live in the executable and not in any shared library,
so without `-rdynamic` (`ENABLE_EXPORTS` in CMake, set on `netlab_process_tests`) `dlopen` fails at
load time on undefined symbols. Every program that is to load authored models needs it; the
simulator's other binaries do not have it yet, and will need it when they grow a path to 3.5.

**Loading over a model that is already registered is refused rather than ignored.** The registry
keeps the *first* registration of a name and reports a duplicate, which the generated entry point
has no way to pass back, so a second load would leave the run using the other model — the previous
build of the same model during an editing loop, or a model compiled into this product whose name
the author happened to reuse. `load_model` checks before it compiles and says which. A run builds
its own registry, so the ordinary edit-compile-run loop never meets this.

**An empty include path is its own error.** The generated unit includes this product's headers, and
with nothing to say where they are the compile fails on the first `#include` with a diagnostic
about a file the author never wrote. It is the most likely deployment mistake and the most
confusing symptom, so it is caught before the compiler is run.

**The cache** is a directory of `<key>.so` and `<key>.cpp`, keyed on a 128-bit hash of the emitted
source, the compiler's command and identity, every flag, the include path, **and the newest
modification time of the headers in that include path**. The last is not in this design's original
list and is here because the design's list does not hold in a development tree: the headers move
under the cache, and an artefact built against an older `Process` than the binary loading it is a
crash with no line of ours in the trace. In a shipped product the headers travel with the binary
and the compiler identity would have covered it; here they do not. It costs a few hundred `stat` calls, which the measurement
below shows is nothing beside the compile. The source is kept beside the artefact because it is
what a compiler diagnostic is *about*.

**An artefact, once loaded, is never unloaded.** The registry holds a factory that lives in the
artefact's code, every process created from it has a vtable pointing into that code, and its
`FsmDef` is a static inside it. `dlclose` while any of those exists turns a model into a crash with
no line of ours in the trace, so `LoadedModel` does not own the handle in the destructor sense. A
model recompiled during an editing session produces a *new* key and therefore a new artefact; the
old one stays mapped, costing the tens of kilobytes it occupies.

**Determinism is unaffected, and that is tested rather than asserted.** The artefact is a function
of the model, the registration happens before the run, and the kernel calls the author's code at
instants it had already scheduled. `test_compile.cpp` runs an authored model that draws from the
process's own generator, counts, and sends packets across a partition boundary to a model compiled
into this build, at 1 and 2 partitions and 1, 2 and 4 threads, and requires every sample of every
statistic and every scalar to be identical — the same shape as the M/M/1 determinism suite.

#### The two deviations of 3.2, closed

**1. A temporary variable no longer survives an invocation.** Both variable blocks are now emitted
as private *bases* of the generated class rather than as runs of members in it, which buys three
things at once:

- resetting the temporaries is one assignment of a value-initialised aggregate.
  `Process::reset_temporaries()` is a virtual the generated class overrides with exactly that, and
  `ProcessorModule::run_process` calls it immediately before every invocation. That is the whole of
  the distinction the model file draws between the two blocks, and with both as plain members
  there was no way to draw it;
- **both blocks now start at zero.** A generated constructor value-initialises each base, so an
  author who wrote `int seen` gets 0 and not whatever the allocator left there. This was not in the
  plan and is not cosmetic: an indeterminate initial value is the exact opposite of a reproducible
  run, and an author of a C process model expects zeroed process memory;
- the author still writes `seen = 0;` and not `sv_.seen = 0;`, because a base's names are in scope
  unqualified inside the class's own methods.

**2. `diagnostic()` and `terminate()` are called.** `Process` declares a virtual for each, doing
nothing, which every model compiled into this build inherits; the generator emits an override only
where the author wrote that block. `Network::run_until` runs every live process's **termination
block** once, after the last endsim interrupt and before anything reads the results, in module
creation order and then slot order — a property of the topology and not of the partitioning, so it
is the same for every thread count. `Network::diagnose(module)` and `diagnose_all()` run the
**diagnostic block**, which nothing in a run calls: it answers a question, and the caller that asks
it in the reference is the debugger. Neither is an invocation — the FSM does not advance and no
interrupt is current, so a KP that needs one answers `NoContext` while logging, statistics and
scalars work, which is what an end-of-run obligation is made of.

#### What was verified, and on which build

Debug with ASan and UBSan, GCC 15.2.0, this machine, `netlab_process_tests`: **97 cases / 4123
assertions**, the nine new ones of `test_compile.cpp` included (a tenth, the measurement, is
tagged `[.]` and runs only when asked for). The authored model of `test_compile.cpp` carries
something in every one of the six blocks; the suite asserts that it compiles, loads, registers,
runs, counts in a state variable, counts 1 and only 1 in a temporary on every invocation, sends
packets that a compiled-in `sink` receives, writes its scalar from the termination block, prints
from the diagnostic block only when asked, is answered from the cache the second time and not the
first, produces a different key for one changed character, refuses to load over a name the registry
already holds, and gives bit-identical results at 1/2 partitions and 1/2/4 threads. A deliberate
syntax error in one state's exit block is reported by the compiler as `test.nlm/idle.exit:...`,
which is the input 3.4 needs.

The same suite passes in the **optimised build** (Release, `-DNETLAB_SANITIZE=OFF`), where the
artefact is built with `-O2` and no sanitizers: 97 cases / 4123 assertions.

It was also run in the **ThreadSanitizer** build
(`-DNETLAB_SANITIZE=OFF -DNETLAB_TSAN=ON`), where `NETLAB_MODEL_HOST_FLAGS` becomes
`-fsanitize=thread` and the artefact is built with it: 97 cases / 4123 assertions, no race
reported, the authored model's cross-partition determinism case included. Those two builds are the
only thing that exercises the flag-tracking machinery, which is why they were run rather than
reasoned about.

The cases that need a compiler ask for one first and **skip** rather than fail, so the suite passes
on a machine with no toolchain. The cases that need none — which models carry code, what happens
when there is no compiler, the determinism lint — are not guarded and run everywhere.

### 3.4 Diagnostics in the editor — BUILT

Parse the compiler's output, map file and line back through the `#line` map to the block and offset
the user typed in, and show it on that state or transition. 3.3 carries the compiler's output to it
verbatim and unparsed, in `LoadError::output`, together with the `LineMap` whose `by_tag` turns the
file name the compiler quotes back into the author's block — nothing in the loader parses a
diagnostic, because a parser of compiler output belongs to the editor. **This stage decides
whether the feature is a product or a demonstration.** A compiler error that arrives as a wall of
text about a generated file the user never saw is not usable; the same error attached to the state
whose enter block has the typo is. It is listed as its own phase for that reason and must not be
folded into 3.3.

**What was built**, all of it Qt-free in `sim/ui/core` and tested headlessly:

| piece | where |
|---|---|
| `parse_compiler_output` → `RawDiagnostic{file, line, column, severity, message, context}` | `sim/ui/core/{include/netlab/ui/diagnostics.hpp, src/diagnostics.cpp}` |
| `map_diagnostics(output, LineMap, generated_file)` → `DiagnosticSet` of `CodeDiagnostic{severity, message, in_author_code, block, owner, line, column, file, context}` | same |
| `DiagnosticSet::{for_block, worst_for_state, worst_for_transition, count, elsewhere, summary}` | same — `for_block` is what a window marks its lines from, `worst_for_*` is what the diagram marks a state or an arrow from |
| `compile_model_code(model, process_model)` → `CompileReport{ok, compiled, no_compiler, carries_code, headline, diagnostics, lint, seconds, artefact}` | `sim/ui/core/{include/netlab/ui/model_compile.hpp, src/model_compile.cpp}` |
| the `Compile` action (F7), the red ring on a state and the red arrow and badge on a transition, the wash on the line in the open window, the caret moved to it | `sim/ui/app/process/src/{process_editor.cpp, fsm_diagram.cpp, code_window.cpp}` |

**How a diagnostic reaches the block, end to end.** `compile_model_code` decodes the model,
generates the unit **itself** — `generate` is a pure function, so its `LineMap` is the same map
`compile_model` builds internally, and a *failed* compile does not hand one back — then calls
`process::compile_model` with `GenOptions::origin` set to the model's own name, so every `#line`
tag reads `my_mac/idle.enter`. The compiler quotes that name back, `map_diagnostics` matches it
against `BlockSpan::tag`, and the line the compiler gives **is already the author's own line**.
Nothing is computed, estimated or guessed: the directive did the work in 3.2 and this stage reads
the answer.

Five things it does deliberately:

- **A diagnostic is never dropped.** One whose file is a system header or our own generated
  scaffolding is kept, marked `in_author_code = false`, and shown as "not in your code" with the
  file the compiler named. Dropping it would hide a real error, and the error that matters most to
  an author is often in a header they have never opened.
- **Output that matches nothing becomes one fatal diagnostic carrying that text**, so there is no
  input for which a refused compile looks like silence. `Segmentation fault (core dumped)` on its
  own is reported as a fatal error whose context is that line.
- **The earliest severity marker in a line wins, not the first in our table.** A warning whose own
  message contains `: error: ` is a warning; taking the table's order would read it as an error
  whose file name is most of the warning.
- **Template spew is capped** at 500 diagnostics, 40 context lines each and 4000 characters a
  message — and a capped set **says** it was capped, in its summary. A `static_assert` in a header
  routinely produces megabytes, and an editor that turned all of it into widgets would stop
  responding over one wrong type in an author's code.
- **The fallback for directives-off exists and is tested.** `LineMap::at` / `author_line` place a
  diagnostic that quotes the generated file by its *generated* line; a line of our own scaffolding
  in that same file resolves to no span, which is "not in your code", correctly.

**The editor never loads.** `compile_model_code` compiles and stops. `load_model` would `dlopen`
the artefact and register the model in a registry that keeps the FIRST registration of a name and
never unloads (3.3), so loading from an editing session would leave the process holding every
build of every model its user had typed and would refuse the second compile of a model. Compiling
answers the only question the editor has, which is whether the author's code is code.

**A diagnostic belongs to the code that was compiled.** The editor remembers which process model
its diagnostics are about and shows nothing when the chooser moves to another one: marking a state
whose code a compiler has never seen would be worse than marking nothing.

**Verified** on this machine, Debug with ASan and UBSan, GCC 15.2.0: the 14 cases of
`sim/ui/core/tests/test_diagnostics.cpp` and the diagnostics cases of
`sim/ui/app/process/tests/test_code_window.cpp`. Two of those cases drive a **real compiler** and
skip where there is none, the way `netlab_process_tests` does: a `seen$ = 1;` typo in a state's
enter block is reported by GCC, parsed, and lands on `idle / enter` at line 1 with
`worst_for_state("idle") == Error` — one diagnostic, no noise — and the model whose code is code
compiles, then answers from the cache the second time.

### 3.5 Creating models — BUILT

`AddProcessModel`, `AddNodeModel`, `AddPacketFormat`, with the delete and rename forms, in
`sim/ui/core`, validated the way every other command in that layer is: refusing exactly what the
loader refuses.

All nine are in `sim/ui/core/include/netlab/ui/definition_commands.hpp`, with
`tests/test_definition_commands.cpp` (31 cases) beside them; the catalogue entry and the reasoning
are `sim/docs/ui-core.md` 2.1.4 and 2.2. Four things were decided while building it, and they are
decisions rather than typing:

1. **"Refusing exactly what the loader refuses" was taken literally, so the rules are not restated
   here at all.** A creation command takes a WHOLE definition and can therefore be handed anything a
   dialog can build. `sim/modules/model` gained three per-definition entry points —
   `validate_process_model`, `validate_node_model`, `validate_packet_format` — implemented by the
   very functions `model::validate` runs over a document, against a context model that supplies the
   references. The command checks the name and its uniqueness (the two things only it can know) and
   hands the rest to the loader; a refusal is `EditError::DefinitionInvalid` and `problem()` carries
   the loader's own path and wording. A second copy of the width rules or the attribute-schema rules
   in the editor would have drifted, and the copy that already exists in `packet_commands.cpp` is
   the evidence.

2. **Deleting a referenced definition is refused, not cascaded.** `InUse`, with `blocked_by()`
   naming the first referrer in words and `references()` counting them. A cascade would have to edit
   documents out of sight of the gesture, and in two of the three cases could not leave a valid
   document behind at all — a processor must name a process model, and a `Packet` field must name a
   format. `sim/docs/ui-core.md` 2.1.4 is the full argument and states the other half of the rule: a
   delete still cascades inside the editor the gesture happened in.

3. **A rename of a process model moves the name inside its own state table**, through
   `retarget_fsm_model`. This phase is the reason it matters: `process::load_model` registers an
   authored model under `FsmDef::model` and `netmodel` instantiates a module by looking its
   `process_model` up in that registry by name, so a rename that moved `ProcessModel::name` and
   every module's reference and left the table alone would produce a document that validates, saves
   and loads, and whose authored model registers under a name nothing asks for. The loader cannot
   catch it: a state table is an opaque `Value` tree to `model::validate`.

4. **`AddProcessModel(name)` writes the name into the empty machine it creates**, for the same
   reason. The default `state_table` is an empty compound, which decodes to an `FsmDef` whose
   `model` is the empty string, and the first `AddState` re-encodes exactly that — so a model
   authored from scratch in the process editor would have registered itself under no name at all.
   The remaining half of this (a process model that arrives from a library or an older document) is
   written down as item 16 of `sim/docs/ui-core.md` section 8 rather than fixed here.

Not done in this phase: the Qt side. These are command-layer objects with no menu item on them
yet; the process editor and the code windows of 3.6 are where a user will reach them.

### 3.6 The code editor: a block is opened, read and changed in its own window — BUILT

Observed on the reference: choosing a block opens a **separate window** holding only that block's
text. Its title is the path to what is being edited — model, then state, then which block — it
carries its own File and Edit menus and an options menu, a small toolbar for undo, redo and the
clipboard, a line-number gutter down the left, colouring that distinguishes comments, literals,
keywords and called names, and a status bar showing which line the caret is on. The state diagram
stays open behind it, and more than one block can be open at a time.

**We do the same**, and the window's shape is not decoration:

- a block is edited *against* the diagram, not instead of it — the author needs to see which state
  they are typing into;
- the blocks of one model are edited together. An enter block and the function block holding the
  helper it calls are one thought; a single editor that had to be closed between them would make
  the author save, close and reopen to read their own helper;
- the title carrying model, state and block is what keeps several open windows apart.

What this needs that `sim/ui/core` does not have today:

- **A code buffer with its own undo stack, separate from the model's.** Typing must not push four
  hundred entries onto the `Command` stack that owns the document. The block reaches the model as
  **one** command — `SetStateCode`, `SetTransitionCode`, `SetModelBlock` — when the editor commits;
  character-level undo lives inside the editor and never touches the document. This is the same
  separation the project canvas already makes for a drag, arrived at for the same reason.
- **A lexer, and only a lexer.** It classifies comments, string and character literals, numbers,
  keywords and identifiers followed by `(`. It is not a parser and must never be one: if it is
  wrong, text is coloured wrongly, and that is the whole of the damage it can do.
- **An `EditError` for committing into a hole.** A state can be deleted in the diagram while an
  editor on its enter block is open. The commit is refused and says which state went. It does not
  silently recreate it, and it does not discard the text without saying so.

The window is Qt and lives in `sim/ui/app/process`. The buffer, the undo stack, the lexer, the
commit rule and the error cases are Qt-free, live in `sim/ui/core`, and are tested headlessly —
which is what keeps the rule in `CONTRACT.md` intact and keeps the editor's logic testable without
a display.

#### What was built

| piece | where | what it is |
|---|---|---|
| `CodeBuffer` | `sim/ui/core/{include/netlab/ui/code_buffer.hpp, src/code_buffer.cpp}` | the text, the caret and **its own** undo stack: one `CodeChange{pos, removed, inserted}` per edit, typing merged into a run that a newline or a deliberate `break_run` ends, a redo branch discarded by a new edit, and a byte budget (8 MiB) that forgets its oldest entries and never the newest |
| `lex_line` / `lex`, `CodeTokenKind`, `CodeLexState`, `is_code_keyword` | `.../code_lexer.hpp, src/code_lexer.cpp` | the lexer, and only a lexer |
| `CodeBlock`, `CodeBlockRef`, `read_code_block`, `commit_code_block`, `code_block_title`, `transition_fingerprint`, `transition_arrow`, `commits_on`, `proceeds_after_refusal` | `.../code_block.hpp, src/code_block.cpp` | which block, its text, the one command that commits it, and the commit rule |
| `SetStateCode`, `SetTransitionCode`, `SetModelBlock` | `.../fsm_commands.hpp, src/fsm_commands.cpp` | the three commands the design named. One undo entry for a whole block, `NothingToDo` for text the model already holds, `KindInvalid` for the wrong kind of block, `NoSuchObject` / `IndexOutOfRange` for a hole |
| `CodeWindow`, `CodeTextEdit` (the gutter), `CodeHighlighter` | `sim/ui/app/process/{include/netlab/ui/process/code_window.hpp, src/code_window.cpp}` | the window: title, File and Edit menus, toolbar, gutter, colouring, status bar |
| ten `Edit the ... block...` actions, `Compile`, the open-window bookkeeping | `sim/ui/app/process/src/process_editor.cpp` | one action per block, which is what the reference's own `Code Blocks` menu carries |

**The widget's own undo stack is turned off** (`QTextDocument::setUndoRedoEnabled(false)`) and
Ctrl+Z is the window's action over `CodeBuffer`. That is not belt and braces: with Qt's stack left
on, an undo would walk one stack while the buffer walked another and the two would disagree about
what the text is.

**Character-level history never reaches the document, and that is asserted rather than asserted
about.** `test_code_window.cpp` opens a block, types ten characters with real key events, and
requires `Document::can_undo()` to still be **false**; one Apply later it is true, the one entry's
text names the block, and one undo takes the whole block back and empties the stack again.

**The lexer's one known wrongness, recorded rather than fixed:** a raw string literal
(`R"(...)"`) spanning lines is lexed as an ordinary string that ends at the line's end, so the
lines after it are coloured as code. Following it needs the delimiter carried across the line, and
the state a Qt highlighter can carry is an `int`. It is a colour.

#### Open item 7, DECIDED: all three gestures commit, and a refused commit never closes the window

`commits_on(CommitTrigger)` answers **true for `Apply`, for `FocusLost` and for `WindowClosing`**,
and `proceeds_after_refusal` answers **false for all three**. The reasoning, which the document
asked for rather than leaving to whoever wrote the widget:

- **Closing must commit, because closing is what a person does when they are finished.** A window
  that discarded its text on close would be the exact failure this section exists to prevent, and
  no amount of "are you sure?" makes up for it — a dialog at that moment is a question whose
  wrong answer is unrecoverable.
- **Losing the focus must commit, because the panel beside the diagram already does.** `CodeEdit`
  in the process editor commits when the focus leaves it or on Ctrl+Return, and has since the
  first wave. Two editors in one product that disagree about what losing the focus means is a
  product whose users cannot form a habit. For a window of its own, "lost the focus" is
  `QEvent::WindowDeactivate`: the author went back to the diagram, or to another block.
- **An explicit Apply is needed anyway, because `Compile` reads the DOCUMENT.** A compile of a
  model while a window holds the line the author is asking about would answer a question they did
  not ask, so `compile_now` applies every dirty window first — and an author who wants to compile
  without closing anything needs a gesture that does only that.
- **The three are not redundant, they are one rule applied at three moments.** The rule is: *the
  buffer is never discarded in silence.* Every gesture that would end the author's attention on
  this block writes it down first.
- **And a refusal stops the gesture.** If the commit is refused — the state was deleted in the
  diagram behind the window — `closeEvent` calls `event->ignore()`, the window stays open holding
  the text, a banner names the state that went and says the text has not been saved, and the
  status bar carries the reason. A commit that cannot happen must not be allowed to look like one
  that did.

What this costs, stated: an author who types something, thinks better of it and closes the window
has committed it. That is one undo away (the document's own undo, one entry for the whole block),
and `Revert` in the window's File menu is the other way out before the fact. Losing an edit to an
undo is recoverable; losing it to a close is not.

#### What an open window does when the document moves under it

- **Not dirty: it follows the document.** Another view editing the same block, or an undo, refills
  the window.
- **Dirty: the author's text is left alone.** This is the one place the editor departs from "the
  widget always shows what the document holds", and it is the reason the window has a buffer of its
  own at all.
- **The block is gone: the window is orphaned, never closed.** The banner names what went; Apply
  stays enabled, so an author who puts the state back can commit.
- **A transition window whose arrow is still there is rebound, not orphaned.** Renaming a
  transition's condition in the panel changes the fingerprint the commit is checked against and
  leaves the arrow exactly where it was, so the editor updates the window's fingerprint when the
  endpoints still match (`transition_arrow`, `arrow_of_fingerprint`). Only for the model being
  shown, which is where this editor's own edits land.

#### One deviation, recorded

**The two declaration-list blocks lose the window's undo history at a commit.** `state_vars` and
`temp_vars` are a `std::vector<std::string>`, one declaration per entry, so `SetModelBlock` drops
the lines that hold nothing but whitespace — an empty entry is an empty declaration, which no
author means by pressing Return twice. The window then shows what the document holds, which is
this interface's rule for every field, and `show_text` is a load rather than an edit, so the
character-level history of that block goes with it. The other eight blocks are stored exactly as
typed and keep their history across a commit.

**Verified** on this machine, Debug with ASan and UBSan, GCC 15.2.0, headless under
`QT_QPA_PLATFORM=offscreen`: `netlab_ui_core_tests` **220 cases / 7756 assertions** (45 of those
cases are this work's, in four new files: 11 for the buffer, 8 for the lexer, 12 for the blocks
and their commit, 14 for the diagnostics) and `netlab_ui_process_tests` **73 cases / 1548
assertions**
(14 of those cases are this work's). All 38 ctest suites pass on this branch, the two long gates
included.

## 4. What this costs, stated before it is paid

- **A C++ compiler becomes a runtime requirement** of the authoring half of the product. The
  simulator itself keeps building and running without one; a document whose models carry no code
  keeps working.
- **The user's code runs inside the simulation process.** It can therefore crash the simulator, and
  it can break determinism — by reading a clock, by iterating a container in pointer order, by
  reading uninitialised memory. The reference has exactly this property. The decision to accept it
  is deliberate. **The mitigation set is now settled, and by the measurement 3.3 asked for rather
  than by argument — section 4b.**
- **Compile latency** enters the edit loop. It was a guess here and is now a figure: **1.54 s** for
  a six-block model in the development build (1.22 s in an optimised one), and under a millisecond
  when the cache answers. Section 4b has the table and the build each figure came from.

## 4b. The measurements, and what they decided

Measured on this machine (32 cores, Ubuntu 26.04, GCC 15.2.0) by `netlab_process_tests
"[measure]"` — a case tagged `[.]`, so `ctest` never runs it and every figure here can be
reproduced with one command. **Both builds were measured**, because the two things being compared
do not scale together: a compile is a child process whose cost barely moves, while an invocation
of the author's code is thirty-odd times cheaper once the sanitizers are gone. The model is the
one `test_compile.cpp` uses, with something in all six blocks — about 60 lines of the author's
code, 190 lines emitted. Compiles are the median of 7; the machine was shared with other work, and
a second run of the development column gave compile medians within 4% of these.

| | development build<br>Debug, ASan+UBSan | optimised build<br>Release, no sanitizers |
|---|---|---|
| compile, that build's own artefact flags | **1.54 s** (1.53–1.58) | **1.22 s** (1.18–1.27) |
| compile, `-O2` and no sanitizers, for comparison | 1.19 s | 1.18 s |
| cache hit: generate, hash, find the artefact | 0.77 ms | 0.083 ms |
| cache hit, then `dlopen` and register | 0.78 ms | 0.083 ms |
| the determinism lint over the whole model | 0.028 ms | 0.004 ms |
| **one invocation of the authored model**, whole run ÷ invocations | 21.97 µs | **0.382 µs** |
| **one round trip over a process boundary**, pipe to a child that echoes | 3.19 µs | 4.57 µs |

The invocation row is the whole run divided by the number of invocations, so it includes the
kernel's scheduling, the packet the model sends and the sink that receives it: it is an *upper*
bound on the author's own share. The round trip is the cheapest process boundary there is — one
byte each way over a pipe — so it is a *lower* bound on what moving an invocation out of process
would cost. Both bounds lean against the conclusion drawn from them, which is the point.

**What the latency decided.** 1.5 s is an edit-compile-read loop a person tolerates and does not
enjoy, and almost all of it is our own headers: the author's 60 lines are nothing beside
`process.hpp` and the kernel it pulls in — the same unit with the sanitizers off still costs 1.18 s.
Three consequences, two taken and one refused:

- the cache is **not** an optimisation, it is the feature. 0.08–0.8 ms against 1.2–1.5 s is the
  difference between a model that is recompiled when its code changes and one that is recompiled
  whenever anything asks for it;
- a compile is worth doing **before** it is needed — at the editor's own `Compile` action, which
  3.4 exists for, rather than at the start of the run;
- a precompiled header for the generated unit's fixed prologue is the obvious next lever and is
  **not** taken: it would make every artefact depend on a second build product whose staleness is
  one more thing to get wrong, and 1.2 s does not yet justify it. Revisit if 3.6 makes the loop
  tighter than the compile.

**What the mitigation set is, and what each cost.** Four were considered; the measurement sorted
them.

- **A determinism lint over the author's blocks: adopted.** `lint_determinism` scans every block
  for the names by which a model stops being a function of its seed — a random device, the C
  library's generator, a clock, a hash-ordered container, `getenv`, a thread of the model's own —
  and reports the block, the line within it and why, once per reason rather than once per name.
  It costs **0.028 ms**, which is one
  fifty-thousandth of a compile, so there is no case for leaving it out. It is a text scan and
  never a parse: a false positive costs a warning the author can ignore, while a parser costs a
  second C++ front end that disagrees with the first one. It **warns and never refuses**: a model
  that reads a clock is a model whose results are not reproducible, which is the author's decision
  to make and ours to point out.
- **Zero-initialising both variable blocks: adopted**, and it is the cheapest of the four — it
  costs the braces in a generated constructor. Reading uninitialised memory is one of the three
  ways section 4 named for an author to break determinism, and for the variables the model itself
  declares it is now impossible rather than discouraged.
- **Running the author's code out of process, behind a process boundary: refused, and the
  measurement is the reason — though not by the margin this document would have guessed.** In the
  optimised build one invocation costs 0.382 µs and the cheapest possible round trip costs
  4.57 µs, so the boundary is **twelve times the cost of the entire invocation**: a run of a
  million invocations would go from 0.4 s to about 5 s. Not the thousandfold an argument might have
  claimed, and more than enough — a simulator whose every run is thirteen times slower is a
  different product. Note how the development build inverts the appearance: there an invocation
  costs 21.97 µs against a 3.19 µs round trip, and the boundary looks like a 15% overhead. A
  decision taken on the development build's numbers would have been taken on the wrong ones, which
  is why both columns are here. What is given up by refusing it is diagnosed instead: the artefact
  carries the host's sanitizers (section 3.3), so a crash in the author's code arrives as an ASan
  or UBSan report naming their own block and line.
- **Sandboxing the compile: adopted in the weak form, which is the only one that is free.** The
  compiler is run with `posix_spawn` and no shell, so nothing a model's name or an include path
  contains can be read as a shell operator; it is given no flag an author controls; it writes into
  the cache directory and nowhere else; and the artefact is built into a unique temporary and
  renamed, so a half-written `.so` is never visible under its key. A container or a seccomp profile
  around the compiler is **not** adopted: the input to that compiler is a file this product wrote
  from a document the user is editing, which is the same trust boundary as the document itself.

## 4a. The geometry decision is REVERSED: positions are stored in the model

Both editors in this product compute their geometry — the node editor lays modules out in bands by
kind, the process editor runs a breadth-first layering over the states — and neither lets anything
be dragged. That was decided deliberately, and `ui-node.md` section 3 and `ui-process.md` section 3
each argue it at length and price the alternative honestly.

The authoring path removes the premise those arguments rest on. Both of them turn on the same
fact: *the document format carries no geometry, and no model in existence has a coordinate.* That
was true of a product whose models all ship inside it. It stops being true the moment a user can
create a node model, because from then on the models that exist are the ones a user arranged.

Observation of a real model shows the size of the problem. A 64-port Ethernet switch node model in
the reference library holds on the order of three modules per port plus a shared switching
processor — close to two hundred modules — arranged by hand into a readable fan, with the ports
down both sides and the streams converging on the centre. A computed band layout over two hundred
modules produces a band two hundred wide. The diagram would be correct and unreadable, and no
improvement to the band algorithm rescues it: which port belongs next to which is knowledge the
model does not carry and the author does.

**The decision, taken 2026-12-14: module and state positions are stored in the model, and the
existing computed layout becomes the starting arrangement for a model that has none.**

Both halves of that sentence carry weight.

- *Stored.* `model::Module` and `process::StateDef` gain a position. Moving one is a command —
  `MoveModule`, `MoveState` — in `sim/ui/core`, one undo entry per drag, coalesced over the drag
  the way the project canvas already coalesces a node move.
- *Starting arrangement, not fallback.* `ui::layout_of_node_model` and `ui::layout_fsm` are not
  deleted and do not become dead code. They are what a newly created model is given, once, at
  creation, and they remain the answer for a model read out of an older document that carries no
  positions — which is then written back with the positions it was given. There is never a model
  being drawn whose geometry is unknown.

The costs are exactly the ones the two geometry sections already priced. They are now accepted:

- **The format gains presentation.** A node model file stops being purely structural. This is what
  the reference does. The alternative that keeps the format clean — a sidecar keyed by model and
  module name — was priced in `ui-node.md` and costs more, because then a rename or a delete has to
  keep two files in step or leave an orphan behind.
- **Canonical bytes change.** The writer's rule that one model always produces one byte sequence
  still holds; what changes is that those bytes now carry coordinates, so a document written by
  this build differs from one written before it even when nobody dragged anything. That is a
  version bump, handled the way `fsm_version` 2 is handled in 3.1: read the old, write the new.
- **The views regain the guards they were spared.** A coordinate that came out of a document can be
  NaN, infinite or absurd. The project canvas already carries three guards for precisely this, and
  they are the template for what the node and process views now need. The work is not of an unknown
  shape.
- **Two documents must be corrected rather than left to contradict this one.** `ui-node.md`
  section 3 and `ui-process.md` section 3 stated that a module cannot be dragged and that the
  layout is a pure function of the model. They carried a note at the head of that section saying
  they were superseded here; **since 2026-12-17 both sections instead describe what the editors
  do**, and each keeps its original argument underneath — `ui-node.md` 3.0 and 3.3,
  `ui-process.md` 3.0 and 3.2 — with every item the argument priced marked as fixed, still true,
  or answered. What they say about *how* the computed layout works stays accurate and still
  applies, because that layout still runs. (And the layout *is* still a pure function of the
  model: a position is part of the model.)

This is recorded in the authoring design rather than in the UI documents because authoring is its
cause. It is not a change of taste about editors; it is the consequence of letting a user build
models large enough that no automatic arrangement can serve them.

### 4a.1 What was built — BOTH HALVES, 2026-12-17

Node-model geometry and FSM geometry are both done: stored, commanded, coalesced, versioned,
guarded, tested and documented. What each piece is:

| | where |
|---|---|
| a module's position | `model::Module::x`, `::y`, `::has_position` — the **centre** of its box, `.nlm` schema `Module`, **format minor 1** |
| a state's position | `process::StateDef::x`, `::y`, `::has_position` — the **centre** of its circle, state table **`fsm_version` 3** |
| moving one | `ui::MoveModule`, `ui::MoveState` in `sim/ui/core`, each with `absorb` so `Document::run_coalescing` makes one drag one undo entry |
| throwing an arrangement away | `ui::ArrangeNodeModel`, `ui::ArrangeFsm`, one undo entry that restores every previous position exactly |
| the starting arrangement | `ui::layout_of_node_model` and `ui::layout_fsm`, both now taking a `ui::LayoutMode`; `ui::computed_module_positions` / `ui::computed_state_positions` are what an `Arrange` stores and what a model is given |
| given to a document that has none | `ui::Document::open`, once, on the way in; `Document::arranged_on_open()` says how many |
| the gesture | a plain left-drag of a box or a circle **moves** it; **Shift** held draws a connection or a transition, which is the gesture that used to be plain |

**The gesture split, and why that way round.** In both editors a plain drag out of an object used
to be the only thing it could be — a connection — *because* there was no position for a drag to
change. There is one now, and moving is the commoner gesture by a wide margin, so moving is what a
plain drag does. The connect gesture keeps the same drag with Shift held, and loses nothing by it:
a wire can also be made from the node editor's `Connect` form and a transition from the process
editor's own panel, while a position can only be reached by dragging. The modifier is read **at
the press**, not on the first move, so letting go of the key halfway through a drag does not
change what the drag means — the project canvas reads Shift the same way for an additive
selection.

**What the views regained.** The three guards `ui-canvas.md` 3.9 records, in the two places they
belong:

1. a **non-finite** stored coordinate leaves the object to the layout engine — it is drawn,
   selectable and draggable, rather than culled. Culling is the canvas's answer for a node and is
   not available here: these diagrams are the only handle a module or a state has, so an object
   that cannot be clicked cannot be renamed, deleted or placed properly either. In
   `layout_of_node_model` and `layout_fsm`;
2. a **finite coordinate a very long way out** is clamped to `ui::kLayoutCoordLimit` (1e7, the
   canvas's `kPixelLimit`) for drawing. This is the worse of the two because such a document is
   **valid** — the validator asks a coordinate to be finite and nothing else — and one object at
   1e300 would put the diagram's bounds, and so the view's scroll range and its origin, out where
   nothing else on the sheet can be reached. Clamping is not correction: the model still holds
   what it held, and the object sits at the far edge of what a pointer can reach so that it can be
   dragged back. Also in the two layouts;
3. every **pixel is clamped before it is cast to an `int`**, in the views. The process diagram
   already had this; the node diagram gained it, along with the project canvas's
   `recompute_content(keep_view)` trick — the box the scroll bars span comes from the objects' own
   coordinates, so dragging the leftmost box to the right shrinks the box on the left, which moves
   the origin, which moves where the pointer points *while the pointer is holding something*, and
   the box then runs away from it.

**What a 200-module model now looks like**, measured by `netlab_ui_core_tests` rather than
asserted: a 64-port switch of 193 modules lays out as a band **10 000+ units wide** computed, and
as **under 1000 units wide** when its ports are placed down two columns with the fabric in the
middle — a factor of more than ten, and every one of the 193 boxes still answers `module_at` at
its own centre. That is the case section 4a exists for.

**The band guides go when the diagram is arranged.** `NodeLayout::placed` is how a view knows: the
node diagram draws its five band separators and captions only while `placed == 0`. Five horizontal
bands drawn across a hand-arranged diagram would be furniture describing a layout that is not on
screen, and a box dragged two bands up would sit under the wrong caption.

## 5. Clean room

Nothing here was copied. The loader of 3.3 is POSIX (`posix_spawn`, `dlopen`, `dlsym`) against our
own `Process` and `ProcessModelRegistry`; that the reference drives an external compiler is
behaviour observed on the installation, and how it drives one was neither read nor reproduced.

The block set, the pipeline and the external-compiler requirement are
behaviour observed on the reference installation and described in our own words; the file format
below the observation is not reproduced, the generator's output is our own design against our own
`process::Process` and `Bindings`, and no symbol of the reference's API appears in it. Study notes
stay outside the repository under `~/netlab-oracles/`.

## 6. What is NOT settled

1. ~~Whether the declaration blocks are four or fewer.~~ **Closed 2026-12-14.** Settled twice
   over: the reference has six (section 2), and all six are adopted, with the reason each is
   needed, in section 3.1.
2. Whether a transition condition should be an expression rather than a statement block.
3. ~~What happens to a document whose models carry code when it is opened where no compiler
   exists.~~ **Closed 2026-12-17. The document opens and edits; the RUN is refused, as a whole,
   before any of it starts.** `load_models` finds the toolchain before it compiles a single model,
   so a machine with no compiler produces one error naming every model that would have needed one
   and leaves the registry exactly as it was. The alternative — running the models that need no
   compilation — was refused for a reason the product cannot talk its way out of: a node whose
   process model is missing is a hole in the network, and a run with a hole in it produces results
   that look valid and are not. A user who cannot see the hole cannot discount the numbers. Editing
   is unaffected, because nothing about reading or changing a block needs a compiler: this is
   exactly the line between "the simulator keeps working without one" and "the authoring path does
   not", which section 4's first bullet draws. The error names what was looked for and
   `NETLAB_MODEL_CXX`, so the fix is in the message.
4. ~~Whether the compiled artefact is cached inside the document or beside it.~~ **Closed
   2026-12-17: beside it, never inside, in a directory of its own.** `$NETLAB_MODEL_CACHE`, else
   `$XDG_CACHE_HOME/netlab/models`, else `~/.cache/netlab/models`. Four reasons, in the order they
   decided it:
   - a document carrying a binary stops being portable. The artefact is a function of *this*
     machine's compiler and flags, so a document written here and opened elsewhere would carry an
     object that cannot load — and the writer's rule that one model always produces one byte
     sequence would break, because the bytes would depend on who compiled it last;
   - a binary inside a shared document is an execution vector. Opening someone's document would
     load their compiled code with no compile step in between, which is a different and much worse
     trust boundary than "a compiler the user ran turned the user's own code into an object";
   - losing the cache costs a compile and nothing else — 1.5 s by section 4b — because the artefact
     is reproducible from the model. A document is not allowed to grow for something that cheap to
     rebuild;
   - the key already carries the compiler's identity and the flags, so one cache serves every
     document on the machine and two documents with the same model share one artefact. A cache
     inside each document could not.
5. ~~Everything in section 4's second and third bullets: the mitigation set, and the latency.~~
   **Closed 2026-12-17 in section 4b**, with the measurement that was asked for, taken in both
   builds because the quantities being compared do not scale together: the latency is 1.54 s cold
   and 0.77 ms cached in the development build, 1.22 s and 0.083 ms in an optimised one; the lint
   and the zero-initialisation are adopted at 0.028 ms and nothing; the weak sandbox is adopted
   because it is free; and out-of-process execution of the author's code is refused because a
   process boundary measures twelve times the cost of a whole invocation in the optimised build —
   a margin the development build's own numbers would have got backwards.
6. ~~Inside the geometry decision of 4a: the unit and the clamp, optional or required, and
   whether an explicit "arrange automatically" survives.~~ **Closed 2026-12-17.** All three
   decided and built; 4a.1 is what was built and this is why.

   **The unit is the layout unit, which is a pixel at 1:1 zoom, and it is the centre of the
   object.** There was one other candidate — a unit of the model's own, say millimetres or a
   dimensionless grid step, converted on the way to a view — and it was refused for two reasons.
   The first is that the layout engines already emit these units, and 4a requires their output to
   be *stored as it stands* when a model is given a starting arrangement; a conversion there would
   mean the arrangement a model is given is not the arrangement it was drawn with. The second is
   that `Node::x`/`Node::y` on the project canvas are already in exactly this unit, so a second
   convention would mean this product measures position two ways. The centre rather than a corner,
   again because `Node::x` is a centre, and because a box whose size a view chooses cannot store a
   corner without storing the size too.

   **It is clamped on WRITE, and guarded — never silently corrected — on READ.** The two halves
   are deliberately asymmetric:
   - on write, `MoveModule` and `MoveState` **refuse** a non-finite coordinate with `ValueInvalid`
     (which is what `model::validate` says of such a coordinate too: a command refuses what the
     validator refuses) and **clamp** a finite one to `ui::kLayoutCoordLimit`. So nothing this
     product stores is ever outside the range a pointer can reach;
   - on read, nothing is rewritten. Clamping on read would make the writer's canonical-bytes rule
     lie in the one way that matters: read-then-write of a document nobody edited would change its
     bytes, and "same model, same bytes" would stop being a property of the model and start being a
     property of how many times it had been opened. Instead the **views** carry the three guards,
     which is where `ui-canvas.md` 3.9 put them and what 4a predicted. A coordinate out of a
     document is input, and input is guarded at the point of use, not laundered at the door.

   **A position is OPTIONAL PER OBJECT**, carried by a `has_position` flag beside the two
   coordinates. Four reasons, in the order they decided it:
   - it is the only way to answer the question `ui-node.md` 3 said option (b1) had no good answer
     to: "a module at (0, 0) and a module whose position has never been set are the same bytes and
     must mean different things". A sentinel coordinate cannot do it, because the validator refuses
     a non-finite double and (0, 0) is a position an author can choose. A flag can, and it costs
     one bool — and it is not even a new idiom in this format, which already spells `AttrDef`'s
     range `has_range` + `min` + `max` for the same reason;
   - it buys the behaviour 4a names as wanted: a module added to a hand-arranged 64-port switch is
     placed by the layout engine while its 192 neighbours keep what the author gave them.
     "Required for all" would mean `AddModule` has to invent a position, and the only one it could
     invent without consulting the layout engine is (0, 0) — on top of something;
   - it makes "there is never a model being drawn whose geometry is unknown" true **per object**
     rather than merely per model, which is strictly the stronger statement;
   - "all or none" cannot represent a half-arranged model, and a half-arranged model is exactly
     what a document is between two edits.

     What fills the gaps is fixed and testable rather than clever: the layout engine runs over the
     whole model as it always did, the placed objects take their stored positions, and **the block
     of unplaced ones is translated to sit below the placed ones**, keeping its own internal
     arrangement. A model with nothing placed therefore lays out byte-identically to the way it did
     before positions existed — which is what an older document and every model compiled into this
     build get — and a newly added object appears in a block of its own under the arrangement:
     visible, never on top of a neighbour, and in a place a test can name. The alternative, letting
     a new module keep its computed column index in a 200-module list, puts it at the right-hand
     end of a band over ten thousand units wide - off screen, and useless.

   **The editors KEEP an explicit "arrange automatically"** — `ui::ArrangeNodeModel` and
   `ui::ArrangeFsm`, in both editors' menus. Three reasons:
   - storing positions makes it possible to reach a state no gesture can get out of: a diagram
     arranged by somebody else at a scale this user cannot work in, or two hundred modules a script
     placed on top of each other. Without this the only cure is two hundred drags;
   - it is what keeps the layout engines **reachable by a user** rather than only by the path that
     reads an old document. 4a forbids them becoming dead code, and a code path whose only caller
     is a migration is on its way to being exactly that;
   - and it is only an acceptable thing to offer because it is **one undo entry that restores every
     previous position exactly**, including which objects had none. A command that destroys an
     author's work and cannot be taken back would not have been added whatever it bought. The node
     editor's form of it says so in words — "replacing the positions they had. Undo brings those
     back." — because a user should not have to discover that by trying it.
7. ~~Inside the editor of 3.6: which gesture commits a block.~~ **Closed 2026-12-17: all three —
   an explicit Apply, losing the focus, and closing the window — and a refused commit never
   completes the gesture that asked for it.** The rule is one sentence: *the buffer is never
   discarded in silence*, applied at every moment the author's attention leaves the block. It is
   two functions in `sim/ui/core` (`commits_on`, `proceeds_after_refusal`) rather than a habit of
   a widget's event handlers, so it is tested headlessly; the argument for each of the three, and
   what the decision costs, is in section 3.6.
8. The reference's own generator was not run. The VM's command relay stopped on 2026-12-12 at
   11:57 and this design did not need it, but a measurement of what the reference emits — and of how
   long it takes — is still owed before any claim of 1:1 on the authoring path.
