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

#include "SignatureRun.h"

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <system_error>
#include <utility>
#include <vector>

#include "FixedFitPlan.h"
#include "FixedPoleRoute.h"
#include "FixedRunner.h"
#include "Inputs.h"
#include "Payload.h"
#include "Sha256.h"

namespace diracfit {

namespace {

bool ReadBytes(const std::filesystem::path& path, std::string& bytes) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        std::fprintf(stderr, "inputs: cannot open %s\n", path.c_str());
        return false;
    }
    bytes.assign((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return true;
}

// A staging directory of this invocation's own, so two runs never share a record, a stage
// file or the artifact's temporary.
std::filesystem::path MakeStaging(const std::filesystem::path& out) {
    std::string pattern = (out / ".run.XXXXXX").string();
    std::vector<char> buffer(pattern.begin(), pattern.end());
    buffer.push_back('\0');
    if (mkdtemp(buffer.data()) == nullptr) return {};
    return std::filesystem::path(buffer.data());
}

}  // namespace

SignatureRun::SignatureRun(std::filesystem::path home) : home_(std::move(home)) {}

bool SignatureRun::ReadMeasurement() {
    std::string bytes;
    if (!ReadBytes(home_ / "inputs.json", bytes)) return false;
    inputs_sha256_ = sha256_hex(bytes);
    if (inputs_sha256_ != fixed::kInputsSha256) {
        std::fprintf(stderr,
                     "inputs: %s does not hash to the measured file (%s measured, %s on disk)\n",
                     (home_ / "inputs.json").c_str(), fixed::kInputsSha256,
                     inputs_sha256_.c_str());
        return false;
    }
    try {
        measurement_ = nlohmann::json::parse(bytes);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "inputs: not readable JSON: %s\n", e.what());
        return false;
    }
    inputs_digest_ = bytes_digest(bytes);
    std::printf("inputs sha256 %s  digest %s\n", inputs_sha256_.c_str(), inputs_digest_.c_str());
    return true;
}

bool SignatureRun::FitRate(int rate, nlohmann::json& design) {
    const std::string label = std::to_string(rate);
    std::printf("== %s Hz\n", label.c_str());
    const Measured measured = diracfit::measured(measurement_, rate);
    const Grid grid = make_grid(rate, measured.taps, measured.hd, fixed::kTarget);
    const Options options =
        fixed::options_for(rate, (staging_ / (label + "-fixed-pole.json")).string(),
                           inputs_digest_);
    FixedPoleRoute route;
    FixedRunner runner(options, grid);
    const RunReport report = runner.run_ladder(route);
    // A qualifying result is the plan at its cap, exported on the first attempt: a tightened
    // cap, a missing candidate or a failed record is not this plan's answer.
    if (!report.ok || !report.best || report.record_path.empty()) {
        std::fprintf(stderr, "%s: the fit did not produce a record\n", label.c_str());
        return false;
    }
    if (report.cap_tightenings != 0) {
        std::fprintf(stderr,
                     "%s: the export gate tightened the cap %d time(s); this plan did not "
                     "export at %.17g\n",
                     label.c_str(), report.cap_tightenings, fixed::kPoleCap);
        return false;
    }
    std::string bytes;
    if (!ReadBytes(report.record_path, bytes)) return false;
    nlohmann::json record;
    try {
        record = nlohmann::json::parse(bytes);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "%s: %s is not readable JSON: %s\n", label.c_str(),
                     report.record_path.c_str(), e.what());
        return false;
    }
    if (!record.contains("payload") || !record["payload"].contains("terms") ||
        record["payload"]["terms"].size() != size_t(fixed::kSections)) {
        std::fprintf(stderr, "%s: the record does not carry %d sections\n", label.c_str(),
                     fixed::kSections);
        return false;
    }
    design = {{"record_sha256", sha256_hex(bytes)},
              {"stage", report.published_stage},
              {"stages_run", report.stages_run},
              {"payload", record["payload"]},
              {"payload_score", record["payload_score"]},
              {"peak", report.best->payload.peak},
              {"at", report.best->payload.at},
              {"pole_max", report.best->payload.pole_max}};
    std::printf("== %s Hz: %.9f dB at %.0f Hz  stage %d  %s\n", label.c_str(),
                report.best->payload.peak, report.best->payload.at, report.published_stage,
                report.record_path.c_str());
    return true;
}

bool SignatureRun::Run() {
    if (!ReadMeasurement()) return false;
    const std::filesystem::path out = home_ / "out";
    std::error_code ec;
    std::filesystem::create_directories(out, ec);
    if (ec) {
        std::fprintf(stderr, "output: cannot create %s: %s\n", out.c_str(), ec.message().c_str());
        return false;
    }
    staging_ = MakeStaging(out);
    if (staging_.empty()) {
        std::fprintf(stderr, "output: cannot create a staging directory under %s\n",
                     out.c_str());
        return false;
    }

    nlohmann::json artifact{{"schema", 1},
                            {"inputs", inputs_digest_},
                            {"inputs_sha256", inputs_sha256_},
                            {"sections", fixed::kSections},
                            {"cap", fixed::kPoleCap},
                            {"designs", nlohmann::json::object()}};
    for (int rate : fixed::kRates) {
        nlohmann::json design;
        if (!FitRate(rate, design)) return false;
        artifact["designs"][std::to_string(rate)] = std::move(design);
    }

    // Both rates passed, so the artifact replaces the last one in one rename: a reader never
    // sees a half-written file, and a failure above leaves the previous result standing.
    const std::filesystem::path published = out / "fixed-pole-signature.json";
    const std::string text = artifact.dump(1) + "\n";
    const std::filesystem::path temp = staging_ / "fixed-pole-signature.json";
    {
        std::ofstream file(temp);
        if (!file) {
            std::fprintf(stderr, "output: cannot write %s\n", temp.c_str());
            return false;
        }
        file << text;
        file.close();
        if (!file) {
            std::fprintf(stderr, "output: cannot write %s\n", temp.c_str());
            return false;
        }
    }
    std::filesystem::rename(temp, published, ec);
    if (ec) {
        std::fprintf(stderr, "output: cannot publish %s: %s\n", published.c_str(),
                     ec.message().c_str());
        return false;
    }
    std::filesystem::remove_all(staging_, ec);
    std::printf("published %s  sha256 %s\n", published.c_str(), sha256_hex(text).c_str());
    return true;
}

}  // namespace diracfit
