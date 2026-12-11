// A QApplication has to exist before the first widget and has to outlive the last one, so these
// tests bring their own main() instead of Catch2's.
//
// The server has no display. `QT_QPA_PLATFORM=offscreen` is set on the ctest test (see this
// directory's CMakeLists.txt); it is set here as well, as a default only, so that running the
// binary by hand during development behaves the same way.
#include <QApplication>
#include <catch2/catch_session.hpp>
#include <cstdlib>

int main(int argc, char** argv) {
    qputenv("QT_QPA_PLATFORM", qgetenv("QT_QPA_PLATFORM").isEmpty() ? QByteArray("offscreen")
                                                                    : qgetenv("QT_QPA_PLATFORM"));
    QApplication app(argc, argv);
    return Catch::Session().run(argc, argv);
}
