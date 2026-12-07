/*
 * Copyright (C) 2026 The LineageOS Project
 * Copyright (C) 2026 Edrick Sinsuan <evcsinsuan@gmail.com>
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

// A route whose fit ends in the shared polish.
#ifndef DIRACFIT_POLISH_ROUTE_H
#define DIRACFIT_POLISH_ROUTE_H

#include "Engine.h"
#include "FitRoute.h"
#include "Seed.h"

namespace diracfit {

// A route that places its own seed and hands it to the polish. The engine that does the
// polishing belongs here, so no route repeats the hand-off; each route still decides what
// its seed is and what its options say, and nothing else is shared.
class PolishRoute : public FitRoute {
  protected:
    // Polishes from `seed`, which the engine borrows for this call only. The seed is built
    // by the caller in its own statement: an argument is evaluated in an unspecified order,
    // so building it beside a moved `o` could read the moved-from object.
    RouteResult polish(const Grid& g, FitResources& resources, Options o, const Seed& seed);

    // Polishes from the baseline placement in the mode the request's `--start-mode` names.
    RouteResult polish_from_baseline(const Grid& g, FitResources& resources, Options o);

    // The same, in a mode the route fixes rather than the request.
    RouteResult polish_from_baseline(const Grid& g, FitResources& resources, Options o,
                                     RandomSeed::Mode mode);

  private:
    // This route's own polish: configured per run, shared with no other route.
    Engine engine_;
};

}  // namespace diracfit

#endif  // DIRACFIT_POLISH_ROUTE_H
