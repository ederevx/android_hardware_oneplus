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

#ifndef DIRACFIT_SEED_H
#define DIRACFIT_SEED_H

#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

#include <Eigen/Core>

#include "Bank.h"
#include "Result.h"

namespace diracfit {

// How a record enters a run: as the model it reached, numerators included (`kModel`), so a
// continuation resumes where that fit stopped; or as its pole set with the numerators
// re-solved from its poles (`kPoles`), which cannot reproduce the record it came from and
// therefore restarts from a different basin.
enum class Continuation { kModel, kPoles };

// One start's placement: the sections themselves, the work spent finding them, and any
// diagnostic the seed wants carried into the result.
struct Placement {
    std::vector<Section> sections;
    long long trials = 0;
    // How this start was placed, when it differs from the seed's own name: a seed that
    // relocates one start and falls back to the baseline placement for the others records
    // each start for what it was.
    std::string label;
};

// The seed a route places. A route owns one privately and hands it to its own engine;
// no route ever accepts another route's seed, so a comparison measures searches and not
// a shared starting point.
class Seed {
  public:
    virtual ~Seed() = default;

    // This start's placement. Const because every start is placed concurrently.
    virtual bool place(int start, Placement& out) const = 0;

    // Where the placement came from, for the record.
    virtual std::string label() const = 0;
};

// The route-agnostic baseline placement: each start draws its own band, radius and pole
// spacing from its own stream, or takes the fixed geometric ladder.
class RandomSeed final : public Seed {
  public:
    enum class Mode { kRandom, kGeometric, kDc };

    void configure(int k, int rate, double cap, std::uint32_t base_seed, int start_offset,
                   Mode mode);

    bool place(int start, Placement& out) const override;
    std::string label() const override;

    // The placement itself, for callers that grow or carry a bank and need poles.
    std::vector<Pole> poles_for(int start) const;

  private:
    std::vector<Pole> geometric() const;
    std::vector<Pole> dc_anchored() const;

    int k_ = 16;
    int rate_ = 44100;
    double cap_ = 0.9976;
    std::uint32_t base_seed_ = 1234u;
    int start_offset_ = 0;
    Mode mode_ = Mode::kRandom;
};

// A verified record, read under the cap it was fitted at. A start enters from it either as
// its pole set, with the numerators re-solved from those poles, or as the whole model it
// was fitted to, which resumes where that fit stopped.
class RecordSeed final : public Seed {
  public:
    RecordSeed(const Eigen::VectorXd& params, int k, double cap);

    bool place(int start, Placement& out) const override;
    std::string label() const override;

    // The record's own parameters, when this run fits them exactly: same order, same cap.
    bool model(int k, double cap, Eigen::VectorXd& out) const;

  private:
    Eigen::VectorXd params_;
    double cap_ = 0.0;
    std::vector<Section> sections_;
};

// The baseline mode a --start-mode name asks for. Every route reads the name here, so a
// new placement is added in one place and every route can use it.
RandomSeed::Mode baseline_mode(std::string_view name);

}  // namespace diracfit

#endif  // DIRACFIT_SEED_H
