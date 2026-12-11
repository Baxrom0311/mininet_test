// A QApplication has to exist before the first widget and has to outlive the last one, so these
// tests bring their own main() instead of Catch2's. (Copied in shape from
// sim/ui/app/frame/tests/test_main.cpp, which the frame's own document tells editor authors to
// copy; there is nothing editor-specific in it.)
//
// The project server has no display. `QT_QPA_PLATFORM=offscreen` is set on the ctest test by
// this directory's CMakeLists.txt, and defaulted here as well so that running the binary by hand
// behaves the same way.
#include <QApplication>
#include <catch2/catch_session.hpp>

int main(int argc, char** argv) {
    qputenv("QT_QPA_PLATFORM", qgetenv("QT_QPA_PLATFORM").isEmpty() ? QByteArray("offscreen")
                                                                    : qgetenv("QT_QPA_PLATFORM"));
    QApplication app(argc, argv);
    return Catch::Session().run(argc, argv);
}
