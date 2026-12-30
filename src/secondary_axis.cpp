#include "axes_impl.h"
#include "rich_text.h"
#include "ticker.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>
#include <utility>

namespace sextant {
namespace {
    std::optional<double> finite_result(double value) {
        if (!std::isfinite(value)) return std::nullopt;
        return value;
    }

    // An exponent separate from the mantissa lets even a tiny product
    // survive cancellation of two products larger than DBL_MAX.
    struct Term {
        int exponent = 0;
        double mantissa = 0;

        Term() = default;
        explicit Term(double x, int scale = 0) {
            mantissa = std::frexp(x, &exponent);
            exponent += scale;
        }
    };

    // Four products, each split by fma into at most two exact terms.
    // Accumulate from small to large, retaining each addition's roundoff.
    struct Numerator {
        std::array<Term, 8> terms{};
        std::size_t count = 0;

        void add(Term carry) {
            if (carry.mantissa == 0) return;
            std::size_t out = 0;
            for (std::size_t i = 0; i < count; ++i) {
                Term small = terms[i];
                if (carry.mantissa == 0) {
                    carry = small;
                    continue;
                }
                if (small.exponent > carry.exponent) std::swap(small, carry);
                const int gap = carry.exponent - small.exponent;
                if (gap > 54) {
                    terms[out++] = small;
                    continue;
                }
                const double l = std::ldexp(small.mantissa, -gap), h = carry.mantissa;
                const double sum = h + l;
                const double err = std::abs(h) >= std::abs(l) ? (h - sum) + l : (l - sum) + h;
                if (err != 0) terms[out++] = Term(err, carry.exponent);
                carry = Term(sum, carry.exponent);
            }
            if (carry.mantissa != 0) terms[out++] = carry;
            count = out;
        }

        void product(double x, double y) {
            const Term p(x), q(y);
            const int scale = p.exponent + q.exponent;
            const double hi = p.mantissa * q.mantissa;
            add(Term(std::fma(p.mantissa, q.mantissa, -hi), scale));
            add(Term(hi, scale));
        }
    };

    double blend(double a, double b, double u, double v, double x) {
        // Expand (b-x)*u + (x-a)*v before dividing: even the fraction
        // (x-a)/(b-a) may underflow while the mapped value is normal.
        Numerator n;
        n.product(b, u);
        n.product(-x, u);
        n.product(x, v);
        n.product(-a, v);
        if (!n.count) return 0;
        const int scale = n.terms[n.count - 1].exponent;
        const double high = n.terms[n.count - 1].mantissa;
        double low = 0;
        for (std::size_t i = 0; i + 1 < n.count; ++i)
            low += std::ldexp(n.terms[i].mantissa, n.terms[i].exponent - scale);
        const int shift = std::isfinite(b - a) ? 0 : 1;
        a = std::ldexp(a, -shift);
        b = std::ldexp(b, -shift);
        const double d = b - a;
        const double tail = std::abs(b) >= std::abs(a) ? (b - d) - a : (-a - d) + b;
        const Term span(d);
        const double q = high / span.mantissa;
        const double residual = std::fma(-q, span.mantissa, high) + low - q * std::ldexp(tail, -span.exponent);
        const double result = std::ldexp(q + residual / span.mantissa, scale - span.exponent - shift);
        return std::clamp(result, std::min(u, v), std::max(u, v));
    }

