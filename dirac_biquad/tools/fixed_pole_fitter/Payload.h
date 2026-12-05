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

// The exported form of a finished model: its doubles, how they are written, how a reader
// takes them back, and the one evaluator every caller scores through.
#ifndef DIRACFIT_PAYLOAD_H
#define DIRACFIT_PAYLOAD_H

#include <stdexcept>
#include <string>

#include <nlohmann/json.hpp>

#include "Grid.h"
#include "Result.h"

namespace diracfit {

using Json = nlohmann::json;

// A payload that is not the model it was normalized from. The export gate owns this
// classification, so a caller can tighten the fit instead of losing the run.
struct ExportGateFailure : std::runtime_error {
    using std::runtime_error::runtime_error;
};

Json encode(const Payload& b);

Payload decode(const Json& bytes);

// The payload a writer just encoded, taken back and held to the model it was normalized from:
// every double must survive the round trip bit for bit, or the export is not that model and
// nothing that reads these doubles may grade it. A mismatch throws ExportGateFailure.
Payload decode_export(const Json& bytes, const Payload& expected);

// A record's exported payload. A caller that scores the shipped doubles reads them here,
// never from a peak the record claims.
Payload load_payload(const std::string& path);

// One shipped section bank's response at one grid row, for callers that combine two
// payloads without leaving the module's own algebra.
Complex payload_at(const Payload& b, Complex q, Complex q2);

}  // namespace diracfit

#endif  // DIRACFIT_PAYLOAD_H
