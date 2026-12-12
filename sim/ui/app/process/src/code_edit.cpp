#include "netlab/ui/process/code_edit.hpp"

#include <QFontDatabase>
#include <QKeyEvent>

namespace netlab::ui::proc {

CodeEdit::CodeEdit(QWidget* parent) : QPlainTextEdit(parent) {
    setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    setLineWrapMode(QPlainTextEdit::NoWrap);
    setTabChangesFocus(true);  // Tab leaves the field, which is also how a commit happens
}

CodeEdit::~CodeEdit() = default;

void CodeEdit::show_text(const QString& text) {
    if (toPlainText() == text) return;
    setPlainText(text);
}

void CodeEdit::focusOutEvent(QFocusEvent* event) {
    QPlainTextEdit::focusOutEvent(event);
    Q_EMIT committed();
}

void CodeEdit::keyPressEvent(QKeyEvent* event) {
    const bool enter = event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter;
    if (enter && (event->modifiers() & Qt::ControlModifier) != 0) {
        Q_EMIT committed();
        event->accept();
        return;
    }
    QPlainTextEdit::keyPressEvent(event);
}

}  // namespace netlab::ui::proc
