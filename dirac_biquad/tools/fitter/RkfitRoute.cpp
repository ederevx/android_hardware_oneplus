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
#include "RkfitRoute.h"

#include <cstdio>
#include <utility>

#include "Fitter.h"

namespace diracfit {

std::string_view RkfitRoute::name() const noexcept { return "rkfit"; }

RouteResult RkfitRoute::run(const FitRequest& request, FitResources& resources) {
    Options o = options_of(request);
    const bool resumed = !o.init_values.empty() || !o.init.empty();
    // A verified record of this order is start 0 itself, so a single-start continuation needs no
    // relocation at all.
    if (resumed && o.starts <= 1) return polish_from_baseline(request.grid, resources, std::move(o));
    seed_.configure(o.k, request.rate, o.cap, o.base_seed, o.start_offset, 6, request.criterion);
    if (!seed_.prepare(request.grid, o.starts, resources.row_pool)) {
        // A relocation this route cannot complete is never passed off as its fit, and it is not
        // replaced by another placement's bank: the run says which stage refused and stops.
        std::fprintf(stderr, "%s: no usable relocation (%s)\n", name().data(),
                     seed_.failure().c_str());
        return RouteResult{0, 0, "no-seed"};
    }
    return polish(request.grid, resources, std::move(o), seed_);
}

}  // namespace diracfit
