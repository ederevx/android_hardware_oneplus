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

// The runner: it owns one rate's output path, its record and its single publication
// path, reduces every candidate a route submits to one winner, and reports what the run
// produced. A plan has one start and one route, so the sweep bookkeeping the instrument
// carries has no place here.
#ifndef DIRACFIT_FIXED_RUNNER_H
#define DIRACFIT_FIXED_RUNNER_H

#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "Fitter.h"
#include "FitRoute.h"

namespace diracfit {

// The sink a route publishes through. It reduces every submitted candidate to one
// winner, publishes that winner, and latches a write failure across chain threads.
class RecordSink final : public CheckpointSink {
  public:
    explicit RecordSink(const Options& options);

    void submit(const Checkpoint& checkpoint) override;

    // Publishes the reduced winner. Only called once the route has joined.
    PublishResult finish();

    bool failed() const;
    bool published_winner() const;

    const IncumbentScore& incumbent() const { return incumbent_; }
    const std::optional<Result>& winner() const;
    const std::map<int, Result>& finishes() const;

  private:
    bool beats(const Result& candidate, const Result& held) const;

    mutable std::mutex mutex_;
    Options options_;
    Record record_;
    std::optional<Result> winner_;
    std::map<int, Result> finishes_;
    std::optional<Result> written_;  // the candidate this invocation last wrote
    IncumbentScore incumbent_;
    bool failed_ = false;
    bool published_winner_ = false;
};

struct RunReport {
    RouteResult result;
    std::optional<Result> best;  // the sink's reduction over every submitted candidate
    bool published = false;      // this invocation wrote the winner it reports
    bool ok = true;
    int stages_run = 1;          // ladder stages executed, including the first
    int published_stage = 0;     // the stage whose record this report carries
    bool export_failed = false;  // the export gate refused this attempt, so it may tighten
    double cap = 0.0;            // the pole cap this report's work ran at
    int cap_tightenings = 0;     // how many times the gate restarted this plan colder
    std::string record_path;     // the record this report carries, empty when none was written
    // The phase lane's incumbent, the bounds it was admitted under and its own record. It is
    // carried beside the magnitude winner, never in place of it, and a caller gates it again.
    std::optional<Result> phase;
    PayloadScore phase_limits{};
    std::string phase_record_path;
};

class FixedRunner {
  public:
    FixedRunner(const Options& options, const Grid& grid);

    // The plan's ladder: stage 0 is this request's own cold run, each further stage is
    // seeded from the record the previous stage accepted.
    RunReport run_ladder(FitRoute& route);

  private:
    // One attempt at the plan as given, or its whole ladder.
    RunReport run_once(FitRoute& route);
    RunReport run_ladder_once(FitRoute& route);

    // The plan repeated at 0.9 times the pole cap for as many attempts as the export
    // gate's retry budget allows, each attempt a cold run at its own cap.
    RunReport run_with_export_retry(FitRoute& route,
                                    RunReport (FixedRunner::*attempt)(FitRoute&));

    // A same-order seed must name its fixture and carry this order's coefficients.
    bool seed_allowed(FitRoute& route);

  public:
    // One phase polish at this rung's budget, from whichever of the rung's own candidate and the
    // lane's incumbent ranks first, since a later rung starts where the angle is already best. A
    // candidate is admissible only when both exported magnitude scores stay inside the pinned
    // bounds and it ranks ahead of the incumbent on the phase key; it is written to its own
    // record, never to the mirror, so a phase gain can never move the magnitude bar the ladder
    // ranks on.
    std::optional<Result> phase_attempt(const Result& seed, const Result& bound);

  private:
    // A candidate is eligible for the lane only inside both of the bounds the lane accepted.
    bool phase_feasible(const Result& r) const;

    Options options_;
    const Grid& grid_;
    // The model with the lowest chord loss that has cleared the pinned magnitude bounds; the
    // first attempt files the rung's own candidate as both the bar to beat and the bounds.
    std::optional<Result> phase_incumbent_;
    std::optional<PayloadScore> phase_limits_;
    std::string phase_record_path_;
};

}  // namespace diracfit

#endif  // DIRACFIT_FIXED_RUNNER_H
