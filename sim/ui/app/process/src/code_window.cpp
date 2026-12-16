#include "netlab/ui/process/code_window.hpp"

#include <QAction>
#include <QApplication>
#include <QCloseEvent>
#include <QEvent>
#include <QFontDatabase>
#include <QKeySequence>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QPainter>
#include <QPlainTextEdit>
#include <QScrollBar>
#include <QStatusBar>
#include <QTextBlock>
#include <QTextCharFormat>
#include <QTextCursor>
#include <QTextEdit>
#include <QToolBar>
#include <QVBoxLayout>
#include <QWidget>
#include <algorithm>
#include <utility>

#include "netlab/ui/process/label_text.hpp"

namespace netlab::ui::proc {
namespace {

// The space on each side of the line numbers, in pixels. The gutter's width is this twice plus
// the digits of the largest line number, so a block of ten thousand lines widens it rather than
// clipping the numbers.
constexpr int kGutterMargin = 8;

QString as_text(std::string_view s) {
    return QString::fromUtf8(s.data(), static_cast<int>(s.size()));
}

// The gutter widget. It has no behaviour of its own: it exists so that the text area has a
// margin it does not scroll, and it asks the edit to paint it, which is where the font metrics
// and the first visible block already are.
class Gutter final : public QWidget {
public:
    explicit Gutter(CodeTextEdit* owner) : QWidget(owner), owner_(owner) {}

