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

// The fitter's core, as one owner per purpose: options, the seed and its polish, the
// finished model, and the single publication path. Routes call these; the runner
// owns the record and the output path.
#ifndef DIRACFIT_FITTER_H
#define DIRACFIT_FITTER_H

#include <cstdint>
#include <functional>
#include <limits>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include <Eigen/Dense>
#include <nlohmann/json.hpp>

#include "Bank.h"
#include "FitRoute.h"
#include "Seed.h"
#include "Grid.h"
#include "Inputs.h"
#include "Payload.h"
#include "Criterion.h"
#include "Result.h"
#include "RowPool.h"
#include "Workspace.h"

namespace diracfit {

struct Options {
    int rate = 44100;
    int k = 16;
    double cap = 0.9976;
    std::string target = "product";
    int starts = 64;
    int rounds = 12;
    int iters = 100;
    std::string out = "fit-cxx.json";
    std::string init;
    std::vector<double> init_values;  // a seed already read and verified
    // What this run optimises: the per-row weighting and the blend of the error's percentile
    // against its peak. Its weights are the ones the solve uses, so no second factor can drift
    // from it.
    Criterion criterion;
    double init_cap = 0.9976;
    double init_cap_explicit = 0.0;  // non-zero only when --init-cap was given
    Continuation continuation = Continuation::kModel;  // how a record seed enters a start
    bool ranked = false;     // a ranked run demands a seed manifest, not a claim
    std::string route;
    std::string start_mode = "random";
    std::string inputs_digest;  // the measurement file this result was fitted to
    std::string init_digest;    // the seed record's bytes, empty for a cold run
    std::string init_source_route;  // the route recorded by the verified same-order seed
    std::string argv_line;      // the command that produced the record
    std::string build_digest;
    int stage = 0;              // 0 is the request's own run; later stages are the ladder's
    int ladder_stages = 0;      // requested stages, so every path this run may write is known   // the binary that produced it, so argv alone is not the claim
    int start_offset = 0;
    std::uint32_t base_seed = 1234u;
    bool grow = false;
    // How auto-max escalates: 0 off, 1 doubles iters per ladder stage, 2 walks the
    // base budget and doubles iters, then rounds, only when a stage stalls.
    int auto_max = 0;
    // A benchmark replays this fixed schedule instead of the adaptive ladder: every rung
    // runs whatever the rung before it published, so a route's budget never depends on
    // whether its own last rung produced an admissible candidate.
    std::vector<FitBudget> benchmark;
    // Keep the seeded poles and move only the numerators: the fixed-pole floor needs the
    // best numerator those poles admit, and a run that also moved the poles would answer a
    // different question than the one the bracket asks.
    bool freeze_poles = false;
    // How many times a failed export may restart this plan cold at a tighter pole cap;
    // zero disables tightening.
    int export_cap_retries = 1;
    // The donor a reduced seed descends from: its path and bytes for the record, its order
    // and cap for the reduction, and the coefficients the runner read once and verified.
    // `seed_from` is empty unless this run descends from another order.
    std::string seed_from;
    std::string seed_from_digest;
    std::string seed_policy;
    int seed_from_k = 0;
    double seed_from_cap = 0.0;
    std::vector<double> seed_from_values;
    // The polish reports the best model it reaches at every improving round, with that
    // round's one-based index and the placement label the start was seeded under.
    std::function<void(int, const Eigen::VectorXd&, std::string_view)> on_round;

