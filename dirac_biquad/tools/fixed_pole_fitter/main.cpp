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

// The fitter: one plan, two rates, one published artifact. It takes no arguments, reads the
// measurement beside itself, and refuses anything that would make its result a different
// measurement or a different plan.

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <system_error>

#include <nlohmann/json.hpp>

#include "FixedFitPlan.h"
#include "FixedPoleRoute.h"
#include "FixedRunner.h"
#include "Inputs.h"
#include "Payload.h"
#include "Sha256.h"

namespace {

constexpr int kExitOk = 0;
constexpr int kExitFailure = 1;
constexpr int kExitUsage = 2;

int Usage(const char* program) {
    std::fprintf(stderr,
                 "usage: %s\n"
                 "  no arguments: the plan, the measurement and both rates are fixed\n"
                 "  inputs.json is read beside the executable and hashed before the fit\n",
                 program);
    return kExitUsage;
}

// The directory the binary runs from, so the shipped layout decides the paths a caller
// would otherwise have to name.
std::filesystem::path ExecutableDir() {
    std::error_code ec;
    const std::filesystem::path self = std::filesystem::read_symlink("/proc/self/exe", ec);
    if (ec) return {};
    return self.parent_path();
}

bool ReadBytes(const std::filesystem::path& path, std::string& bytes) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        std::fprintf(stderr, "inputs: cannot open %s\n", path.c_str());
        return false;
    }
    bytes.assign((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return true;
}

// One rate's record, read back from the file the fitter published: the artifact carries the
// doubles a reader would find there, not a value kept only in memory.
bool ReadRecord(const std::filesystem::path& record, nlohmann::json& out, const char* rate) {
    std::string bytes;
    if (!ReadBytes(record, bytes)) return false;
    try {
        out = nlohmann::json::parse(bytes);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "%s: %s is not readable JSON: %s\n", rate, record.c_str(), e.what());
        return false;
    }
    out["sha256"] = diracfit::sha256_hex(bytes);
    return true;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc != 1) return Usage(argv[0]);
    const std::filesystem::path here = ExecutableDir();
    if (here.empty()) {
        std::fprintf(stderr, "inputs: cannot resolve the executable's directory\n");
        return kExitFailure;
    }

    std::string inputs_bytes;
    if (!ReadBytes(here / "inputs.json", inputs_bytes)) return kExitFailure;
    const std::string inputs_sha256 = diracfit::sha256_hex(inputs_bytes);
    if (inputs_sha256 != diracfit::fixed::kInputsSha256) {
        std::fprintf(stderr,
                     "inputs: %s does not hash to the measured file (%s measured, %s on disk)\n",
                     (here / "inputs.json").c_str(), diracfit::fixed::kInputsSha256,
                     inputs_sha256.c_str());
        return kExitFailure;
    }
    // One read: the bytes that were hashed are the bytes parsed, so no later read can see a
    // different file than the digest names.
    nlohmann::json measurement;
    try {
        measurement = nlohmann::json::parse(inputs_bytes);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "inputs: not readable JSON: %s\n", e.what());
        return kExitFailure;
    }
    const std::string inputs_digest = diracfit::bytes_digest(inputs_bytes);
    std::printf("inputs sha256 %s  digest %s\n", inputs_sha256.c_str(), inputs_digest.c_str());

    const std::filesystem::path out = here / "out";
    // Every invocation fits into a staging directory of its own: the ladder reads back the
    // record it just wrote, so a previous run's record standing there would be an incumbent
    // this run never measured. A failed run leaves the staging directory for diagnosis; a
    // successful one leaves only the published artifact.
    const std::filesystem::path staging = out / ".run";
    std::error_code ec;
    std::filesystem::remove_all(staging, ec);
    std::filesystem::create_directories(staging, ec);
    if (ec) {
        std::fprintf(stderr, "output: cannot create %s: %s\n", staging.c_str(),
                     ec.message().c_str());
        return kExitFailure;
    }

    nlohmann::json artifact{{"schema", 1},
                            {"inputs", inputs_digest},
                            {"inputs_sha256", inputs_sha256},
                            {"sections", diracfit::fixed::kSections},
                            {"cap", diracfit::fixed::kPoleCap},
                            {"designs", nlohmann::json::object()}};
    for (int rate : diracfit::fixed::kRates) {
        const std::string label = std::to_string(rate);
        std::printf("== %s Hz\n", label.c_str());
        const diracfit::Measured measured =
            diracfit::measured(measurement, rate);
        const diracfit::Grid grid =
            diracfit::make_grid(rate, measured.taps, measured.hd, diracfit::fixed::kTarget);
        diracfit::Options options = diracfit::fixed::options_for(
            rate, (staging / (label + "-fixed-pole.json")).string(), inputs_digest);
        diracfit::FixedPoleRoute route;
        diracfit::FixedRunner runner(options, grid);
        const diracfit::RunReport report = runner.run_ladder(route);
        // A qualifying result is the plan at its cap, exported on the first attempt: a
        // tightened cap, a missing candidate or a failed record is not this plan's answer.
        if (!report.ok || !report.best || report.record_path.empty()) {
            std::fprintf(stderr, "%s: the fit did not produce a record\n", label.c_str());
            return kExitFailure;
        }
        if (report.cap_tightenings != 0) {
            std::fprintf(stderr,
                         "%s: the export gate tightened the cap %d time(s); this plan did not "
                         "export at %.17g\n",
                         label.c_str(), report.cap_tightenings, diracfit::fixed::kPoleCap);
            return kExitFailure;
        }
        nlohmann::json record;
        if (!ReadRecord(report.record_path, record, label.c_str())) return kExitFailure;
        if (!record.contains("payload") || !record["payload"].contains("terms") ||
            record["payload"]["terms"].size() != size_t(diracfit::fixed::kSections)) {
            std::fprintf(stderr, "%s: the record does not carry %d sections\n", label.c_str(),
                         diracfit::fixed::kSections);
            return kExitFailure;
        }
        artifact["designs"][label] = {{"record_sha256", record["sha256"]},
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
    }

    // Both rates passed, so the artifact replaces the last one in one step: a reader never
    // sees a half-written file, and a failure above leaves the previous result standing.
    const std::filesystem::path published = out / "fixed-pole-signature.json";
    const std::filesystem::path temp = published.string() + ".tmp";
    {
        std::ofstream file(temp);
        if (!file) {
            std::fprintf(stderr, "output: cannot write %s\n", temp.c_str());
            return kExitFailure;
        }
        file << artifact.dump(1) << "\n";
        file.close();
        if (!file) {
            std::remove(temp.c_str());
            std::fprintf(stderr, "output: cannot write %s\n", temp.c_str());
            return kExitFailure;
        }
    }
    std::filesystem::rename(temp, published, ec);
    if (ec) {
        std::remove(temp.c_str());
        std::fprintf(stderr, "output: cannot publish %s: %s\n", published.c_str(),
                     ec.message().c_str());
        return kExitFailure;
    }
    std::filesystem::remove_all(staging, ec);
    std::printf("published %s  sha256 %s\n", published.c_str(),
                diracfit::sha256_hex(artifact.dump(1) + "\n").c_str());
    return kExitOk;
}
