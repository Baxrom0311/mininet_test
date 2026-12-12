#include "netlab/ui/node/field_stack.hpp"

#include <QFontMetrics>
#include <QMouseEvent>
#include <QPainter>
#include <QPaintEvent>
#include <QPen>
#include <QResizeEvent>
#include <QScrollBar>
#include <algorithm>
#include <cmath>
#include <utility>

namespace netlab::ui::node {
namespace {

QColor field_colour(model::FieldType t) {
    switch (t) {
        case model::FieldType::Integer: return QColor(0x2e, 0x6f, 0xa8);
        case model::FieldType::Float: return QColor(0x5a, 0x4a, 0x8a);
        case model::FieldType::Bytes: return QColor(0x2e, 0x8b, 0x57);
        case model::FieldType::Packet: return QColor(0x8a, 0x6d, 0x1f);
    }
    return QColor(0x80, 0x80, 0x80);
}

}  // namespace

FieldStack::FieldStack(frame::DocumentHost& host, QWidget* parent)
    : QAbstractScrollArea(parent), host_(host) {
    setObjectName(QStringLiteral("packet.stack"));
    viewport()->setMouseTracking(true);
    rebuild();
}

FieldStack::~FieldStack() = default;

void FieldStack::set_packet_format(std::string name) {
    if (pf_ == name) return;
    pf_ = std::move(name);
    selected_.clear();
    drag_field_.clear();
    dragging_ = false;
    rebuild();
    Q_EMIT selection_changed();
}

void FieldStack::rebuild() {
    layout_ = ui::layout_of_packet_format(model(), pf_);
    // A name is not a handle that survives every edit: a delete takes one away.
    if (!selected_.empty() && !position_of(selected_).has_value()) {
        selected_.clear();
    }
    if (!drag_field_.empty() && !position_of(drag_field_).has_value()) {
        drag_field_.clear();
        dragging_ = false;
    }
    update_scrollbars();
    viewport()->update();
}

void FieldStack::document_reloaded() {
    pf_.clear();
    selected_.clear();
    drag_field_.clear();
    dragging_ = false;
    rebuild();
}

void FieldStack::select(std::string field) {
    if (field == selected_) return;
    selected_ = std::move(field);
    viewport()->update();
    Q_EMIT selection_changed();
}

std::optional<std::size_t> FieldStack::position_of(const std::string& field) const {
    for (std::size_t i = 0; i < layout_.fields.size(); ++i) {
        if (layout_.fields[i].name == field) return i;
    }
    return std::nullopt;
}

std::optional<std::size_t> FieldStack::selected_position() const {
    if (selected_.empty()) return std::nullopt;
    return position_of(selected_);
}

void FieldStack::update_scrollbars() {
    const int height = static_cast<int>(layout_.fields.size()) * kRowHeight;
    const int vh = viewport()->height();
    verticalScrollBar()->setRange(0, std::max(0, height - vh));
    verticalScrollBar()->setPageStep(vh);
    verticalScrollBar()->setSingleStep(kRowHeight);
    scroll_y_ = verticalScrollBar()->value();
}

void FieldStack::scrollContentsBy(int dx, int dy) {
    (void)dx;
    (void)dy;
    scroll_y_ = verticalScrollBar()->value();
    viewport()->update();
}

void FieldStack::resizeEvent(QResizeEvent* event) {
    QAbstractScrollArea::resizeEvent(event);
    update_scrollbars();
}

int FieldStack::box_width(const ui::FieldBox& f) const {
    const int available =
        std::max(kMinBoxWidth, viewport()->width() - kLeftMargin - kRightMargin);
    // A variable-length field has no width to be proportional to, so it takes the whole line:
    // "the rest of the packet" is what it means, and drawing it as a sliver would say the
    // opposite of the truth.
    if (f.variable && f.bits == 0) return available;
    const double share = std::clamp(f.share, 0.0, 1.0);
    const int width = static_cast<int>(std::lround(share * static_cast<double>(available)));
    return std::clamp(width, kMinBoxWidth, available);
}

QRect FieldStack::box_of(std::size_t position) const {
    if (position >= layout_.fields.size()) return QRect();
    const ui::FieldBox& f = layout_.fields[position];
    const int y = static_cast<int>(position) * kRowHeight - scroll_y_;
    return QRect(kLeftMargin, y + 2, box_width(f), kRowHeight - 4);
}

std::string FieldStack::field_at(QPoint px) const {
    // The whole ROW is the target, not just the coloured box: a 1-bit field is 12 pixels wide
    // and a user aiming at its label would otherwise hit nothing.
    const int row = (px.y() + scroll_y_) / kRowHeight;
    if (px.y() + scroll_y_ < 0) return std::string();
    if (row < 0 || row >= static_cast<int>(layout_.fields.size())) return std::string();
    return layout_.fields[static_cast<std::size_t>(row)].name;
}

std::size_t FieldStack::drop_position(QPoint px) const {
    if (layout_.fields.empty()) return 0;
    const int row = (px.y() + scroll_y_) / kRowHeight;
    const int clamped = std::clamp(row, 0, static_cast<int>(layout_.fields.size()) - 1);
    return static_cast<std::size_t>(clamped);
}

std::optional<std::size_t> FieldStack::drag_target() const {
    if (!dragging_) return std::nullopt;
    return drag_to_;
}

void FieldStack::mousePressEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton) {
        QAbstractScrollArea::mousePressEvent(event);
        return;
    }
    const std::string at = field_at(event->position().toPoint());
    select(at);
    drag_field_ = at;
    dragging_ = false;
    event->accept();
}

