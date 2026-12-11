#include "netlab/ui/frame/editor.hpp"

namespace netlab::ui::frame {

Editor::Editor(DocumentHost& host, QWidget* parent) : QWidget(parent), host_(host) {}

Editor::~Editor() = default;

void Editor::report_selection(const Selection& s) {
    if (s == selection_) return;
    selection_ = s;
    Q_EMIT selection_changed(selection_);
}

}  // namespace netlab::ui::frame