    // Back to a cold run at the cap this plan carries: no seed, no donor, no lineage.
    void clear_seed();
};

// One owner for publication: it holds the bar, replaces the record only when a
// candidate beats it and the write landed, and never lets two callers race.
struct Record {
    std::mutex mutex;
    double best_peak = std::numeric_limits<double>::infinity();
    std::optional<int> written_start;   // set only by this invocation's writes
    std::optional<int> written_round;   // the round of the model last written here
};

enum class PublishResult { written, kept, failed };

// A route's view of a request: the algorithm fields, and only those.
Options options_of(const FitRequest& request);

// The route-agnostic baseline placement, configured from the request's own choices. One
// owner for it, so a route never re-derives which mode its start mode names; the mode
// overload exists for a route that pins its own placement instead.
RandomSeed baseline_of(const Options& o);
RandomSeed baseline_of(const Options& o, RandomSeed::Mode mode);

int host_workers();

// The seeded multi-start loop every Lawson-family route shares: the route chooses
// its options, this owns the scheduling, the reduction and the checkpoints.
// Numerator-only solve for a fixed pole placement, which is the step every
// linearised route needs before the engine polishes its seed.
void solve_numerators(Eigen::VectorXd& p, int k, double cap, const Grid& g, Workspace& w);

// The one implementation of the fixed-pole least squares over the first `cols` columns of
// `w.tall` and `w.tall_b`: the leading block the rank threshold allows is solved into
// `w.x`, and the rank actually used is returned. A caller that assembles its own basis
// (the reduction) reaches the same solve through this rather than a second copy of it.
Eigen::Index solve_numerator_system(Workspace& w, Eigen::Index cols);

// The round-boundary weight update every polish applies: Lawson's running product of each
// row's residual share of `peak`, then mean-normalised. Exported so the harness drives this
// rule rather than a copy of it.
void reweight(Eigen::VectorXd& weight, const Eigen::VectorXd& r, double peak);

// The per-row weight the normal equations are built with: the criterion's factor exactly once,
// times Lawson's factor. Separate from the polish so the property can be checked directly.
Eigen::VectorXd weight_of(const std::vector<double>& row_weights, const Eigen::VectorXd& lawson);

// The larger pole radius of a denominator pair: the cap invariant on the parameterisation is
// stated through it, so it is part of the model's own algebra rather than a local helper.
double pole_radius(double a1, double a2);

// The one owner of the scheduling decision: with fewer chains than workers every
// chain's rows are swept by the whole pool, so the pool is worth creating; with more,
// the chains take a worker each and no sweep is shared. One worker has nothing to share.
bool uses_row_pool(const Options& o, int workers);

// The one pass that measures a residual vector: the peak pair, the error at the criterion's
// percentile rank, the weighted peak and, when `loss_weights` is given, the weighted sum of
// squares a step is accepted on. `magnitudes` is the caller's buffer, one entry per row, that
// the percentile is selected from. The rows are read in order, so this is the serial scorer
// every trajectory was fitted under, now also the pooled one -- a caller never re-reads the
// rows it just wrote.
ResidualScore score_rows(const Grid& g, const Eigen::VectorXd& r, std::span<double> magnitudes,
                         const std::vector<double>* criterion_weights = nullptr,
                         const Eigen::VectorXd* loss_weights = nullptr);

// The anchored dB residual at `p`, into `dest` (the accepted vector by default), with its
// Jacobian into `w.jac` when `want_jac`. Measured in the same call when `scoring` is asked
// for, so scoring a trial costs no second sweep.
ResidualScore residual(const Eigen::VectorXd& p, int k, double cap, const Grid& g, Workspace& w,
                       bool want_jac, Eigen::VectorXd* dest = nullptr, RowPool* pool = nullptr,
                       const std::vector<double>* criterion_weights = nullptr,
                       const Eigen::VectorXd* loss_weights = nullptr, bool measure = true);

Score score(const Eigen::VectorXd& p, int k, double cap, const Grid& g, Workspace& w,
            RowPool* pool = nullptr, const std::vector<double>* criterion_weights = nullptr);

// The weighted normal equations from the Jacobian and residual already in the workspace: the
// tiles' partial products, merged in tile order, so the system never depends on the workers.
void assemble_normal(Workspace& w, size_t nfree, RowPool* pool);

// The shipped form of a finished model: its residual, score, parameters, payload and its
// exported score. The sweep happens here, so the residual the reload comparison reads always
// belongs to the model being exported. The criterion comes in because it owns the weights
// and the blend.
void finalize(const Eigen::VectorXd& p, int k, double cap, const Grid& g, Workspace& w,
              const Criterion& criterion, Result& r, RowPool* pool = nullptr);

Result run_start(const Options& o, const Grid& g, int start, Workspace& w, RowPool* pool,
                 const Seed* seed);

Result run_grow(const Options& o, const Grid& g, RowPool* pool);

PublishResult publish(const Options& o, Record& record, const Result& r);

// The bar a previous run left, in the metric this run promotes on. One reader, four states,
// so a caller never has to invent a meaning for an unreadable or foreign record.
enum class Incumbent { missing, comparable, incomparable, invalid };

struct IncumbentScore {
    Incumbent state = Incumbent::missing;
    double value = 0.0;  // meaningful only when comparable
    std::string reason;
};

IncumbentScore record_score(const std::string& path, const Options& options);

// One record's weighting block read against one criterion, in the reader's own states: a block
// under another criterion, formula or rank is incomparable, a malformed or retired block is
// invalid, and only a current block over matching settings is comparable. `reason` says what
// the state means, so both the reader and the harness report one wording.
Incumbent criterion_match(const Json& weighting, const Criterion& criterion,
                          std::string& reason);

// The saved terms a current record's criterion is rebuilt from: the percentile, the peak it was
// blended with, and the scalar that blend produced. Read and validated here so the reader and
// the harness refuse the same malformed record; `reason` says what is wrong when it is.
struct SavedTerms {
    double p80 = 0.0;
    double peak = 0.0;
    double criterion = 0.0;
};

bool read_saved_terms(const Json& score, const Criterion& criterion, SavedTerms& terms,
                      std::string& reason);

// The exported doubles, unity at the anchor, after a JSON round trip held to the model they
// were normalized from; `w` supplies the section coefficients the parameters map through.
Payload payload_of(const Eigen::VectorXd& p, int k, double cap, const Grid& g, Workspace& w);

// The score of an exported payload under an optional per-row weighting: the one row scorer
// the fitter and the harness both read, so a record's figures cannot come from two loops.
// `magnitudes` is the caller's buffer, one entry per grid row.
PayloadScore score_payload(const Payload& b, const Grid& g, std::span<double> magnitudes,
                           const Eigen::VectorXd* model_err = nullptr,
                           const std::vector<double>* weights = nullptr,
                           std::span<double> signed_rows = {});

// How closely a record's stated criterion must rebuild from its own terms: a tolerance on two
// readings of the same decoded doubles, not a fit tolerance.
constexpr double kSavedCriterionToleranceDb = 1e-9;

bool write_result(const Options& o, const Result& best);

int replay_record(const Json& record, int rate, const Grid& g, const std::string& out_path);

// One row of a band report, in the order the table prints it: the grid frequency, the target
// there, and the payload's reading against that target, plain and weighted.
struct BandRow {
    double hz = 0.0;
    double target_db = 0.0;
    double payload_db = 0.0;
    double signed_db = 0.0;
    double weighted_db = 0.0;
};

// The rows a band report carries and the peak it states. The rows are the scorer's own
// residuals, so no second evaluation of the target or the bank lives in a reader, and the peak
// is the whole grid's, so a narrow band cannot claim a smaller number than the record.
struct BandReport {
    bool reproduces = false;
    double peak = 0.0;
    double at = 0.0;
    double recorded = 0.0;
    std::vector<BandRow> rows;
};

BandReport band_report(const Json& record, const Grid& g, double low, double high,
                       const Criterion& criterion);

int check_jacobian(const Options& o, const Grid& g, double seed_radius);

int check_fir(int rate, const std::vector<double>& taps, const Grid& fir);

std::string arg_value(int argc, char** argv, const std::string& name, const std::string& def);

}  // namespace diracfit

#endif  // DIRACFIT_FITTER_H
