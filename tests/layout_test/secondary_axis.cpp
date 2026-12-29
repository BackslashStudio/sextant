#include "layout_test.h"
#include <limits>
#include <stdexcept>

namespace lt {
    using namespace sextant;

    namespace {
        template<class T>
        concept HasSecondary = requires(T& host, AxisTransform t) {
            host.secondary_xaxis(t);
            host.secondary_yaxis(t);
        };
        static_assert(HasSecondary<Axes> && !HasSecondary<PolarAxes> && !HasSecondary<Axes3D>
                      && !HasSecondary<Plane2D> && !HasSecondary<SecondaryAxis>);

        bool rejects(auto call) {
            try { call(); } catch (const std::invalid_argument&) { return true; }
            return false;
        }

        void test_transforms() {
            using T = AxisTransform;
            const double inf = std::numeric_limits<double>::infinity();
            const double nan = std::numeric_limits<double>::quiet_NaN();
            const double max = std::numeric_limits<double>::max();
            const auto affine = T::affine(-2, 5), reciprocal = T::reciprocal(-12);
            const auto up = T::table({0, 2, 6}, {1, 9, 13});
            std::vector<double> x{0, 2, 6}, y{10, 6, -6};
            const auto down = T::table(x, y);
            auto assigned = affine;
            assigned = down;
            check(assigned.forward(2) == 6 && assigned.inverse(0) == 4,
                  "secondary: replacing an affine transform copies both sample arrays");
            x.clear();
            y[1] = 0;
            check(affine.forward(3) == -1 && affine.inverse(-1) == 3, "secondary: affine with offset");
            check(reciprocal.forward(-3) == 4 && reciprocal.inverse(4) == -3, "secondary: reciprocal");
            check(up.forward(1) == 5 && up.inverse(10) == 3, "secondary: distinct segment slopes");
            check(down.forward(1) == 8 && down.inverse(0) == 4 && down.forward(2) == 6,
                  "secondary: decreasing calibration owns samples and preserves knots");
            check(down.forward(0) == 10 && down.inverse(10) == 0 && down.forward(6) == -6 && down.inverse(-6) == 6,
                  "secondary: both ends included");
            for (const auto* t : {&affine, &reciprocal, &up, &down}) {
                for (double v : {1., 2., 3., 4., 6.}) {
                    const auto f = t->forward(v);
                    check(f && t->inverse(*f) == v, "secondary: inverse round trip");
                }
                check(!t->forward(inf) && !t->forward(nan) && !t->inverse(-inf) && !t->inverse(nan),
                      "secondary: nonfinite inputs undefined");
            }
            check(!down.forward(-1) && !down.forward(7) && !down.inverse(-7) && !down.inverse(11)
                      && !up.inverse(0) && !up.inverse(14), "secondary: no extrapolation in either direction");
            check(!reciprocal.forward(-0.) && !reciprocal.inverse(0), "secondary: reciprocal excludes zero");
            check(!affine.forward(max) && !T::affine(.5, 0).inverse(max) && !T::reciprocal(max).inverse(.5),
                  "secondary: overflowing result undefined");
            const auto tiny = T::reciprocal(std::numeric_limits<double>::min());
            check(!tiny.forward(max) && !tiny.inverse(-max), "secondary: underflow cannot return a reciprocal pole");
            const auto symmetric = T::table({-1e20, 1e20}, {-1e20, 1e20});
            check(symmetric.forward(1) == 1 && symmetric.inverse(-1) == -1,
                  "secondary: retain small offsets across zero");
            const auto shifted = T::table({-1e20, 1e20}, {-1e20, 1e20 + 16384});
            check(shifted.forward(1) == 8193 && std::abs(*shifted.inverse(8193) - 1) < 1e-10,
                  "secondary: retain the intercept when a large segment nearly passes through zero");
            const auto cancel = T::table({-1, 1}, {-0x1p159, 0x1.0000000000001p159});
            constexpr double near_zero = -0x1p-53 + 0x1p-106;
            check(cancel.forward(near_zero) == 1 && cancel.inverse(1) == near_zero,
                  "secondary: cancellation across several product residuals");
            constexpr double s = 0x1p1000;
            const auto huge = T::table({-.75*s, .5*s}, {-.5625*s, .375*s});
            check(huge.forward(0x1p-200) == 0x1.8p-201 && huge.inverse(0x1.8p-201) == 0x1p-200,
                  "secondary: equal cross products with different input exponents");
            const auto scaled = T::table({0, 1e300}, {0, 1e300});
            check(scaled.forward(1e-100) == 1e-100 && scaled.inverse(1e-100) == 1e-100,
                  "secondary: normalized fraction can underflow before a finite product");
            const auto wide = T::table({-1e20, 0}, {1e20, 0});
            check(wide.forward(-1) == 1 && wide.inverse(1) == -1, "secondary: retain small distance to last knot");
            const auto extreme = T::affine(1.5, -max / 2);
            check(extreme.forward(max) == max && extreme.inverse(max) == max,
                  "secondary: overflowing difference with finite affine inverse at the range limit");
            check(T::table({-max, max}, {max, -max}).inverse(0) == 0 && T::affine(2, -max).inverse(max) == max,
                  "secondary: finite conversion despite wide interval");
            for (double bad : {0., nan, inf}) {
                check(rejects([&] { T::affine(bad, 1); }) && rejects([&] { T::reciprocal(bad); }),
                      "secondary: finite nonzero coefficients required");
            }
            check(rejects([&] { T::affine(1, inf); }), "secondary: finite offset required");
            check(rejects([] { T::table({1}, {2}); }) && rejects([] { T::table({1, 2}, {2, 3, 4}); }),
                  "secondary: at least two matching samples");
            check(rejects([&] { T::table({0, inf}, {1, 2}); }) && rejects([&] { T::table({1, 2}, {nan, 1}); }),
                  "secondary: finite samples required");
            check(rejects([] { T::table({2, 1}, {1, 2}); }) && rejects([] { T::table({1, 1}, {2, 1}); }),
                  "secondary: strictly increasing x required");
            check(rejects([] { T::table({0, 1}, {2, 2}); }) && rejects([] { T::table({0, 1, 2}, {2, 1, 3}); })
                      && rejects([] { T::table({0, 1, 2}, {1, 2, 1}); }), "secondary: strictly monotonic y required");
        }
    }

