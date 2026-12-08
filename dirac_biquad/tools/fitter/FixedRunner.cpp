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

#include "FixedRunner.h"

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <system_error>
#include <utility>

#include "Inputs.h"
#include "Ladder.h"
#include "RowPool.h"

namespace diracfit {

namespace {

// The mirror a ladder publishes: copied through a temporary, so a reader never sees a
// half-written record, and a failed copy leaves the previous mirror in place.
bool mirror_record(const std::string& from, const std::string& to) {
    std::error_code ec;
    const std::string tmp = to + ".tmp";
    std::filesystem::copy_file(from, tmp, std::filesystem::copy_options::overwrite_existing, ec);
    if (ec) {
        std::fprintf(stderr, "ladder: cannot copy %s: %s\n", from.c_str(), ec.message().c_str());
        return false;
    }
    std::filesystem::rename(tmp, to, ec);
    if (ec) {
        std::filesystem::remove(tmp);
        std::fprintf(stderr, "ladder: cannot replace %s: %s\n", to.c_str(),
                     ec.message().c_str());
        return false;
    }
    return true;
}

}  // namespace

RecordSink::RecordSink(const Options& options) : options_(options) {
    incumbent_ = record_score(options_.out, options_);
    record_.best_peak = incumbent_.state == Incumbent::comparable
                            ? incumbent_.value
                            : incumbent_.state == Incumbent::missing
                                  ? std::numeric_limits<double>::infinity()
                                  : -std::numeric_limits<double>::infinity();
}

bool RecordSink::beats(const Result& candidate, const Result& held) const {
    const double mine = options_.criterion.of(candidate.payload);
    const double theirs = options_.criterion.of(held.payload);
    if (mine != theirs) return mine < theirs;
    if (candidate.start != held.start) return candidate.start < held.start;
    return candidate.last_model_improving_round < held.last_model_improving_round;
}

void RecordSink::submit(const Checkpoint& checkpoint) {
    std::lock_guard<std::mutex> held(mutex_);
    if (checkpoint.kind == CheckpointKind::finished_start)
        finishes_[checkpoint.start] = checkpoint.result;
    // Keep finished starts in the report even when their criterion cannot enter the reduction.
    if (!std::isfinite(options_.criterion.of(checkpoint.result.payload))) return;
    if (!winner_ || beats(checkpoint.result, *winner_)) winner_ = checkpoint.result;
    const PublishResult outcome = publish(options_, record_, checkpoint.result);
    if (outcome == PublishResult::failed) failed_ = true;
    if (outcome == PublishResult::written) written_ = checkpoint.result;
}

PublishResult RecordSink::finish() {
    std::lock_guard<std::mutex> held(mutex_);
    if (!winner_) return PublishResult::kept;
    const PublishResult outcome = publish(options_, record_, *winner_);
    if (outcome == PublishResult::failed) failed_ = true;
    if (outcome == PublishResult::written) written_ = *winner_;
    // A kept result is still ours when this invocation wrote that same candidate.
    published_winner_ = written_ && written_->start == winner_->start &&
                        options_.criterion.of(written_->payload) ==
                            options_.criterion.of(winner_->payload) &&
                        written_->last_model_improving_round == winner_->last_model_improving_round;
    return outcome;
}

bool RecordSink::published_winner() const {
    std::lock_guard<std::mutex> held(mutex_);
    return published_winner_;
}

bool RecordSink::failed() const {
    std::lock_guard<std::mutex> held(mutex_);
    return failed_;
}

const std::optional<Result>& RecordSink::winner() const { return winner_; }

const std::map<int, Result>& RecordSink::finishes() const { return finishes_; }

FixedRunner::FixedRunner(const Options& options, const Grid& grid)
    : options_(options), grid_(grid) {}

// An unranked seed names its producer and matches this run's fixture. The bytes read here
// are the seed, so no later read can see a different file.
bool FixedRunner::seed_allowed(FitRoute& route) {
    if (options_.init.empty()) return true;
    Json record;
    std::ifstream in(options_.init, std::ios::binary);
    if (!in) {
        std::fprintf(stderr, "seed: cannot open %s\n", options_.init.c_str());
        return false;
    }
    const std::string seed_bytes((std::istreambuf_iterator<char>(in)),
                                 std::istreambuf_iterator<char>());
    options_.init_digest = bytes_digest(seed_bytes);
    try {
        record = Json::parse(seed_bytes);
    } catch (const std::exception&) {
        std::fprintf(stderr, "seed: %s is not readable JSON\n", options_.init.c_str());
        return false;
    }
    std::vector<double> values;
    try {
        if (!record.contains("route") || !record["route"].is_string() ||
            record["route"].get_ref<const std::string&>().empty()) {
            std::fprintf(stderr, "seed: %s names no producing route; refusing it\n",
                         options_.init.c_str());
            return false;
        }
        if (record["rate"].get<int>() != options_.rate ||
            record["k"].get<int>() != options_.k ||
            record["target"].get<std::string>() != options_.target) {
            std::fprintf(stderr, "seed: %s was fitted as %d Hz/k%d/%s, this run is %d Hz/k%d/%s\n",
                         options_.init.c_str(), record["rate"].get<int>(), record["k"].get<int>(),
                         record["target"].get<std::string>().c_str(), options_.rate, options_.k,
                         options_.target.c_str());
            return false;
        }
        if (!record["inputs"].is_string() || record["inputs"].get<std::string>() != options_.inputs_digest) {
            std::fprintf(stderr, "seed: %s was fitted to %s, not to %s\n", options_.init.c_str(),
                         record["inputs"].is_string() ? record["inputs"].get<std::string>().c_str()
                                                      : "no recorded fixture",
                         options_.inputs_digest.c_str());
            return false;
        }
        options_.init_cap = record["cap"].get<double>();
        if (!(options_.init_cap > 0.0 && options_.init_cap < 1.0)) {
            std::fprintf(stderr, "seed: %s records a cap of %.17g, which is not a pole radius\n",
                         options_.init.c_str(), options_.init_cap);
            return false;
        }
        if (options_.init_cap != options_.cap) {
            std::fprintf(stderr,
                         "seed: %s was produced at cap %.17g, this plan fits at %.17g\n",
                         options_.init.c_str(), options_.init_cap, options_.cap);
            return false;
        }
        const Json& fixture = record.contains("params") ? record : record["best"];
        const Json& params = fixture.contains("params") ? fixture["params"] : fixture;
        values.assign(params.size(), 0.0);
        for (size_t i = 0; i < params.size(); ++i) values[i] = params[i].get<double>();
    } catch (const std::exception&) {
        std::fprintf(stderr, "seed: %s does not record its fixture and coefficients\n",
                     options_.init.c_str());
        return false;
    }
    if (values.size() != size_t(4 * options_.k + 1)) {
        std::fprintf(stderr, "seed: %s carries %zu coefficients, this run needs %d\n",
                     options_.init.c_str(), values.size(), 4 * options_.k + 1);
        return false;
    }
    options_.init_values = std::move(values);
    options_.init_source_route = record["route"].get<std::string>();
    return true;
}

RunReport FixedRunner::run_once(FitRoute& route) {
    RunReport report;
    report.cap = options_.cap;
    if (!seed_allowed(route)) {
        report.ok = false;
        return report;
    }
    // A seed's own digest comes from the bytes its validation read; only a seed that was
    // not validated here is digested from disk.
    if (options_.init_digest.empty() && !options_.init.empty())
        options_.init_digest = content_digest(options_.init);

    // The weighting is one factor per grid row, built here where the grid is owned, so every
    // candidate the sink ranks and every route scores the same rows the same way. It is
    // attached before the sink copies the options: a sink holding an unweighted criterion ranks
    // on the raw peak while the record states the weighted score.
    options_.criterion = options_.criterion.with_weights(grid_.f);

    const int workers = host_workers();
    RecordSink sink(options_);
    std::unique_ptr<RowPool> pool;
    if (uses_row_pool(options_, workers)) pool = std::make_unique<RowPool>(workers, size_t(4 * options_.k + 1));

    FitRequest request{grid_, options_.rate, options_.k, options_.cap, options_.target,
                       SeedPolicy{options_.start_mode, options_.init, options_.init_values,
                                  options_.init_cap, options_.base_seed,
                                  options_.start_offset, options_.continuation,
                                  options_.seed_policy, options_.seed_from_k,
                                  options_.seed_from_cap, options_.seed_from_values,
                                  options_.grow},
                       FitBudget{options_.starts, options_.rounds, options_.iters},
                       options_.freeze_poles, options_.criterion, options_.ranked};
    FitResources resources{workers, pool.get(), sink};
    RouteResult result;
    try {
        result = route.run(request, resources);
    } catch (const ExportGateFailure& e) {
        std::fprintf(stderr, "export gate: stage %d cap %.17g: %s\n", options_.stage,
                     options_.cap, e.what());
        report.ok = false;
        // A record that could not be written is this attempt's own failure to report, not
        // something another cap would repair.
        report.export_failed = !sink.failed();
        if (sink.failed()) std::fprintf(stderr, "record: publication failed\n");
        return report;
    } catch (const std::exception& e) {
        // A failed chain is reported here, after the engine joined it, and never from a
        // worker thread.
        std::fprintf(stderr, "fit failed: %s\n", e.what());
        return RunReport{RouteResult{}, std::nullopt, false, false};
    }

    for (const auto& [start, r] : sink.finishes()) {
        char initial[32];
        if (std::isfinite(r.initial_export))
            std::snprintf(initial, sizeof(initial), "%.6f", r.initial_export);
        else
            std::snprintf(initial, sizeof(initial), "unavailable");
        std::printf("  start=%d seed=%s initial_export_db=%s final_export_db=%.6f"
                    " final_criterion_db=%.17g reload_delta_db=%.3e"
                    " last_model_improving_round=%d completed_trials=%lld stop=%s\n",
                    start, r.seed.empty() ? options_.start_mode.c_str() : r.seed.c_str(),
                    initial, r.payload.peak, options_.criterion.of(r.payload),
                    r.payload.reload_delta, r.last_model_improving_round, r.trials, r.stop);
        if (start == 0 && r.seed == "init-model" && !options_.init_source_route.empty())
            std::printf("  start=0 init_source_route=%s init_digest=%s\n",
                        options_.init_source_route.c_str(), options_.init_digest.c_str());
    }
    const PublishResult outcome = sink.finish();
    if (outcome == PublishResult::kept && sink.winner()) {
        if (sink.incumbent().state == Incumbent::comparable)
            std::printf("  record kept at %.6f against this run's %.6f\n",
                        sink.incumbent().value,
                        options_.criterion.of(sink.winner()->payload));
        else if (sink.incumbent().state != Incumbent::missing)
            std::printf("  record kept: the output is occupied (%s); this run reached %.6f\n",
                        sink.incumbent().reason.c_str(),
                        options_.criterion.of(sink.winner()->payload));
    }
    report.best = sink.winner();
    report.result = result;
    if (sink.failed()) report.ok = false;
    report.published = sink.published_winner();
    if (!report.ok) std::fprintf(stderr, "record: publication failed\n");
    // Only a record this invocation wrote is this report's own.
    if (report.ok && report.published) report.record_path = options_.out;
    return report;
}

// A candidate is eligible for the lane only inside both bounds the lane accepted: the peak the
// export would carry and the sigma the criterion measures it by.
bool FixedRunner::phase_feasible(const Result& r) const {
    if (!phase_limits_) return false;
    return std::isfinite(r.phase.loss) && r.payload.peak <= phase_limits_->peak &&
           r.payload.weighted_sigma <= phase_limits_->weighted_sigma;
}

std::optional<Result> FixedRunner::phase_attempt(const Result& seed, const Result& bound) {
    // A magnitude plan runs no phase lane at all, so its bounds and incumbent stay empty and the
    // report it produces carries no phase selection.
    if (!options_.phase_enabled) return std::nullopt;
    if (!phase_limits_) {
        // The rung's own candidate fixes the two magnitude bounds for the whole ladder: a bound
        // that moved with the rung would let a worse model pay for a better angle. A stated
        // budget replaces the bound it belongs to, tighter or looser, because it is the owner's
        // own number; a zero leaves that bound at the candidate's score.
        const auto stated = [](double value, const char* what) {
            if (!std::isfinite(value) || value < 0.0)
                throw std::runtime_error(std::string("the plan states a negative or non-finite ") +
                                         what);
            return value;
        };
        phase_limits_ = bound.payload;
        const double peak_db = stated(options_.phase_peak_db, "phase peak budget");
        const double sigma_db = stated(options_.phase_sigma_db, "phase sigma budget");
        if (peak_db > 0.0) phase_limits_->peak = peak_db;
        if (sigma_db > 0.0) phase_limits_->weighted_sigma = sigma_db;
        // A candidate the budget already refuses cannot be the bar every later rung is measured
        // against: it is left out, and a rung that does fit becomes the incumbent instead.
        if (!phase_feasible(seed)) return std::nullopt;
        phase_incumbent_ = seed;
        return std::nullopt;
    }
    // A rung's own candidate is eligible only under the same budget, and the search starts from
    // whichever of the two the key ranks first. A re-polish can only report an improvement,
    // since the incumbent's own standing is the bar its search starts from.
    const bool seed_eligible = phase_feasible(seed);
    const bool seed_leads = seed_eligible && (!phase_incumbent_ ||
                             phase_key(seed.phase, seed.payload) <
                                 phase_key(phase_incumbent_->phase, phase_incumbent_->payload));
    if (!seed_leads && !phase_incumbent_) return std::nullopt;
    const Result& start = seed_leads ? seed : *phase_incumbent_;
    Options o = options_;
    o.route = "phase";
    o.out = options_.out + ".phase.json";
    Eigen::VectorXd p;
    try {
        p = start.params.empty() ? params_from_payload(start.bytes, o.k, o.cap)
                                 : Eigen::Map<const Eigen::VectorXd>(start.params.data(),
                                                                    long(start.params.size()));
    } catch (const std::exception& e) {
        std::fprintf(stderr, "phase: %s\n", e.what());
        return std::nullopt;
    }
    const int workers = host_workers();
    Workspace w(o.k, size_t(kGridSize));
    std::unique_ptr<RowPool> pool;
    if (workers > 1) pool = std::make_unique<RowPool>(workers, size_t(4 * o.k + 1));
    Result accepted = start;
    const PolishStats stats =
        phase_polish(p, o.k, o.cap, o, grid_, w, *phase_limits_, accepted, pool.get(), "phase");
    const double base_loss = start.phase.loss;
    const bool admitted = !phase_incumbent_ ||
                          phase_key(accepted.phase, accepted.payload) <
                              phase_key(phase_incumbent_->phase, phase_incumbent_->payload);
    std::printf("  phase: loss %.9f against %.9f  peak %.6f (limit %.6f) sigma %.6f (limit %.6f)"
                " stop=%s -> %s\n",
                accepted.phase.loss, base_loss, accepted.payload.peak, phase_limits_->peak,
                accepted.payload.weighted_sigma, phase_limits_->weighted_sigma, stats.stop,
                admitted ? "admitted" : "refused");
    if (!admitted) return std::nullopt;
    accepted.seed = "phase";
    accepted.trials = stats.trials;
    accepted.stop = stats.stop;
    // The record's own model-side score and reload diagnostic belong to the accepted point, not to
    // the seed the search started from: the sweep moves the parameters, so both are re-measured
    // here, against the payload those parameters actually export.
    try {
        accepted.score =
            residual(p, o.k, o.cap, grid_, w, false, nullptr, pool.get(), &o.criterion.weights())
                .score;
        accepted.payload =
            score_payload(accepted.bytes, grid_, &w.r, &o.criterion.weights());
    } catch (const std::exception& e) {
        std::fprintf(stderr, "phase: %s\n", e.what());
        return std::nullopt;
    }
    if (!write_result(o, accepted)) {
        std::fprintf(stderr, "phase: cannot write %s\n", o.out.c_str());
        return std::nullopt;
    }
    phase_record_path_ = o.out;
    phase_incumbent_ = accepted;
    return accepted;
}

// Stage 0 is the request's own run; each further stage is seeded from the record this
// ladder last accepted, so a descent is one command instead of a shell loop.
RunReport FixedRunner::run_ladder_once(FitRoute& route) {
    const int stages = options_.ladder_stages;
    Ladder ladder(options_);
    const std::string mirror = options_.out;
    // Stage 0 owns a file of its own as well, so the mirror can hold the best stage
    // without ever standing in for the record a later stage reads.
    options_.out = mirror + ".stage0.json";
    options_.stage = 0;
    RunReport best = run_once(route);
    if (!best.ok || !best.best) return best;
    // The ladder continues from stage 0's own file, so that file must be this run's.
    if (!best.published) {
        std::fprintf(stderr,
                     "ladder: %s already holds a record this run did not beat; not continuing\n",
                     options_.out.c_str());
        return best;
    }
    // A ladder continues only from a record this ladder beats: the mirror may already hold
    // a better vector, and replacing it would pass this run's work off as that record's.
    const IncumbentScore held = record_score(mirror, options_);
    const bool free_slot = held.state == Incumbent::missing;
    const double bar = held.state == Incumbent::comparable
                           ? held.value
                           : (free_slot ? std::numeric_limits<double>::infinity()
                                        : -std::numeric_limits<double>::infinity());
    const double mine = options_.criterion.of(best.best->payload);
    if (!(mine < bar)) {
        if (held.state == Incumbent::comparable)
            std::fprintf(stderr,
                         "ladder: %s already holds %.6f; this run reached %.6f and does not "
                         "replace it\n",
                         mirror.c_str(), held.value, mine);
        else
            std::fprintf(stderr, "ladder: %s is occupied (%s); this run reached %.6f and keeps "
                                 "it\n",
                         mirror.c_str(), held.reason.c_str(), mine);
        return best;
    }
    if (!mirror_record(options_.out, mirror)) {
        best.ok = false;
        return best;
    }
    // The counters live outside the report: a publishing stage replaces it, and the work
    // spent across stages is not any single stage's.
    int total_starts = best.result.completed_starts;
    std::uint64_t total_trials = best.result.trials;
    int published_stage = 0;
    int stages_run = 1;
    // The record a stage is seeded from: only a stage that was mirrored becomes this.
    std::string accepted_record = options_.out;
    // The rung's own candidate opens the phase lane; every later rung starts its polish from
    // whichever model the ladder currently publishes.
    phase_attempt(*best.best, *best.best);
    // Auto-max 2 keeps each rung at the budget it last escalated to: a stalled rung escalates
    // iters, a stalled iters escalation moves on to rounds, and a stalled rounds escalation
    // ends the ladder. Rounds is the outer axis and is always written first.
    int* escalating = nullptr;  // the axis auto-max 2 doubles on a stall; none at base
    int* pending = nullptr;     // the axis the next rung doubles
    bool escalated = false;     // this rung ran at a budget the rung before it did not
    for (int stage = 1; stage <= stages; ++stage) {
        const double previous = options_.criterion.of(best.best->payload);
        // A perfect or unusable incumbent has nothing to continue from.
        if (!(std::isfinite(previous) && previous > 0.0)) break;
        // Each stage owns a file it writes once and is seeded from the record this ladder
        // last accepted - never from a stage the incumbent beat.
        options_.out = mirror + ".stage" + std::to_string(stage) + ".json";
        options_.stage = stage;
        ladder.continue_from_record(accepted_record);
        int* const axis = options_.auto_max == 1 ? &options_.iters : pending;
        escalated = axis != nullptr;
        if (axis) {
            if (*axis <= 0 || *axis > std::numeric_limits<int>::max() / 2) {
                std::fprintf(stderr, "ladder: cannot double the %s budget at stage %d\n",
                             axis == &options_.rounds ? "round" : "iteration", stage);
                best.ok = false;
                break;
            }
            *axis *= 2;
            pending = nullptr;
            std::printf("auto-max stage %d: rounds %d  iters %d\n", stage, options_.rounds, options_.iters);
        }
        RunReport next = run_once(route);
        // The stage was attempted as soon as it returned, whether or not it produced a
        // candidate: a refused terminal stage is still a stage this ladder ran.
        stages_run = stage + 1;
        if (!next.ok) {
            // A failed run is not a missing candidate: the ladder must say so and stop.
            std::fprintf(stderr, "ladder: stage %d failed\n", stage);
            best.export_failed = next.export_failed;
            best.ok = false;
            break;
        }
        total_starts += next.result.completed_starts;
        total_trials += next.result.trials;
        if (!next.best) {
            // An earlier stage's record still stands: reporting it as lost would be wrong.
            std::fprintf(stderr, "ladder: stage %d produced no candidate; keeping stage %d's record\n",
                         stage, published_stage);
            break;
        }
        const double now = options_.criterion.of(next.best->payload);
        const bool promoted = next.published && now < previous;
        if (promoted) {
            // Update the in-memory incumbent only after the mirror copy succeeds.
            if (!mirror_record(options_.out, mirror)) {
                best.ok = false;
                break;
            }
            std::printf("ladder stage %d: %.6f dB at %.0f Hz  rms %.6f\n", stage, now,
                        next.best->payload.at, next.best->payload.rms);
            accepted_record = options_.out;
            best = std::move(next);
            published_stage = stage;
        } else {
            std::printf("ladder stage %d: %.6f dB did not replace stage %d's %.6f dB; record kept\n",
                        stage, now, published_stage, previous);
        }
        // The phase polish runs on every rung the plan actually attempts, before the stopping
        // decision, so a rung that only improves the angle is still a rung that ran.
        phase_attempt(*best.best, *best.best);
        // An unpublished apparent gain is treated as a tie for the stopping test.
        const double measured = !promoted && now < previous ? previous : now;
        if (!ladder.note_stage(previous, measured)) {
            // A stall ends the ladder unless auto-max 2 still has an axis to escalate.
            if (options_.auto_max != 2 || (escalated && escalating == &options_.rounds)) break;
            if (!escalating || escalated)
                escalating = escalating ? &options_.rounds : &options_.iters;
            pending = escalating;
        }
    }
    best.result.completed_starts = total_starts;
    best.result.trials = total_trials;
    best.stages_run = stages_run;
    best.published_stage = published_stage;
    best.record_path = mirror;
    return best;
}

RunReport FixedRunner::run_ladder(FitRoute& route) {
    return run_with_export_retry(route, &FixedRunner::run_ladder_once);
}

// A failed export is a model this plan cannot ship at its cap, so the plan is repeated
// colder: one attempt per retry the budget allows, each a cold run at 0.9 times the last
// cap, until an attempt exports or the retries or the cap's own floor run out.
RunReport FixedRunner::run_with_export_retry(FitRoute& route,
                                             RunReport (FixedRunner::*attempt)(FitRoute&)) {
    constexpr double kCapScale = 0.9;
    // Bank::place() divides by cap squared, so the smallest normal radius squared is the
    // last cap that can still describe a pole.
    const double floor = std::sqrt(std::numeric_limits<double>::min());
    Options plan = options_;
    for (int tightened = 0;; ++tightened) {
        FixedRunner runner(plan, grid_);
        RunReport report = (runner.*attempt)(route);
        // The lane's state lives on the runner that ran, not on the report the ladder happens to
        // return, because a later stage promotion replaces that report wholesale.
        report.phase = runner.phase_incumbent_;
        report.phase_limits = runner.phase_limits_.value_or(PayloadScore{});
        report.phase_record_path = runner.phase_record_path_;
        report.cap = plan.cap;
        report.cap_tightenings = tightened;
        if (!report.export_failed) return report;

        const double next = kCapScale * plan.cap;
        const bool at_limit = tightened >= plan.export_cap_retries;
        if (at_limit || !(next >= floor && next < plan.cap && next < 1.0)) {
            std::fprintf(stderr,
                         "export gate: stopping at cap %.17g after %d tightenings (%s)\n",
                         plan.cap, tightened, at_limit ? "retry limit" : "cap floor");
            return report;
        }

        const double previous = plan.cap;
        plan.cap = next;
        plan.stage = 0;
        // The tighter cap is a new fixture: no seed or lineage reaches across it.
        plan.clear_seed();
        char suffix[64];
        std::snprintf(suffix, sizeof(suffix), ".cap%.17g.json", next);
        plan.out = options_.out + suffix;
        std::fprintf(stderr,
                     "export gate: tightening %d/%d cap %.17g -> %.17g; cold run %s\n",
                     tightened + 1, plan.export_cap_retries, previous, next, plan.out.c_str());
    }
}

}  // namespace diracfit
