// The drawing surface of the packet format editor: the fields of one format as a stack of boxes
// whose WIDTH ON SCREEN is the field's width in bits.
//
// That width is the whole reason this is drawn rather than listed. A table of numbers tells a
// user that their header is 48, 48, 16 and 368 bits; a stack of boxes tells them at a glance
// that the payload is as long as everything else put together, and that the 3-bit flag they
// just added is a sliver next to a 32-bit address. `sim/docs/spec-ui.md` 4.4: "a user who can
// see that their header is 37 bits will not ship a header that is 37 bits."
//
// It owns no geometry either: `ui::layout_of_packet_format` in `sim/ui/core` works out each
// field's width and its SHARE of the widest one, over the model, with no widget in sight. What
// is left here is turning a share into pixels, which needs the window's width and so cannot
// live anywhere else.
#pragma once

#include <QAbstractScrollArea>
#include <QRect>
#include <QString>
#include <optional>
#include <string>

#include "netlab/ui/frame/host.hpp"
#include "netlab/ui/node_layout.hpp"

class QMouseEvent;
class QPainter;
class QPaintEvent;

namespace netlab::ui::node {

class FieldStack final : public QAbstractScrollArea {
    Q_OBJECT

public:
    explicit FieldStack(frame::DocumentHost& host, QWidget* parent = nullptr);
    ~FieldStack() override;

    // --- which format ----------------------------------------------------------------------

    const std::string& packet_format() const { return pf_; }
    void set_packet_format(std::string name);

    // --- the document moved ----------------------------------------------------------------

    void rebuild();
    void document_reloaded();

    // --- what the user picked --------------------------------------------------------------

    // The selected field, by NAME, empty when none. Looked up again after every edit: a delete
    // takes a name away and nothing in this format can rename a field, but a file can be
    // replaced under the view at any moment.
    const std::string& selected() const { return selected_; }
    void select(std::string field);
    void clear_selection() { select(std::string{}); }
    // Where the selected field is in the header, or nothing when none is selected. The position
    // is what `ui::ReorderField` addresses, so it is read from the layout rather than kept.
    std::optional<std::size_t> selected_position() const;

    const ui::FormatLayout& layout() const { return layout_; }

    // --- geometry, for the editor and for a test -------------------------------------------

    // Each box is this tall, in pixels. The stack scrolls; a format with 400 fields in it is a
    // long stack and not 400 unreadable slivers.
    static constexpr int kRowHeight = 30;
    // The narrowest a box is drawn, whatever its share. A 1-bit flag beside a 4096-bit payload
    // is 0.02 % of the width, which rounds to nothing: it would be a field the user can see is
    // there and cannot click.
    static constexpr int kMinBoxWidth = 12;
    static constexpr int kLeftMargin = 8;
    static constexpr int kRightMargin = 8;

    // The box of the field at a position, in viewport pixels. Empty when out of range.
    QRect box_of(std::size_t position) const;
    // The field at a viewport point, empty when none.
    std::string field_at(QPoint px) const;
    // Where a drop at this point would put the dragged field. Clamped to the ends, so a drag
    // that leaves the widget still means something.
    std::size_t drop_position(QPoint px) const;
    // The position the field being dragged would land at right now, or nothing when no drag is
    // in progress. A test reads this to check a preview without looking at pixels.
    std::optional<std::size_t> drag_target() const;

Q_SIGNALS:
    void selection_changed();
    // A drag that ended somewhere else in the stack. ONE of these per gesture, and none at all
    // when the field would land where it already is - which is what makes a gesture one undo
    // entry, or no undo entry.
    void reorder_requested(std::size_t from, std::size_t to);
    void status_message(const QString& text);

protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void scrollContentsBy(int dx, int dy) override;

private:
    const model::Model& model() const { return host_.model(); }
    void update_scrollbars();
    int box_width(const ui::FieldBox& f) const;
    std::optional<std::size_t> position_of(const std::string& field) const;

    frame::DocumentHost& host_;
    std::string pf_;
    ui::FormatLayout layout_;
    std::string selected_;

    // The reorder gesture. The field is held by NAME, not by position: an edit from another
    // editor in the middle of a drag can move it, and a position would then be pointing at
    // somebody else's field.
    std::string drag_field_;
    bool dragging_ = false;
    std::size_t drag_to_ = 0;
    int scroll_y_ = 0;
};

}  // namespace netlab::ui::node
