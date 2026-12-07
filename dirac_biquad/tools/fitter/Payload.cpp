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

#include "Payload.h"

#include <bit>
#include <cstdint>
#include <fstream>
#include <stdexcept>

namespace diracfit {

Complex payload_at(const Payload& b, Complex q, Complex q2) {
    Complex h(b.direct, 0.0);
    for (const Section& s : b.terms) h += (s.e0 * q + s.e1 * q2) / (1.0 + s.a1 * q + s.a2 * q2);
    return h;
}

// One owner for the exported shape: the generator's rows, in binary64.
Json encode(const Payload& b) {
    Json terms = Json::array();
    for (const Section& s : b.terms) terms.push_back({s.e0, s.e1, s.a1, s.a2});
    return {{"direct", b.direct}, {"terms", terms}};
}

Payload decode(const Json& bytes) {
    Payload b;
    b.direct = bytes.at("direct").get<double>();
    const Json& terms = bytes.at("terms");
    if (!terms.is_array()) throw std::runtime_error("payload terms must be an array");
    b.terms.reserve(terms.size());
    for (const auto& row : terms) {
        if (!row.is_array() || row.size() != 4)
            throw std::runtime_error("a payload section must have four coefficients");
        b.terms.push_back({row.at(0).get<double>(), row.at(1).get<double>(),
                           row.at(2).get<double>(), row.at(3).get<double>()});
    }
    return b;
}

Payload decode_export(const Json& bytes, const Payload& expected) {
    Payload actual = decode(bytes);
    const auto same = [](double a, double b) {
        return std::bit_cast<std::uint64_t>(a) == std::bit_cast<std::uint64_t>(b);
    };
    if (!same(actual.direct, expected.direct) || actual.terms.size() != expected.terms.size())
        throw ExportGateFailure("the exported payload differs from the normalized model");
    for (size_t s = 0; s < expected.terms.size(); ++s) {
        const Section& a = actual.terms[s];
        const Section& b = expected.terms[s];
        if (!same(a.e0, b.e0) || !same(a.e1, b.e1) || !same(a.a1, b.a1) || !same(a.a2, b.a2))
            throw ExportGateFailure("the exported payload differs from the normalized model");
    }
    return actual;
}

Payload load_payload(const std::string& path) {
    std::ifstream in(path);
    if (!in) throw std::runtime_error("cannot read " + path);
    return decode(Json::parse(in).at("payload"));
}

}  // namespace diracfit
