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
