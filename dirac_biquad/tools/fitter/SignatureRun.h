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

// One invocation of the fixed plan: it owns the measurement, the staging directory the
// rates are fitted into, and the single publication of the two-rate artifact.
#ifndef DIRACFIT_SIGNATURE_RUN_H
#define DIRACFIT_SIGNATURE_RUN_H

#include <filesystem>
#include <string>

#include <nlohmann/json.hpp>

#include "FixedFitPlan.h"

namespace diracfit {

class SignatureRun {
  public:
    // The program's directory: the measurement is read beside the binary and the artifact
    // is published into its `out/`, so the shipped layout decides every path.
    explicit SignatureRun(std::filesystem::path home);

    SignatureRun(const SignatureRun&) = delete;
    SignatureRun& operator=(const SignatureRun&) = delete;

    // Fits both rates in order and publishes one artifact. False when the measurement is
    // not the pinned one, a rate does not produce a record, or publication fails; a failed
    // run leaves its staging directory in place for diagnosis.
    bool Run();

  private:
    // One read of the measurement: the bytes that are hashed are the bytes parsed.
    bool ReadMeasurement();

    // One rate's ladder, and the design block the artifact carries for it.
    bool FitRate(int rate, nlohmann::json& design);

    std::filesystem::path home_;
    std::filesystem::path staging_;
    nlohmann::json measurement_;
    std::string inputs_digest_;
    // The owner's phase budget, read once from phase-plan.json beside the measurement and
    // handed to both rates, so the two designs cannot run under different budgets.
    fixed::PhasePlan phase_plan_;
    std::string inputs_sha256_;
};

}  // namespace diracfit

#endif  // DIRACFIT_SIGNATURE_RUN_H
