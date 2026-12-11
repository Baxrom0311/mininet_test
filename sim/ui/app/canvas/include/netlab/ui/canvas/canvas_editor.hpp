// The project canvas: the editor the user spends their time in.
//
// It is the network as icons and wires on a scrollable, zoomable sheet, one scope at a time - a
// subnet, or the top level - with a palette of what can be placed, a breadcrumb for where the
// user is, and a line that says what just happened. `sim/docs/ui-canvas.md` is the document for
// it; `sim/docs/ui-frame.md` sections 1 to 3 are the contract it is written against.
//
// The split with `CanvasView` is: this class owns everything about the DOCUMENT that the frame
// does not - the palette, the libraries, which commands a gesture turns into, the names new
// objects get - and the view owns everything about the SHEET: the scope, the zoom, the pan, the
// selection, and the pointer.
#pragma once

#include <QList>
#include <QString>
#include <cstddef>
#include <string>
#include <utility>
#include <vector>

#include "netlab/ui/canvas/canvas_view.hpp"
#include "netlab/ui/frame/editor.hpp"
#include "netlab/ui/palette.hpp"

class QAction;
class QHBoxLayout;
class QLabel;
class QListWidget;
class QToolButton;

namespace netlab::ui::canvas {

using frame::ChangeScope;
using frame::DocumentHost;
using frame::Editor;
using frame::Selection;

class CanvasEditor final : public Editor {
    Q_OBJECT

public:
    explicit CanvasEditor(DocumentHost& host, QWidget* parent = nullptr);
    ~CanvasEditor() override;

    QString tab_title() const override { return QStringLiteral("Project"); }
    QString menu_title() const override { return QStringLiteral("Canvas"); }
    void document_changed(ChangeScope scope) override;
    QList<QAction*> menu_actions() const override;

    CanvasView* view() const { return view_; }

    // --- the palette ----------------------------------------------------------------------

    // What can be placed: the document's own node and link models, plus those of any library the
    // user has opened. `ui::Palette`'s own rules decide clashes; nothing here re-decides them.
    const ui::Palette& catalogue() const { return catalogue_; }
    // Opens a library `.nlm` and adds its models to the palette. False, with a message in the
    // status line, when the file is not a model - the palette may not offer something out of a
    // file the simulator would refuse to read.
    bool open_library(const QString& path);
    QListWidget* palette_list() const { return palette_list_; }
    // Arms the view with whatever is selected in the palette list. The next click places it.
    void arm_from_palette();

    // --- what a test reads instead of looking at the window -------------------------------

    // The last thing the editor had to say: a refused edit, a gesture that cannot be made here,
    // what a delete cost. Empty when there is nothing to say. It is a label and never a dialog,
    // for the reason the frame's status area is one.
    QString status_text() const;
    // The breadcrumb as one line, `Top > campus > floor1`.
    QString scope_text() const;
    // The breadcrumb's buttons, in order, the hidden spares left out.
    QList<QToolButton*> crumbs() const;

    // How many steps of the parent chain the breadcrumb shows. Nothing in the `.nlm` format or in
    // `model::validate` limits how deep subnets nest, and one button per level would be a row of
    // widgets as long as the document is deep. Past this, the DEEPEST levels are shown - they are
    // the ones near where the user is standing - behind one button that goes straight to the top.
    static constexpr int kMaxCrumbs = 16;

    // --- the actions, each with a stable objectName ---------------------------------------

    QAction* action_select_all() const { return select_all_; }
    QAction* action_deselect() const { return deselect_; }
    QAction* action_delete() const { return delete_; }
    QAction* action_enter() const { return enter_; }
    QAction* action_up() const { return up_; }
    QAction* action_new_subnet() const { return new_subnet_; }
    QAction* action_place() const { return place_; }
    QAction* action_zoom_in() const { return zoom_in_; }
    QAction* action_zoom_out() const { return zoom_out_; }
    QAction* action_zoom_reset() const { return zoom_reset_; }
    QAction* action_zoom_fit() const { return zoom_fit_; }

private:
    void rebuild_palette();
    bool palette_shape_changed() const;
    void refresh_breadcrumb();
    void refresh_actions();
    void say(const QString& text);

    void on_view_selection();
    void on_place_node(const QString& entry, double x, double y);
    void on_place_link(const QString& entry, const QString& a, const QString& b);
    void on_delete();
    void on_new_subnet();
    void on_open_library();

    // A name no object of that kind has yet: `node_1`, `link_3`, `subnet_2`. The user renames it
    // afterwards; what matters is that placing twice does not collide.
    std::string fresh_name(ui::ObjectKind kind, const char* stem) const;
    // Puts a library's definition into the document, so that a node placed from one leaves a
    // document that stands on its own. Returns false with a message when it conflicts.
    bool ensure_node_model(const ui::PaletteEntry& e);
    bool ensure_link_model(const ui::PaletteEntry& e);

    CanvasView* view_ = nullptr;
    QListWidget* palette_list_ = nullptr;
    QLabel* status_ = nullptr;
    QHBoxLayout* crumb_row_ = nullptr;
    // Reused, never rebuilt. A breadcrumb that destroyed its buttons on every scope change would
    // be deleting the very button whose `clicked` is still being emitted - the click is what
    // changed the scope - and `deleteLater` only moves that problem to the next trip round the
    // event loop, leaving the old buttons as children of this widget until then.
    std::vector<QToolButton*> crumb_buttons_;
    QToolButton* crumb_button(std::size_t at);

    QAction* select_all_ = nullptr;
    QAction* deselect_ = nullptr;
    QAction* delete_ = nullptr;
    QAction* enter_ = nullptr;
    QAction* up_ = nullptr;
    QAction* new_subnet_ = nullptr;
    QAction* place_ = nullptr;
    QAction* zoom_in_ = nullptr;
    QAction* zoom_out_ = nullptr;
    QAction* zoom_reset_ = nullptr;
    QAction* zoom_fit_ = nullptr;

    ui::Palette catalogue_;
    // The libraries the user has opened, kept as the models they were loaded as. The palette is
    // rebuilt from the document after an edit that changes what the document defines, and a
    // library is re-added from memory rather than re-read from the disk: a palette that went back
    // to the file system after every edit would be reading a `.nlm` on the path of a drag, and a
    // library is a snapshot anyway (`sim/docs/ui-core.md` 8.8).
    std::vector<std::pair<std::string, model::Model>> libraries_;
    // The names the palette was built from, so that the cheap question can be asked first: an
    // edit that does not change what the document DEFINES leaves the palette alone, and that is
    // every edit a user makes thousands of.
    std::vector<std::string> palette_shape_;
};

}  // namespace netlab::ui::canvas
