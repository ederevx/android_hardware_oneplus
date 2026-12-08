#ifndef DIRACFIT_RESULT_H
#define DIRACFIT_RESULT_H

#include <limits>
#include <string>
#include <vector>

namespace diracfit {

// The bank as the generator emits it: a direct term and one real second-order row
// per section, in binary64, sharing no coordinate with the parameter vector.
struct Section {
    double e0 = 0.0;
    double e1 = 0.0;
    double a1 = 0.0;
    double a2 = 0.0;
};

struct Payload {
    double direct = 0.0;
    std::vector<Section> terms;
};

struct PayloadScore {
    double peak = 0.0;
    double signed_at_peak = 0.0;
    double at = 0.0;
    double rms = 0.0;
    double sigma = 0.0;   // the population standard deviation of the signed error
    double mean = 0.0;    // its mean, which rms and sigma differ by
    double pole_max = 0.0;
    double unity = 0.0;
    double reload_delta = 0.0;
    double weighted_peak = 0.0;
    double weighted_at = 0.0;
    double weighted_sigma = 0.0;
    double weighted_mean = 0.0;
    double criterion = 0.0;
};

struct Score {
    double peak = 0.0;
    double signed_at_peak = 0.0;
    double at = 0.0;
    double rms = 0.0;
    double sigma = 0.0;
    double weighted_peak = 0.0;
    double weighted_at = 0.0;
    double weighted_sigma = 0.0;
};

// One residual sweep yields the ranking score, the step acceptance loss and
// whether the measurement was finite.
struct ResidualScore {
    Score score;
    double loss = 0.0;
    bool finite = false;
};

// The phase half of the score: the target-energy-weighted chord distance between the
// candidate's unit phasor and the target's, with the readings a regression has to be visible
// in. Continuous across the wrap, and it takes no rotation at the anchor: both rows carry the
// recorded time origin's own phase.
struct PhaseScore {
    double loss = 0.0;      // sum of w*|u-v|^2 over the grid, in [0,4]
    double err_100 = 0.0;   // arg(u * conj(v)), radians, at 100 Hz
    double err_1k = 0.0;    // the same at 1 kHz
    double err_10k = 0.0;   // the same at 10 kHz
    // The signed group-delay error in samples, mean over each band.
    double gd_low = 0.0;    // [1, 100) Hz
    double gd_mid = 0.0;    // [100, 1000) Hz
    double gd_high = 0.0;   // [1000, 10000) Hz
    double gd_top = 0.0;    // [10000, 20040] Hz
};

struct Result {
    int start = 0;
    double seed_peak = 0.0;
    Score score;
    PayloadScore payload;
    PhaseScore phase;
    Payload bytes;
    std::vector<double> params;
    double pole_max = 0.0;
    // The provenance row: the exported score at the seed, the polish's own
    // accounting, and why it stopped.
    double initial_export = 0.0;
    // The seed this start actually used, in the route's own words.
    std::string seed;
    long long trials = 0;
    int last_model_improving_round = 0;
    const char* stop = "rounds-exhausted";
};

}  // namespace diracfit

#endif  // DIRACFIT_RESULT_H
