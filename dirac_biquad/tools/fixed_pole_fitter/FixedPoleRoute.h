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

#ifndef DIRACFIT_FIXED_POLE_ROUTE_H
#define DIRACFIT_FIXED_POLE_ROUTE_H

#include "PolishRoute.h"

namespace diracfit {

// Bank's audio design: the section centre frequencies are spread logarithmically over the
// fitted band with a radius per section, and the shared polish moves the numerators and the
// poles from there.
class FixedPoleRoute final : public PolishRoute {
  public:
    std::string_view name() const noexcept override;
    RouteResult run(const FitRequest& request, FitResources& resources) override;
};

}  // namespace diracfit

#endif  // DIRACFIT_FIXED_POLE_ROUTE_H