    QSize sizeHint() const override { return QSize(owner_->gutter_width(), 0); }

protected:
    void paintEvent(QPaintEvent* event) override { owner_->paint_gutter(event); }

private:
    CodeTextEdit* owner_;
};

bool is_dark(const QColor& c) {
    // Rec. 601 luma, which is the cheap test every toolkit uses for this and is good enough to
    // choose between two sets of six colours.
    return (0.299 * c.redF() + 0.587 * c.greenF() + 0.114 * c.blueF()) < 0.5;
}

}  // namespace

// --- CodeTextEdit ----------------------------------------------------------------------------

CodeTextEdit::CodeTextEdit(QWidget* parent) : QPlainTextEdit(parent) {
    setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    setLineWrapMode(QPlainTextEdit::NoWrap);
    // Tab inserts a tab here, unlike the panel's `CodeEdit`: this window is for typing code, and
    // a Tab that left the field would make an indented block impossible to type.
    setTabChangesFocus(false);
    gutter_ = new Gutter(this);

    connect(this, &QPlainTextEdit::blockCountChanged, this,
            [this](int) { setViewportMargins(gutter_width(), 0, 0, 0); });
    connect(this, &QPlainTextEdit::updateRequest, this, [this](const QRect& rect, int dy) {
        if (dy != 0) {
            gutter_->scroll(0, dy);
        } else {
            gutter_->update(0, rect.y(), gutter_->width(), rect.height());
        }
    });
    connect(this, &QPlainTextEdit::cursorPositionChanged, this, [this] { refresh_marks(); });
    setViewportMargins(gutter_width(), 0, 0, 0);
}

CodeTextEdit::~CodeTextEdit() = default;

int CodeTextEdit::gutter_width() const {
    int digits = 1;
    for (int n = std::max(1, blockCount()); n >= 10; n /= 10) ++digits;
    return kGutterMargin + fontMetrics().horizontalAdvance(QLatin1Char('9')) * digits +
           kGutterMargin;
}

void CodeTextEdit::resizeEvent(QResizeEvent* event) {
    QPlainTextEdit::resizeEvent(event);
    const QRect cr = contentsRect();
    gutter_->setGeometry(QRect(cr.left(), cr.top(), gutter_width(), cr.height()));
}

void CodeTextEdit::paint_gutter(QPaintEvent* event) {
    QPainter p(gutter_);
    p.fillRect(event->rect(), palette().color(QPalette::Window));
    const QColor ink = palette().color(QPalette::Mid);

    QTextBlock block = firstVisibleBlock();
    int number = block.blockNumber();
    int top = static_cast<int>(blockBoundingGeometry(block).translated(contentOffset()).top());
    int bottom = top + static_cast<int>(blockBoundingRect(block).height());
    while (block.isValid() && top <= event->rect().bottom()) {
        if (block.isVisible() && bottom >= event->rect().top()) {
            p.setPen(ink);
            p.drawText(0, top, gutter_->width() - kGutterMargin, fontMetrics().height(),
                       Qt::AlignRight, QString::number(number + 1));
        }
        block = block.next();
        top = bottom;
        bottom = top + static_cast<int>(blockBoundingRect(block).height());
        ++number;
    }
}

void CodeTextEdit::set_marked_lines(std::vector<std::size_t> lines, bool errors) {
    marked_ = std::move(lines);
    marks_are_errors_ = errors;
    refresh_marks();
}

void CodeTextEdit::refresh_marks() {
    QList<QTextEdit::ExtraSelection> selections;
    // The line the caret is on, which is what makes a gutter read as a gutter rather than as a
    // column of numbers beside unrelated text.
    {
        QTextEdit::ExtraSelection current;
        QColor wash = palette().color(QPalette::AlternateBase);
        current.format.setBackground(wash);
        current.format.setProperty(QTextFormat::FullWidthSelection, true);
        current.cursor = textCursor();
        current.cursor.clearSelection();
        selections.append(current);
    }
    for (std::size_t line : marked_) {
        if (line == 0 || line > static_cast<std::size_t>(blockCount())) continue;
        const QTextBlock block = document()->findBlockByNumber(static_cast<int>(line) - 1);
        if (!block.isValid()) continue;
        QTextEdit::ExtraSelection mark;
        // A wash and never a dialog, and a colour that survives greyscale by being darker as well
        // as redder than the base: the same reasoning the diagram's dashed warning ring is drawn
        // with. An error is stronger than a warning so that the two are told apart at a glance.
        mark.format.setBackground(marks_are_errors_ ? QColor(190, 60, 50, 70)
                                                    : QColor(190, 140, 20, 60));
        mark.format.setProperty(QTextFormat::FullWidthSelection, true);
        mark.cursor = QTextCursor(block);
        mark.cursor.clearSelection();
        selections.append(mark);
    }
    setExtraSelections(selections);
}

// --- CodeHighlighter -------------------------------------------------------------------------

CodeHighlighter::CodeHighlighter(QTextDocument* document) : QSyntaxHighlighter(document) {
    choose_colours();
}

CodeHighlighter::~CodeHighlighter() = default;

void CodeHighlighter::choose_colours() {
    const bool dark = is_dark(QApplication::palette().color(QPalette::Base));
    if (dark) {
        comment_ = QColor(130, 160, 120);
        literal_ = QColor(205, 150, 110);
        number_ = QColor(180, 170, 220);
        keyword_ = QColor(120, 170, 220);
        call_ = QColor(220, 200, 130);
    } else {
        comment_ = QColor(60, 120, 60);
        literal_ = QColor(150, 70, 30);
        number_ = QColor(90, 60, 170);
        keyword_ = QColor(20, 70, 160);
        call_ = QColor(110, 80, 10);
    }
}

void CodeHighlighter::highlightBlock(const QString& text) {
    // The lexer works on bytes and Qt on UTF-16, so the line crosses the boundary once, here.
    const QByteArray utf8 = text.toUtf8();
    std::vector<CodeToken> tokens;
    const int in = previousBlockState();
    const CodeLexState state = lex_line(
        std::string_view(utf8.constData(), static_cast<std::size_t>(utf8.size())),
        in == 1 ? CodeLexState::BlockComment : CodeLexState::Normal, tokens);
    setCurrentBlockState(state == CodeLexState::BlockComment ? 1 : 0);

    const bool ascii_only = utf8.size() == text.size();
    for (const CodeToken& t : tokens) {
        QColor colour;
        switch (t.kind) {
            case CodeTokenKind::Comment: colour = comment_; break;
            case CodeTokenKind::String:
            case CodeTokenKind::Char: colour = literal_; break;
            case CodeTokenKind::Number: colour = number_; break;
            case CodeTokenKind::Keyword: colour = keyword_; break;
            case CodeTokenKind::Call: colour = call_; break;
            case CodeTokenKind::Plain: continue;
        }
        QTextCharFormat format;
        format.setForeground(colour);
        if (t.kind == CodeTokenKind::Keyword) format.setFontWeight(QFont::DemiBold);
        if (ascii_only) {
            setFormat(static_cast<int>(t.offset), static_cast<int>(t.length), format);
            continue;
        }
        // A line with a character outside ASCII in it: the byte offsets the lexer answered are
        // not Qt's positions, so they are converted. Only for such a line, because the conversion
        // is two substring decodes per token and every line of every model in this tree is ASCII.
        const auto start = QString::fromUtf8(utf8.left(static_cast<qsizetype>(t.offset))).size();
        const auto length = QString::fromUtf8(utf8.mid(static_cast<qsizetype>(t.offset),
                                                       static_cast<qsizetype>(t.length)))
                                .size();
        setFormat(static_cast<int>(start), static_cast<int>(length), format);
    }
}

// --- CodeWindow ------------------------------------------------------------------------------

CodeWindow::CodeWindow(const CodeBlockRef& ref, QWidget* parent)
    : QMainWindow(parent, Qt::Window), ref_(ref) {
    setObjectName(QStringLiteral("process.code_window"));
    setAttribute(Qt::WA_QuitOnClose, false);
    // The title is the path to what is being edited, which is the only thing that keeps several
    // open windows apart. `label_of` because a state name out of a document is unbounded.
    // "[*]" is Qt's placeholder for the modified marker, which `setWindowModified` fills in: a
    // window holding something the document does not say so in its own title bar.
    setWindowTitle(label_of(code_block_title(ref_)) + QStringLiteral("[*]"));

    auto* central = new QWidget(this);
    auto* column = new QVBoxLayout(central);
    column->setContentsMargins(0, 0, 0, 0);
    banner_ = new QLabel(central);
    banner_->setObjectName(QStringLiteral("process.code_banner"));
    banner_->setWordWrap(true);
    banner_->setVisible(false);
    edit_ = new CodeTextEdit(central);
    edit_->setObjectName(QStringLiteral("process.code_text"));
    column->addWidget(banner_);
    column->addWidget(edit_);
    setCentralWidget(central);

    // THE WIDGET'S OWN UNDO STACK IS TURNED OFF, and that is the whole point of `CodeBuffer`:
    // one stack, ours, which the window can also reach from its Edit menu and which never
    // reaches the document.
    edit_->document()->setUndoRedoEnabled(false);
    colours_ = new CodeHighlighter(edit_->document());

    caret_ = new QLabel(this);
    caret_->setObjectName(QStringLiteral("process.code_caret"));
    note_ = new QLabel(this);
    note_->setObjectName(QStringLiteral("process.code_note"));
    statusBar()->addPermanentWidget(caret_);
    statusBar()->addWidget(note_, 1);

    build_menus();

    connect(edit_, &QPlainTextEdit::textChanged, this, &CodeWindow::on_text_changed);
    connect(edit_, &QPlainTextEdit::cursorPositionChanged, this, &CodeWindow::on_cursor_moved);
    refresh_status();
    refresh_actions();
    resize(640, 480);
}

CodeWindow::~CodeWindow() = default;

void CodeWindow::build_menus() {
    const auto add = [this](QMenu* menu, const QString& text, const QString& name,
                            const QKeySequence& key, auto slot) {
        auto* a = new QAction(text, this);
        a->setObjectName(name);
        if (!key.isEmpty()) a->setShortcut(key);
        connect(a, &QAction::triggered, this, slot);
        menu->addAction(a);
        actions_.append(a);
        return a;
    };

    QMenu* file = menuBar()->addMenu(QStringLiteral("&File"));
    add(file, QStringLiteral("&Apply"), QStringLiteral("code.apply"),
        QKeySequence(Qt::CTRL | Qt::Key_Return), [this] { request_commit(CommitTrigger::Apply); });
    add(file, QStringLiteral("&Revert"), QStringLiteral("code.revert"), QKeySequence(), [this] {
        // Back to what the document holds, in one step, and it is NOT undoable: the undo stack is
        // for typing, and an author who reverts has said that the typing was a mistake.
        buffer_.load(buffer_.committed());
        show_buffer();
        say(QStringLiteral("reverted to what the document holds"));
    });
    file->addSeparator();
    add(file, QStringLiteral("&Close"), QStringLiteral("code.close"), QKeySequence(),
        [this] { close(); });

    QMenu* editm = menuBar()->addMenu(QStringLiteral("&Edit"));
    add(editm, QStringLiteral("&Undo"), QStringLiteral("code.undo"),
        QKeySequence(Qt::CTRL | Qt::Key_Z), &CodeWindow::on_undo);
    add(editm, QStringLiteral("&Redo"), QStringLiteral("code.redo"),
        QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Z), &CodeWindow::on_redo);
    editm->addSeparator();
    add(editm, QStringLiteral("Cu&t"), QStringLiteral("code.cut"),
        QKeySequence(Qt::CTRL | Qt::Key_X), [this] { edit_->cut(); });
    add(editm, QStringLiteral("&Copy"), QStringLiteral("code.copy"),
        QKeySequence(Qt::CTRL | Qt::Key_C), [this] { edit_->copy(); });
    add(editm, QStringLiteral("&Paste"), QStringLiteral("code.paste"),
        QKeySequence(Qt::CTRL | Qt::Key_V), [this] { edit_->paste(); });
    editm->addSeparator();
    add(editm, QStringLiteral("Select &all"), QStringLiteral("code.select_all"),
        QKeySequence(Qt::CTRL | Qt::Key_A), [this] { edit_->selectAll(); });

