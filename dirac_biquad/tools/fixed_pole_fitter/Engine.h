#ifndef DIRACFIT_ENGINE_H
#define DIRACFIT_ENGINE_H

#include <utility>

#include "FitRoute.h"
#include "Fitter.h"
#include "Seed.h"

namespace diracfit {

struct Grid;

// The polish that every route runs once its own seed is placed. A route owns one Engine
// and configures it with its own options, including its own seed policy; the engine owns
// the options and every workspace it uses, so no route reads another route's state and
// nothing but the request and the sink is shared through the entry point.
class Engine {
  public:
    void configure(Options options) { o_ = std::move(options); }

    // The route's own seed. It must outlive the run; the engine never owns it.
    void set_seed(const Seed& seed) noexcept { seed_ = &seed; }

    // Runs every start, reports each result to the sink, and joins every thread it
    // starts before returning.
    RouteResult run(const Grid& g, FitResources& resources);

  private:
    Options o_;
    const Seed* seed_ = nullptr;
};

}  // namespace diracfit

#endif  // DIRACFIT_ENGINE_H
