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

#ifndef DIRACFIT_WORKSPACE_H
#define DIRACFIT_WORKSPACE_H

#include <cstddef>
#include <memory>
#include <vector>

#include <Eigen/Dense>

#include "Grid.h"

namespace diracfit {

struct Coefficients {
    Eigen::VectorXd a1, a2, g1;
};

// The normal-equation product's packing buffers, owned by the workspace.
using GramBlocking = Eigen::internal::gemm_blocking_space<Eigen::ColMajor, double, double,
                                                          Eigen::Dynamic, Eigen::Dynamic,
                                                          Eigen::Dynamic>;
using GramProduct = Eigen::internal::general_matrix_matrix_product<
    Eigen::Index, double, Eigen::RowMajor, false, double, Eigen::ColMajor, false,
    Eigen::ColMajor, 1>;

// The Jacobian is stored row-major: a worker sweeps a contiguous band of rows, so its writes
// stay sequential in memory instead of striding across every column.
using JacobianMatrix = Eigen::Matrix<double, Eigen::Dynamic, Eigen::Dynamic, Eigen::RowMajor>;

// The rows one normal-equation tile covers unless a caller chooses otherwise. It is a
// workspace setting, never a property of the worker count, so a tile's arithmetic and the
// merge order stay the same however many workers run.
constexpr size_t kDefaultNormalTileRows = 512;

// Every buffer the model, the residual and the polish touch, sized once.
struct Workspace {
    int k = 0;
    size_t np = 0;
    const size_t tile_rows;  // rows per normal-equation tile
    JacobianMatrix jac;    // grid x params, row-major
    Eigen::MatrixXd tall;  // 2 * grid x params, the fixed-pole least squares
    Eigen::VectorXd tall_b;  // 2 * grid, its right-hand side
    Eigen::MatrixXd jtj;   // free x free
    Eigen::VectorXd r;     // grid, the accepted model's residual
    Eigen::VectorXd trial_r; // grid, the candidate model's residual
    std::vector<double> percentile_magnitudes;  // grid, the magnitudes one selection ranks
    Eigen::VectorXd wr;    // grid
    Eigen::VectorXd grad;  // free
    Eigen::VectorXd step;  // free
    Eigen::VectorXd trial; // params
    Eigen::VectorXd dscale;
    Eigen::VectorXd weight;  // grid
    Eigen::VectorXd lawson;  // grid, Lawson's factor alone: the weight is rebuilt from it
    Eigen::VectorXd sqrt_weight;  // grid, its square roots
    std::vector<Complex> dh;   // params
    std::vector<Complex> dh0;  // params
    std::vector<double> corr;  // params, the anchor's Jacobian column
    std::vector<int> free_idx;
    Coefficients coeff;       // the sections' coefficient pairs
    Eigen::MatrixXd damped;   // free x free, the damped normal equations
    Eigen::LDLT<Eigen::MatrixXd> ldlt;
    Eigen::ColPivHouseholderQR<Eigen::MatrixXd> qr;
    Eigen::VectorXd x;            // 2k+1, the fixed-pole least squares solution
    Eigen::VectorXd best_params;  // params
    // One entry per tile: that tile's weighted Jacobian, weighted residual, and the partial
    // products it yields, plus its own packing space so no worker shares one.
    std::vector<Eigen::MatrixXd> jf_tile;      // tile x free params
    std::vector<Eigen::VectorXd> wr_tile;      // tile
    std::vector<Eigen::MatrixXd> gram_tile;    // free x free, partial
    std::vector<Eigen::VectorXd> grad_tile;    // free, partial
    std::vector<std::unique_ptr<GramBlocking>> gram_blocking_tile;

    Workspace(int sections, size_t grid, size_t normal_tile_rows = kDefaultNormalTileRows);
};

}  // namespace diracfit

#endif  // DIRACFIT_WORKSPACE_H
