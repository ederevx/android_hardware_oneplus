// The spread of a signed error curve: its mean, its variance about that mean, and the
// standard deviation that follows from them. One unit accumulates weighted samples and
// reports the three moments, so a row curve and a log-frequency curve are measured by the
// same arithmetic and a comparison between them means something.
#ifndef DIRACFIT_SPREAD_H
#define DIRACFIT_SPREAD_H

#include <algorithm>
#include <cmath>

namespace diracfit {

class Spread {
public:
    void add(double value, double weight) {
        weight_ += weight;
        sum_ += weight * value;
        square_ += weight * value * value;
    }

    // The curve's own bias: the anchored score is zero at 1 kHz, not at its mean, so a
    // curve that sits above or below the target has a mean that its rms hides.
    double mean() const { return weight_ > 0.0 ? sum_ / weight_ : 0.0; }

    // The mean square of the signed error, whose square root is the peak criterion's rms.
    // It includes the bias, so variance and mean square differ by the square of the mean.
    double mean_square() const { return weight_ > 0.0 ? square_ / weight_ : 0.0; }

    double variance() const {
        const double m = mean();
        return weight_ > 0.0 ? std::max(0.0, square_ / weight_ - m * m) : 0.0;
    }

    double standard_deviation() const { return std::sqrt(variance()); }

private:
    double weight_ = 0.0;
    double sum_ = 0.0;
    double square_ = 0.0;
};

}  // namespace diracfit

#endif
