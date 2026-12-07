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

#ifndef DIRACFIT_INPUTS_H
#define DIRACFIT_INPUTS_H

#include <string>
#include <utility>
#include <vector>

#include <Eigen/Dense>
#include <nlohmann/json.hpp>

#include "Grid.h"

namespace diracfit {

using Json = nlohmann::json;

Json load_json(const std::string& path);

// A content digest for a file, so a seed names the bytes it was, not the path it sat
// at. FNV-1a is a checksum, not a signature: it catches a swapped or edited artifact,
// and nothing here defends against one crafted to collide.
std::string bytes_digest(const std::string& bytes);
std::string content_digest(const std::string& path);

// One read of a JSON file: the bytes, the digest of exactly those bytes, and the document
// they carry. A caller that binds a record to a fixture compares the digest and scores the
// document from the same read, so the two can never come from different files. It is not a
// record reader: the bank and the inputs file are read through it too.
class JsonFile {
  public:
    static JsonFile read(const std::string& path);

    const std::string& bytes() const noexcept { return bytes_; }
    const std::string& digest() const noexcept { return digest_; }
    const Json& json() const noexcept { return json_; }

  private:
    JsonFile(std::string bytes, std::string digest, Json json)
        : bytes_(std::move(bytes)), digest_(std::move(digest)), json_(std::move(json)) {}

    std::string bytes_;
    std::string digest_;
    Json json_;
};

// The 4k+1 coefficients an initializer carries, under either key it may use.
Eigen::VectorXd init_params(const Json& init, size_t np);

// The FIR stage's impulse response and the hdsound stage's sampled curve, taken from
// the measurement file. Nothing else in the tree may supply either.
struct Measured {
    std::vector<double> taps;
    std::vector<Complex> hd;
};

std::vector<double> taps_of(const Json& bank, int rate);

std::vector<Complex> captured(const Json& capture, int rate);

Measured measured(const Json& inputs, int rate);

// `which`: "sum" is the FIR added to the captured curve, which the module drives with
// the FIR's own delayed input; "fir" and "hd" are its two terms.
Grid make_grid(int rate, const std::vector<double>& taps, const std::vector<Complex>& hd,
               const std::string& which);

}  // namespace diracfit

#endif  // DIRACFIT_INPUTS_H