    // The toolbar carries the six the reference's own does, and nothing else: undo, redo, cut,
    // copy, paste - plus Apply, which is this editor's own commit gesture and the one action an
    // author presses most.
    auto* bar = addToolBar(QStringLiteral("Edit"));
    bar->setObjectName(QStringLiteral("process.code_toolbar"));
    bar->setMovable(false);
    for (const QString& name :
         {QStringLiteral("code.apply"), QString(), QStringLiteral("code.undo"),
          QStringLiteral("code.redo"), QString(), QStringLiteral("code.cut"),
          QStringLiteral("code.copy"), QStringLiteral("code.paste")}) {
        if (name.isEmpty()) {
            bar->addSeparator();
        } else if (QAction* a = action(name); a != nullptr) {
            bar->addAction(a);
        }
    }
}

QAction* CodeWindow::action(const QString& object_name) const {
    for (QAction* a : actions_) {
        if (a->objectName() == object_name) return a;
    }
    return nullptr;
}

// --- the text --------------------------------------------------------------------------------

void CodeWindow::show_text(const QString& text) {
    buffer_.load(text.toStdString());
    show_buffer();
    refresh_actions();
}

QString CodeWindow::text() const { return QString::fromStdString(buffer_.text()); }

void CodeWindow::mark_committed() {
    buffer_.mark_committed();
    buffer_.break_run();
    refresh_actions();
}