void FieldStack::mouseMoveEvent(QMouseEvent* event) {
    if (drag_field_.empty() || (event->buttons() & Qt::LeftButton) == 0) {
        event->accept();
        return;
    }
    const std::optional<std::size_t> from = position_of(drag_field_);
    if (!from.has_value()) {  // it went away mid-gesture
        drag_field_.clear();
        dragging_ = false;
        event->accept();
        return;
    }
    dragging_ = true;
    drag_to_ = drop_position(event->position().toPoint());
    viewport()->update();
    event->accept();
}

void FieldStack::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton) {
        QAbstractScrollArea::mouseReleaseEvent(event);
        return;
    }
    const std::string field = drag_field_;
    const bool was_dragging = dragging_;
    const std::size_t to = drag_to_;
    drag_field_.clear();
    dragging_ = false;
    viewport()->update();
    event->accept();
    if (field.empty() || !was_dragging) return;  // a plain click: a selection and no more
    const std::optional<std::size_t> from = position_of(field);
    if (!from.has_value()) return;
    // A gesture that changes nothing is NO undo entry at all, not an entry that does nothing:
    // the signal is simply not emitted, so no command is ever built.
    if (*from == to) return;
    Q_EMIT reorder_requested(*from, to);
}

// --- painting ------------------------------------------------------------------------------

void FieldStack::paintEvent(QPaintEvent* event) {
    QPainter p(viewport());
    p.fillRect(event->rect(), palette().color(QPalette::Base));
    if (layout_.missing) {
        p.setPen(palette().color(QPalette::PlaceholderText));
        p.drawText(viewport()->rect(), Qt::AlignCenter,
                   pf_.empty() ? QStringLiteral("No packet format selected")
                               : QStringLiteral("No packet format called '%1'")
                                     .arg(QString::fromStdString(pf_)));
        return;
    }
    if (layout_.fields.empty()) {
        p.setPen(palette().color(QPalette::PlaceholderText));
        p.drawText(viewport()->rect(), Qt::AlignCenter,
                   QStringLiteral("This packet format has no fields yet"));
        return;
    }
    const QFontMetrics fm(p.font());
    const int available =
        std::max(kMinBoxWidth, viewport()->width() - kLeftMargin - kRightMargin);
    for (std::size_t i = 0; i < layout_.fields.size(); ++i) {
        const ui::FieldBox& f = layout_.fields[i];
        const QRect r = box_of(i);
        if (!r.intersects(viewport()->rect())) continue;  // off screen: nothing to paint
        const bool selected = f.name == selected_;
        QColor fill = field_colour(f.type);
        fill.setAlpha(selected ? 220 : 150);
        p.setBrush(fill);
        p.setPen(QPen(selected ? palette().color(QPalette::Highlight)
                               : palette().color(QPalette::Dark),
                      selected ? 2.2 : 1.0));
        p.drawRect(r);
        if (f.variable) {
            // The fixed part is solid and the rest is dashed out to the right-hand edge: the
            // number on the ruler is the fixed part only, and the drawing says so.
            QPen dashed(palette().color(QPalette::Dark), 1.0, Qt::DashLine);
            p.setPen(dashed);
            p.setBrush(Qt::NoBrush);
            p.drawRect(QRect(r.right(), r.top(), kLeftMargin + available - r.right(), r.height()));
        }

        QString text = QStringLiteral("%1  ·  %2  ·  %3 bits")
                           .arg(QString::fromStdString(f.name),
                                QString::fromLatin1(ui::describe(f.type)))
                           .arg(f.bits);
        if (f.variable) text += QStringLiteral("  + variable");
        if (f.cyclic) text += QStringLiteral("  ·  CONTAINS ITSELF");
        if (f.unresolved) text += QStringLiteral("  ·  no such format");
        p.setPen(palette().color(QPalette::Text));
        const QRect label(kLeftMargin + 4, r.top(), available - 8, r.height());
        p.drawText(label, Qt::AlignVCenter | Qt::AlignLeft,
                   fm.elidedText(text, Qt::ElideRight, label.width()));
    }
    if (dragging_) {
        // Where the field would land. A line, not a moving box: the stack's order is the
        // header's order, and the question the user is asking is "between which two?".
        const int y = static_cast<int>(drag_to_) * kRowHeight - scroll_y_;
        p.setPen(QPen(palette().color(QPalette::Highlight), 3.0));
        p.drawLine(kLeftMargin, y, kLeftMargin + available, y);
    }
}

}  // namespace netlab::ui::node
