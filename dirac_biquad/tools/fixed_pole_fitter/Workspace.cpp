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

#include "Workspace.h"

#include <algorithm>
#include <stdexcept>

namespace diracfit {

Workspace::Workspace(int sections, size_t grid, size_t normal_tile_rows)
    : k(sections),
      np(size_t(4 * sections + 1)),
      tile_rows(normal_tile_rows),
      ldlt(long(4 * sections)),
      qr(2 * long(grid), 2 * long(sections) + 1) {
    if (tile_rows == 0) throw std::invalid_argument("a normal-equation tile needs rows");
    jac.resize(grid, np);
    tall.resize(2 * grid, 2 * sections + 1);
    tall.col(0).head(long(grid)).setOnes();
    tall.col(0).tail(long(grid)).setZero();
    tall_b.resize(2 * grid);
    jtj.resize(np - 1, np - 1);
    r.resize(grid);
    trial_r.resize(grid);
    percentile_magnitudes.resize(grid);
    wr.resize(grid);
    weight.resize(grid);
    sqrt_weight.resize(grid);
    grad.resize(np - 1);
    step.resize(np - 1);
    trial.resize(np);
    dscale.resize(np - 1);
    dh.resize(np);
    dh0.resize(np);
    corr.resize(np);
    free_idx.reserve(np);
    coeff.a1.resize(sections);
    coeff.a2.resize(sections);
    coeff.g1.resize(sections);
    damped.resize(np - 1, np - 1);
    x.resize(2 * sections + 1);
    best_params.resize(np);
    // The tiles partition the grid; each owns its weighted Jacobian, residual and partials,
    // and its packing space, so a sweep never allocates and two workers never share a buffer.
    const size_t tiles = grid / tile_rows + (grid % tile_rows != 0 ? 1 : 0);
    jf_tile.resize(tiles);
    wr_tile.resize(tiles);
    gram_tile.resize(tiles);
    grad_tile.resize(tiles);
    gram_blocking_tile.resize(tiles);
    for (size_t t = 0; t < tiles; ++t) {
        const long rows = long(std::min(tile_rows, grid - t * tile_rows));
        jf_tile[t].resize(rows, long(np - 1));
        wr_tile[t].resize(rows);
        gram_tile[t].resize(long(np - 1), long(np - 1));
        grad_tile[t].resize(long(np - 1));
        gram_blocking_tile[t] = std::make_unique<GramBlocking>(long(np - 1), long(np - 1), rows,
                                                              1, true);
        gram_blocking_tile[t]->allocateAll();
    }
}

}  // namespace diracfit
