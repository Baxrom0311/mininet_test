// A sample series, painted.
//
// NO QT CHARTS. Qt Charts is GPL v3, and this project links Qt under LGPL v3 and may not take a
// GPL component (sim/CONTRACT.md, and sim/docs/ui-frame.md 7 says it again for the app layer).
// So this is a `QWidget` with a `paintEvent`, which is also all a line through a series needs.
//
// It is the third thing the results viewer shows and the least important: the TABLE and the
// SUMMARY are what have to be right, and they are built from `validate::reduce` over the whole
// loaded series. The plot is a picture OF that series and says nothing the numbers do not - in
// particular it reduces nothing. What it does do is decimate: a series with more samples than
// the widget has pixel columns is drawn as one vertical segment per column, from the smallest
// value in that column to the largest, so a spike one sample wide is still visible instead of
// being averaged away or skipped by a stride.
//
// LIFETIME, which is this class's one trap: it holds a POINTER to the series rather than a copy,
// because a copy of two million samples per repaint is not something to do to a desktop tool.
// The owner must call `set_series(nullptr)` BEFORE the vector it points at is replaced or
// destroyed. `ResultsView` does exactly that, and the rule is the same one `sim/docs/ui-core.md`
// 9.4 states for the model: an editor holds nothing into a container across a change to it.
#pragma once

#include <QString>
#include <QWidget>
#include <cstddef>
#include <vector>

#include "netlab/validate/reduction.hpp"

class QPaintEvent;

namespace netlab::ui::run {

// How many buckets the series is reduced to, ONCE, when it is loaded.
//
// The envelope the plot draws has to be rebuilt whenever the widget's width changes, and a
// rebuild straight from the samples is a pass over every one of them: at 400000 samples that was
// 76 ms per pixel of a resize drag in the development build, which is a window that cannot be
// dragged (measured, tests/test_cost.cpp). So the pass over the samples happens once, into this
// many buckets, and a width change only re-buckets THOSE - four thousand of them, whatever the
// series is.
//
// What it costs in fidelity is one bucket's worth of horizontal position, and the number is
// chosen so that it is less than a pixel on any display this will run on: 4096 buckets across a
// plot that is at most a few thousand pixels wide means a bucket is narrower than a column, so
// the minimum and the maximum a column shows are still the real extremes of the samples in it,
// which is the property the envelope exists for.
inline constexpr std::size_t kEnvelopeBuckets = 4096;

class SeriesPlot final : public QWidget {
    Q_OBJECT

public:
    explicit SeriesPlot(QWidget* parent = nullptr);

    // `samples` must outlive the next call, and the caller must pass `nullptr` before the vector
    // moves, is cleared or goes away. The label is what the plot writes above itself.
    void set_series(const std::vector<validate::Sample>* samples, QString label = {});

    // How many of the loaded rows could not be drawn because their value is not finite. A
    // statistic whose model wrote a NaN is a statistic a user needs to be told about, and a NaN
    // reaching a pixel coordinate is undefined behaviour rather than a wrong picture.
    //
    // `no_value` is the part of that which is EXPECTED: an object-attached statistic opens its
    // series with one row at the run's start carrying no value when it has none there, which is
    // the reference's `Undefined` and is not a sample (netlab/results/series_bounds.hpp). Those
    // rows are counted here and worded differently, because telling a user that every statistic in
    // their run wrote a NaN would be telling them something false.
    std::size_t non_finite() const { return non_finite_; }
    std::size_t no_value() const { return no_value_; }
    // What the widget would say if it were read instead of looked at: the label, the value range
    // and the time range, or why there is nothing to draw. The headless tests read this.
    QString description() const;

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    // One pixel column: the smallest and the largest value of the samples that fall in it.
    struct Column {
        double lo = 0, hi = 0;
        bool used = false;
    };
    // One pass over the samples, into `buckets_`. Called when the series changes and never on a
    // resize.
    void rebuild_buckets();
    // `buckets_` to one entry per pixel column. O(kEnvelopeBuckets), whatever the series holds.
    void project(int columns);

    const std::vector<validate::Sample>* samples_ = nullptr;
    QString label_;
    std::vector<Column> buckets_;
    std::vector<Column> columns_;
    std::size_t built_for_size_ = 0;  // samples_->size() the envelope was built from
    int built_for_columns_ = 0;
    std::size_t non_finite_ = 0;
    std::size_t no_value_ = 0;
    double v_lo_ = 0, v_hi_ = 0;
    double t_lo_s_ = 0, t_hi_s_ = 0;
    bool have_range_ = false;
};

}  // namespace netlab::ui::run
