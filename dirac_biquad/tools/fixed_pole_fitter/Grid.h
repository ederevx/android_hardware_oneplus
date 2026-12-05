#ifndef DIRACFIT_GRID_H
#define DIRACFIT_GRID_H

#include <complex>
#include <cstddef>
#include <vector>

namespace diracfit {

constexpr double kAnchor = 1000.0;
constexpr int kGridSize = 20040;

using Complex = std::complex<double>;

struct Grid {
    std::vector<double> f;      // Hz
    std::vector<Complex> q;     // z^-1
    std::vector<Complex> q2;    // z^-2, the same on every sweep
    std::vector<Complex> h;     // the target response
    std::vector<double> rhs;    // the target, packed for the fixed-pole solve
    std::vector<double> ref;    // its anchored dB level
    size_t anchor = 0;
};

}  // namespace diracfit

#endif  // DIRACFIT_GRID_H
