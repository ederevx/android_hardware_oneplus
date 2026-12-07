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

#include <bit>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <system_error>
#include <utility>
#include <vector>

#include "FixedFitPlan.h"
#include "FixedRunner.h"
#include "RkfitRoute.h"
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

// The 97 binary64 words a rate publishes - the direct term, then every section - as the
// little-endian bytes their digest is taken over. A candidate's digest can then be compared
// word for word with the export that measured it, without keeping the record.
std::string PayloadWords(const nlohmann::json& payload) {
    std::string bytes;
    bytes.reserve((1 + 4 * fixed::kSections) * sizeof(double));
    const auto append = [&bytes](double value) {
        const std::uint64_t word = std::bit_cast<std::uint64_t>(value);
        for (int shift = 0; shift < 64; shift += 8) bytes.push_back(char((word >> shift) & 0xff));
    };
    append(payload["direct"].get<double>());
    for (const auto& term : payload["terms"])
        for (const auto& value : term) append(value.get<double>());
    return bytes;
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

    // Each offset is its own ladder: a fresh route and runner, its own record, and the plan's
    // own qualification applied to it, so a start that would be discarded by a shared ladder
    // still stands as the candidate it measured. A candidate qualifies on its exported peak and
    // is ranked by the criterion the plan fixes, and the lower offset holds an exact tie.
    int winning_offset = -1;
    nlohmann::json winning_record;
    std::string winning_bytes;
    std::string winning_criterion;
    double winning_ranked = 0.0;
    double winning_peak = 0.0;
    double winning_at = 0.0;
    double winning_pole_max = 0.0;
    int winning_stage = 0;
    int winning_stages_run = 0;
    for (int index = 0; index < fixed::kLadderStarts; ++index) {
        const std::string name = label + "-" + fixed::kRoute + "-" + std::to_string(index) + ".json";
        Options options = fixed::options_for(rate, (staging_ / name).string(), inputs_digest_);
        options.start_offset = fixed::kStartOffset + index;
        RkfitRoute route;
        FixedRunner runner(options, grid);
        const RunReport report = runner.run_ladder(route);
        // A qualifying result is the plan at its cap, exported on the first attempt: a
        // tightened cap, a missing candidate or a failed record is not this plan's answer.
        if (!report.ok || !report.best || report.record_path.empty()) {
            std::fprintf(stderr, "%s: offset %d did not produce a record\n", label.c_str(),
                         options.start_offset);
            return false;
        }
        if (report.cap_tightenings != 0) {
            std::fprintf(stderr,
                         "%s: offset %d tightened the cap %d time(s); this plan did not "
                         "export at %.17g\n",
                         label.c_str(), options.start_offset, report.cap_tightenings,
                         fixed::kPoleCap);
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
            std::fprintf(stderr, "%s: offset %d does not carry %d sections\n", label.c_str(),
                         options.start_offset, fixed::kSections);
            return false;
        }
        const double peak = report.best->payload.peak;
        const double ranked = options.criterion.of(report.best->payload);
        const std::string words = sha256_hex(PayloadWords(record["payload"]));
        std::printf("   offset %d: %.17g dB at %.17g Hz  spread %.17g  stage %d\n",
                    options.start_offset, peak, report.best->payload.at, ranked,
                    report.published_stage);
        std::printf("     payload_words %s\n", words.c_str());
        if (peak > fixed::kPeakCeiling) {
            std::fprintf(stderr, "%s: offset %d exports %.17g dB, over the %.17g dB budget\n",
                         label.c_str(), options.start_offset, peak, fixed::kPeakCeiling);
            return false;
        }
        if (winning_offset < 0 || ranked < winning_ranked) {
            winning_offset = options.start_offset;
            winning_ranked = ranked;
            winning_criterion = options.criterion.describe();
            winning_peak = peak;
            winning_at = report.best->payload.at;
            winning_pole_max = report.best->payload.pole_max;
            winning_stage = report.published_stage;
            winning_stages_run = report.stages_run;
            winning_record = std::move(record);
            winning_bytes = std::move(bytes);
        }
    }
    // The selected record is staged with this invocation's own files: it reaches the public
    // directory only once both rates qualify, under a name its digest fixes.
    const std::filesystem::path kept = staging_ / (label + "-qualified.json");
    {
        std::ofstream file(kept, std::ios::binary);
        if (!file) {
            std::fprintf(stderr, "%s: cannot write %s\n", label.c_str(), kept.c_str());
            return false;
        }
        file << winning_bytes;
        file.close();
        if (!file) {
            std::fprintf(stderr, "%s: cannot write %s\n", label.c_str(), kept.c_str());
            return false;
        }
    }
    design = {{"record_sha256", sha256_hex(winning_bytes)},
              {"stage", winning_stage},
              {"stages_run", winning_stages_run},
              {"winning_offset", winning_offset},
              {"payload", winning_record["payload"]},
              {"payload_score", winning_record["payload_score"]},
              {"criterion", winning_criterion},
              {"peak", winning_peak},
              {"ranked", winning_ranked},
              {"at", winning_at},
              {"pole_max", winning_pole_max}};
    std::printf("== %s Hz: offset %d  %.9f dB  stage %d  %s\n", label.c_str(), winning_offset,
                winning_peak, winning_stage, kept.c_str());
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
                            {"ladder_starts", fixed::kLadderStarts},
                            {"start_offset", fixed::kStartOffset},
                            {"designs", nlohmann::json::object()}};
    for (int rate : fixed::kRates) {
        nlohmann::json design;
        if (!FitRate(rate, design)) return false;
        artifact["designs"][std::to_string(rate)] = std::move(design);
    }

    // Both rates passed. The selected record of each rate is installed beside the artifact
    // under a digest-fixed name first, so an artifact always sits beside the evidence its
    // own design blocks name; a record already standing there is reused only if its bytes
    // are the ones this run selected.
    for (const auto& [key, block] : artifact["designs"].items()) {
        const std::filesystem::path staged = staging_ / (key + "-qualified.json");
        std::string bytes;
        if (!ReadBytes(staged, bytes)) return false;
        const std::string digest = block["record_sha256"].get<std::string>();
        if (sha256_hex(bytes) != digest) {
            std::fprintf(stderr, "%s: the staged record does not hash to its design\n",
                         key.c_str());
            return false;
        }
        const std::filesystem::path installed = out / (key + "-" + digest + "-qualified.json");
        // The staged file is this invocation's own, so a hard link installs exactly these bytes:
        // no second write, no temporary name two runs could share, and no replacement.
        std::filesystem::create_hard_link(staged, installed, ec);
        if (ec == std::errc::file_exists) {
            std::string present;
            if (!ReadBytes(installed, present)) return false;
            if (present != bytes) {
                std::fprintf(stderr, "output: %s stands with other bytes\n",
                             installed.c_str());
                return false;
            }
        } else if (ec) {
            std::fprintf(stderr, "output: cannot install %s: %s\n", installed.c_str(),
                         ec.message().c_str());
            return false;
        }
    }

    // The artifact replaces the last one in one rename: a reader never sees a half-written
    // file, and a failure above leaves the previous result standing.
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