void CodeWindow::show_buffer() {
    const QString want = QString::fromStdString(buffer_.text());
    if (edit_->toPlainText() == want) {
        refresh_status();
        return;
    }
    syncing_ = true;
    const int scroll = edit_->verticalScrollBar()->value();
    edit_->setPlainText(want);
    edit_->verticalScrollBar()->setValue(scroll);
    syncing_ = false;
    place_caret(buffer_.caret());
    refresh_status();
}

void CodeWindow::place_caret(std::size_t offset) {
    // The buffer counts BYTES and Qt counts UTF-16 units, so the prefix is converted rather than
    // assumed equal. Every block in this tree is ASCII, where the two agree; a block with a
    // comment in another script is where assuming would put the caret in the wrong place.
    const std::string& text = buffer_.text();
    const std::size_t clamped = std::min(offset, text.size());
    const auto position = QString::fromStdString(text.substr(0, clamped)).size();
    QTextCursor cursor = edit_->textCursor();
    cursor.setPosition(static_cast<int>(
        std::min<qsizetype>(position, edit_->document()->characterCount() - 1)));
    edit_->setTextCursor(cursor);
}

void CodeWindow::on_text_changed() {
    if (syncing_) return;
    buffer_.set_text(edit_->toPlainText().toStdString());
    refresh_actions();
    refresh_status();
}

void CodeWindow::on_cursor_moved() {
    // A caret moved by hand ends the run of typing: the next keystroke is a new undo entry,
    // which is what "characters typed at one place without interruption" means.
    if (!syncing_) buffer_.break_run();
    refresh_status();
}

void CodeWindow::on_undo() {
    if (!buffer_.undo()) return;
    show_buffer();
    refresh_actions();
}

void CodeWindow::on_redo() {
    if (!buffer_.redo()) return;
    show_buffer();
    refresh_actions();
}

void CodeWindow::refresh_actions() {
    if (QAction* a = action(QStringLiteral("code.undo")); a != nullptr) {
        a->setEnabled(buffer_.can_undo());
    }
    if (QAction* a = action(QStringLiteral("code.redo")); a != nullptr) {
        a->setEnabled(buffer_.can_redo());
    }
    if (QAction* a = action(QStringLiteral("code.apply")); a != nullptr) {
        a->setEnabled(buffer_.dirty() && !detached_);
    }
    if (QAction* a = action(QStringLiteral("code.revert")); a != nullptr) {
        a->setEnabled(buffer_.dirty());
    }
    setWindowModified(buffer_.dirty());
}

