#include "Ladder.h"

#include <cmath>

#include "Fitter.h"

namespace diracfit {

namespace {

// Criterion resolution for ladder continuation.
constexpr double kImprovement = 1e-6;

}  // namespace

void Ladder::continue_from_record(const std::string& path) {
    // The seed is this ladder's own record at this run's cap, so whatever seeded the first
    // stage no longer applies; a donor of another order seeds stage 0 only.
    options_.clear_seed();
    options_.init = path;
}

bool Ladder::note_stage(double previous, double now) {
    if (!(std::isfinite(previous) && std::isfinite(now) && previous > 0.0 && now > 0.0))
        return false;
    return now < previous - kImprovement;
}

}  // namespace diracfit
