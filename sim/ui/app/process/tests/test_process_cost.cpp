// What one interaction with the process editor costs, and whether anything in it is quadratic.
//
// Most of this PRINTS rather than asserts: a number from a machine that is building thirty other
// things is not a gate. Which build it came from is printed with it, every time, because the
// development build is unoptimised with ASan and UBSan and an interface ships optimised - they
// differ by more than an order of magnitude and a figure without its build is worthless.
//
// Two cases do assert, and each asserts a SHAPE rather than a number of milliseconds: that the
// cost per state does not grow with the size of the machine, and that one edit produces one
// notification.
#include <QAction>
#include <QElapsedTimer>
#include <QImage>
#include <QPainter>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <memory>
#include <vector>

#include "netlab/ui/fsm_commands.hpp"
#include "process_fixture.hpp"

using namespace netlab;
using namespace netlab::ui::proc::test;

namespace {

#if defined(__SANITIZE_ADDRESS__)
constexpr const char* kBuild = "development (unoptimised, ASan+UBSan)";
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
constexpr const char* kBuild = "development (unoptimised, ASan+UBSan)";
#else
constexpr const char* kBuild = "no sanitizer";
#endif
#else
constexpr const char* kBuild = "no sanitizer";
#endif

long rss_kib() {
    long size = 0, resident = 0;
    std::FILE* f = std::fopen("/proc/self/statm", "r");
    if (f == nullptr) return 0;
    if (std::fscanf(f, "%ld %ld", &size, &resident) != 2) resident = 0;
    std::fclose(f);
    return resident * 4;  // pages of 4 KiB
}

// A machine of `states` states, each with four transitions out of it: 500 states is already far
// more than any process model in the reference's standard library.
model::Model machine_of(std::size_t states) {
    process::FsmDef def;
    def.model = "big";
    def.initial = "st_0";
    for (std::size_t i = 0; i < states; ++i) {
        def.states.push_back(process::StateDef{"st_" + std::to_string(i), i % 4 == 0,
                                               "enter_" + std::to_string(i), "", ""});
    }
    for (std::size_t i = 0; i < states; ++i) {
        for (std::size_t k = 1; k <= 4; ++k) {
            def.transitions.push_back(process::TransitionDef{
                "st_" + std::to_string(i), "st_" + std::to_string((i + k) % states),
                "c" + std::to_string(k), "", ""});
        }
    }
    model::Model m = sample_document();
    m.process_models.front().state_table = ui::encode_fsm(def);
    return m;
}

// The median of several timings of `fn`, which is what keeps another agent's link step out of the
// figure without hiding it from the range.
double median_ms(int rounds, const std::function<void()>& fn) {
    std::vector<double> times;
    for (int i = 0; i < rounds; ++i) {
        const auto start = std::chrono::steady_clock::now();
        fn();
        times.push_back(
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
                .count());
    }
    std::sort(times.begin(), times.end());
    return times[times.size() / 2];
}

void repaint(QWidget* w) {
    QImage image(w->size(), QImage::Format_ARGB32_Premultiplied);
    QPainter painter(&image);
    w->render(&painter, QPoint(), QRegion(), QWidget::DrawChildren);
}

}  // namespace

TEST_CASE("what one interaction costs on a 500-state machine", "[process][cost]") {
    Fixture f(machine_of(500));
    REQUIRE(f.diagram()->layout().states.size() == 500);
    REQUIRE(f.diagram()->layout().transitions.size() == 2000);

    // One notification of one edit: the whole rebuild - decode, layout, warnings, panels, the
    // warning list - which is what every editor pays after every command anywhere in the
    // document.
    const double notify = median_ms(7, [&f] {
        f.editor()->document_changed(frame::ChangeScope::Edited);
    });
    const double metadata = median_ms(7, [&f] {
        f.editor()->document_changed(frame::ChangeScope::Metadata);
    });
    const double reload = median_ms(5, [&f] {
        f.editor()->document_changed(frame::ChangeScope::Reloaded);
    });
    const double paint = median_ms(7, [&f] { repaint(f.diagram()->viewport()); });
    f.diagram()->zoom_to_fit();
    const double paint_out = median_ms(5, [&f] { repaint(f.diagram()->viewport()); });
    f.diagram()->zoom_reset();

    const QPoint at = f.pixel_of("st_0");
    const double one_click = median_ms(7, [&f, at] { click(f.sheet(), at); });
    // A click on a STATE is answered without looking at a single curve - `hit_test_fsm` takes the
    // states first and returns - so the honest worst case is a click on empty space, which
    // samples all two thousand curves before answering that there is nothing there.
    const double click_nothing =
        median_ms(7, [&f, at] { click(f.sheet(), at + QPoint(0, 10000)); });
    const double fit = median_ms(5, [&f] { f.diagram()->zoom_to_fit(); });
    f.diagram()->zoom_reset();

    // One edit, end to end: the command, the frame's revalidation and every editor's rebuild.
    const double one_edit = median_ms(5, [&f] {
        f.editor()->action(QStringLiteral("process.new_state"))->trigger();
    });
    const double one_undo = median_ms(5, [&f] { f.host().undo(); });

    std::printf(
        "\n[process cost, %s] 500 states, 2000 transitions, viewport %dx%d:"
        "\n  document_changed(Edited)     %.2f ms"
        "\n  document_changed(Metadata)   %.2f ms"
        "\n  document_changed(Reloaded)   %.2f ms"
        "\n  one repaint, 1:1             %.2f ms"
        "\n  one repaint, zoomed to fit   %.2f ms"
        "\n  one click on a state         %.2f ms"
        "\n  one click on empty space     %.2f ms"
        "\n  zoom to fit                  %.2f ms"
        "\n  one edit, end to end         %.2f ms"
        "\n  one undo                     %.2f ms\n",
        kBuild, f.diagram()->viewport()->width(), f.diagram()->viewport()->height(), notify,
        metadata, reload, paint, paint_out, one_click, click_nothing, fit, one_edit, one_undo);

    // The one thing that is asserted here: `Metadata` is the notification an editor must not pay
    // for, because the file moving is not the model moving.
    CHECK(metadata < notify);
}