    std::optional<double> interpolate(const std::vector<double>& from, const std::vector<double>& to,
                                      double value) {
        if (from.empty() || !std::isfinite(value)) return std::nullopt;
        const bool increasing = from.front() < from.back();
        auto it = std::lower_bound(from.begin(), from.end(), value, [increasing](double a, double b) {
            return increasing ? a < b : a > b;
        });
        if (it == from.end()) return std::nullopt;
        const auto i = static_cast<std::size_t>(it - from.begin());
        if (*it == value) return to[i];
        if (i == 0) return std::nullopt;
        return blend(from[i - 1], from[i], to[i - 1], to[i], value);
    }
}

AxisTransform AxisTransform::affine(double a, double b) {
    if (!std::isfinite(a) || !std::isfinite(b) || a == 0)
        throw std::invalid_argument("AxisTransform::affine: expected finite coefficients and nonzero slope");
    return AxisTransform(Kind::Affine, a, b);
}

AxisTransform AxisTransform::reciprocal(double k) {
    if (!std::isfinite(k) || k == 0)
        throw std::invalid_argument("AxisTransform::reciprocal: expected a finite nonzero numerator");
    return AxisTransform(Kind::Reciprocal, k, 0);
}

AxisTransform AxisTransform::table(std::vector<double> x, std::vector<double> y) {
    if (x.size() < 2 || x.size() != y.size())
        throw std::invalid_argument("AxisTransform::table: expected at least two matching samples");
    const bool increasing = y[0] < y[1];
    for (std::size_t i = 0; i < x.size(); ++i) {
        if (!std::isfinite(x[i]) || !std::isfinite(y[i]))
            throw std::invalid_argument("AxisTransform::table: samples must be finite");
        if (i && (x[i] <= x[i - 1] || (increasing ? y[i] <= y[i - 1] : y[i] >= y[i - 1])))
            throw std::invalid_argument("AxisTransform::table: x must increase and y must be strictly monotonic");
    }
    AxisTransform result(Kind::Table, 0, 0);
    result.x_ = std::move(x);
    result.y_ = std::move(y);
    return result;
}

std::optional<double> AxisTransform::forward(double x) const {
    if (!std::isfinite(x)) return std::nullopt;
    if (kind_ == Kind::Table) return interpolate(x_, y_, x);
    if (kind_ == Kind::Affine) return finite_result(std::fma(a_, x, b_));
    if (x == 0) return std::nullopt;
    const double result = a_ / x;
    if (result == 0) return std::nullopt; // underflow would map to the pole
    return finite_result(result);
}

std::optional<double> AxisTransform::inverse(double y) const {
    if (kind_ == Kind::Reciprocal) return forward(y);
    if (kind_ == Kind::Table) return interpolate(y_, x_, y);
    if (!std::isfinite(y)) return std::nullopt;
    const double delta = y - b_;
    if (std::isfinite(delta)) return finite_result(delta / a_);
    // The difference overflowed. Divide its half, correcting the rounding
    // of the subtraction before restoring the exponent at the range limit.
    const double l = y / 2, r = -b_ / 2, half = l + r;
    const double tail = std::abs(l) >= std::abs(r) ? (l - half) + r : (r - half) + l;
    const double q = half / a_;
    if (!std::isfinite(q)) return std::nullopt;
    return finite_result(2 * (q + (std::fma(-q, a_, half) + tail) / a_));
}

bool detail::SecondaryData::intersect(double& lo, double& hi) const {
    if (transform.kind_ == AxisTransform::Kind::Reciprocal) return lo > 0 || hi < 0;
    if (transform.kind_ == AxisTransform::Kind::Table) {
        if (transform.x_.empty()) return false;
        lo = std::max(lo, transform.x_.front());
        hi = std::min(hi, transform.x_.back());
    }
    return lo <= hi;
}

SecondaryAxis::SecondaryAxis(std::shared_ptr<SecondaryAxis>& slot, AxisTransform transform, bool x, bool mathtext)
    : slot_(&slot), data_(std::make_shared<detail::SecondaryData>(std::move(transform), x, mathtext)) {}

const AxisTransform& SecondaryAxis::transform() const { return data_->transform; }
const std::string& SecondaryAxis::title() const { return data_->title; }
const SecondaryAxisStyle& SecondaryAxis::style() const { return data_->style; }
bool SecondaryAxis::visible() const { return data_->visible; }

SecondaryAxis& SecondaryAxis::set_scale(Scale scale, ScaleOptions opts) {
    data_->scale = checked_axis_scale(scale, opts, "SecondaryAxis::set_scale");
    return changed();
}

SecondaryAxis& SecondaryAxis::set_ticks(std::span<const double> pos, std::vector<std::string> labels) {
    for (const auto& label : labels) warn_math(data_->mathtext, "SecondaryAxis::set_ticks", label);
    if (pos.empty()) data_->ticks.reset();
    else data_->ticks = make_tick_override(pos, std::move(labels));
    data_->stamps.ticks = next_snapshot_generation();
    return changed();
}

SecondaryAxis& SecondaryAxis::set_tick_count(int count) {
    if (count < 1) throw std::invalid_argument("SecondaryAxis::set_tick_count: count must be positive");
    data_->count = count;
    data_->stamps.count = next_snapshot_generation();
    return changed();
}

SecondaryAxis& SecondaryAxis::set_tick_format(std::string_view fmt) {
    if (!fmt.empty() && !tick_format_ok(fmt))
        throw std::invalid_argument("SecondaryAxis::set_tick_format: expected one floating-point conversion");
    warn_math(data_->mathtext, "SecondaryAxis::set_tick_format", fmt);
    data_->format = fmt;
    data_->stamps.format = next_snapshot_generation();
    return changed();
}

SecondaryAxis& SecondaryAxis::set_tick_rotation(float degrees) {
    if (!std::isfinite(degrees)) throw std::invalid_argument("SecondaryAxis: tick rotation must be finite");
    data_->style.tick_rotation = degrees;
    data_->stamps.style = next_snapshot_generation();
    return changed();
}

SecondaryAxis& SecondaryAxis::set_title(std::string_view text) {
    warn_math(data_->mathtext, "SecondaryAxis::set_title", text);
    data_->title = text;
    data_->stamps.title = next_snapshot_generation();
    return changed();
}

SecondaryAxis& SecondaryAxis::set_style(SecondaryAxisStyle style) {
    for (float v : {style.spine_linewidth.value_or(0), style.tick_length, style.tick_linewidth,
                    style.minor_tick_length, style.label_fontsize, style.tick_rotation, style.title_fontsize})
        if (!std::isfinite(v)) throw std::invalid_argument("SecondaryAxis: style dimensions must be finite");
    if (style.spine_linewidth.value_or(0) < 0 || style.tick_linewidth < 0 || style.tick_length < 0
        || style.minor_tick_length < 0 || style.label_fontsize <= 0 || style.title_fontsize <= 0)
        throw std::invalid_argument("SecondaryAxis: expected nonnegative marks and widths and positive font sizes");
    for (const Color c : {style.spine.color.value_or(Color{}), style.tick_color, style.label_color, style.title_color})
        if (!std::isfinite(c.r) || !std::isfinite(c.g) || !std::isfinite(c.b) || !std::isfinite(c.a))
            throw std::invalid_argument("SecondaryAxis: colours must be finite");
    data_->style = std::move(style);
    data_->stamps.style = next_snapshot_generation();
    return changed();
}

SecondaryAxis& SecondaryAxis::set_visible(bool on) {
    data_->visible = on;
    data_->stamps.visible = next_snapshot_generation();
    return changed();
}

SecondaryAxis& SecondaryAxis::changed() {
    data_->layout_stamp = next_snapshot_generation();
    return *this;
}

bool SecondaryAxis::remove() {
    if (!slot_) return false;
    std::exchange(slot_, nullptr)->reset();
    return true;
}

void Axes::Impl::clear_secondary() {
    if (secondary_x) secondary_x->remove();
    if (secondary_y) secondary_y->remove();
}

std::shared_ptr<SecondaryAxis> Axes::Impl::make_secondary(bool x, AxisTransform transform) {
    if (host) throw std::invalid_argument("Secondary axes belong on the host, not a twin");
    if (x ? twin_y : twin_x)
        throw std::invalid_argument("A twin already occupies this secondary axis edge");
    auto& slot = x ? secondary_x : secondary_y;
    if (slot) {
        slot->data_->transform = std::move(transform);
        slot->changed();
    } else slot.reset(new SecondaryAxis(slot, std::move(transform), x, mathtext));
    return slot;
}

std::shared_ptr<SecondaryAxis> Axes::secondary_xaxis(AxisTransform transform) {
    return d->make_secondary(true, std::move(transform));
}

std::shared_ptr<SecondaryAxis> Axes::secondary_yaxis(AxisTransform transform) {
    return d->make_secondary(false, std::move(transform));
}
} // namespace sextant
