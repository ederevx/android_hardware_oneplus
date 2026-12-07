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

// One fitting algorithm, constructible and destructible, run by the entry point.
//
// The runner owns the grid, the worker pool and the record; a route owns its own
// algorithm state and releases it when the object is destroyed. Routes never
// retain a reference into the request or a checkpoint past the call that
// produced it.
#ifndef DIRACFIT_FIT_ROUTE_H
#define DIRACFIT_FIT_ROUTE_H

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "Criterion.h"
#include "Result.h"
#include "Seed.h"

namespace diracfit {

struct Grid;
class RowPool;

// How a route seeds its starts. A verified same-order record can supply start 0.
// The route supplies its baseline placement for the other starts.
struct SeedPolicy {
    std::string start_mode;
    std::string init_path;  // The earlier record supplied for start 0.
    std::vector<double> init_values;  // the verified coefficients; empty when cold
    double init_cap = 0.0;
    std::uint32_t base_seed = 1234u;
    int start_offset = 0;
    // How a verified record enters a start: as the model it reached, or as its pole set.
    Continuation continuation = Continuation::kModel;
    // A donor of another order, read and verified by the runner: `seed_policy` names the
    // reduction, and `seed_from_k`/`seed_from_cap` are the donor's own, never this run's.
    // Empty together with an empty vector when this run is not descending from one.
    std::string seed_policy;
    int seed_from_k = 0;
    double seed_from_cap = 0.0;
    std::vector<double> seed_from_values;
    // Build the bank one section at a time from k=2; a verified record or donor outranks it,
    // so a ladder's later stages continue from what the grow published.
    bool grow = false;
};

struct FitBudget {
    int starts = 1;
    int rounds = 0;
    int iterations_per_round = 0;
};

struct FitRequest {
    const Grid& grid;  // the product: the model every route is scored against
    int rate = 0;
    int k = 0;
    double cap = 0.0;
    std::string target;
    SeedPolicy seed;
    FitBudget budget;
    // Keep the seeded poles and move only the numerators.
    bool freeze_poles = false;
    // What the run optimises: empty weights with a peak-only blend is the criterion every
    // earlier record used, and a named weighting carries one factor per grid row.
    Criterion criterion;
    // A ranked run's record is a claim about a route, so a route that cannot place its own
    // seed must say so rather than publish another placement's model under its name.
    bool ranked = false;
};

enum class CheckpointKind { improving_round, finished_start };

struct Checkpoint {
    int start = 0;
    int round = 0;  // One-based; zero for a seed-only result.
    CheckpointKind kind = CheckpointKind::finished_start;
    const Result& result;  // Valid for the duration of submit().
};

class CheckpointSink {
  public:
    virtual ~CheckpointSink() = default;
    virtual void submit(const Checkpoint& checkpoint) = 0;
};

struct FitResources {
    int workers = 1;
    RowPool* row_pool = nullptr;  // Borrowed; null means serial row evaluation.
    CheckpointSink& output;
};

struct RouteResult {
    int completed_starts = 0;
    std::uint64_t trials = 0;
    std::string stop;
    // `stop` names why the run ended; where each start's seed came from is carried per
    // start on Result::seed, because starts of one run can differ.
};

class FitRoute {
  public:
    virtual ~FitRoute() = default;
    virtual std::string_view name() const noexcept = 0;
    // A seed mode is a route's own placement, so a route says here which ones it consumes
    // and the runner refuses every other one rather than hand it a seed it never placed.
    virtual bool supports_reduced_seed() const noexcept { return false; }
    virtual bool supports_grow() const noexcept { return false; }
    // Joins every thread it started before returning, and leaves nothing of the
    // request or the sink behind.
    virtual RouteResult run(const FitRequest& request, FitResources& resources) = 0;
};

}  // namespace diracfit

#endif  // DIRACFIT_FIT_ROUTE_H
