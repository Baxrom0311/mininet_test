#include "netlab/ui/palette.hpp"

#include <algorithm>
#include <memory>
#include <set>
#include <utility>

#include "edit_detail.hpp"

namespace netlab::ui {
namespace {

using detail::find_by_name;

// Ordering of the list a palette shows: by kind, then by name, then by the order the sources
// were added - which puts a shadowed entry directly after the entry that shadows it.
bool entry_before(const PaletteEntry& a, const PaletteEntry& b) {
    if (a.kind != b.kind) return a.kind < b.kind;
    if (a.name != b.name) return a.name < b.name;
    return a.source_index < b.source_index;
}

}  // namespace

const char* describe(PaletteKind k) {
    switch (k) {
        case PaletteKind::NodeModel: return "node model";
        case PaletteKind::LinkModel: return "link model";
    }
    return "model";
}

Palette Palette::from_document(const model::Model& m) {
    Palette p;
    std::size_t added = 0;
    p.sources_.push_back(std::make_unique<Source>(Source{std::string(), m}));
    p.add_models(m, 0, std::string(), &added);
    return p;
}

std::size_t Palette::add_library(const model::Model& library, std::string source) {
    const std::size_t index = sources_.size();
    sources_.push_back(std::make_unique<Source>(Source{source, library}));
    std::size_t added = 0;
    add_models(library, index, source, &added);
    return added;
}

std::expected<std::size_t, model::Error> Palette::add_library(const std::string& path) {
    auto loaded = model::load_file(path);
    if (!loaded) return std::unexpected(loaded.error());
    return add_library(*loaded, path);
}

void Palette::add_models(const model::Model& m, std::size_t source_index, const std::string& source,
                         std::size_t* added) {
    // What is already offered, so that "has this name been taken?" is a lookup and not a scan of
    // the whole palette for every model in the library. A library of 4000 models cost 20 ms the
    // other way, and the cost was growing with the square of the palette. Every name added
    // earlier is in here, which answers the same question `find` does: when an entry of that kind
    // and name exists at all, exactly one of them is the unshadowed one.
    std::set<std::pair<PaletteKind, std::string>> taken;
    for (const PaletteEntry& e : entries_) taken.emplace(e.kind, e.name);

    for (const model::NodeModel& nm : m.node_models) {
        PaletteEntry e;
        e.kind = PaletteKind::NodeModel;
        e.name = nm.name;
        e.description = nm.description;
        e.source = source;
        e.source_index = source_index;
        e.shadowed = !taken.emplace(PaletteKind::NodeModel, nm.name).second;
        entries_.push_back(std::move(e));
        ++*added;
    }
    for (const model::LinkModel& lm : m.link_models) {
        PaletteEntry e;
        e.kind = PaletteKind::LinkModel;
        e.name = lm.name;
        e.source = source;
        e.source_index = source_index;
        e.link_kind = lm.kind;
        e.shadowed = !taken.emplace(PaletteKind::LinkModel, lm.name).second;
        entries_.push_back(std::move(e));
        ++*added;
    }
    std::stable_sort(entries_.begin(), entries_.end(), entry_before);
}

std::vector<PaletteEntry> Palette::visible() const {
    std::vector<PaletteEntry> out;
    for (const PaletteEntry& e : entries_) {
        if (!e.shadowed) out.push_back(e);
    }
    return out;
}

const PaletteEntry* Palette::find(PaletteKind kind, const std::string& name) const {
    for (const PaletteEntry& e : entries_) {
        if (e.kind == kind && e.name == name && !e.shadowed) return &e;
    }
    return nullptr;
}

const model::Model* Palette::source_model(const PaletteEntry& e) const {
    if (e.source_index >= sources_.size()) return nullptr;
    return &sources_[e.source_index]->model;
}

// --- collect_node_model ---------------------------------------------------------------------

std::optional<ModelImport> collect_node_model(const model::Model& library, const std::string& name) {
    const model::NodeModel* nm = find_by_name(library.node_models, name);
    if (nm == nullptr) return std::nullopt;

    ModelImport out;
    out.node_model = *nm;
    for (const model::Module& mod : nm->modules) {
        if (mod.process_model.empty()) continue;
        if (find_by_name(out.process_models, mod.process_model) != nullptr) continue;
        const model::ProcessModel* pm = find_by_name(library.process_models, mod.process_model);
        if (pm == nullptr) continue;  // the library is incomplete; say so by leaving it out
        out.process_models.push_back(*pm);
    }
    // A packet format may carry another, so the walk is transitive; the guard is the library's
    // own format count, past which the references are a cycle the loader would have refused.
    std::vector<std::string> pending;
    for (const model::ProcessModel& pm : out.process_models) {
        for (const std::string& pf : pm.packet_formats) pending.push_back(pf);
    }
    for (std::size_t guard = 0; !pending.empty() && guard <= library.packet_formats.size() + 1;
         ++guard) {
        std::vector<std::string> next;
        for (const std::string& want : pending) {
            if (find_by_name(out.packet_formats, want) != nullptr) continue;
            const model::PacketFormat* pf = find_by_name(library.packet_formats, want);
            if (pf == nullptr) continue;
            out.packet_formats.push_back(*pf);
            for (const model::PacketField& f : pf->fields) {
                if (f.type == model::FieldType::Packet && !f.format_ref.empty()) {
                    next.push_back(f.format_ref);
                }
            }
        }
        pending = std::move(next);
    }
    return out;
}

// --- ImportNodeModel ------------------------------------------------------------------------

ImportNodeModel::ImportNodeModel(ModelImport import) : import_(std::move(import)) {}

std::string ImportNodeModel::describe() const { return "add the model " + import_.node_model.name; }

EditError ImportNodeModel::apply(model::Model& m) {
    conflict_.clear();
    if (const model::NodeModel* have = find_by_name(m.node_models, import_.node_model.name);
        have != nullptr) {
        if (*have == import_.node_model) return EditError::NameInUse;
        conflict_ = import_.node_model.name;
        return EditError::InUse;
    }
    // Every definition is checked before anything is appended: a command that returns an error
    // must leave the model exactly as it found it.
    for (const model::ProcessModel& pm : import_.process_models) {
        const model::ProcessModel* have = find_by_name(m.process_models, pm.name);
        if (have != nullptr && !(*have == pm)) {
            conflict_ = pm.name;
            return EditError::InUse;
        }
    }
    for (const model::PacketFormat& pf : import_.packet_formats) {
        const model::PacketFormat* have = find_by_name(m.packet_formats, pf.name);
        if (have != nullptr && !(*have == pf)) {
            conflict_ = pf.name;
            return EditError::InUse;
        }
    }

    process_added_ = packet_added_ = 0;
    for (const model::PacketFormat& pf : import_.packet_formats) {
        if (find_by_name(m.packet_formats, pf.name) != nullptr) continue;
        m.packet_formats.push_back(pf);
        ++packet_added_;
    }
    for (const model::ProcessModel& pm : import_.process_models) {
        if (find_by_name(m.process_models, pm.name) != nullptr) continue;
        m.process_models.push_back(pm);
        ++process_added_;
    }
    m.node_models.push_back(import_.node_model);
    node_model_added_ = true;
    return EditError::Ok;
}

void ImportNodeModel::revert(model::Model& m) {
    // Everything was appended, in this order, and nothing since has touched those lists.
    if (node_model_added_ && !m.node_models.empty()) m.node_models.pop_back();
    for (std::size_t i = 0; i < process_added_ && !m.process_models.empty(); ++i) {
        m.process_models.pop_back();
    }
    for (std::size_t i = 0; i < packet_added_ && !m.packet_formats.empty(); ++i) {
        m.packet_formats.pop_back();
    }
}

// --- ImportLinkModel ------------------------------------------------------------------------

ImportLinkModel::ImportLinkModel(model::LinkModel link_model) : lm_(std::move(link_model)) {}

std::string ImportLinkModel::describe() const { return "add the link model " + lm_.name; }

EditError ImportLinkModel::apply(model::Model& m) {
    if (find_by_name(m.link_models, lm_.name) != nullptr) return EditError::NameInUse;
    m.link_models.push_back(lm_);
    return EditError::Ok;
}

void ImportLinkModel::revert(model::Model& m) { m.link_models.pop_back(); }

}  // namespace netlab::ui
