#include "netlab/ui/run/series_plot.hpp"

#include <QFontMetrics>
#include <QLineF>
#include <QPainter>
#include <QPaintEvent>
#include <QPen>
#include <QPointF>
#include <QRectF>
#include <algorithm>
#include <cmath>
#include <utility>

#include "netlab/results/series_bounds.hpp"
#include "netlab/validate/report.hpp"

namespace netlab::ui::run {
namespace {

// Room for the value labels on the left and the time labels underneath. Plain numbers rather
// than a tick algorithm: the plot states its two extremes and draws the series between them,
// which is what a series of one statistic needs, and a grid of rounded ticks would be inventing
// a chart library.
constexpr double kMarginLeft = 78.0;
constexpr double kMarginRight = 10.0;
constexpr double kMarginTop = 22.0;
constexpr double kMarginBottom = 20.0;

QString num(double v) { return QString::fromStdString(validate::format_number(v, 6)); }

}  // namespace

SeriesPlot::SeriesPlot(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("results.plot"));
    setMinimumHeight(120);
}

void SeriesPlot::set_series(const std::vector<validate::Sample>* samples, QString label) {
    samples_ = samples;
    label_ = std::move(label);
    columns_.clear();
    built_for_columns_ = 0;
    v_lo_ = v_hi_ = t_lo_s_ = t_hi_s_ = 0;
    rebuild_buckets();
    update();
}

void SeriesPlot::rebuild_buckets() {
    buckets_.assign(kEnvelopeBuckets, Column{});
    columns_.clear();
    built_for_columns_ = 0;
    built_for_size_ = samples_ == nullptr ? 0 : samples_->size();
    non_finite_ = 0;
    no_value_ = 0;
    have_range_ = false;
    if (samples_ == nullptr || samples_->empty()) return;

    SimTime t_lo = samples_->front().time, t_hi = samples_->front().time;
    for (const validate::Sample& s : *samples_) {
        t_lo = std::min(t_lo, s.time);
        t_hi = std::max(t_hi, s.time);
        if (!std::isfinite(s.value)) {
            // A model that wrote a NaN into a statistic is a thing a user has to be told; a NaN
            // turned into a pixel coordinate is undefined behaviour in the widget, so it is
            // counted here and drawn nowhere. The series' own opening row carries no value by
            // design and is counted apart, so the user is not told their run wrote a NaN when all
            // it did was open a statistic that had no value yet.
            ++non_finite_;
            if (results::is_no_value(s.value)) ++no_value_;
            continue;
        }
        if (!have_range_) {
            v_lo_ = v_hi_ = s.value;
            have_range_ = true;
        } else {
            v_lo_ = std::min(v_lo_, s.value);
            v_hi_ = std::max(v_hi_, s.value);
        }
    }
    t_lo_s_ = t_lo.seconds();
    t_hi_s_ = t_hi.seconds();
    if (!have_range_) return;

    // In DOUBLES, both the span and each sample's offset in it, because `t_hi.ps() - t_lo.ps()`
    // is an int64 subtraction and a damaged file can put the two ends of a series more than
    // `INT64_MAX` picoseconds apart - signed overflow, which is undefined behaviour and not a
    // large number. (Measured: UBSan reports it here on a results file whose instants are
    // INT64_MIN+1 and INT64_MAX.) A double loses picoseconds at that magnitude and a pixel
    // column does not care: this is the same reason the painting below works in seconds.
    const double t_lo_ps = static_cast<double>(t_lo.ps());
    const double span = static_cast<double>(t_hi.ps()) - t_lo_ps;
    for (const validate::Sample& s : *samples_) {
        if (!std::isfinite(s.value)) continue;
        std::size_t b = 0;
        if (span > 0) {
            // The NAMES are the cost review's (it made the buckets a member, so a resize of
            // the plot no longer walks the whole series per pixel) and the ARITHMETIC is the
            // correctness review's, which is not a matter of taste: `s.time.ps() - t_lo.ps()`
            // is the int64 subtraction the paragraph above exists to avoid, and the cost
            // review's version brought it back while renaming around it. Converted first, then
            // clamped BEFORE the cast - a fraction outside [0, 1], which rounding at this
            // magnitude can produce and which a series that is not in time order produces
            // outright, is undefined behaviour on the way to a `size_t` and not a wrong column.
            const double f = std::clamp((static_cast<double>(s.time.ps()) - t_lo_ps) / span, 0.0, 1.0);
            b = static_cast<std::size_t>(f * static_cast<double>(buckets_.size() - 1) + 0.5);
            b = std::min(b, buckets_.size() - 1);
        }
        Column& bucket = buckets_[b];
        if (!bucket.used) {
            bucket.used = true;
            bucket.lo = bucket.hi = s.value;
        } else {
            bucket.lo = std::min(bucket.lo, s.value);
            bucket.hi = std::max(bucket.hi, s.value);
        }
    }
}