TEST_CASE("nothing in the editor is quadratic in the size of the machine", "[process][cost]") {
    // The quantity reported is the cost PER STATE: flat for a linear cost, multiplied by eight
    // over this eight-fold range for a quadratic one.
    struct Point {
        std::size_t states;
        double per_state;
        double total;
    };
    std::vector<Point> curve;
    for (const std::size_t states : {125u, 250u, 500u, 1000u}) {
        Fixture f(machine_of(states));
        const double total = median_ms(5, [&f] {
            f.editor()->document_changed(frame::ChangeScope::Edited);
        });
        curve.push_back(Point{states, total / static_cast<double>(states), total});
    }
    std::printf("\n[process cost, %s] one notification against the size of the machine:\n", kBuild);
    for (const Point& p : curve) {
        std::printf("  %4zu states, %5zu transitions: %7.2f ms total, %.4f ms per state\n",
                    p.states, p.states * 4, p.total, p.per_state);
    }
    const double ratio = curve.back().per_state / curve.front().per_state;
    std::printf("  cost per state over an eight-fold range: x%.2f (linear is 1, quadratic is 8)\n",
                ratio);
    // The bound is loose on purpose - this machine is shared, and the point of the assertion is to
    // catch a shape, not to police a few milliseconds. A quadratic cost would be 8 here.
    CHECK(ratio < 3.0);
}

TEST_CASE("one edit is one rebuild, whatever the size of the machine", "[process][cost]") {
    // A counting editor, so that "the editor does not answer a change with a change of its own"
    // is a number and not a reading of the source.
    class Counter final : public frame::Editor {
    public:
        explicit Counter(frame::DocumentHost& host) : frame::Editor(host) {}
        QString tab_title() const override { return QStringLiteral("counter"); }
        void document_changed(frame::ChangeScope) override { ++told; }
        int told = 0;
    };
    Fixture f(machine_of(200));
    auto* counter = new Counter(f.host());
    f.window().add_editor(counter);
    counter->told = 0;

    f.editor()->action(QStringLiteral("process.new_state"))->trigger();
    CHECK(counter->told == 1);
    f.diagram()->select_state("st_0");
    counter->told = 0;
    click_button(f.editor()->forced_box());
    CHECK(counter->told == 1);
    counter->told = 0;
    type_code(f.editor()->enter_field(), QStringLiteral("something_else"));
    CHECK(counter->told == 1);
}

TEST_CASE("the history a long afternoon in this editor builds up", "[process][cost]") {
    // Every FSM command keeps the process model's whole previous state table so that it can put
    // it back verbatim (`fsm_commands.hpp` says why), so the undo history grows with the SIZE OF
    // THE MACHINE per edit rather than with the edit. `ui::Document` has a budget and starts
    // forgetting its oldest entries; this is what that looks like from here.
    Fixture f(machine_of(200));
    const long before = rss_kib();
    long worst = before;
    for (int round = 0; round < 100; ++round) {
        f.editor()->action(QStringLiteral("process.new_state"))->trigger();
        f.diagram()->select_state("st_0");
        REQUIRE(f.host().submit(std::make_unique<ui::SetStateForced>(
                    "src_proc", "st_0", round % 2 == 0)) == ui::EditError::Ok);
        f.host().undo();
        f.host().redo();
        repaint(f.diagram()->viewport());
        worst = std::max(worst, rss_kib());
    }
    const long after = rss_kib();
    std::printf(
        "\n[process cost, %s] 100 rounds of two edits, an undo, a redo and a repaint on a "
        "200-state machine:"
        "\n  RSS %ld KiB -> %ld KiB (%+ld KiB), peak %ld KiB"
        "\n  undo history %zu bytes, %zu entries forgotten\n",
        kBuild, before, after, after - before, worst, f.document().history_bytes(),
        f.document().history_forgotten());
    // The history is bounded by the document's budget, which is the defence that matters here.
    CHECK(f.document().history_bytes() <= f.document().history_budget());
}