    void test_secondary_axis() {
        test_transforms();
        const auto t = AxisTransform::affine(2, 1);
        auto fig = Figure::create();
        auto host = fig->add_subplot(1, 1, 1);
        auto top = host->secondary_xaxis(t);
        check(rejects([&] { host->twiny(); }), "secondary: top alone blocks twiny");
        fig->remove_axes(host->twinx());
        auto right = host->secondary_yaxis(t);
        check(host->secondary_xaxis(AxisTransform::reciprocal(10)) == top && top->transform().forward(2) == 5
                  && top->transform().forward(1) == 10 && right->transform().forward(1) == 3,
              "secondary: replacing one transform retains identity and leaves the other alone");
        check(rejects([&] { host->twiny(); }) && rejects([&] { host->twinx(); }) && top->attached() && right->attached(),
              "secondary: same-edge twins refused");
        check(top->remove() && !top->attached() && top->transform().inverse(5) == 2, "secondary: removed handle readable");
        auto next = host->secondary_xaxis(t);
        check(next != top && !top->remove() && next->attached(), "secondary: stale remove cannot affect replacement");
        host->cla();
        check(!next->attached() && !right->attached(), "secondary: cla detaches both");
        auto tx = host->twinx();
        auto fresh = host->secondary_xaxis(t);
        check(fresh->attached() && !next->remove() && rejects([&] { host->secondary_yaxis(t); }),
              "secondary: twinx permits only the top edge");
        check(rejects([&] { tx->secondary_xaxis(t); }) && rejects([&] { tx->secondary_yaxis(t); }),
              "secondary: a twin cannot host either edge");
        auto free = fig->add_axes({0, 0, .5, .5});
        auto inset = free->inset_axes({.1, .1, .8, .8});
        auto side = free->secondary_yaxis(t);
        check(rejects([&] { free->twinx(); }), "secondary: right alone blocks twinx");
        auto ty = free->twiny();
        check(side->attached() && rejects([&] { free->secondary_xaxis(t); }) && rejects([&] { ty->secondary_yaxis(t); }),
              "secondary: free host permits opposite twin; twiny owns top");
        auto inner = inset->secondary_xaxis(t);
        check(inner->attached(), "secondary: inset host");
        fig->remove_axes(free);
        check(!inner->attached() && !side->attached() && fresh->attached(), "secondary: removing subtree detaches its handles");
        host.reset();
        fig.reset();
        check(!fresh->attached() && !fresh->remove(), "secondary: handle outlives destroyed host");
    }
} // namespace lt
