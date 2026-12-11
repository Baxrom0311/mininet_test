// The palette: what a user can place on the canvas.
//
// It is the node models and link models the document already holds, plus those of any library
// `.nlm` files the user has open, presented as one list with what a palette needs to show -
// a name, a description, and which kind of thing it is.
//
// NAME CLASHES. A model may be in more than one library, and two libraries may define different
// things under one name. The rule is FIRST WINS, with the document first of all:
//
//   1. the document's own models win over every library, because the document is what will be
//      saved and what the simulator will run - a palette that silently preferred a library's
//      definition would place a node that behaves differently from the one already on the canvas
//      under the same name;
//   2. among libraries, the one added first wins, which makes the order the user opened them in
//      the order of precedence, and makes the result independent of the file system;
//   3. the loser is NOT dropped. It stays in the list with `shadowed` set and its source named,
//      so the palette can tell the user that two libraries offer `ethernet_station` and which
//      one a placement will use. Silently hiding it is how a user ends up believing they placed
//      something they did not.
//
// IMPORTING. Placing from a library is not just an `AddNode`: the document must also gain the
// definition, or it would hold a node whose node model is not there. `collect_node_model`
// gathers a node model with the process models and packet formats it references, and
// `ImportNodeModel` is the command that puts them in.
#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "netlab/model/io.hpp"
#include "netlab/model/model.hpp"
#include "netlab/ui/command.hpp"

namespace netlab::ui {

enum class PaletteKind : std::uint8_t { NodeModel = 0, LinkModel };

const char* describe(PaletteKind k);

struct PaletteEntry {
    PaletteKind kind = PaletteKind::NodeModel;
    std::string name;
    std::string description;
    // Where it came from: empty for the document itself, otherwise the library's path as it was
    // given to `add_library`.
    std::string source;
    // Meaningful for a link model: a palette groups point-to-point, bus and radio separately
    // because they are not interchangeable - a bus link is placed once and tapped by many nodes.
    model::LinkKind link_kind = model::LinkKind::PointToPoint;
    // True when another entry of the same kind and name was added earlier and will be the one a
    // placement uses.
    bool shadowed = false;
    // Index into the palette's sources; `source_model` resolves it.
    std::size_t source_index = 0;

    bool operator==(const PaletteEntry&) const = default;
};

class Palette {
public:
    // The document's own models. This is always the first source, so the document always wins a
    // name clash.
    static Palette from_document(const model::Model& m);

    // Loads a library and adds its models. The file goes through `model::io::load_file`, so a
    // library is validated exactly like a document: a palette cannot offer a model out of a file
    // the simulator would refuse to read. Returns how many entries were added - including the
    // shadowed ones, because they are in the list.
    std::expected<std::size_t, model::Error> add_library(const std::string& path);

    // The same, for a library already in memory (and for tests). `source` is what the entries
    // report; it is not read as a path.
    std::size_t add_library(const model::Model& library, std::string source);

    // Every entry, ordered by (kind, name, the order its source was added). Shadowed entries sit
    // directly after the entry that shadows them.
    const std::vector<PaletteEntry>& entries() const { return entries_; }
    // Only the entries a placement can use.
    std::vector<PaletteEntry> visible() const;

    // The winning entry of that kind and name, or nothing. The pointer is into this palette's
    // own list and the next `add_library` invalidates it, so it is for looking at, not for
    // keeping.
    const PaletteEntry* find(PaletteKind kind, const std::string& name) const;
    // The model an entry came out of, for the import that placement needs. Unlike `find`, this
    // pointer SURVIVES a later `add_library`: a view resolves an entry's source when the user
    // picks it and then collects the import, and a library opened in between must not pull the
    // ground out from under it. Each source is held separately for that reason.
    const model::Model* source_model(const PaletteEntry& e) const;

    std::size_t source_count() const { return sources_.size(); }

private:
    void add_models(const model::Model& m, std::size_t source_index, const std::string& source,
                    std::size_t* added);

    struct Source {
        std::string name;    // empty = the document
        model::Model model;
    };
    // Held one by one, so that adding a source does not move the ones already there. A plain
    // `vector<Source>` reallocates, and every `const model::Model*` handed out by
    // `source_model` would then point into freed memory.
    std::vector<std::unique_ptr<Source>> sources_;
    std::vector<PaletteEntry> entries_;
};

// --- importing a definition into the document ---------------------------------------------

// A node model and everything it refers to: the process models its modules run, and the packet
// formats those process models name. Collected from a library so that placing a node from the
// palette leaves a document that stands on its own.
struct ModelImport {
    model::NodeModel node_model;
    std::vector<model::ProcessModel> process_models;
    std::vector<model::PacketFormat> packet_formats;

    bool operator==(const ModelImport&) const = default;
};

// Nothing when `library` has no node model of that name. A process model or packet format the
// library itself is missing is left out rather than invented: the import then produces a
// document the validator complains about, which is the honest outcome - the library is
// incomplete, and saying so is better than pretending the reference was never there.
std::optional<ModelImport> collect_node_model(const model::Model& library, const std::string& name);

// Adds a collected node model to the document, with every process model and packet format it
// needs that the document does not have yet.
//
// It REFUSES, with `EditError::InUse`, when the document already has a definition of one of
// those names whose content differs - `conflict()` says which. Taking the document's own
// definition would place a node that looks like the library's and behaves like the document's;
// overwriting it would change every node already placed. Neither is something to do quietly, so
// the user is told instead.
//
// A definition that is already there and IDENTICAL is not a conflict: a process model or packet
// format the document already has is simply not appended again, and a node model the document
// already has makes the whole import unnecessary, which is `EditError::NameInUse` - there is
// nothing for this command to do and nothing for an undo entry to undo.
class ImportNodeModel final : public Command {
public:
    explicit ImportNodeModel(ModelImport import);
    std::string describe() const override;
    EditError apply(model::Model& m) override;
    void revert(model::Model& m) override;

    const std::string& conflict() const { return conflict_; }
    std::size_t process_models_added() const { return process_added_; }
    std::size_t packet_formats_added() const { return packet_added_; }

private:
    ModelImport import_;
    std::string conflict_;
    bool node_model_added_ = false;
    std::size_t process_added_ = 0;
    std::size_t packet_added_ = 0;
};

class ImportLinkModel final : public Command {
public:
    explicit ImportLinkModel(model::LinkModel link_model);
    std::string describe() const override;
    EditError apply(model::Model& m) override;
    void revert(model::Model& m) override;

private:
    model::LinkModel lm_;
};

}  // namespace netlab::ui
