#include "PolishRoute.h"

#include <utility>

#include "Fitter.h"

namespace diracfit {

RouteResult PolishRoute::polish(const Grid& g, FitResources& resources, Options o,
                                const Seed& seed) {
    engine_.set_seed(seed);
    engine_.configure(std::move(o));
    return engine_.run(g, resources);
}

RouteResult PolishRoute::polish_from_baseline(const Grid& g, FitResources& resources, Options o) {
    // Built for this call; the engine releases it before returning, whichever way it ends.
    const RandomSeed seed = baseline_of(o);
    return polish(g, resources, std::move(o), seed);
}

RouteResult PolishRoute::polish_from_baseline(const Grid& g, FitResources& resources, Options o,
                                              RandomSeed::Mode mode) {
    const RandomSeed seed = baseline_of(o, mode);
    return polish(g, resources, std::move(o), seed);
}

}  // namespace diracfit