void SeriesPlot::project(int columns) {
    columns = std::max(1, columns);
    columns_.assign(static_cast<std::size_t>(columns), Column{});
    built_for_columns_ = columns;
    if (buckets_.size() < 2) return;
    for (std::size_t b = 0; b < buckets_.size(); ++b) {
        if (!buckets_[b].used) continue;
        const double f = static_cast<double>(b) / static_cast<double>(buckets_.size() - 1);
        std::size_t c = static_cast<std::size_t>(f * static_cast<double>(columns - 1) + 0.5);
        c = std::min(c, columns_.size() - 1);
        Column& col = columns_[c];
        if (!col.used) {
            col.used = true;
            col.lo = buckets_[b].lo;
            col.hi = buckets_[b].hi;
        } else {
            col.lo = std::min(col.lo, buckets_[b].lo);
            col.hi = std::max(col.hi, buckets_[b].hi);
        }
    }
}

QString SeriesPlot::description() const {
    if (samples_ == nullptr || samples_->empty()) return QStringLiteral("no series");
    if (!have_range_) {
        // Every row carries no value: the series was registered and never written, which is a
        // statistic's legitimate state and not a damaged file (results/series_bounds.hpp).
        if (no_value_ == non_finite_) return QStringLiteral("no sample: every row carries no value");
        return QStringLiteral("no finite sample to draw");
    }
    QString out = label_.isEmpty() ? QString() : label_ + QStringLiteral(": ");
    out += QStringLiteral("value %1 .. %2 over t %3 .. %4 s")
               .arg(num(v_lo_), num(v_hi_), num(t_lo_s_), num(t_hi_s_));
    if (const std::size_t broken = non_finite_ - no_value_; broken != 0) {
        out += QStringLiteral(", %1 sample(s) not finite and not drawn").arg(broken);
    }
    if (no_value_ != 0) {
        out += QStringLiteral(", %1 row(s) carry no value").arg(no_value_);
    }
    return out;
}

void SeriesPlot::paintEvent(QPaintEvent* event) {
    QPainter p(this);
    p.fillRect(event->rect(), palette().base());

    const QRectF box(kMarginLeft, kMarginTop, static_cast<double>(width()) - kMarginLeft - kMarginRight,
                     static_cast<double>(height()) - kMarginTop - kMarginBottom);
    p.setPen(palette().mid().color());
    if (box.width() <= 1.0 || box.height() <= 1.0) return;  // nothing legible fits
    p.drawRect(box);

    p.setPen(palette().text().color());
    if (!label_.isEmpty()) p.drawText(QPointF(kMarginLeft, kMarginTop - 6.0), label_);

    if (samples_ == nullptr || samples_->empty()) {
        p.drawText(box, Qt::AlignCenter, QStringLiteral("no samples"));
        return;
    }
    const int columns = static_cast<int>(box.width());
    // A series that changed under the widget is a bug in the caller (set_series(nullptr) first),
    // but it is checked rather than assumed, and it is the only thing that costs a pass over the
    // samples. A width change costs a re-projection of the buckets and nothing more.
    if (built_for_size_ != samples_->size()) rebuild_buckets();
    if (built_for_columns_ != columns) project(columns);
    if (!have_range_) {
        p.drawText(box, Qt::AlignCenter, QStringLiteral("no finite sample to draw"));
        return;
    }

    // A flat series is drawn down the middle rather than along an edge, and a single sample is a
    // dot in the middle: dividing by a zero range is how a plot of a constant becomes a plot of
    // nothing at all.
    const double v_span = v_hi_ - v_lo_;
    const auto y_of = [&](double v) {
        if (!(v_span > 0)) return box.center().y();
        return box.bottom() - (v - v_lo_) / v_span * box.height();
    };

    p.drawText(QPointF(2.0, kMarginTop + 10.0), num(v_hi_));
    p.drawText(QPointF(2.0, box.bottom()), num(v_lo_));
    const QFontMetrics fm(p.font());
    const QString t_hi_text = num(t_hi_s_) + QStringLiteral(" s");
    p.drawText(QPointF(kMarginLeft, box.bottom() + static_cast<double>(fm.ascent()) + 3.0), num(t_lo_s_));
    p.drawText(QPointF(box.right() - static_cast<double>(fm.horizontalAdvance(t_hi_text)),
                       box.bottom() + static_cast<double>(fm.ascent()) + 3.0),
               t_hi_text);

    p.setPen(QPen(palette().highlight().color(), 1.0));
    const double t_span = t_hi_s_ - t_lo_s_;  // seconds, so no int64 subtraction here either
    if (samples_->size() <= static_cast<std::size_t>(columns)) {
        // Fewer samples than pixel columns: the series itself, as a line through its points.
        // Drawing the envelope here would turn a sparse series into a comb of one-pixel ticks.
        QPointF previous;
        bool have_previous = false;
        for (const validate::Sample& s : *samples_) {
            if (!std::isfinite(s.value)) continue;
            const double f = t_span > 0 ? (s.time.seconds() - t_lo_s_) / t_span : 0.5;
            const QPointF point(box.left() + f * box.width(), y_of(s.value));
            if (have_previous) {
                p.drawLine(QLineF(previous, point));
            } else {
                p.drawPoint(point);
            }
            previous = point;
            have_previous = true;
        }
        return;
    }
    // More samples than columns: one vertical segment per column, from the smallest value in it
    // to the largest, so a one-sample spike survives.
    for (std::size_t c = 0; c < columns_.size(); ++c) {
        if (!columns_[c].used) continue;
        const double x = box.left() + static_cast<double>(c);
        p.drawLine(QLineF(x, y_of(columns_[c].lo), x, y_of(columns_[c].hi)));
    }
}

}  // namespace netlab::ui::run
