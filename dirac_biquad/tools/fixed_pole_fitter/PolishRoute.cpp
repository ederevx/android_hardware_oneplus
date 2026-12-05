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
