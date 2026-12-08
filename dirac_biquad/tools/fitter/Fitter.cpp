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

// Fit the shipped parallel bank to the folded product, in C++ with Eigen.
//
// The model is the module's own: one direct term plus one second-order term per
// pole, in the fit coordinates the module's coefficients use, so a winner is
// emitted without translation.  The objective is the shipped one: the peak
// anchored dB error over the dense 1..20040 Hz grid under the rate's pole cap.
//
// Everything the polish loop touches is preallocated once in Workspace: the
// Jacobian, its normal equations, its factorisation and packing buffers, and
// every working vector, so no iteration allocates.  Setup and result
// construction still do.

#include <algorithm>
#include <cmath>
#include <complex>
#include <condition_variable>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <limits>
#include <mutex>
#include <optional>
#include <numeric>
#include <random>
#include <sched.h>
#include <span>
#include <string>
#include <thread>
#include <vector>

#include <Eigen/Dense>
#include <nlohmann/json.hpp>

#include "Fitter.h"
#include "Criterion.h"
#include "Grid.h"
#include "Inputs.h"
#include "Result.h"
#include "RowPool.h"
#include "Spread.h"
#include "Workspace.h"

namespace diracfit {

constexpr double kDelta = kBankDelta;
constexpr double kLogScale = 20.0 / 2.30258509299404568402;  // 20 / ln 10

// ---------------------------------------------------------------- model

// Both buffers are sized with the workspace, so refilling allocates nothing.
void fill_coeffs(const Eigen::VectorXd& p, int k, double cap, Coefficients& c) {
    for (int i = 0; i < k; ++i) {
        c.g1[i] = 1.0 + p[k + i];
        c.a1[i] = cap * c.g1[i] * p[i];
        c.a2[i] = cap * cap * p[k + i];
    }
}


// Response at one frequency, its gradient written into `grad` when given.  Every
// parameter entry is assigned, so no column needs clearing first.
Complex at(const Eigen::VectorXd& p, int k, double cap, const Coefficients& c, Complex z,
           Complex z2, std::vector<Complex>* grad) {
    Complex h(p[4 * k], 0.0);
    if (grad) (*grad)[size_t(4 * k)] = Complex(1.0, 0.0);
    for (int s = 0; s < k; ++s) {
        const Complex den = 1.0 + c.a1[s] * z + c.a2[s] * z2;
        const Complex num = p[2 * k + s] * z + p[3 * k + s] * z2;
        h += num / den;
        if (!grad) continue;
        (*grad)[size_t(2 * k + s)] = z / den;
        (*grad)[size_t(3 * k + s)] = z2 / den;
        const Complex den2 = den * den;
        const Complex da1 = -num * z / den2;
        const Complex da1_cap = da1 * cap;
        const Complex da2 = -num * z2 / den2;
        (*grad)[size_t(s)] = da1_cap * c.g1[s];
        (*grad)[size_t(k + s)] = da1_cap * p[s] + da2 * cap * cap;
    }
    return h;
}

// The anchored dB residual into `dest` (the accepted vector by default), and its
// Jacobian into `w.jac` when `want_jac`. After the sweep writes every row, one ordered pass
// measures the completed residual and accumulates the trial loss, so a caller that wants both
// asks for them here instead of re-reading the rows it just wrote.
ResidualScore residual(const Eigen::VectorXd& p, int k, double cap, const Grid& g, Workspace& w,
                       bool want_jac, Eigen::VectorXd* dest, RowPool* pool,
                       const std::vector<double>* criterion_weights,
                       const Eigen::VectorXd* loss_weights, bool measure) {
    fill_coeffs(p, k, cap, w.coeff);
    const Coefficients& c = w.coeff;
    Eigen::VectorXd& r = dest ? *dest : w.r;
    const Complex h0 =
        at(p, k, cap, c, g.q[g.anchor], g.q2[g.anchor], want_jac ? &w.dh0 : nullptr);
    const double h0abs = std::abs(h0);
    if (want_jac) {
        const Complex c0 = std::conj(h0);
        for (size_t j = 0; j < size_t(p.size()); ++j)
            w.corr[j] = kLogScale * ((c0 * w.dh0[j]).real() / h0abs) / h0abs;
    }
    auto rows = [&](int worker, size_t, size_t begin, size_t end) {
        std::vector<Complex>& dh = pool ? pool->scratch(worker) : w.dh;
        for (size_t i = begin; i < end; ++i) {
            const Complex h = at(p, k, cap, c, g.q[i], g.q2[i], want_jac ? &dh : nullptr);
            const double habs = std::abs(h);
            r[long(i)] = 20.0 * std::log10(habs / h0abs) - g.ref[i];
            if (!want_jac) continue;
            const Complex hc = std::conj(h);
            const double scale = kLogScale / (habs * habs);
            for (size_t j = 0; j < w.np; ++j)
                w.jac(long(i), long(j)) = scale * (hc * dh[j]).real() - w.corr[j];
        }
    };
    if (pool) pool->run(size_t(kGridSize), pool->jobs_for(w.tile_rows, size_t(kGridSize)), rows);
    else rows(0, 0, 0, size_t(kGridSize));
    if (!measure) return ResidualScore{};
    return score_rows(g, r, criterion_weights, loss_weights);
}

// The weighted normal equations over fixed row tiles. Each tile builds its own weighted
// Jacobian, Gram product and gradient, and the caller merges them in ascending tile order,
// so the system the solve sees depends on the grid alone and never on the worker count.
void assemble_normal(Workspace& w, size_t nfree, RowPool* pool) {
    const long cols = long(nfree);
    auto body = [&](int, size_t, size_t first, size_t last) {
        for (size_t t = first; t < last; ++t) {
            Eigen::MatrixXd& jf = w.jf_tile[t];
            Eigen::VectorXd& wr = w.wr_tile[t];
            const long rows = jf.rows();
            const long begin = long(t * w.tile_rows);
            const auto scale = w.sqrt_weight.segment(begin, rows).array();
            wr.array() = w.r.segment(begin, rows).array() * scale;
            w.wr.segment(begin, rows) = wr;
            for (long j = 0; j < cols; ++j)
                jf.col(j).array() =
                    w.jac.col(w.free_idx[size_t(j)]).segment(begin, rows).array() * scale;
            w.gram_tile[t].setZero();
            GramProduct::run(cols, cols, rows, jf.data(), jf.outerStride(), jf.data(),
                             jf.outerStride(), w.gram_tile[t].data(),
                             w.gram_tile[t].innerStride(), w.gram_tile[t].outerStride(), 1.0,
                             *w.gram_blocking_tile[t]);
            Eigen::Map<Eigen::VectorXd> grad(w.grad_tile[t].data(), cols);
            grad.noalias() = jf.leftCols(cols).transpose() * wr;
        }
    };
    if (pool) pool->run(w.jf_tile.size(), pool->jobs_for(1, w.jf_tile.size()), body);
    else body(0, 0, 0, w.jf_tile.size());
    w.jtj.setZero();
    w.grad.setZero();
    for (size_t t = 0; t < w.jf_tile.size(); ++t) {
        w.jtj.topLeftCorner(cols, cols) += w.gram_tile[t].topLeftCorner(cols, cols);
        w.grad.head(cols) += w.grad_tile[t].head(cols);
    }
}

// ---------------------------------------------------------------- payload

// The larger pole radius of a denominator pair.
double pole_radius(double a1, double a2) {
    const double disc = a1 * a1 - 4.0 * a2;
    return (disc >= 0.0) ? 0.5 * (std::abs(a1) + std::sqrt(disc)) : std::sqrt(std::max(a2, 0.0));
}

// The exported doubles, unity at the anchor, after a JSON round trip.
Payload payload_of(const Eigen::VectorXd& p, int k, double cap, const Grid& g, Workspace& w) {
    fill_coeffs(p, k, cap, w.coeff);
    const Coefficients& c = w.coeff;
    const double gain = std::abs(at(p, k, cap, c, g.q[g.anchor], g.q2[g.anchor], nullptr));
    if (!(gain > 0.0) || !std::isfinite(gain))
        throw ExportGateFailure("the anchor gain is zero or non-finite");
    Payload b;
    b.direct = p[4 * k] / gain;
    if (!std::isfinite(b.direct))
        throw ExportGateFailure("the payload direct coefficient is non-finite");
    b.terms.reserve(size_t(k));
    for (int s = 0; s < k; ++s) {
        const Section row{p[2 * k + s] / gain, p[3 * k + s] / gain, c.a1[s], c.a2[s]};
        for (double v : {row.e0, row.e1, row.a1, row.a2})
            if (!std::isfinite(v)) throw ExportGateFailure("a payload coefficient is non-finite");
        b.terms.push_back(row);
    }
    try {
        return decode_export(Json::parse(encode(b).dump()), b);
    } catch (const Json::exception& e) {
        throw ExportGateFailure(e.what());
    }
}

// The score of the exported doubles; `model_err` supplies the reload diagnostic, and
// `weights` the per-row factor the criterion scores under.
PayloadScore score_payload(const Payload& b, const Grid& g,
                           const Eigen::VectorXd* model_err,
                           const std::vector<double>* weights,
                           std::span<double> signed_rows) {
    // A caller that asks for the rows gets them from this loop, so a band report reads the same
    // residuals the aggregate is scored from rather than a second evaluation of its own.
    if (!signed_rows.empty() && signed_rows.size() != size_t(kGridSize))
        throw std::invalid_argument("signed_rows must hold one entry per grid row");
    const double h0 = std::abs(payload_at(b, g.q[g.anchor], g.q2[g.anchor]));
    if (!(h0 > 0.0) || !std::isfinite(h0))
        throw std::runtime_error("the payload is zero or non-finite at the anchor");
    PayloadScore s;
    Spread plain;
    Spread weighted;
    for (int i = 0; i < kGridSize; ++i) {
        const Complex h = payload_at(b, g.q[size_t(i)], g.q2[size_t(i)]);
        const double e = 20.0 * std::log10(std::abs(h) / h0) - g.ref[i];
        if (!std::isfinite(e)) throw std::runtime_error("a payload residual is non-finite");
        plain.add(e, 1.0);
        if (std::abs(e) > s.peak) {
            s.peak = std::abs(e);
            s.signed_at_peak = e;
            s.at = g.f[size_t(i)];
        }
        const double w = weights ? (*weights)[size_t(i)] : 1.0;
        const double we = w * e;
        if (!std::isfinite(we))
            throw std::runtime_error("a weighted payload residual is non-finite");
        weighted.add(we, 1.0);
        if (std::abs(we) > s.weighted_peak) {
            s.weighted_peak = std::abs(we);
            s.weighted_at = g.f[size_t(i)];
        }
        if (!signed_rows.empty()) signed_rows[size_t(i)] = e;
        if (model_err)
            s.reload_delta = std::max(s.reload_delta, std::abs(e - (*model_err)[long(i)]));
    }
    s.rms = std::sqrt(plain.mean_square());
    s.sigma = plain.standard_deviation();
    s.mean = plain.mean();
    s.weighted_sigma = weighted.standard_deviation();
    s.weighted_mean = weighted.mean();
    if (!weights) {
        s.weighted_peak = s.peak;
        s.weighted_at = s.at;
        s.weighted_sigma = s.sigma;
        s.weighted_mean = s.mean;
    }
    s.unity = std::abs(h0 - 1.0);
    for (const Section& t : b.terms) s.pole_max = std::max(s.pole_max, pole_radius(t.a1, t.a2));
    return s;
}

// The phase half of the score. Each row contributes the target's own share of the total energy
// against the squared chord between the two unit phasors, so a near-null neither decides the
// score nor divides by zero, and a candidate that meets the target in magnitude but not in
// phase cannot read as met. The group delays come from the same phasor product between adjacent
// rows, assigned to the interval's midpoint band.
PhaseScore phase_score(const Payload& b, const Grid& g) {
    PhaseScore s;
    std::vector<Complex> unit(static_cast<size_t>(kGridSize));
    std::vector<Complex> target_unit(static_cast<size_t>(kGridSize));
    double energy = 0.0;
    for (int i = 0; i < kGridSize; ++i) energy += std::norm(g.h[size_t(i)]);
    if (!(energy > 0.0) || !std::isfinite(energy)) return s;
    for (int i = 0; i < kGridSize; ++i) {
        const Complex h = payload_at(b, g.q[size_t(i)], g.q2[size_t(i)]);
        const double hm = std::abs(h);
        const double tm = std::abs(g.h[size_t(i)]);
        if (!std::isfinite(hm) || !std::isfinite(tm)) continue;
        if (!(tm > 0.0)) continue;
        if (!(hm > 0.0)) continue;
        unit[size_t(i)] = h / hm;
        target_unit[size_t(i)] = g.h[size_t(i)] / tm;
        s.loss += (std::norm(g.h[size_t(i)]) / energy) *
                  std::norm(unit[size_t(i)] - target_unit[size_t(i)]);
    }
    // The grid is one hertz per row, so a named frequency is its own row.
    std::pair<int, double*> named[] = {{100, &s.err_100}, {1000, &s.err_1k}, {10000, &s.err_10k}};
    for (const auto& [hz, slot] : named) {
        const size_t i = size_t(hz - 1);
        if (!(std::abs(unit[i]) > 0.0) || !(std::abs(target_unit[i]) > 0.0)) continue;
        *slot = std::arg(unit[i] * std::conj(target_unit[i]));
    }
    double sum[4] = {0.0, 0.0, 0.0, 0.0};
    long long count[4] = {0, 0, 0, 0};
    for (int i = 0; i + 1 < kGridSize; ++i) {
        const Complex& a = unit[size_t(i)];
        const Complex& b_ = unit[size_t(i) + 1];
        const Complex& ta = target_unit[size_t(i)];
        const Complex& tb = target_unit[size_t(i) + 1];
        if (!(std::abs(a) > 0.0) || !(std::abs(b_) > 0.0)) continue;
        if (!(std::abs(ta) > 0.0) || !(std::abs(tb) > 0.0)) continue;
        const double df = g.f[size_t(i) + 1] - g.f[size_t(i)];
        if (!(df > 0.0) || !(g.rate > 0)) continue;
        const Complex u0 = a * std::conj(ta);
        const Complex u1 = b_ * std::conj(tb);
        const double delay = -std::arg(u1 * std::conj(u0)) / (2.0 * M_PI * df / double(g.rate));
        if (!std::isfinite(delay)) continue;
        const double mid = 0.5 * (g.f[size_t(i)] + g.f[size_t(i) + 1]);
        const int band = mid < 100.0 ? 0 : mid < 1000.0 ? 1 : mid < 10000.0 ? 2 : 3;
        sum[band] += delay;
        ++count[band];
    }
    double* mean[4] = {&s.gd_low, &s.gd_mid, &s.gd_high, &s.gd_top};
    for (int band = 0; band < 4; ++band)
        *mean[band] = count[band] ? sum[band] / double(count[band]) : 0.0;
    return s;
}

// ---------------------------------------------------------------- scoring

// The score of a residual already computed, without a new sweep. `weights` applies the same
// per-row factor the exported score uses, so a criterion ranks the model the record ships.
// One pass reads each row once: the peak pair, the criterion's percentile, and, when asked,
// the weighted sum of squares a step is accepted on. The row order is fixed, so the pooled
// sweep that produced the residual and this measurement agree bit for bit with the serial
// scorer every recorded trajectory was fitted under.
ResidualScore score_rows(const Grid& g, const Eigen::VectorXd& r,
                         const std::vector<double>* criterion_weights,
                         const Eigen::VectorXd* loss_weights) {
    ResidualScore out;
    Score& s = out.score;
    Spread plain;
    Spread weighted;
    double peak = -1.0;
    long peak_row = 0;
    double weighted_peak = 0.0;
    long weighted_row = 0;
    bool finite = true;
    out.loss = 0.0;
    for (long j = 0; j < long(r.size()); ++j) {
        const double e = r[j];
        if (!std::isfinite(e)) {
            finite = false;
            break;
        }
        const double magnitude = std::abs(e);
        if (magnitude > peak) {
            peak = magnitude;
            s.signed_at_peak = e;
            peak_row = j;
        }
        plain.add(e, 1.0);
        if (criterion_weights) {
            const double we = (*criterion_weights)[size_t(j)] * e;
            if (!std::isfinite(we)) {
                finite = false;
                break;
            }
            const double magnitude_w = std::abs(we);
            weighted.add(we, 1.0);
            if (magnitude_w > weighted_peak) {
                weighted_peak = magnitude_w;
                weighted_row = j;
            }
        }
        if (loss_weights) out.loss += (*loss_weights)[j] * e * e;
    }
    if (!finite || !std::isfinite(out.loss) || !std::isfinite(plain.mean()) ||
        !std::isfinite(plain.mean_square()) ||
        (criterion_weights && (!std::isfinite(weighted.mean()) ||
                               !std::isfinite(weighted.mean_square())))) {
        out.finite = false;
        return out;
    }
    s.peak = peak < 0.0 ? 0.0 : peak;
    s.at = g.f[size_t(peak_row)];
    s.rms = std::sqrt(plain.mean_square());
    s.sigma = plain.standard_deviation();
    s.weighted_sigma = criterion_weights ? weighted.standard_deviation() : s.sigma;
    s.weighted_peak = s.peak;
    s.weighted_at = s.at;
    if (criterion_weights) {
        s.weighted_peak = weighted_peak;
        s.weighted_at = g.f[size_t(weighted_row)];
    }
    out.finite = true;
    return out;
}


Score score(const Eigen::VectorXd& p, int k, double cap, const Grid& g, Workspace& w,
            RowPool* pool, const std::vector<double>* criterion_weights) {
    return residual(p, k, cap, g, w, false, nullptr, pool, criterion_weights).score;
}

// ---------------------------------------------------------------- search

// The compute budget: what this process may actually run on, not a fixed number.
// The engine's view of a request. A route fills its algorithm fields from the
// request alone, so no route can be handed another route's state.
void Options::clear_seed() {
    init.clear();
    init_values.clear();
    init_cap = cap;
    init_cap_explicit = 0.0;
    init_digest.clear();
    init_source_route.clear();
    seed_from.clear();
    seed_from_digest.clear();
    seed_policy.clear();
    seed_from_k = 0;
    seed_from_cap = 0.0;
    seed_from_values.clear();
}

Options options_of(const FitRequest& request) {
    Options o;
    o.rate = request.rate;
    o.k = request.k;
    o.cap = request.cap;
    o.target = request.target;
    o.starts = request.budget.starts;
    o.rounds = request.budget.rounds;
    o.iters = request.budget.iterations_per_round;
    o.start_mode = request.seed.start_mode;
    o.init_values = request.seed.init_values;
    // With verified coefficients in hand the file is unreachable, so a path cannot be
    // reopened after it was checked.
    o.init = request.seed.init_values.empty() ? request.seed.init_path : "";
    o.init_cap = request.seed.init_cap;
    o.continuation = request.seed.continuation;
    o.start_offset = request.seed.start_offset;
    o.base_seed = request.seed.base_seed;
    o.grow = request.seed.grow;
    o.freeze_poles = request.freeze_poles;
    o.criterion = request.criterion;
    o.ranked = request.ranked;
    return o;
}

bool uses_row_pool(const Options& o, int workers) {
    // A grow is one chain whatever --starts says, so its rows are what the workers share.
    // One worker has nothing to share, and at one chain per worker the chains own their rows.
    return workers > 1 && (o.grow || o.starts < workers);
}

int host_workers() {
#ifdef __linux__
    cpu_set_t set;
    if (sched_getaffinity(0, sizeof(set), &set) == 0) {
        const int allowed = CPU_COUNT(&set);
        if (allowed > 0) return allowed;
    }
#endif
    return int(std::thread::hardware_concurrency());
}


// The route-agnostic baseline placement, configured from the request's own choices.
RandomSeed baseline_of(const Options& o) { return baseline_of(o, baseline_mode(o.start_mode)); }

RandomSeed baseline_of(const Options& o, RandomSeed::Mode mode) {
    RandomSeed seed;
    seed.configure(o.k, o.rate, o.cap, o.base_seed, o.start_offset, mode);
    return seed;
}

// Numerators and the direct term at fixed poles: real least squares in 2k+1 unknowns.
Eigen::Index solve_numerator_system(Workspace& w, Eigen::Index cols) {
    w.qr.compute(w.tall.leftCols(cols));
    // The leading block the rank threshold keeps: rank() counts qualifying pivots
    // anywhere, while the triangular solve below consumes a prefix of them, so a
    // rank-deficient seed is solved only as far as the leading block reaches.
    const double cutoff = w.qr.threshold() * w.qr.maxPivot();
    const Eigen::MatrixXd& qr = w.qr.matrixQR();
    const Eigen::Index pivots = w.qr.nonzeroPivots();
    Eigen::Index rank = 0;
    while (rank < pivots && std::abs(qr(rank, rank)) > cutoff) ++rank;
    w.x.setZero();
    if (rank != 0) {
        w.tall_b.applyOnTheLeft(w.qr.householderQ().setLength(rank).adjoint());
        w.qr.matrixQR().topLeftCorner(rank, rank)
            .triangularView<Eigen::Upper>()
            .solveInPlace(w.tall_b.head(rank));
        for (Eigen::Index i = 0; i < rank; ++i)
            w.x[w.qr.colsPermutation().indices()[i]] = w.tall_b[i];
    }
    return rank;
}

void solve_numerators(Eigen::VectorXd& p, int k, double cap, const Grid& g,
                      Workspace& w) {
    fill_coeffs(p, k, cap, w.coeff);
    const Coefficients& c = w.coeff;
    const long n = long(kGridSize);
    std::copy(g.rhs.begin(), g.rhs.end(), w.tall_b.data());
    for (long i = 0; i < n; ++i) {
        const Complex z = g.q[size_t(i)];
        const Complex z2 = g.q2[size_t(i)];
        for (int s = 0; s < k; ++s) {
            const Complex den = 1.0 + c.a1[s] * z + c.a2[s] * z2;
            const Complex b0 = z / den;
            const Complex b1 = z2 / den;
            w.tall(i, long(1 + 2 * s)) = b0.real();
            w.tall(i + n, long(1 + 2 * s)) = b0.imag();
            w.tall(i, long(2 + 2 * s)) = b1.real();
            w.tall(i + n, long(2 + 2 * s)) = b1.imag();
        }
    }
    solve_numerator_system(w, w.tall.cols());
    for (int s = 0; s < k; ++s) {
        p[2 * k + s] = w.x[1 + 2 * s];
        p[3 * k + s] = w.x[2 + 2 * s];
    }
    p[4 * k] = w.x[0];
}

// Lawson-weighted Levenberg on the anchored dB error.  Steps are accepted on the
// weighted objective and damped by each parameter's own curvature; the model with
// the lowest peak seen is the one returned.  A rejected step re-solves the damped
// system at the same parameters, so its linearisation is built once.
PolishStats polish(Eigen::VectorXd& p, int k, double cap, const Options& o, const Grid& g,
                   Workspace& w, RowPool* pool, std::string_view seed) {
    PolishStats stats;
    Eigen::Index gauge_rel = 0;
    p.tail(2 * k + 1).cwiseAbs().maxCoeff(&gauge_rel);
    const int gauge = 2 * k + int(gauge_rel);
    w.free_idx.clear();
    // Poles occupy p[0 .. 2k-1]; freezing them leaves the numerators and the direct term,
    // which is the only thing the bracket's question allows to move.
    const int first_free = o.freeze_poles ? 2 * k : 0;
    for (int j = first_free; j < int(p.size()); ++j)
        if (j != gauge) w.free_idx.push_back(j);
    const double anchor = p[gauge];
    const size_t nfree = w.free_idx.size();
    // The normal equations are sized for every parameter but the gauge, while a frozen run
    // fills only its first `nfree` columns. assemble_normal() zeroes the system before it
    // merges, so the columns no free parameter owns stay zero and unit damping there yields
    // a zero step instead of a phantom regressor from an earlier polish.
    const long unused = long(w.jtj.rows()) - long(nfree);

    const std::vector<double>& row_weights = o.criterion.weights();
    // Lawson's factor is the only weighting state a round carries; the criterion's own factors
    // are applied to it afresh in weight_of(), so they can never be counted twice.
    w.lawson = Eigen::VectorXd::Ones(static_cast<Eigen::Index>(g.ref.size()));
    if (!row_weights.empty() && row_weights.size() != size_t(g.ref.size()))
        throw std::logic_error("the criterion's weight grid does not match the fit grid");
    if (!row_weights.empty()) {
        for (size_t i = 0; i < row_weights.size(); ++i) w.weight[long(i)] = row_weights[i];
        w.sqrt_weight.array() = w.weight.array().sqrt();
    } else {
        w.weight.setOnes();
        w.sqrt_weight.setOnes();
    }
    // The seed's residual is measured as it is swept, and the criterion's factors rank it
    // exactly as they will rank every trial below.
    const std::vector<double>* criterion_weights =
        o.criterion.weighted() ? &o.criterion.weights() : nullptr;
    const ResidualScore opening =
        residual(p, k, cap, g, w, false, nullptr, pool, criterion_weights);
    if (!opening.finite) throw std::runtime_error("the seed's residual is non-finite");
    Score best = opening.score;
    w.best_params = p;
    double round_peak = o.criterion.of(best);
    // The Jacobian belongs to the parameters and the weighted system to the
    // weights, so each is rebuilt at its own trigger, and a round boundary that
    // only reweights keeps the Jacobian it already has.
    bool jac_valid = false;
    bool weighted_valid = false;
    double before = 0.0;
    double lambda = 1e-3;
    for (int round = 0; round < o.rounds; ++round) {
        bool improved = false;
        const char* inner = "iters-exhausted";

        for (int it = 0; it < o.iters; ++it) {
            if (!weighted_valid) {
                if (!jac_valid) {
                    residual(p, k, cap, g, w, true, nullptr, pool, nullptr, nullptr, false);
                    jac_valid = true;
                }
                assemble_normal(w, nfree, pool);
                before = w.wr.squaredNorm();
                w.dscale = w.jtj.diagonal().cwiseAbs().cwiseMax(1e-12);
                // Unit damping on the unused block leaves it decoupled and its step exactly
                // zero, so the convergence and finiteness checks see only real parameters.
                if (unused > 0) w.dscale.tail(unused).setOnes();
                weighted_valid = true;
            }
            w.damped = w.jtj;
            w.damped.diagonal() += lambda * w.dscale;
            w.ldlt.compute(w.damped);
            w.step = w.ldlt.solve(w.grad);
            w.step = -w.step;
            if (!w.step.allFinite()) {
                inner = "nonfinite-step";
                break;
            }
            w.trial = p;
            for (size_t j = 0; j < nfree; ++j) {
                const int jj = w.free_idx[j];
                double value = p[jj] + w.step[long(j)];
                if (jj < 2 * k) value = std::clamp(value, -1.0 + kDelta, 1.0 - kDelta);
                w.trial[jj] = value;
            }
            w.trial[gauge] = anchor;
            // One sweep answers both the acceptance question and the ranking question: the
            // loss is accumulated in row order through the same expression the serial loop
            // used, so every trajectory this rule produced is reproduced exactly.
            const ResidualScore trial = residual(w.trial, k, cap, g, w, false, &w.trial_r, pool,
                                                 criterion_weights, &w.weight);
            ++stats.trials;
            if (trial.finite && trial.loss < before) {
                p = w.trial;
                w.r.swap(w.trial_r);
                lambda = std::max(lambda * 0.3, 1e-9);
                improved = true;
                jac_valid = false;
                weighted_valid = false;
                if (o.criterion.of(trial.score) < o.criterion.of(best)) {
                    best = trial.score;
                    stats.last_model_improving_round = round + 1;
                    w.best_params = p;
                }
                if (w.step.norm() < 1e-13) break;
            } else {
                lambda = std::min(lambda * 8.0, 1e6);
                if (lambda > 1e5) {
                    inner = "damping-limit";
                    break;
                }
            }
        }
        if (!improved) {
            stats.stop = inner;
            break;
        }
        // Reported only when the round lowered the best, so a stalled chain does not
        // re-export the model it already published.
        const double round_key = o.criterion.of(best);
        if (o.on_round && round_key < round_peak) {
            round_peak = round_key;
            o.on_round(round + 1, w.best_params, seed);
        }
        // The round rule replaces the weights every round. Lawson's factor compounds by design
        // (that is the algorithm), and the criterion's factors are applied to it once, here,
        // rather than multiplied into a weight that already holds last round's copy of them.
        reweight(w.lawson, w.r, best.peak);
        w.weight = weight_of(row_weights, w.lawson);
        w.sqrt_weight.array() = w.weight.array().sqrt();
        weighted_valid = false;
    }
    p = w.best_params;
    return stats;
}

// The parameter vector a payload's doubles came from, for a search that starts where the
// exported model is rather than where the fit last stood.
Eigen::VectorXd params_from_payload(const Payload& b, int k, double cap) {
    if (int(b.terms.size()) != k)
        throw std::runtime_error("the payload is not this order");
    Eigen::VectorXd p = Eigen::VectorXd::Zero(4 * k + 1);
    for (int s = 0; s < k; ++s) {
        const Section& t = b.terms[size_t(s)];
        p[k + s] = t.a2 / (cap * cap);
        const double g1 = 1.0 + p[k + s];
        if (!(std::abs(g1) > 1e-12) || !std::isfinite(g1))
            throw std::runtime_error("the payload's denominator has no pole coordinate");
        p[s] = t.a1 / (cap * g1);
        p[2 * k + s] = t.e0;
        p[3 * k + s] = t.e1;
    }
    p[4 * k] = b.direct;
    return p;
}

// The phase half of the same Levenberg: the same damping, clamp, gauge and round budget, run
// against the angle between the candidate's unit phasor and the target's instead of against the
// magnitude. Each row carries the anchored phasor cross product's imaginary part, whose
// gradient is the response derivative projected onto that row's own tangent, so one real row
// per frequency holds the same normal equations the two real chord rows would.
// A step is accepted only when the full chord loss falls: the projected residual alone cannot
// tell the two polarities apart, the chord loss can.
bool phase_sweep(const Eigen::VectorXd& q, int k, double cap, const Grid& g, Workspace& w,
                 Eigen::VectorXd& dest, bool want_jac, double& chord) {
    fill_coeffs(q, k, cap, w.coeff);
    const Coefficients& c = w.coeff;
    double acc = 0.0;
    for (size_t i = 0; i < static_cast<size_t>(kGridSize); ++i) {
        const Complex h = at(q, k, cap, c, g.q[i], g.q2[i], want_jac ? &w.dh : nullptr);
        const double habs = std::abs(h);
        if (!std::isfinite(habs) || !(habs > 0.0)) return false;
        const double tabs = std::abs(g.h[i]);
        if (!(tabs > 0.0)) {
            dest[long(i)] = 0.0;
            continue;
        }
        const Complex hc = std::conj(h);
        const Complex cross = hc * g.h[i];
        // The row is the sine of the angle *from* the target's phasor, so its gradient is the
        // response derivative projected on that row's own tangent: one real row, the same
        // normal equations the two real chord rows would give.
        dest[long(i)] = -cross.imag() / (habs * tabs);
        // The chord itself, in its exact form: the subtraction near zero phase is what an
        // expansion would lose, and this search works at a part in a million.
        acc += w.weight[long(i)] *
               std::norm(h / habs - g.h[i] / tabs);
        if (!want_jac) continue;
        const double scale = 1.0 / (habs * habs);
        for (size_t j = 0; j < w.np; ++j)
            w.jac(long(i), long(j)) = scale * (hc * w.dh[j]).imag();
    }
    chord = acc;
    return true;
}

PolishStats phase_polish(Eigen::VectorXd& p, int k, double cap, const Options& o, const Grid& g,
                         Workspace& w, const PayloadScore& limits, Result& accepted,
                         RowPool* pool, std::string_view seed) {
    if (o.phase_sweep < 1)
        throw std::runtime_error("the plan states no phase sweep depth");
    // The budget is stated in ISO-weighted units, so a trial scored without the criterion's own
    // factors would be measured in a different unit than the one it is compared against.
    if (o.criterion.weights().size() != size_t(g.f.size()))
        throw std::logic_error("the phase lane needs the criterion's weight grid to score by");
    (void)seed;
    PolishStats stats;
    Eigen::Index gauge_rel = 0;
    p.tail(2 * k + 1).cwiseAbs().maxCoeff(&gauge_rel);
    const int gauge = 2 * k + int(gauge_rel);
    w.free_idx.clear();
    const int first_free = o.freeze_poles ? 2 * k : 0;
    for (int j = first_free; j < int(p.size()); ++j)
        if (j != gauge) w.free_idx.push_back(j);
    const double anchor = p[gauge];
    const size_t nfree = w.free_idx.size();
    const long unused = long(w.jtj.rows()) - long(nfree);

    // The target's own share of the total energy: the weights this search ranks rows by, taken
    // from the recorded target and held fixed across rounds so a round cannot reweight its way
    // to a lower score.
    double energy = 0.0;
    for (int i = 0; i < kGridSize; ++i) energy += std::norm(g.h[size_t(i)]);
    if (!(energy > 0.0) || !std::isfinite(energy))
        throw std::runtime_error("the target has no energy to weight phase by");
    for (int i = 0; i < kGridSize; ++i)
        w.weight[long(i)] = std::norm(g.h[size_t(i)]) / energy;
    w.sqrt_weight.array() = w.weight.array().sqrt();

    // The accepted point starts at the seed and only ever moves to a decoded model that holds
    // both bounds and ranks ahead of it on the phase key. Any strictly lower representable loss
    // wins, so the tie this rule prevents is the exact one, not a near miss.
    w.best_params = p;
    bool jac_valid = false;
    bool weighted_valid = false;
    double lambda = 1e-3;
    for (int round = 0; round < o.rounds; ++round) {
        bool improved = false;
        const char* inner = "iters-exhausted";
        for (int it = 0; it < o.iters; ++it) {
            if (!weighted_valid) {
                if (!jac_valid) {
                    double discarded = 0.0;
                    if (!phase_sweep(p, k, cap, g, w, w.r, true, discarded)) {
                        inner = "nonfinite-residual";
                        break;
                    }
                    jac_valid = true;
                }
                assemble_normal(w, nfree, pool);
                w.dscale = w.jtj.diagonal().cwiseAbs().cwiseMax(1e-12);
                if (unused > 0) w.dscale.tail(unused).setOnes();
                weighted_valid = true;
            }
            w.damped = w.jtj;
            w.damped.diagonal() += lambda * w.dscale;
            w.ldlt.compute(w.damped);
            w.step = w.ldlt.solve(w.grad);
            w.step = -w.step;
            if (!w.step.allFinite()) {
                inner = "nonfinite-step";
                break;
            }
            // A direction that leaves the feasible set at full length may still enter it at a
            // fraction of that length, so the trial is a backtracking search and never a single
            // projected point: clamping after the fact cannot restore a magnitude the step spent.
            // One direction, swept in full: every fraction that clears both bounds and decodes is
            // scored, and the sweep keeps the best of them, so the accepted step follows the
            // objective instead of stopping wherever a bound first truncates the line.
            bool landed = false;
            double alpha = 1.0;
            const char* last = "phase-not-lowered";
            Payload best_bytes;
            PayloadScore best_score = accepted.payload;
            PhaseScore best_phase = accepted.phase;
            for (int back = 0; back < o.phase_sweep; ++back, alpha *= 0.5) {
                w.trial = p;
                for (size_t j = 0; j < nfree; ++j) {
                    const int jj = w.free_idx[j];
                    double value = p[jj] + alpha * w.step[long(j)];
                    if (jj < 2 * k) value = std::clamp(value, -1.0 + kDelta, 1.0 - kDelta);
                    w.trial[jj] = value;
                }
                w.trial[gauge] = anchor;
                if ((w.trial.array() == p.array()).all()) break;
                ++stats.trials;
                // The bounds are checked on the doubles that would ship, not on the model that
                // produced them, and the sigma is read with the criterion's own weights so it is
                // measured in the unit the budget was stated in.
                try {
                    Payload bytes = payload_of(w.trial, k, cap, g, w);
                    PayloadScore score = score_payload(bytes, g, nullptr, &o.criterion.weights());
                    if (bytes.terms.size() != size_t(k) || !(score.pole_max < cap)) {
                        last = "export-structure";
                        continue;
                    }
                    if (!(score.peak <= limits.peak) ||
                        !(score.weighted_sigma <= limits.weighted_sigma)) {
                        last = "magnitude-bound";
                        continue;
                    }
                    const PhaseScore phase = phase_score(bytes, g);
                    if (!std::isfinite(phase.loss) ||
                        !(phase_key(phase, score) < phase_key(best_phase, best_score)))
                        continue;
                    best_bytes = std::move(bytes);
                    best_score = score;
                    best_phase = phase;
                    w.best_params = w.trial;
                    landed = true;
                } catch (const std::exception&) {
                    last = "export-unreadable";
                }
            }
            if (landed) {
                p = w.best_params;
                accepted.bytes = std::move(best_bytes);
                accepted.payload = best_score;
                accepted.phase = best_phase;
                accepted.params.assign(p.data(), p.data() + p.size());
                accepted.pole_max = best_score.pole_max;
            }
            if (landed) {
                lambda = std::max(lambda * 0.3, 1e-9);
                improved = true;
                jac_valid = false;
                weighted_valid = false;
            } else {
                // Keep why the search stopped last, so a feasibility stall is not reported as a
                // convergence it never reached.
                if (std::string(last) == "magnitude-bound") stats.stop = "feasibility-stall";
                lambda = std::min(lambda * 8.0, 1e6);
                if (lambda > 1e5) {
                    inner = last;
                    break;
                }
            }
        }
        if (!improved) {
            stats.stop = inner;
            break;
        }
    }
    p = w.best_params;
    return stats;
}

// Lawson's rule is the running product of each row's residual share, which parks the weight
// on the extremal rows. Dividing out the mean keeps the product from drifting to either
// extreme; the floor inside each factor keeps a row near a zero crossing from being zeroed
// in one round.
void reweight(Eigen::VectorXd& weight, const Eigen::VectorXd& r, double peak) {
    const double peak_floor = std::max(peak, 1e-12);
    for (Eigen::Index i = 0; i < weight.size(); ++i)
        weight[i] *= std::abs(r[i]) / peak_floor + 1e-3;
    weight /= weight.sum() / double(weight.size());
}

// The per-row weight the normal equations are built with: the criterion's factor exactly once,
// times Lawson's factor, whatever the round count. Its own function so that the property can be
// checked without running a polish.
Eigen::VectorXd weight_of(const std::vector<double>& row_weights, const Eigen::VectorXd& lawson) {
    if (row_weights.size() != size_t(lawson.size())) return lawson;
    Eigen::VectorXd weight(lawson.size());
    for (Eigen::Index i = 0; i < lawson.size(); ++i) weight[i] = row_weights[size_t(i)] * lawson[i];
    return weight;
}

// The shipped form of a finished model: its parameters, payload and its score. The
// criterion comes in with the call because it owns the weights and the blend.
// The export half of finalize(), for a workspace that already holds `p`'s measured residual
// and coefficients: the poles, the parameters, the payload and its own score.
void finalize_payload(const Eigen::VectorXd& p, int k, double cap, const Grid& g, Workspace& w,
                      const Criterion& criterion, Result& r) {
    r.pole_max = 0.0;
    for (int s = 0; s < k; ++s)
        r.pole_max = std::max(r.pole_max, pole_radius(w.coeff.a1[s], w.coeff.a2[s]));
    r.params.assign(p.data(), p.data() + p.size());
    r.bytes = payload_of(p, k, cap, g, w);
    r.payload = score_payload(r.bytes, g, &w.r,
                              criterion.weighted() ? &criterion.weights() : nullptr);
    r.payload.criterion = criterion.of(r.payload);
    r.phase = phase_score(r.bytes, g);
}

void finalize(const Eigen::VectorXd& p, int k, double cap, const Grid& g, Workspace& w,
              const Criterion& criterion, Result& r, RowPool* pool) {
    // The model's own residual is swept here, so the rows the reload comparison reads belong
    // to `p` by construction and cannot be a previous candidate's.
    const std::vector<double>* criterion_weights =
        criterion.weighted() ? &criterion.weights() : nullptr;
    const ResidualScore measured =
        residual(p, k, cap, g, w, false, nullptr, pool, criterion_weights);
    if (!measured.finite) throw std::runtime_error("the candidate's residual is non-finite");
    r.score = measured.score;
    finalize_payload(p, k, cap, g, w, criterion, r);
}

// Every start's model is derived from its denominators alone, whatever placed them: the
// sections in one order, under this run's cap, with the numerators those poles solve for.
Eigen::VectorXd seed_model(std::vector<Section> sections, int k, double cap, const Grid& g,
                           Workspace& w) {
    std::sort(sections.begin(), sections.end(), [](const Section& a, const Section& b) {
        return a.a1 < b.a1 || (a.a1 == b.a1 && a.a2 < b.a2);
    });
    const Bank bank(k, cap);
    Eigen::VectorXd p = bank.zeros();
    bank.place(sections, p);
    solve_numerators(p, k, cap, g, w);
    return p;
}

// The seeded start: pole placement, numerators, then the polish.
Result run_start(const Options& o, const Grid& g, int start, Workspace& w, RowPool* pool,
                 const Seed* seed) {
    const size_t np = size_t(4 * o.k + 1);
    std::optional<RecordSeed> record;
    if (start == 0 && !o.init_values.empty()) {
        if (o.init_values.size() != np)
            throw std::runtime_error("the verified seed does not carry 4k+1 coefficients");
        record.emplace(Eigen::Map<const Eigen::VectorXd>(o.init_values.data(), long(np)), o.k,
                       o.init_cap);
    } else if (start == 0 && !o.init.empty()) {
        record.emplace(init_params(load_json(o.init), np), o.k, o.init_cap);
    }
    // The route owns its seed; a start it cannot place is a programming error, not a
    // reason to fall back to another route's placement.
    if (!record && seed == nullptr) throw std::logic_error("the engine was given no seed");
    Result r;
    r.start = start;
    Eigen::VectorXd p;
    // A record fitted at this order and cap is resumed as the model it reached: its own
    // numerators carry, so the start is where that fit stopped rather than a re-solve from
    // its poles; --continuation poles asks for the restart instead.
    if (record && o.continuation == Continuation::kModel && record->model(o.k, o.cap, p)) {
        r.seed = "init-model";
    } else {
        const Seed& source = record ? static_cast<const Seed&>(*record) : *seed;
        Placement placement;
        if (!source.place(start, placement) || int(placement.sections.size()) != o.k)
            throw std::runtime_error("the route's seed did not place this start");
        const std::string placed_as =
            placement.label.empty() ? source.label() : placement.label;
        p = seed_model(std::move(placement.sections), o.k, o.cap, g, w);
        r.seed = placed_as;
        r.trials = placement.trials;
    }
    // The seed's residual is measured once; only the export can fail, and its failure leaves
    // the measured peak in place instead of reporting a zero.
    const ResidualScore seed_sweep =
        residual(p, o.k, o.cap, g, w, false, nullptr, pool,
                 o.criterion.weighted() ? &o.criterion.weights() : nullptr);
    if (!seed_sweep.finite) throw std::runtime_error("the seed's residual is non-finite");
    r.seed_peak = seed_sweep.score.peak;
    try {
        finalize_payload(p, o.k, o.cap, g, w, o.criterion, r);
        r.initial_export = r.payload.peak;
    } catch (const std::exception&) {
        r.initial_export = std::numeric_limits<double>::quiet_NaN();
    }
    const PolishStats stats = polish(p, o.k, o.cap, o, g, w, pool, r.seed);
    // One export owns the final score: the polish's last accepted step already has its
    // residual, but the model it returns is the best one seen, so it is swept once more here.
    finalize(p, o.k, o.cap, g, w, o.criterion, r, pool);
    r.trials += stats.trials;
    r.last_model_improving_round = stats.last_model_improving_round;
    r.stop = stats.stop;
    return r;
}

// One pair added at a time: the new pole sits at the largest residual and the model
// is polished before the next add.
Result run_grow(const Options& o, const Grid& g, RowPool* pool) {
    Eigen::VectorXd prev;
    Result best;
    for (int k = 2; k <= o.k; ++k) {
        Workspace w(k, size_t(kGridSize));
        Options sub = o;
        sub.k = k;
        std::vector<Section> sections = Bank::sections_of(baseline_of(sub).poles_for(0));
        if (k > 2 && prev.size() == 4 * (k - 1) + 1) {
            // The carried sections as they are, and one new pole at the largest residual.
            sections = Bank(k - 1, o.cap).sections(prev);
            residual(prev, k - 1, o.cap, g, w, false, nullptr, pool, nullptr, nullptr, false);
            Eigen::Index at_idx = 0;
            w.r.cwiseAbs().maxCoeff(&at_idx);
            sections.push_back(
                Bank::sections_of({{2.0 * M_PI * g.f[size_t(at_idx)] / o.rate, o.cap * 0.999}})
                    .front());
        }
        Eigen::VectorXd p = seed_model(std::move(sections), k, o.cap, g, w);
        const PolishStats stats = polish(p, k, o.cap, sub, g, w, pool, "grow");
        const Score s = score(p, k, o.cap, g, w, pool);
        std::printf("  grow k=%2d  %.6f dB at %.0f Hz  trials %lld\n", k, s.peak, s.at,
                    stats.trials);
        // The grow's own work is the sum of its per-order polishes, so the report of a grow
        // run is not a zero that reads as 'spent nothing'.
        best.trials += stats.trials;
        prev = p;
        best.score = s;
        if (k == o.k) finalize(p, k, o.cap, g, w, o.criterion, best, pool);
    }
    return best;
}

// ---------------------------------------------------------------- replay

// Every parameter row a record carries, re-exported and measured by its own doubles.
int replay_record(const Json& record, int rate, const Grid& g, const std::string& out_path) {
    const int k = record.value("k", 16);
    const double cap = record.value("cap", 0.9976);
    Workspace w(k, size_t(kGridSize));
    Json rows = Json::array();
    auto add = [&](const Json& params, const std::string& label, double recorded) {
        std::vector<double> v;
        for (const auto& x : params) v.push_back(x.get<double>());
        if (v.size() != size_t(4 * k + 1))
            throw std::runtime_error(label + " carries " + std::to_string(v.size()) +
                                     " coefficients, not 4k+1");
        const Eigen::VectorXd p = Eigen::Map<const Eigen::VectorXd>(v.data(), long(v.size()));
        const Payload b = payload_of(p, k, cap, g, w);
        residual(p, k, cap, g, w, false, nullptr, nullptr, nullptr, nullptr, false);
        const PayloadScore s = score_payload(b, g, &w.r);
        std::printf("  %-14s %10.6f dB at %6.0f  signed %+9.6f  rms %9.6f  pole %.9f  "
                    "unity %.2e  delta %.2e  recorded %10.6f\n",
                    label.c_str(), s.peak, s.at, s.signed_at_peak, s.rms, s.pole_max, s.unity,
                    s.reload_delta, recorded);
        rows.push_back({{"label", label},
                        {"recorded", recorded},
                        {"score",
                         {{"peak", s.peak},
                          {"at", s.at},
                          {"signed_at_peak", s.signed_at_peak},
                          {"rms", s.rms},
                          {"pole_max", s.pole_max},
                          {"unity", s.unity},
                          {"reload_delta", s.reload_delta}}},
                        {"payload", encode(b)}});
    };
    if (record.contains("polished"))
        for (size_t i = 0; i < record["polished"].size(); ++i) {
            const Json& row = record["polished"][i];
            add(row["params"], "polished[" + std::to_string(i) + "]", row.value("peak", 0.0));
        }
    if (record.contains("best") && record["best"].contains("params"))
        add(record["best"]["params"], "walk best", record["best"].value("max", 0.0));
    Json out;
    out["rate"] = rate;
    out["k"] = k;
    out["cap"] = cap;
    out["rows"] = rows;
    std::ofstream(out_path) << out.dump(1) << "\n";
    return 0;
}

BandReport band_report(const Json& record, const Grid& g, double low, double high,
                       const Criterion& criterion) {
    const std::vector<double>& weights = criterion.weights();
    const Payload payload = decode(record.at("payload"));
    std::vector<double> signed_rows(static_cast<size_t>(kGridSize));
    const PayloadScore scored = score_payload(payload, g, nullptr,
                                             criterion.weighted() ? &weights : nullptr,
                                             signed_rows);
    BandReport out;
    out.peak = scored.peak;
    out.at = scored.at;
    out.recorded = record.at("payload_score").at("peak").get<double>();
    out.reproduces = std::abs(scored.peak - out.recorded) <= 1e-6;
    // The grid is sorted by frequency, so the band is one contiguous run whose length is known
    // before any row is built, whatever range the caller names.
    const auto first = std::lower_bound(g.f.begin(), g.f.end(), low);
    const auto last = std::upper_bound(first, g.f.end(), high);
    out.rows.reserve(size_t(last - first));
    for (auto it = first; it != last; ++it) {
        const size_t i = size_t(it - g.f.begin());
        const double weight = criterion.weighted() ? weights[i] : 1.0;
        out.rows.push_back({g.f[i], g.ref[i], g.ref[i] + signed_rows[i], signed_rows[i],
                            weight * signed_rows[i]});
    }
    return out;
}

std::string arg_value(int argc, char** argv, const std::string& name, const std::string& def) {
    for (int i = 1; i + 1 < argc; ++i)
        if (name == argv[i]) return argv[i + 1];
    return def;
}

namespace {
// A field read that never throws on a well-formed JSON document whose value is of the wrong
// type: the schema is ours, the file on disk is not.
bool number_at(const Json& j, const char* key, double& out) {
    const auto it = j.find(key);
    if (it == j.end() || !it->is_number()) return false;
    out = it->get<double>();
    return true;
}
bool text_at(const Json& j, const char* key, std::string& out) {
    const auto it = j.find(key);
    if (it == j.end() || !it->is_string()) return false;
    out = it->get<std::string>();
    return true;
}
}  // namespace

bool read_saved_terms(const Json& score, SavedTerms& terms, std::string& reason) {
    if (!number_at(score, Criterion::kStatisticKey, terms.weighted_sigma) ||
        !number_at(score, "weighted_peak", terms.weighted_peak) ||
        !number_at(score, "criterion", terms.criterion)) {
        reason = "its weighted sigma, weighted peak or criterion is missing or not a number";
        return false;
    }
    if (!(std::isfinite(terms.weighted_sigma) && std::isfinite(terms.weighted_peak) &&
          std::isfinite(terms.criterion) && terms.weighted_sigma >= 0.0 &&
          terms.weighted_peak >= 0.0 && terms.criterion >= 0.0 &&
          terms.weighted_sigma <= terms.weighted_peak + kSavedCriterionToleranceDb)) {
        reason = "its weighted sigma is not a finite share of its weighted peak";
        return false;
    }
    if (std::abs(terms.criterion - terms.weighted_sigma) > kSavedCriterionToleranceDb) {
        reason = "its criterion does not agree with its weighted sigma";
        return false;
    }
    return true;
}

Incumbent criterion_match(const Json& weighting, const Criterion& criterion,
                          std::string& reason) {
    if (!weighting.is_object()) {
        reason = "its weighting is malformed";
        return Incumbent::invalid;
    }
    std::string kind, formula;
    text_at(weighting, "formula", formula);
    if (formula == "p80_nearest_rank_peak_v1" || weighting.contains("percentile_rank") ||
        weighting.contains("percentile_weight") || weighting.contains("peak_weight") ||
        weighting.contains("blend_formula") || weighting.contains("spread_weight") ||
        weighting.contains("variance_weight") || weighting.contains("reference_sigma") ||
        weighting.contains("reference_peak")) {
        reason = "it was scored under a retired criterion";
        return Incumbent::incomparable;
    }
    double phon = 0.0;
    if (weighting.size() != 3 || !text_at(weighting, "kind", kind) || kind.empty() ||
        formula.empty() || !number_at(weighting, "phon", phon) || !std::isfinite(phon)) {
        reason = "its weighting is malformed";
        return Incumbent::invalid;
    }
    if (kind != criterion.kind() || phon != criterion.phon() || formula != Criterion::kFormula) {
        reason = "it was scored under another criterion";
        return Incumbent::incomparable;
    }
    return Incumbent::comparable;
}

IncumbentScore record_score(const std::string& path, const Options& options) {
    IncumbentScore out;
    std::error_code ec;
    // One lookup decides: only a name with nothing at it is a free slot. A directory entry of
    // any other kind - a directory, a dangling symlink, a path whose status cannot be read -
    // is occupied and stays so.
    const std::filesystem::file_type entry = std::filesystem::symlink_status(path, ec).type();
    // `not_found` is reported for a name with nothing at it, with or without an errno; every
    // other outcome, a failed lookup included, names something that is there.
    if (entry == std::filesystem::file_type::not_found) {
        out.reason = "no record at this path";
        return out;
    }
    if (ec || entry != std::filesystem::file_type::regular) {
        out.state = Incumbent::invalid;
        out.reason = "the path is occupied but holds no record file";
        return out;
    }
    std::ifstream in(path);
    if (!in) {
        out.state = Incumbent::invalid;
        out.reason = "the record exists but cannot be read";
        return out;
    }
    const Json record = Json::parse(in, nullptr, false);
    if (!record.is_object() || !record.contains("payload_score") ||
        !record["payload_score"].is_object()) {
        out.state = Incumbent::invalid;
        out.reason = "the record carries no payload score";
        return out;
    }
    const Json& score = record["payload_score"];
    // Complete identity before any comparison: a record fitted to another rate, order, cap,
    // target or fixture is not this run's incumbent whatever its score says.
    double rate = 0.0, order = 0.0, cap = 0.0;
    std::string target, inputs;
    const bool r_ok = number_at(record, "rate", rate);
    const bool k_ok = number_at(record, "k", order);
    const bool c_ok = number_at(record, "cap", cap);
    const bool t_ok = text_at(record, "target", target);
    // The fixture digest is checked only when this run knows its own, so a reader without
    // the measurement file can still rank a record it can otherwise identify.
    const bool f_ok = options.inputs_digest.empty() || text_at(record, "inputs", inputs);
    if (!r_ok || !k_ok || !c_ok || !t_ok || !f_ok) {
        out.state = Incumbent::invalid;
        out.reason = "its rate, order, cap, target or fixture is missing or malformed";
        return out;
    }
    const bool same = rate == options.rate && order == options.k && cap == options.cap &&
                      target == options.target &&
                      (options.inputs_digest.empty() || inputs == options.inputs_digest);
    if (!same) {
        out.state = Incumbent::incomparable;
        out.reason = "it was fitted to another rate, order, cap, target or fixture";
        return out;
    }
    const auto weighting = record.find("weighting");
    if (weighting == record.end()) {
        out.state = Incumbent::incomparable;
        out.reason = "it carries no weighting, so it was scored under another criterion";
        return out;
    }
    out.state = criterion_match(*weighting, options.criterion, out.reason);
    if (out.state != Incumbent::comparable) return out;

    SavedTerms terms;
    if (!read_saved_terms(score, terms, out.reason)) {
        out.state = Incumbent::invalid;
        return out;
    }
    out.value = terms.weighted_sigma;
    return out;
}

bool write_result(const Options& o, const Result& best) {
    Json out;
    out["rate"] = o.rate;
    out["k"] = o.k;
    out["cap"] = o.cap;
    out["target"] = o.target;
    out["start_mode"] = o.start_mode;
    if (!o.inputs_digest.empty()) out["inputs"] = o.inputs_digest;
    out["route"] = o.route;
    if (!o.build_digest.empty()) out["build"] = o.build_digest;
    out["seed_params"] = {{"base_seed", o.base_seed}, {"start_offset", o.start_offset}};
    if (!o.argv_line.empty()) out["argv"] = o.argv_line;
    out["stage"] = o.stage;
    // A cross-order seed names the donor, the reduction and both orders; a reader that
    // expects a same-order continuation refuses it instead of resuming a model it does not
    // carry. A same-order continuation names its record by path and bytes; a cold run says
    // so.
    if (!o.seed_from.empty() && !o.seed_from_digest.empty() && best.seed == "reduced") {
        const std::filesystem::path here = std::filesystem::absolute(o.out).parent_path();
        out["init"] = {
            {"kind", "reduced"},
            {"policy", o.seed_policy},
            {"path", std::filesystem::relative(std::filesystem::absolute(o.seed_from), here).string()},
            {"digest", o.seed_from_digest},
            {"source_k", o.seed_from_k},
            {"source_cap", o.seed_from_cap}};
    }
    else if (!o.init.empty() && !o.init_digest.empty()) {
        // Relative to the record's own directory: a walker resolves it from there.
        const std::filesystem::path here = std::filesystem::absolute(o.out).parent_path();
        out["init"] = {{"path", std::filesystem::relative(std::filesystem::absolute(o.init), here).string()},
                       {"digest", o.init_digest},
                       {"source_route", o.init_source_route}};
    }
    else
        out["init"] = nullptr;
    // Written only when the winner's seed differs from the request's own mode, so every
    // record that predates the routes stays byte-identical.
    if (!best.seed.empty() && best.seed != o.start_mode && best.seed != "init")
        out["seed"] = best.seed;
    out["best"] = {{"peak", best.score.peak},
                   {"at", best.score.at},
                   {"rms", best.score.rms},
                   {"signed_at_peak", best.score.signed_at_peak},
                   {"start", best.start},
                   {"pole_max", best.pole_max},
                   {"params", best.params}};
    out["payload"] = encode(best.bytes);
    out["payload_score"] = {{"peak", best.payload.peak},
                            {"at", best.payload.at},
                            {"rms", best.payload.rms},
                            {"reload_delta", best.payload.reload_delta},
                            {"weighted_peak", best.payload.weighted_peak},
                            {Criterion::kStatisticKey, best.payload.weighted_sigma},
                            {"criterion", o.criterion.of(best.payload)}};
    out["phase_score"] = {{"loss", best.phase.loss},
                          {"err_100", best.phase.err_100},
                          {"err_1k", best.phase.err_1k},
                          {"err_10k", best.phase.err_10k},
                          {"gd_low", best.phase.gd_low},
                          {"gd_mid", best.phase.gd_mid},
                          {"gd_high", best.phase.gd_high},
                          {"gd_top", best.phase.gd_top}};
    out["weighting"] = {{"kind", o.criterion.kind()},
                        {"phon", o.criterion.phon()},
                        {"formula", Criterion::kFormula}};
    // Written through a temporary: an interrupted run must leave the previous
    // record or none, never a half-written one, and a record that did not land
    // must not raise the bar for the next attempt.
    const std::string tmp = o.out + ".tmp";
    {
        std::ofstream file(tmp);
        file << out.dump(1) << "\n";
        file.close();
        if (!file) {
            std::fprintf(stderr, "record: cannot write %s\n", tmp.c_str());
            std::remove(tmp.c_str());
            return false;
        }
    }
    if (std::rename(tmp.c_str(), o.out.c_str()) != 0) {
        std::fprintf(stderr, "record: cannot replace %s\n", o.out.c_str());
        std::remove(tmp.c_str());
        return false;
    }
    return true;
}

PublishResult publish(const Options& o, Record& record, const Result& r) {
    std::lock_guard<std::mutex> held(record.mutex);
    const double peak = o.criterion.of(r.payload);
    // This invocation's writes tie by the same key the sink reduces with, so the
    // retained file and the reported winner cannot disagree. Against a record loaded
    // from disk only the exported peak counts, since its round is not this run's.
    bool wins = peak < record.best_peak;
    if (!wins && record.written_start && peak == record.best_peak) {
        const int round = r.last_model_improving_round;
        wins = r.start < *record.written_start ||
               (r.start == *record.written_start && record.written_round &&
                round < *record.written_round);
    }
    if (!wins) return PublishResult::kept;
    // A stage record is written once per invocation: a file this run did not write belongs
    // to another run and is never replaced; one it wrote is its own to improve.
    if (o.stage > 0 && !record.written_start && std::filesystem::exists(o.out)) {
        std::fprintf(stderr, "record: %s exists; stage records are written once\n", o.out.c_str());
        return PublishResult::failed;
    }
    if (!write_result(o, r)) return PublishResult::failed;
    record.best_peak = peak;
    record.written_start = r.start;
    record.written_round = r.last_model_improving_round;
    return PublishResult::written;
}

// The Jacobian against centred differences, then the worst entry against an
// independent anchored reference in long double.  Returns 0 for a pass, 1 for a
// non-finite or out-of-tolerance comparison, 2 when nothing could be judged.
int check_jacobian(const Options& o, const Grid& g, double seed_radius) {
    Workspace w(o.k, size_t(kGridSize));
    Eigen::VectorXd p = Eigen::VectorXd::Zero(4 * o.k + 1);
    std::mt19937 rng(7);
    std::vector<Pole> poles = baseline_of(o).poles_for(3);
    if (seed_radius > 0.0)
        for (auto& pl : poles) pl.radius = seed_radius;
    long seed_rank = -1, seed_pivots = -1;
    if (!o.init.empty()) {
        p = init_params(load_json(o.init), size_t(p.size()));
    } else {
        Bank(o.k, o.cap).place(poles, p);
        solve_numerators(p, o.k, o.cap, g, w);
        seed_rank = long(w.qr.rank());
        seed_pivots = long(w.qr.nonzeroPivots());
    }
    if (seed_rank >= 0) {
        double num_max = 0.0;
        for (int t = 0; t < o.k; ++t)
            num_max = std::max(num_max, std::max(std::abs(p[2 * o.k + t]), std::abs(p[3 * o.k + t])));
        std::printf("  seed solve: qr rank %ld, nonzero pivots %ld, largest numerator %.6e\n",
                    seed_rank, seed_pivots, num_max);
    }
    residual(p, o.k, o.cap, g, w, true, nullptr, nullptr, nullptr, nullptr, false);
    // Two step sizes agree only where the quotient has reached the derivative, and
    // only those entries judge the analytic column: a dB residual across a near-null
    // magnitude has no bounded slope, so slope never excuses an entry.
    const double kTol = 1e-6;
    // The reference compares two precisions of one formula, so its gate is looser
    // than the difference-quotient agreement test: it governs the derivative
    // verdict, while kTol only decides whether a quotient has settled.
    const double kRefTol = 1e-5;
    const double kStep = 1e-7;
    const Eigen::Index rows = w.r.size();
    Eigen::VectorXd q = p, fd1(rows), fd2(rows);
    auto centered = [&](int j, double step, Eigen::VectorXd& fd) {
        q = p;
        q[j] += step;
        residual(q, o.k, o.cap, g, w, false, nullptr, nullptr, nullptr, nullptr, false);
        fd = w.r;
        q[j] -= 2.0 * step;
        residual(q, o.k, o.cap, g, w, false, nullptr, nullptr, nullptr, nullptr, false);
        fd -= w.r;
        fd /= 2.0 * step;
    };
    double worst = 0.0;
    int worst_col = -1, worst_row = -1;
    long agreed = 0, unresolved = 0, nonfinite = 0, columns_unresolved = 0;
    std::vector<long> over(size_t(p.size()), 0);
    for (int j = 0; j < int(p.size()); ++j) {
        centered(j, kStep, fd1);
        centered(j, kStep / 2.0, fd2);
        long unclear = 0;
        for (Eigen::Index i = 0; i < rows; ++i) {
            const double a = w.jac(i, j);
            if (!std::isfinite(a) || !std::isfinite(fd1[i]) || !std::isfinite(fd2[i])) {
                ++nonfinite;
                continue;
            }
            if (!(std::abs(fd1[i] - fd2[i]) <=
                  kTol * (1.0 + std::max(std::abs(fd1[i]), std::abs(fd2[i]))))) {
                ++unresolved;
                ++unclear;
                continue;
            }
            ++agreed;
            const double ratio = std::abs(a - fd2[i]) / (kTol * (1.0 + std::abs(fd2[i])));
            if (ratio > worst) {
                worst = ratio;
                worst_col = j;
                worst_row = int(i);
            }
            if (ratio > 1.0) ++over[size_t(j)];
        }
        if (unclear) ++columns_unresolved;
    }
    residual(p, o.k, o.cap, g, w, false, nullptr, nullptr, nullptr, nullptr, false);
    std::printf("jacobian check: worst %.3e of tolerance at column %d row %d"
                "  (%ld agreed, %ld unresolved, %ld non-finite)\n",
                worst, worst_col, worst_row, agreed, unresolved, nonfinite);
    for (size_t j = 0; j < size_t(p.size()); ++j)
        if (over[j]) std::printf("  column %zu: %ld over tolerance\n", j, over[j]);
    std::printf("  %ld columns carry unresolved entries\n", columns_unresolved);
    // The verdict: every entry against the anchored reference, built in long double
    // from the parameters themselves, so no entry is judged by a quotient.
    using LD = std::complex<long double>;
    struct SectionTerms {
        LD a1 = LD(0.0L, 0.0L);
        LD a2 = LD(0.0L, 0.0L);
        LD den = LD(1.0L, 0.0L);
        LD num = LD(0.0L, 0.0L);
    };
    const LD cap_l = LD(o.cap), cap2_l = cap_l * cap_l;
    // The denominator pair depends on the parameters and the section alone, so it
    // is prepared once and only the grid powers vary per row.
    std::vector<SectionTerms> anchor_terms(size_t(o.k)), terms(size_t(o.k));
    for (int t = 0; t < o.k; ++t) {
        const LD a1 = cap_l * (1.0L + LD(p[o.k + t])) * LD(p[t]);
        const LD a2 = cap2_l * LD(p[o.k + t]);
        anchor_terms[size_t(t)].a1 = terms[size_t(t)].a1 = a1;
        anchor_terms[size_t(t)].a2 = terms[size_t(t)].a2 = a2;
    }
    auto fill_row = [&](size_t i, std::vector<SectionTerms>& out, double& parts) {
        const LD z(g.q[i].real(), g.q[i].imag());
        const LD z2(g.q2[i].real(), g.q2[i].imag());
        LD h((long double)p[4 * o.k], 0.0L);
        parts = std::abs(double(p[4 * o.k]));
        for (int t = 0; t < o.k; ++t) {
            out[size_t(t)].den = 1.0L + out[size_t(t)].a1 * z + out[size_t(t)].a2 * z2;
            out[size_t(t)].num = LD(p[2 * o.k + t]) * z + LD(p[3 * o.k + t]) * z2;
            const LD piece = out[size_t(t)].num / out[size_t(t)].den;
            h += piece;
            parts += double(std::abs(piece));
        }
        return h;
    };
    double parts_anchor = 0.0;
    const LD h_anchor = fill_row(g.anchor, anchor_terms, parts_anchor);
    auto slope = [&](const std::vector<SectionTerms>& e, size_t i, int col) -> LD {
        const LD z(g.q[i].real(), g.q[i].imag());
        const LD z2(g.q2[i].real(), g.q2[i].imag());
        if (col == 4 * o.k) return LD(1.0L, 0.0L);
        const int s = col % o.k;
        const SectionTerms& t = e[size_t(s)];
        if (col == 2 * o.k + s) return z / t.den;
        if (col == 3 * o.k + s) return z2 / t.den;
        const LD dnum = t.num / (t.den * t.den);
        if (col == s) return -dnum * z * cap_l * (1.0L + LD(p[o.k + s]));
        return -dnum * (cap_l * LD(p[s]) * z + cap2_l * z2);
    };
    std::vector<LD> d_anchor(size_t(p.size()));
    for (int j = 0; j < int(p.size()); ++j)
        d_anchor[size_t(j)] = slope(anchor_terms, g.anchor, j) / h_anchor;
    double ref_worst = -1.0;
    double ref_want = 0.0, ref_h = 0.0;
    long ref_fail = 0, ref_checked = 0;
    int ref_col = -1, ref_row = -1;
    double cond_worst = 0.0;
    int cond_row = -1;
    for (int i = 0; i < kGridSize; ++i) {
        double parts = 0.0;
        const LD h = fill_row(size_t(i), terms, parts);
        const double cond = parts / std::max(double(std::abs(h)), 1e-300);
        if (cond > cond_worst) {
            cond_worst = cond;
            cond_row = i;
        }
        for (int j = 0; j < int(p.size()); ++j) {
            const LD d_row = slope(terms, size_t(i), j);
            const double want = double((LD(kLogScale) * (d_row / h - d_anchor[size_t(j)])).real());
            const double have = w.jac(i, j);
            if (!std::isfinite(want) || !std::isfinite(have)) {
                ++nonfinite;
                continue;
            }
            ++ref_checked;
            const double ratio = std::abs(have - want) / (kRefTol * (1.0 + std::abs(want)));
            if (ratio > ref_worst) {
                ref_worst = ratio;
                ref_col = j;
                ref_row = i;
                ref_want = want;
                ref_h = double(std::abs(h));
            }
            if (ratio > 1.0) ++ref_fail;
        }
    }
    std::printf("  reference: worst %.3e of tolerance at column %d row %d (%.0f Hz)"
                "  %ld of %ld entries over tolerance  |H| %.6e / %.6e\n",
                ref_worst, ref_col, ref_row, ref_row >= 0 ? g.f[size_t(ref_row)] : 0.0,
                ref_fail, ref_checked, ref_h, double(std::abs(h_anchor)));
    if (ref_row >= 0) {
        fill_coeffs(p, o.k, o.cap, w.coeff);
        const size_t row = size_t(ref_row);
        const Complex h_double =
            at(p, o.k, o.cap, w.coeff, g.q[row], g.q2[row], nullptr);
        std::printf("  worst entry: analytic %.9e  reference %.9e  |H| double %.6e"
                    " long double %.6e\n",
                    w.jac(ref_row, ref_col), ref_want, std::abs(h_double), ref_h);
    }
    if (cond_row >= 0)
        std::printf("  conditioning: worst (|direct| + sum|num/den|) / |H| %.3e at row %d (%.0f Hz)\n",
                    cond_worst, cond_row, g.f[size_t(cond_row)]);
    int rc = 0;
    if (nonfinite != 0 || ref_worst > 1.0) rc = 1;
    else if (ref_checked == 0) rc = 2;
    std::printf("  residual rms %.6f peak %.6f dB  %s\n",
                std::sqrt(w.r.squaredNorm() / w.r.size()), w.r.cwiseAbs().maxCoeff(),
                rc == 0 ? "ok" : (rc == 2 ? "inconclusive" : "FAIL"));
    return rc;
}

// The tap recurrence against a direct per-frequency sum, at every grid row.
int check_fir(int rate, const std::vector<double>& taps, const Grid& fir) {
    double sum = 0.0, worst = 0.0;
    for (double t : taps) sum += std::abs(t);
    const double bound = 1e-13 * sum;
    bool failed = false;
    for (int i = 0; i < kGridSize; ++i) {
        Complex direct(0.0, 0.0);
        for (size_t t = 0; t < taps.size(); ++t)
            direct += taps[t] * std::polar(1.0, -2.0 * M_PI * t * fir.f[size_t(i)] / rate);
        const double diff = std::abs(fir.h[size_t(i)] - direct);
        if (!std::isfinite(diff)) failed = true;
        else worst = std::max(worst, diff);
    }
    const bool ok = !failed && std::isfinite(worst) && std::isfinite(bound) && worst <= bound;
    std::printf("fir check %d Hz: worst |recurrence - direct| %.3e, bound %.3e  %s\n", rate,
                worst, bound, ok ? "ok" : "FAIL");
    return ok ? 0 : 1;
}

}  // namespace diracfit
