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

#include "Engine.h"

#include <algorithm>
#include <atomic>
#include <exception>
#include <thread>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "Workspace.h"

namespace diracfit {
RouteResult Engine::run(const Grid& g, FitResources& resources) {
    const Options& o = o_;
    // Every route places its own seeds; an engine without one is a wiring error.
    if (!seed_) throw std::logic_error("the engine was given no seed");
    // The seed is borrowed for this call only, whichever way the call ends.
    struct Release {
        const Seed*& held;
        ~Release() { held = nullptr; }
    } release{seed_};
    const int workers = resources.workers;
    RouteResult out;
    std::vector<Result> results(size_t(o.starts));

    // A finished candidate: scored, finalised, and handed to the sink, which owns
    // both the reduction and publication. Round candidates use their own workspace so
    // the running chain keeps the residual it holds.
    auto emit = [&](int start, int round, CheckpointKind kind, const Eigen::VectorXd& p,
                    Workspace& w, std::string_view seed, RowPool* pool) {
        Result part;
        part.start = start;
        // The placement this checkpoint descends from: a round candidate is published as
        // the winner often enough that leaving it unnamed would lose the seed's identity.
        part.seed.assign(seed);
        // One export owns the sweep, the score and the payload, so a checkpoint's figures
        // all describe the parameters submitted with it.
        finalize(p, o.k, o.cap, g, w, o.criterion, part, pool);
        part.last_model_improving_round = round;
        resources.output.submit(Checkpoint{start, round, kind, part});
    };

    auto run_chain = [&](int start, Workspace& w, Workspace& round_w, RowPool* pool) {
        Options local = o;
        local.on_round = [&](int round, const Eigen::VectorXd& p, std::string_view seed) {
            emit(start, round, CheckpointKind::improving_round, p, round_w, seed, pool);
        };
        const Result& r = results[size_t(start)] = run_start(local, g, start, w, pool, seed_);
        resources.output.submit(
            Checkpoint{start, r.last_model_improving_round, CheckpointKind::finished_start, r});
    };

    if (resources.row_pool != nullptr) {
        Workspace w(o.k, size_t(kGridSize));
        Workspace round_w(o.k, size_t(kGridSize));
        for (int s = 0; s < o.starts; ++s) run_chain(s, w, round_w, resources.row_pool);
    } else {
        std::vector<std::thread> chains;
        const int threads = std::min(workers, o.starts);
        std::vector<std::exception_ptr> failed(static_cast<size_t>(threads));
        // Starts are claimed, not dealt: a thread takes the next unclaimed start as soon as its
        // chain ends, so a short chain cannot leave a worker idle behind a long one. The counter
        // only hands out ids, so relaxed ordering is enough; every start owns its own result slot.
        std::atomic<size_t> next_start{0};
        chains.reserve(size_t(threads));
        try {
            for (int t = 0; t < threads; ++t)
                chains.emplace_back([&, t] {
                    // A failure inside a chain is carried out to the caller instead of
                    // ending the process from a worker thread.
                    try {
                    Workspace w(o.k, size_t(kGridSize));
                    Workspace round_w(o.k, size_t(kGridSize));
                    for (size_t s = next_start.fetch_add(1, std::memory_order_relaxed);
                         s < size_t(o.starts);
                         s = next_start.fetch_add(1, std::memory_order_relaxed))
                        run_chain(int(s), w, round_w, nullptr);
                    } catch (...) {
                        failed[size_t(t)] = std::current_exception();
                    }
                });
        } catch (...) {
            for (std::thread& th : chains)
                if (th.joinable()) th.join();
            throw;
        }
        for (std::thread& th : chains) th.join();
        // An export gate failure is the one a caller may answer by tightening, so it is
        // carried out as its own type; any other failure keeps priority.
        std::exception_ptr export_failure;
        for (const std::exception_ptr& e : failed) {
            if (!e) continue;
            try {
                std::rethrow_exception(e);
            } catch (const ExportGateFailure&) {
                if (!export_failure) export_failure = e;
            }
        }
        if (export_failure) std::rethrow_exception(export_failure);
    }

    out.completed_starts = o.starts;
    for (const Result& r : results) out.trials += std::uint64_t(std::max<long long>(r.trials, 0));
    return out;
}

}  // namespace diracfit
