// The executable: a window, the frame's editors, and either the file named on the command line
// or an empty document.
//
// It is deliberately this short. Everything it does is reachable from a test without it, which
// is why the headless suite can drive the whole frame and this file has no logic of its own.
#include <QApplication>
#include <QCommandLineParser>
#include <QStringList>
#include <cstdio>

#include "netlab/ui/canvas/canvas_editor.hpp"
#include "netlab/ui/frame/host.hpp"
#include "netlab/ui/frame/main_window.hpp"
#include "netlab/ui/frame/outline.hpp"
#include "netlab/ui/node/node_editor.hpp"
#include "netlab/ui/node/packet_format_editor.hpp"
#include "netlab/ui/process/process_editor.hpp"
#include "netlab/ui/run/document_file.hpp"
#include "netlab/ui/run/run_editor.hpp"

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    QApplication::setApplicationName(QStringLiteral("NetLab"));
    QApplication::setApplicationVersion(QStringLiteral("0.1"));

    QCommandLineParser parser;
    parser.setApplicationDescription(
        QStringLiteral("NetLab network modelling environment. With a .nlm file, opens it."));
    parser.addHelpOption();
    parser.addVersionOption();
    parser.addPositionalArgument(QStringLiteral("model"),
                                 QStringLiteral("A .nlm model file to open."));
    parser.process(app);

    // The host owns the document and outlives the window; see host.hpp.
    netlab::ui::frame::FrameHost host(netlab::ui::frame::new_document());
    netlab::ui::frame::MainWindow window(host);
    // The project canvas first, because it is the editor a user works in; the outline beside it.
    window.add_editor(new netlab::ui::canvas::CanvasEditor(host));
    window.add_editor(new netlab::ui::frame::OutlineEditor(host));
    // What is INSIDE one node, and the shape of the packets that travel between them. They sit
    // next to the canvas because that is the product's central workflow: build a node out of
    // modules, give a module a process model, define the packet it sends.
    window.add_editor(new netlab::ui::node::NodeEditor(host));
    window.add_editor(new netlab::ui::node::PacketFormatEditor(host));
    // The process editor: a process model's state machine. It needs nothing but the host - no
    // file, no path - because a machine lives inside the document.
    window.add_editor(new netlab::ui::proc::ProcessEditor(host));

    // The run editor needs the three things about the document's FILE that `DocumentHost`
    // deliberately does not say, and this is where they come from: the document for the first
    // two, and the window's own `File > Save` path - dialogs, Save As and error reporting
    // included - for the third. See sim/ui/app/run/include/netlab/ui/run/document_file.hpp.
    netlab::ui::run::DocumentFile file;
    file.path = [&host] { return host.document().path(); };
    file.modified = [&host] { return host.document().modified(); };
    file.save = [&window] { return window.do_save(); };
    window.add_editor(new netlab::ui::run::RunEditor(host, file));
    window.resize(1100, 740);

    const QStringList args = parser.positionalArguments();
    if (!args.isEmpty()) {
        // Reported on stderr rather than in a dialog: the window is not up yet, and exiting
        // beats showing an unrelated empty document.
        window.set_error_reporter([](const QString& message) {
            std::fprintf(stderr, "netlab-studio: %s\n", message.toLocal8Bit().constData());
        });
        const bool opened = window.do_open_path(args.front());
        window.use_dialogs();
        if (!opened) return 2;
    }

    window.show();
    return QApplication::exec();
}
