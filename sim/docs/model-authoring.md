# Authoring a model: how a user's own code becomes simulation behaviour

Status: **design, nothing implemented.** This document settles the shape of the work and names what
is still unmeasured. It is written before the code so that the decision can be argued with rather
than discovered afterwards.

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
- `ProcessModel`: a header block (includes and declarations), state variables (the members that
  persist for the life of one process), a function block (helpers the states call), and temporary
  variables.

Serialisation is additive by luck of an earlier decision: `model::ProcessModel::state_table` is an
opaque `Value` compound (`sim/modules/model/include/netlab/model/model.hpp:118`) with a
`fsm_version` the codec checks by name, and there is an `extensions` list beside it. A document
written by this build stays readable by an older one until `fsm_version` is raised, and the codec
already refuses a version it does not know **by name** rather than by crashing.

### 3.2 The generator

From (FSM + blocks) emit one C++ translation unit: a class deriving from `process::Process`, the
state variables as members, the function block as member functions, one method per state entry and
exit, one `bool` method per transition condition, and a `bind(Bindings&)` that registers each under
the name the FSM uses. The user's code is placed inside those method bodies behind `#line`
directives, so a compiler diagnostic names **the user's own line in the user's own block**, not a
line of generated scaffolding.

The generator is a pure function from model to text, which means it is testable without a compiler:
given a model, assert the emitted unit. That is how it will be tested.

### 3.3 Compile and load

Invoke the system C++ compiler to produce a shared object, `dlopen` it, and take a factory from one
`extern "C"` entry point. Cache on a hash of (emitted source, compiler identity, flags) so that a
model whose code did not change is not rebuilt. Determinism of the run is unaffected: the artefact
is a function of the model, and the kernel calls it at instants it already scheduled.

### 3.4 Diagnostics in the editor

Parse the compiler's output, map file and line back through the `#line` map to the block and offset
the user typed in, and show it on that state or transition. **This stage decides whether the feature
is a product or a demonstration.** A compiler error that arrives as a wall of text about a generated
file the user never saw is not usable; the same error attached to the state whose enter block has
the typo is. It is listed as its own phase for that reason and must not be folded into 3.3.

### 3.5 Creating models

`AddProcessModel`, `AddNodeModel`, `AddPacketFormat`, with the delete and rename forms, in
`sim/ui/core`, validated the way every other command in that layer is: refusing exactly what the
loader refuses.

## 4. What this costs, stated before it is paid

- **A C++ compiler becomes a runtime requirement** of the authoring half of the product. The
  simulator itself keeps building and running without one; a document whose models carry no code
  keeps working.
- **The user's code runs inside the simulation process.** It can therefore crash the simulator, and
  it can break determinism — by reading a clock, by iterating a container in pointer order, by
  reading uninitialised memory. The reference has exactly this property. The decision to accept it
  is deliberate and belongs in writing here rather than being discovered later; what mitigations are
  worth it (a determinism lint over the emitted unit, a guard page, running the compile in a
  sandbox) is **not settled** and should be decided with a measurement, not an argument.
- **Compile latency** enters the edit loop. A process model is small and a warm compiler should cost
  about a second, but that is a guess and is marked as one: it must be measured on this machine
  before any figure is quoted, the way every other figure in these documents is.

## 4a. A gap the authoring path inherits: the layout is computed, and theirs is not

Both editors in this product compute their geometry — the node editor lays modules out in bands by
kind, the process editor runs a breadth-first layering over the states — and neither lets anything
be dragged. That was decided deliberately and for good reasons, which `ui-node.md` and
`ui-process.md` each argue in their own geometry section.

Observation of a real model shows the cost of it at scale. A 64-port Ethernet switch node model in
the reference library holds on the order of **three modules per port plus a shared switching
processor** — close to two hundred modules — arranged by hand into a readable fan, with the ports
down both sides and the streams converging on the centre. A computed band layout over two hundred
modules produces a band two hundred wide. The diagram would be correct and unreadable.

This is **not** part of the authoring path and is not fixed here, but it is recorded here because
authoring is what will produce models that large: as soon as a user can create node models, they
will create one with sixty-four ports, and the first thing they will meet is this. The options are
to store positions in the model (which the reference does, and which makes the model file carry
presentation), to improve the computed layout for repetitive structure, or to allow dragging over a
computed starting point. None of them is chosen yet.

## 5. Clean room

Nothing here was copied. The block set, the pipeline and the external-compiler requirement are
behaviour observed on the reference installation and described in our own words; the file format
below the observation is not reproduced, the generator's output is our own design against our own
`process::Process` and `Bindings`, and no symbol of the reference's API appears in it. Study notes
stay outside the repository under `~/netlab-oracles/`.

## 6. What is NOT settled

1. ~~Whether the declaration blocks are four or fewer.~~ **Settled by observation (section 2): the
   reference has six.** What is still open is whether ours needs all six — in particular whether a
   diagnostic block earns its place in a product whose debugger story is not yet written, and
   whether temporary variables are worth a block of their own rather than ordinary locals in the
   method the generator already emits.
2. Whether a transition condition should be an expression rather than a statement block.
3. What happens to a document whose models carry code when it is opened where no compiler exists —
   refuse the run with a clear reason, or run the models that need no compilation.
4. Whether the compiled artefact is cached inside the document or beside it.
5. Everything in section 4's second and third bullets: the mitigation set, and the latency.
6. The reference's own generator was not run. The VM's command relay stopped on 2026-12-12 at
   11:57 and this design did not need it, but a measurement of what the reference emits — and of how
   long it takes — is still owed before any claim of 1:1 on the authoring path.
