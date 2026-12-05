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

#include "FixedPoleRoute.h"

#include <cstdio>
#include <utility>

#include "FixedPoleSeed.h"
#include "Fitter.h"
#include "Grid.h"

namespace diracfit {

std::string_view FixedPoleRoute::name() const noexcept { return "fixed-pole"; }

RouteResult FixedPoleRoute::run(const FitRequest& request, FitResources& resources) {
    Options o = options_of(request);
    FixedPoleSeed seed;
    seed.configure(o.k, request.rate, o.cap, request.grid.f.front(), request.grid.f.back(),
                   o.base_seed, o.start_offset);
    Placement probe;
    if (!seed.place(0, probe)) {
        std::fprintf(stderr, "fixed-pole: the band placed no section\n");
        return RouteResult{0, 0, "no-seed"};
    }
    return polish(request.grid, resources, std::move(o), seed);
}

}  // namespace diracfit
