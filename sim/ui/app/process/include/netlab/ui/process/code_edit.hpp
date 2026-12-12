// A plain-text box for the user's own code: a state's enter and exit executives, a transition's
// condition and executive.
//
// WHY PLAIN TEXT AND NOTHING CLEVERER. `fsm_codec.hpp` says it: these are TEXT, nothing in this
// product parses them, and the specification's own note warns the first wave not to assume an
// executive name is a C++ identifier chosen by a programmer - once a user types them, they will
// not be. So there is no completion, no syntax check and no validation; a monospaced font,
// because code read in a proportional font is code misread.
//
// WHY A SUBCLASS. `QPlainTextEdit` has no `editingFinished`, so there is nowhere to hang the one
// rule every field in this interface obeys: a value the document will not hold is not an edit,
// and the widget always shows what the document holds. This adds the one signal that gives a
// commit a moment - losing the focus, or Ctrl+Return - and `show_text` to put the document's
// value back without that counting as the user typing.
#pragma once

#include <QPlainTextEdit>
#include <QString>

class QFocusEvent;
class QKeyEvent;

namespace netlab::ui::proc {

class CodeEdit final : public QPlainTextEdit {
    Q_OBJECT

public:
    explicit CodeEdit(QWidget* parent = nullptr);
    ~CodeEdit() override;

    // Shows what the document holds. Does nothing at all when that is already what is shown, so
    // that a repaint of the panel does not move the user's cursor or scroll position.
    void show_text(const QString& text);

Q_SIGNALS:
    // The user has finished with this field: the focus left it, or they pressed Ctrl+Return.
    // Whoever is listening decides whether the text is an edit.
    void committed();

protected:
    void focusOutEvent(QFocusEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
};

}  // namespace netlab::ui::proc
