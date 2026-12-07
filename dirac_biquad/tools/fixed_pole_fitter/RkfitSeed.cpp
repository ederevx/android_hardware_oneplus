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
#include "RkfitSeed.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <complex>
#include <limits>
#include <string>
#include <vector>

#include <Eigen/Dense>

#include "Bank.h"
#include "Fitter.h"
#include "Grid.h"
#include "RowPool.h"
#include "Workspace.h"

namespace diracfit {

namespace {

// A denominator this close to zero on a measured row has no basis function to offer: the row
// would divide by nothing and the sweep would read a direction it did not build.
constexpr double kVanishingDenominator = 1e-12;

}  // namespace

void RkfitSeed::configure(int k, int rate, double cap, std::uint32_t base_seed, int start_offset,
                          int sweeps, Criterion criterion) {
    k_ = k;
    rate_ = rate;
    cap_ = cap;
    base_seed_ = base_seed;
    start_offset_ = start_offset;
    sweeps_ = std::max(1, sweeps);
    criterion_ = std::move(criterion);
}

bool RkfitSeed::relocate(const Grid& g, const std::vector<Section>& from, int k, double cap,
                         int sweeps, const Criterion& criterion, std::vector<Section>& out,
                         int& accepted, int* stabilised, const char** stage, RowPool* pool) {
    if (stage != nullptr) *stage = nullptr;
    const auto refuse = [&](const char* why) {
        if (stage != nullptr) *stage = why;
        return false;
    };
    accepted = 0;
    if (stabilised != nullptr) *stabilised = 0;
    const size_t rows = g.f.size();
    if (k < 1 || from.size() != size_t(k) || rows < 8)
        return refuse("the grid is too short for a rational basis");
    const Eigen::Index size = Eigen::Index(rows);
    const Eigen::Index columns = Eigen::Index(1 + 2 * k);
    const Eigen::Index stack = 2 * size;
    Workspace w(k, rows);
    const Bank bank(k, cap);
    // An unbound criterion uses unit factors throughout the relocation, and a bound one the
    // factors of its own grid: the pencil and the score must weight the rows alike.
    const std::vector<double> factors =
        criterion.weighted() ? criterion.factors(g.f) : std::vector<double>(rows, 1.0);
    const std::vector<double>* criterion_weights = criterion.weighted() ? &factors : nullptr;
    Eigen::VectorXd lawson = Eigen::VectorXd::Ones(size);
    std::vector<Section> current = from;
    std::vector<Section> best;
    double best_key = std::numeric_limits<double>::infinity();
    int best_stabilised = 0;
    Eigen::VectorXd p = bank.zeros();
    Eigen::VectorXd weighted_r = Eigen::VectorXd::Zero(size);

    for (int sweep = 0; sweep < std::max(1, sweeps); ++sweep) {
        Eigen::MatrixXd basis(stack, columns);
        std::atomic<bool> vanished{false};
        auto fill_basis = [&](int, size_t, size_t begin, size_t end) {
            for (size_t i = begin; i < end; ++i) {
                const Complex q = g.q[i];
                const Complex q2 = g.q2[i];
                const double weight =
                    std::sqrt(std::max(0.0, factors[i] * lawson(Eigen::Index(i))));
                basis(2 * Eigen::Index(i), 0) = weight;
                basis(2 * Eigen::Index(i) + 1, 0) = 0.0;
                for (int s = 0; s < k; ++s) {
                    const Complex d = 1.0 + current[size_t(s)].a1 * q + current[size_t(s)].a2 * q2;
                    if (std::abs(d) <= kVanishingDenominator) {
                        // A chunk reports its own refusal; the sweep reads it once the rows are
                        // all in, before it factorizes anything.
                        vanished = true;
                        return;
                    }
                    const Complex low = weight * q / d;
                    const Complex high = weight * q2 / d;
                    basis(2 * Eigen::Index(i), Eigen::Index(1 + 2 * s)) = low.real();
                    basis(2 * Eigen::Index(i) + 1, Eigen::Index(1 + 2 * s)) = low.imag();
                    basis(2 * Eigen::Index(i), Eigen::Index(2 + 2 * s)) = high.real();
                    basis(2 * Eigen::Index(i) + 1, Eigen::Index(2 + 2 * s)) = high.imag();
                }
            }
        };
        const size_t grain = 64;
        if (pool != nullptr && rows > grain)
            pool->run(rows, pool->jobs_for(grain, rows), fill_basis);
        else
            fill_basis(0, 0, 0, rows);
        if (vanished) return refuse("a section's denominator vanished on the grid");
        const Eigen::ColPivHouseholderQR<Eigen::MatrixXd> factorization(basis);
        if (factorization.rank() < columns) return refuse("the rational basis lost rank");
        const Eigen::MatrixXd q_orthonormal =
            factorization.householderQ() *
            Eigen::MatrixXd::Identity(stack, columns);
        // The response carried into that basis, column by column: each column is one basis
        // direction multiplied pointwise by the measured response.
        Eigen::MatrixXd carried(stack, columns);
        auto fill_carried = [&](int, size_t, size_t begin, size_t end) {
            for (size_t i = begin; i < end; ++i)
                for (Eigen::Index c = 0; c < columns; ++c) {
                    const Complex column(q_orthonormal(2 * Eigen::Index(i), c),
                                         q_orthonormal(2 * Eigen::Index(i) + 1, c));
                    const Complex value = column * g.h[i];
                    carried(2 * Eigen::Index(i), c) = value.real();
                    carried(2 * Eigen::Index(i) + 1, c) = value.imag();
                }
        };
        if (pool != nullptr && rows > grain)
            pool->run(rows, pool->jobs_for(grain, rows), fill_carried);
        else
            fill_carried(0, 0, 0, rows);
        const Eigen::MatrixXd remainder =
            carried - q_orthonormal * (q_orthonormal.transpose() * carried);
        const Eigen::JacobiSVD<Eigen::MatrixXd> direction(remainder, Eigen::ComputeThinV);
        const Eigen::VectorXd smallest = direction.matrixV().col(columns - 1);
        // Back to the coefficients of the unpermuted basis: the factorization is B*P = Q*R, so a
        // direction v in the orthonormal basis is P*R^-1*v in the denominators' own.
        const Eigen::VectorXd solved =
            factorization.matrixR()
                .topLeftCorner(columns, columns)
                .triangularView<Eigen::Upper>()
                .solve(smallest);
        if (!solved.allFinite()) return refuse("the denominator direction is not finite");
        const Eigen::VectorXd coefficients = factorization.colsPermutation() * solved;
        // The relocation pencil: its finite roots are the zeros of the direction, which is where
        // the next sweep's poles go.
        Eigen::MatrixXd left = Eigen::MatrixXd::Zero(columns, columns);
        Eigen::MatrixXd right = Eigen::MatrixXd::Zero(columns, columns);
        const Eigen::Index states = 2 * Eigen::Index(k);
        for (int s = 0; s < k; ++s) {
            const Eigen::Index row = 2 * Eigen::Index(s);
            left(row, row) = -current[size_t(s)].a1;
            left(row, row + 1) = -current[size_t(s)].a2;
            left(row + 1, row) = 1.0;
            right(row, row) = 1.0;
            right(row + 1, row + 1) = 1.0;
            left(row, states) = 1.0;
            left(states, row) = -coefficients(Eigen::Index(1 + 2 * s));
            left(states, row + 1) = -coefficients(Eigen::Index(2 + 2 * s));
        }
        left(states, states) = -coefficients(0);
        const Eigen::GeneralizedEigenSolver<Eigen::MatrixXd> pencil(left, right, false);
        if (pencil.info() != Eigen::Success) return refuse("the relocation pencil did not converge");
        std::vector<Complex> roots;
        roots.reserve(size_t(states));
        int infinite = 0;
        for (Eigen::Index i = 0; i < columns; ++i) {
            const Complex top = pencil.alphas()(i);
            const double bottom = pencil.betas()(i);
            if (!std::isfinite(top.real()) || !std::isfinite(top.imag()) ||
                !std::isfinite(bottom))
                return refuse("an eigenvalue of the relocation pencil is not finite");
            if (bottom == 0.0) {
                ++infinite;
                continue;
            }
            roots.push_back(top / bottom);
        }
        if (infinite != 1) return refuse("the relocation pencil did not leave one structural root");
        std::vector<Section> relocated;
        int stabilised_now = 0;
        if (!bank.sections_of(roots, relocated, &stabilised_now))
            return refuse("the relocated poles are not a bank this cap holds");
        // The bank's own numerator solve, so the bank a sweep ranks is the bank the engine would
        // rebuild from those denominators.
        bank.place(relocated, p);
        solve_numerators(p, k, cap, g, w);
        const Score measured = score(p, k, cap, g, w, nullptr, criterion_weights);
        const double key = criterion.of(measured);
        if (std::isfinite(key) && key < best_key) {
            best_key = key;
            best = relocated;
            best_stabilised = stabilised_now;
            accepted = sweep + 1;
        }
        // The next sweep looks harder where this one still has error. `w.r` holds the unweighted
        // dB residual, so the criterion's factors are applied here before Lawson's rule sees it;
        // the numerator solve itself stays the shared unweighted complex fit.
        residual(p, k, cap, g, w, false, nullptr, nullptr, criterion_weights, &lawson, true);
        weighted_r.array() =
            Eigen::Map<const Eigen::VectorXd>(factors.data(), size).array() * w.r.array();
        if (!weighted_r.allFinite()) return refuse("the sweep's residual is not finite");
        const double peak = weighted_r.cwiseAbs().maxCoeff();
        // An exact fit has no band left to chase: the bank it just reached is the answer.
        if (!(peak > 0.0)) break;
        reweight(lawson, weighted_r, peak);
        current = relocated;
    }
    if (best.empty()) return refuse("no sweep produced a usable relocated bank");
    out = best;
    if (stabilised != nullptr) *stabilised = best_stabilised;
    return true;
}

bool RkfitSeed::prepare(const Grid& g, int starts, RowPool* pool) {
    placements_.clear();
    failure_.clear();
    if (starts < 1 || k_ < 1) {
        failure_ = "the run asks for no starts";
        return false;
    }
    // Start 0 is the geometric ladder every earlier rkfit record relocated from; any later start
    // relocates from its own baseline draw, so the starts are different placements and not the
    // same chain run again. The offset shifts which start a run is, so an offset above 0 with one
    // start samples that start rather than repeating start 0.
    RandomSeed deterministic;
    deterministic.configure(k_, rate_, cap_, base_seed_, 0, RandomSeed::Mode::kGeometric);
    RandomSeed variant;
    variant.configure(k_, rate_, cap_, base_seed_, 0, RandomSeed::Mode::kRandom);
    placements_.reserve(size_t(starts));
    for (int start = 0; start < starts; ++start) {
        const int global = start_offset_ + start;
        Placement placed;
        const RandomSeed& from = global == 0 ? deterministic : variant;
        if (!from.place(global, placed) || placed.sections.size() != size_t(k_)) {
            failure_ = "start " + std::to_string(global) + ": the baseline placement is short";
            placements_.clear();
            return false;
        }
        std::vector<Section> relocated;
        int accepted = 0;
        int stabilised = 0;
        const char* stage = "the relocation placed nothing";
        if (!relocate(g, placed.sections, k_, cap_, sweeps_, criterion_, relocated, accepted,
                      &stabilised, &stage, pool)) {
            failure_ = "start " + std::to_string(global) + ": " + stage;
            placements_.clear();
            return false;
        }
        placements_.push_back(std::move(relocated));
    }
    return true;
}

bool RkfitSeed::place(int start, Placement& out) const {
    if (start < 0 || size_t(start) >= placements_.size()) return false;
    out.sections = placements_[size_t(start)];
    out.label = label();
    return !out.sections.empty();
}

}  // namespace diracfit
