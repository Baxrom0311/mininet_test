#include "netlab/ui/canvas/canvas_editor.hpp"

#include <QAction>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QKeySequence>
#include <QLabel>
#include <QListWidget>
#include <QListWidgetItem>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSplitter>
#include <QToolButton>
#include <QVBoxLayout>
#include <QVariant>
#include <algorithm>
#include <cmath>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "netlab/ui/commands.hpp"

namespace netlab::ui::canvas {
namespace {

// What a palette row carries, so that a click on it knows what it is without parsing its text.
constexpr int kEntryKindRole = Qt::UserRole + 1;
constexpr int kEntryNameRole = Qt::UserRole + 2;

QString describe_entry(const ui::PaletteEntry& e) {
    QString text = QString::fromStdString(e.name);
    if (e.kind == ui::PaletteKind::LinkModel) {
        const char* kind = "link";
        switch (e.link_kind) {
            case model::LinkKind::PointToPoint: kind = "point to point"; break;
            case model::LinkKind::Bus: kind = "bus"; break;
            case model::LinkKind::Radio: kind = "radio"; break;
        }
        text += QStringLiteral(" (%1)").arg(QString::fromUtf8(kind));
    }
    if (!e.source.empty()) {
        text += QStringLiteral(" [%1]").arg(QString::fromStdString(e.source));
    }
    return text;
}

}  // namespace

CanvasEditor::CanvasEditor(DocumentHost& host, QWidget* parent) : Editor(host, parent) {
    setObjectName(QStringLiteral("editor.canvas"));

    auto* column = new QVBoxLayout(this);
    column->setContentsMargins(0, 0, 0, 0);

    // The breadcrumb: the scope's parent chain, every step of it a way back.
    auto* crumb_host = new QWidget(this);
    crumb_row_ = new QHBoxLayout(crumb_host);
    crumb_row_->setContentsMargins(4, 2, 4, 2);
    crumb_row_->addStretch(1);
    column->addWidget(crumb_host);

    auto* split = new QSplitter(Qt::Horizontal, this);
    auto* side = new QWidget(split);
    auto* side_column = new QVBoxLayout(side);
    side_column->setContentsMargins(2, 2, 2, 2);
    side_column->addWidget(new QLabel(QStringLiteral("Palette"), side));
    palette_list_ = new QListWidget(side);
    palette_list_->setObjectName(QStringLiteral("canvas.palette"));
    side_column->addWidget(palette_list_);
    auto* open = new QPushButton(QStringLiteral("Open library..."), side);
    open->setObjectName(QStringLiteral("canvas.open_library"));
    side_column->addWidget(open);
    split->addWidget(side);

    view_ = new CanvasView(host, split);
    split->addWidget(view_);
    split->setStretchFactor(0, 0);
    split->setStretchFactor(1, 1);
    // The sheet is what the user works on; the palette is a list of names. Left to the two
    // widgets' size hints the list took a third of the window.
    split->setSizes({200, 800});
    column->addWidget(split, 1);

    status_ = new QLabel(this);
    status_->setObjectName(QStringLiteral("canvas.status"));
    status_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    column->addWidget(status_);

    // The actions are built here, once, because the frame asks for the list exactly once when
    // this editor is added: their text and enabled state move, the list does not.
    const auto make = [this](const char* name, const QString& text, QKeySequence key) {
        auto* a = new QAction(text, this);
        a->setObjectName(QString::fromUtf8(name));
        if (!key.isEmpty()) a->setShortcut(key);
        return a;
    };
    select_all_ = make("canvas.select_all", QStringLiteral("Select all"), QKeySequence::SelectAll);
    deselect_ = make("canvas.deselect", QStringLiteral("Select nothing"), QKeySequence{});
    delete_ = make("canvas.delete", QStringLiteral("Delete selected"), QKeySequence::Delete);
    enter_ = make("canvas.enter", QStringLiteral("Open subnet"),
                  QKeySequence(Qt::CTRL | Qt::Key_Down));
    up_ = make("canvas.up", QStringLiteral("Up one level"), QKeySequence(Qt::CTRL | Qt::Key_Up));
    new_subnet_ = make("canvas.new_subnet", QStringLiteral("New subnet here"), QKeySequence{});
    place_ = make("canvas.place", QStringLiteral("Place from palette"), QKeySequence{});
    zoom_in_ = make("canvas.zoom_in", QStringLiteral("Zoom in"), QKeySequence::ZoomIn);
    zoom_out_ = make("canvas.zoom_out", QStringLiteral("Zoom out"), QKeySequence::ZoomOut);
    zoom_reset_ = make("canvas.zoom_reset", QStringLiteral("Zoom 1:1"),
                       QKeySequence(Qt::CTRL | Qt::Key_0));
    zoom_fit_ = make("canvas.zoom_fit", QStringLiteral("Zoom to fit"),
                     QKeySequence(Qt::CTRL | Qt::Key_9));

    connect(select_all_, &QAction::triggered, this, [this] { view_->select_all(); });
    connect(deselect_, &QAction::triggered, this, [this] { view_->clear_selection(); });
    connect(delete_, &QAction::triggered, this, &CanvasEditor::on_delete);
    connect(enter_, &QAction::triggered, this, [this] {
        if (const auto one = view_->selection().single();
            one && one->kind == ui::ObjectKind::Subnet) {
            view_->set_scope(one->name);
        }
    });
    connect(up_, &QAction::triggered, this, [this] { view_->go_up(); });
    connect(new_subnet_, &QAction::triggered, this, &CanvasEditor::on_new_subnet);
    connect(place_, &QAction::triggered, this, &CanvasEditor::arm_from_palette);
    connect(zoom_in_, &QAction::triggered, this, [this] { view_->zoom_in(); });
    connect(zoom_out_, &QAction::triggered, this, [this] { view_->zoom_out(); });
    connect(zoom_reset_, &QAction::triggered, this, [this] { view_->zoom_reset(); });
    connect(zoom_fit_, &QAction::triggered, this, [this] { view_->zoom_to_fit(); });
    connect(open, &QPushButton::clicked, this, &CanvasEditor::on_open_library);

    connect(view_, &CanvasView::selection_changed, this, &CanvasEditor::on_view_selection);
    connect(view_, &CanvasView::scope_changed, this, [this] {
        refresh_breadcrumb();
        refresh_actions();
    });
    connect(view_, &CanvasView::status_message, this, &CanvasEditor::say);
    connect(view_, &CanvasView::place_node_requested, this, &CanvasEditor::on_place_node);
    connect(view_, &CanvasView::place_link_requested, this, &CanvasEditor::on_place_link);
    connect(palette_list_, &QListWidget::itemSelectionChanged, this,
            &CanvasEditor::arm_from_palette);

    rebuild_palette();
    refresh_breadcrumb();
    refresh_actions();
}

CanvasEditor::~CanvasEditor() = default;

QList<QAction*> CanvasEditor::menu_actions() const {
    return {place_,     select_all_, deselect_,   delete_,    new_subnet_, enter_,
            up_,        zoom_in_,    zoom_out_,   zoom_reset_, zoom_fit_};
}

void CanvasEditor::document_changed(ChangeScope scope) {
    if (scope == ChangeScope::Metadata) return;  // the file moved, not the model
    if (scope == ChangeScope::Reloaded) {
        view_->document_reloaded();
        libraries_.clear();  // another document's libraries are not this one's
        rebuild_palette();
        say(QString{});
        refresh_breadcrumb();
        refresh_actions();
        return;
    }
    view_->rebuild();
    if (palette_shape_changed()) rebuild_palette();
    refresh_breadcrumb();
    refresh_actions();
    // No command is submitted from here, in any branch. The host announces every edit it
    // accepts, so an edit made from this handler would announce itself.
}

// --- the palette -------------------------------------------------------------------------

void CanvasEditor::rebuild_palette() {
    catalogue_ = ui::Palette::from_document(model());
    for (const auto& [source, library] : libraries_) catalogue_.add_library(library, source);

    // The list's own selection signal re-arms the view, and a `clear()` emits one with nothing
    // selected - which in the middle of a placement (an import changes what the document defines,
    // so this runs from inside the placement's first command) would disarm the tool the user is
    // holding. The view keeps whatever it was armed with; only the rows are rebuilt.
    const QSignalBlocker quiet(palette_list_);
    const QString armed = view_ == nullptr ? QString{} : view_->armed_entry();
    palette_list_->clear();
    for (const ui::PaletteEntry& e : catalogue_.entries()) {
        auto* row = new QListWidgetItem(describe_entry(e), palette_list_);
        row->setData(kEntryKindRole, static_cast<int>(e.kind));
        row->setData(kEntryNameRole, QString::fromStdString(e.name));
        if (e.shadowed) {
            // Not hidden: a user who cannot see that two libraries offer `station` ends up
            // believing they placed something they did not. It just cannot be picked.
            row->setFlags(row->flags() & ~Qt::ItemIsSelectable & ~Qt::ItemIsEnabled);
            row->setToolTip(QStringLiteral("shadowed; a placement uses the other one"));
        }
        if (QString::fromStdString(e.name) == armed && !e.shadowed) {
            palette_list_->setCurrentItem(row);
        }
    }

    palette_shape_.clear();
    for (const model::NodeModel& nm : model().node_models) palette_shape_.push_back(nm.name);
    for (const model::LinkModel& lm : model().link_models) palette_shape_.push_back(lm.name);
}

bool CanvasEditor::palette_shape_changed() const {
    if (palette_shape_.size() != model().node_models.size() + model().link_models.size()) {
        return true;
    }
    std::size_t i = 0;
    for (const model::NodeModel& nm : model().node_models) {
        if (palette_shape_[i++] != nm.name) return true;
    }
    for (const model::LinkModel& lm : model().link_models) {
        if (palette_shape_[i++] != lm.name) return true;
    }
    return false;
}

bool CanvasEditor::open_library(const QString& path) {
    model::Model library;
    const std::expected<model::Model, model::Error> loaded = model::load_file(path.toStdString());
    if (!loaded.has_value()) {
        say(QStringLiteral("%1 could not be opened: %2")
                .arg(path, QString::fromStdString(loaded.error().message)));
        return false;
    }
    libraries_.emplace_back(path.toStdString(), *loaded);
    rebuild_palette();
    say(QStringLiteral("opened %1").arg(path));
    return true;
}

void CanvasEditor::on_open_library() {
    // The one dialog this directory raises, and it is raised from a button the user pressed. A
    // test calls `open_library` with a path instead, exactly as the frame's tests answer its
    // choosers; nothing in an automatic path reaches a modal dialog.
    const QString path = QFileDialog::getOpenFileName(this, QStringLiteral("Open model library"),
                                                      QString{}, QStringLiteral("*.nlm"));
    if (!path.isEmpty()) open_library(path);
}

void CanvasEditor::arm_from_palette() {
    const QListWidgetItem* row = palette_list_->currentItem();
    if (row == nullptr || !row->isSelected()) {
        view_->arm_select();
        refresh_actions();
        return;
    }
    const QString name = row->data(kEntryNameRole).toString();
    const auto kind = static_cast<ui::PaletteKind>(row->data(kEntryKindRole).toInt());
    if (kind == ui::PaletteKind::NodeModel) {
        view_->arm_place_node(name);
        say(QStringLiteral("click the sheet to place a %1").arg(name));
    } else {
        view_->arm_place_link(name);
        say(QStringLiteral("click the two nodes a %1 joins").arg(name));
    }
    refresh_actions();
}

// --- placing -----------------------------------------------------------------------------

std::string CanvasEditor::fresh_name(ui::ObjectKind kind, const char* stem) const {
    const model::Model& m = model();
    // The names already in use, SORTED ONCE, so that trying a candidate is a binary search
    // rather than a scan of the document.
    //
    // The scan was the version that shipped, and it is quadratic on exactly the document this
    // editor produces: a project whose nodes are `node_1 ... node_2000` makes the first 2000
    // candidates all taken, so the search was 2000 scans of 2000 names - 112 ms of one click in
    // the development build, 2.3 ms optimised, growing with the SQUARE of the project. Sorted,
    // the same answer costs one pass and 2000 binary searches.
    //
    // A sorted vector rather than a hash set deliberately: nothing here iterates it, but a
    // container whose order depends on a hash has no business anywhere near a name a document
    // ends up holding (sim/CONTRACT.md).
    std::vector<std::string_view> taken;
    switch (kind) {
        case ui::ObjectKind::Node:
            taken.reserve(m.nodes.size());
            for (const model::Node& o : m.nodes) taken.emplace_back(o.name);
            break;
        case ui::ObjectKind::Link:
            taken.reserve(m.links.size());
            for (const model::Link& o : m.links) taken.emplace_back(o.name);
            break;
        case ui::ObjectKind::Subnet:
            taken.reserve(m.subnets.size());
            for (const model::Subnet& o : m.subnets) taken.emplace_back(o.name);
            break;
    }
    std::sort(taken.begin(), taken.end());
    for (std::size_t n = 1;; ++n) {
        const std::string candidate = std::string(stem) + "_" + std::to_string(n);
        if (!std::binary_search(taken.begin(), taken.end(), std::string_view(candidate))) {
            return candidate;
        }
    }
}

bool CanvasEditor::ensure_node_model(const ui::PaletteEntry& e) {
    if (e.source.empty()) return true;  // the document's own definition
    const model::Model* library = catalogue_.source_model(e);
    if (library == nullptr) {
        say(QStringLiteral("the library that defines %1 is no longer open")
                .arg(QString::fromStdString(e.name)));
        return false;
    }
    const std::optional<ui::ModelImport> import = ui::collect_node_model(*library, e.name);
    if (!import) {
        say(QStringLiteral("%1 is not in that library any more")
                .arg(QString::fromStdString(e.name)));
        return false;
    }
    const ui::EditError r = submit(std::make_unique<ui::ImportNodeModel>(*import));
    if (r == ui::EditError::Ok || r == ui::EditError::NameInUse) {
        // `NameInUse` is the document already holding exactly this definition: there is nothing
        // to import and nothing to say.
        return true;
    }
    // `ImportNodeModel::conflict()` names the definition that differs, and it cannot be read
    // here: a refused command is destroyed inside the document, and `submit` hands back an
    // `EditError` and nothing else. Naming it would need the frame to return the command, so the
    // message says what it can - see sim/docs/ui-canvas.md section 9.
    say(QStringLiteral("%1 cannot be placed: the document already defines one of its models "
                       "differently")
            .arg(QString::fromStdString(e.name)));
    return false;
}

bool CanvasEditor::ensure_link_model(const ui::PaletteEntry& e) {
    if (e.source.empty()) return true;
    const model::Model* library = catalogue_.source_model(e);
    if (library == nullptr) {
        say(QStringLiteral("the library that defines %1 is no longer open")
                .arg(QString::fromStdString(e.name)));
        return false;
    }
    for (const model::LinkModel& lm : library->link_models) {
        if (lm.name != e.name) continue;
        const ui::EditError r = submit(std::make_unique<ui::ImportLinkModel>(lm));
        if (r == ui::EditError::Ok || r == ui::EditError::NameInUse) return true;
        say(QStringLiteral("%1 cannot be placed: %2")
                .arg(QString::fromStdString(e.name), QString::fromUtf8(ui::describe(r))));
        return false;
    }
    say(QStringLiteral("%1 is not in that library any more").arg(QString::fromStdString(e.name)));
    return false;
}

void CanvasEditor::on_place_node(const QString& entry, double x, double y) {
    const ui::PaletteEntry* e =
        catalogue_.find(ui::PaletteKind::NodeModel, entry.toStdString());
    if (e == nullptr) {
        say(QStringLiteral("there is no node model called %1").arg(entry));
        return;
    }
    // The entry is copied before anything is submitted: `find`'s pointer is into the palette's
    // own list, and the palette is rebuilt when an import changes what the document defines.
    const ui::PaletteEntry picked = *e;
    if (!ensure_node_model(picked)) return;
    const std::string name = fresh_name(ui::ObjectKind::Node, "node");
    const ui::EditError r = submit(std::make_unique<ui::AddNode>(name, picked.name, x, y,
                                                                 view_->scope()));
    if (r != ui::EditError::Ok) {
        say(QStringLiteral("%1 could not be placed: %2")
                .arg(entry, QString::fromUtf8(ui::describe(r))));
        return;
    }
    say(QStringLiteral("placed %1").arg(QString::fromStdString(name)));
    ui::Selection just_placed;
    just_placed.add(ui::ObjectRef{ui::ObjectKind::Node, name});
    view_->set_selection(std::move(just_placed));
}

void CanvasEditor::on_place_link(const QString& entry, const QString& a, const QString& b) {
    const ui::PaletteEntry* e =
        catalogue_.find(ui::PaletteKind::LinkModel, entry.toStdString());
    if (e == nullptr) {
        say(QStringLiteral("there is no link model called %1").arg(entry));
        return;
    }
    const ui::PaletteEntry picked = *e;
    if (!ensure_link_model(picked)) return;
    const std::string name = fresh_name(ui::ObjectKind::Link, "link");
    const ui::EditError r = submit(std::make_unique<ui::AddLink>(name, picked.name,
                                                                 a.toStdString(), b.toStdString()));
    if (r != ui::EditError::Ok) {
        say(QStringLiteral("%1 could not be drawn: %2")
                .arg(entry, QString::fromUtf8(ui::describe(r))));
        return;
    }
    say(QStringLiteral("drew %1 from %2 to %3").arg(QString::fromStdString(name), a, b));
}

void CanvasEditor::on_new_subnet() {
    // In the middle of what the user is looking at, which is where they would have clicked.
    const QPointF middle(static_cast<double>(view_->viewport()->width()) / 2.0,
                         static_cast<double>(view_->viewport()->height()) / 2.0);
    const ui::Point at = view_->to_model(middle);
    const std::string name = fresh_name(ui::ObjectKind::Subnet, "subnet");
    const ui::EditError r =
        std::isfinite(at.x) && std::isfinite(at.y)
            ? submit(std::make_unique<ui::AddSubnet>(name, at.x, at.y, view_->scope()))
            : ui::EditError::ValueInvalid;
    if (r != ui::EditError::Ok) {
        say(QStringLiteral("a subnet could not be added: %1")
                .arg(QString::fromUtf8(ui::describe(r))));
        return;
    }
    say(QStringLiteral("added %1").arg(QString::fromStdString(name)));
}

// --- deleting ----------------------------------------------------------------------------

void CanvasEditor::on_delete() {
    const ui::Selection picked = view_->selection();
    if (picked.empty()) {
        say(QStringLiteral("nothing is selected"));
        return;
    }
    // ONE command for the whole selection, which is one undo entry and - the reason it had to
    // change - one notification. A command per object made the frame tell every editor once per
    // object, and this editor rebuild its scope and its breadcrumb once per object. Measured on
    // a sheet of 5908 objects with `Select all` and one press of Delete: 10 069 ms optimised and
    // 337 624 ms - five minutes and thirty-eight seconds - in the development build, against
    // 90 ms and 6189 ms now; and 5908 entries of undo history, so the Undo that followed brought
    // back one object. `ui::DeleteObjects` orders the links before the nodes for the reason the
    // loop used to (sim/docs/ui-canvas.md 3.6).
    const std::vector<std::string> link_names = picked.names(ui::ObjectKind::Link);
    const std::vector<std::string> node_names = picked.names(ui::ObjectKind::Node);
    const std::size_t subnets = picked.names(ui::ObjectKind::Subnet).size();
    std::size_t links = 0;
    std::size_t nodes = 0;
    QString trouble;
    if (!link_names.empty() || !node_names.empty()) {
        // Counted from the document rather than from the command, which `submit` has taken and
        // which a refusal destroys inside the document. The link count therefore includes the
        // links a node took with it, and that is the number the user wants: a delete of one node
        // that quietly removed three wires should say three.
        const std::size_t nodes_before = model().nodes.size();
        const std::size_t links_before = model().links.size();
        const ui::EditError r =
            submit(std::make_unique<ui::DeleteObjects>(node_names, link_names));
        if (r == ui::EditError::Ok) {
            nodes = nodes_before - model().nodes.size();
            links = links_before - model().links.size();
        } else {
            trouble = QStringLiteral("nothing was deleted: %1")
                          .arg(QString::fromUtf8(ui::describe(r)));
        }
    }

    QString said;
    if (nodes + links > 0) {
        said = QStringLiteral("deleted %1 node(s) and %2 link(s)").arg(nodes).arg(links);
        // How many of those links the user never selected: they ended on a node that went, and
        // may never have been visible from this scope at all. Kept from the fidelity review of
        // this editor, which added it, because `links` counted from the document is the right
        // TOTAL and says nothing about where the extra wires came from - and a delete of one
        // node that silently removes three is the case where the user most wants to be told.
        //
        // Saturating, deliberately: a selected link whose name is already gone (deleted in
        // another editor between the selection and the press) makes `link_names` larger than
        // what was actually removed, and an unsigned subtraction there would print a number
        // close to 2^64 rather than a missing clause.
        const std::size_t asked = link_names.size();
        const std::size_t went_along = links > asked ? links - asked : 0;
        if (went_along > 0) {
            said += QStringLiteral(" (%1 of the links ended on a node that went)").arg(went_along);
        }
        // The fidelity review also reported the number of undo steps here, because a delete was
        // one command per object. It is one command now, so one step, and a line that said
        // "- 1 undo steps" would be noise.
    }
    if (subnets > 0) {
        // `sim/ui/core` has no `DeleteSubnet`: what happens to what is inside a deleted subnet
        // (go with it, or move up a level) is a product decision and not this editor's to make.
        if (!said.isEmpty()) said += QStringLiteral("; ");
        said += QStringLiteral("a subnet cannot be deleted yet");
    }
    if (!trouble.isEmpty()) {
        if (!said.isEmpty()) said += QStringLiteral("; ");
        said += trouble;
    }
    say(said);
}

// --- the frame's side --------------------------------------------------------------------

void CanvasEditor::on_view_selection() {
    // The frame's inspector asks one question - which single object is selected - so a selection
    // of none or of several reports an empty one. That is `ui::Selection::single()`'s rule and
    // the reason it exists; a sheet-wide selection has no one attribute list to show.
    Selection out;
    if (const std::optional<ui::ObjectRef> one = view_->selection().single()) {
        switch (one->kind) {
            case ui::ObjectKind::Node: out.kind = Selection::Kind::Node; break;
            case ui::ObjectKind::Link: out.kind = Selection::Kind::Link; break;
            case ui::ObjectKind::Subnet: out.kind = Selection::Kind::Subnet; break;
        }
        out.object = one->name;
    }
    report_selection(out);
    refresh_actions();
}

QToolButton* CanvasEditor::crumb_button(std::size_t at) {
    while (crumb_buttons_.size() <= at) {
        auto* b = new QToolButton(crumb_row_->parentWidget());
        b->setAutoRaise(true);
        b->setObjectName(QStringLiteral("canvas.crumb"));
        // The scope this button goes to is a PROPERTY read when it is clicked, not something
        // captured when it was made: the button outlives any one breadcrumb.
        connect(b, &QToolButton::clicked, this, [this, b] {
            if (!b->isEnabled()) return;
            view_->set_scope(b->property("netlab.scope").toString().toStdString());
        });
        crumb_row_->insertWidget(static_cast<int>(crumb_buttons_.size()), b);
        crumb_buttons_.push_back(b);
    }
    return crumb_buttons_[at];
}

void CanvasEditor::refresh_breadcrumb() {
    // ONE walk of the parent chain, not two: this runs after every edit, and the walk is the
    // thing that grows with how deeply the document nests (sim/docs/ui-canvas.md 8).
    const ui::ScopeChain path = view_->scope_path();
    const std::vector<std::string>& chain = path.steps;
    const bool broken = path.broken;
    std::size_t at = 0;
    // The elided form keeps the last kMaxCrumbs - 1 steps and puts a way to the top in front of
    // them, so the row is bounded whatever the document's nesting is.
    const std::size_t room = static_cast<std::size_t>(kMaxCrumbs);
    const bool elide = chain.size() > room;
    std::size_t first = 0;
    if (elide) {
        QToolButton* b = crumb_button(at++);
        b->setText(QStringLiteral("Top ..."));
        b->setProperty("netlab.scope", QString{});
        // `room - 1` of the chain's steps are shown beside this button, so the number it stands
        // for is everything before the first of them - not `chain.size() - room`, which is one
        // short and was the count a user would have checked against the row.
        first = chain.size() - (room - 1);
        b->setToolTip(QStringLiteral("%1 levels above this one").arg(first));
        b->setEnabled(true);
        b->show();
    }
    for (std::size_t i = first; i < chain.size(); ++i) {
        const std::string& step = chain[i];
        QToolButton* b = crumb_button(at++);
        b->setText(step.empty() ? QStringLiteral("Top") : QString::fromStdString(step));
        b->setProperty("netlab.scope", QString::fromStdString(step));
        b->setToolTip(QString{});
        b->setEnabled(true);
        b->show();
    }
    if (broken) {
        // The document's own containment does not reach the top level. The frame's status area is
        // already saying the document is invalid; this says where the user is standing.
        QToolButton* b = crumb_button(at++);
        b->setText(QStringLiteral("(broken parent chain)"));
        b->setProperty("netlab.scope", QString{});
        b->setToolTip(QString{});
        b->setEnabled(false);
        b->show();
    }
    for (std::size_t i = at; i < crumb_buttons_.size(); ++i) crumb_buttons_[i]->hide();
}

QList<QToolButton*> CanvasEditor::crumbs() const {
    QList<QToolButton*> out;
    for (QToolButton* b : crumb_buttons_) {
        if (!b->isHidden()) out.push_back(b);
    }
    return out;
}

void CanvasEditor::refresh_actions() {
    const ui::Selection& s = view_->selection();
    delete_->setEnabled(!s.empty());
    deselect_->setEnabled(!s.empty());
    const std::optional<ui::ObjectRef> one = s.single();
    enter_->setEnabled(one.has_value() && one->kind == ui::ObjectKind::Subnet);
    up_->setEnabled(!view_->scope().empty());
    // The same question `arm_from_palette` asks, and it has to be the same one: a row can be
    // CURRENT without being SELECTED - a control-click on the selected row of a single-selection
    // list leaves it current and deselected - and the action was then live while triggering it
    // armed nothing. A menu item that is offered and does nothing is a lie about the tool.
    const QListWidgetItem* row = palette_list_->currentItem();
    place_->setEnabled(row != nullptr && row->isSelected());
    select_all_->setEnabled(!view_->items().empty());
}

void CanvasEditor::say(const QString& text) { status_->setText(text); }

QString CanvasEditor::status_text() const { return status_->text(); }

QString CanvasEditor::scope_text() const {
    QString out;
    for (const std::string& step : view_->scope_chain()) {
        if (!out.isEmpty()) out += QStringLiteral(" > ");
        out += step.empty() ? QStringLiteral("Top") : QString::fromStdString(step);
    }
    return out;
}

}  // namespace netlab::ui::canvas