void CodeWindow::refresh_status() {
    caret_->setText(caret_status());
    QString line = message_;
    if (!diagnostic_.isEmpty()) {
        line = diagnostic_ + (message_.isEmpty() ? QString() : QStringLiteral("  -  ") + message_);
    }
    note_->setText(line);
}

QString CodeWindow::caret_status() const {
    const QTextCursor cursor = edit_->textCursor();
    return QStringLiteral("Line %1, Column %2")
        .arg(cursor.blockNumber() + 1)
        .arg(cursor.columnNumber() + 1);
}

void CodeWindow::say(const QString& message) {
    message_ = message;
    refresh_status();
}

QString CodeWindow::message() const { return message_; }

void CodeWindow::set_orphaned(bool orphaned, const QString& why) {
    orphaned_ = orphaned;
    banner_->setVisible(orphaned);
    banner_->setText(orphaned ? why : QString());
}

void CodeWindow::set_detached(bool detached) {
    if (detached_ == detached) return;
    detached_ = detached;
    if (detached) {
        set_orphaned(true, QStringLiteral(
                               "the document this block came from has been closed. This window "
                               "still holds its text and can no longer save it: copy the text "
                               "elsewhere if you want to keep it."));
    }
    refresh_actions();
}

void CodeWindow::set_diagnostics(const std::vector<const CodeDiagnostic*>& items) {
    std::vector<std::size_t> lines;
    bool errors = false;
    const CodeDiagnostic* worst = nullptr;
    for (const CodeDiagnostic* d : items) {
        if (d->line != 0) lines.push_back(d->line);
        if (d->severity >= DiagSeverity::Error) errors = true;
        if (worst == nullptr || d->severity > worst->severity) worst = d;
    }
    edit_->set_marked_lines(std::move(lines), errors);
    if (worst == nullptr) {
        diagnostic_.clear();
    } else {
        diagnostic_ = QStringLiteral("%1 %2: %3")
                          .arg(as_text(to_string(worst->severity)))
                          .arg(worst->line == 0 ? QStringLiteral("here")
                                                : QStringLiteral("on line %1").arg(worst->line))
                          .arg(label_of(worst->message));
        if (items.size() > 1) {
            diagnostic_ += QStringLiteral(" (and %1 more in this block)").arg(items.size() - 1);
        }
        if (worst->line != 0) {
            // Put the caret where the compiler pointed: the author pressed Compile and the next
            // thing they want is the line, not a search for it.
            place_caret(buffer_.offset_of(worst->line, worst->column));
        }
    }
    refresh_status();
}

QString CodeWindow::diagnostic_text() const { return diagnostic_; }

// --- committing ---------------------------------------------------------------------------

void CodeWindow::request_commit(CommitTrigger trigger) {
    if (!commits_on(trigger)) return;
    if (!buffer_.dirty()) return;  // not an edit, so not a command
    if (detached_) {
        // Nothing to commit INTO. The window says so and closing it is still allowed: holding a
        // window open forever over a document nobody has any more is not a kindness, and the
        // banner has been on screen since the document was replaced.
        say(QStringLiteral("not applied: the document this block came from has been closed"));
        commit_accepted_ = true;
        return;
    }
    buffer_.break_run();
    commit_accepted_ = true;
    Q_EMIT commit_requested(trigger);
}

void CodeWindow::closeEvent(QCloseEvent* event) {
    if (buffer_.dirty()) {
        request_commit(CommitTrigger::WindowClosing);
        if (!commit_accepted_ && !proceeds_after_refusal(CommitTrigger::WindowClosing)) {
            // The commit was refused - the state this window is open on has gone - so the window
            // STAYS OPEN, holding the text, with the reason in its status bar. Closing anyway
            // would be the exact failure section 3.6 exists to prevent.
            event->ignore();
            return;
        }
    }
    event->accept();
    Q_EMIT closed();
}

bool CodeWindow::event(QEvent* ev) {
    if (ev->type() == QEvent::WindowDeactivate) request_commit(CommitTrigger::FocusLost);
    return QMainWindow::event(ev);
}

}  // namespace netlab::ui::proc
