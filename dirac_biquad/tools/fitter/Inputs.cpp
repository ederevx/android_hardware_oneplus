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

#include "Inputs.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <stdexcept>

namespace diracfit {

std::string bytes_digest(const std::string& bytes) {
    std::uint64_t hash = 14695981039346656037ull;  // FNV-1a 64 offset basis
    for (char byte : bytes) {
        hash ^= static_cast<unsigned char>(byte);
        hash *= 1099511628211ull;
    }
    char hex[17];
    std::snprintf(hex, sizeof(hex), "%016llx", static_cast<unsigned long long>(hash));
    return hex;
}

std::string content_digest(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return "";
    std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return bytes_digest(bytes);
}

JsonFile JsonFile::read(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("cannot open " + path);
    std::string bytes;
    bytes.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    const std::string digest = bytes_digest(bytes);
    Json json = Json::parse(bytes);
    return JsonFile(std::move(bytes), digest, std::move(json));
}

Json load_json(const std::string& path) {
    std::ifstream in(path);
    if (!in) throw std::runtime_error("cannot open " + path);
    Json value;
    in >> value;
    return value;
}

Eigen::VectorXd init_params(const Json& init, size_t np) {
    const Json& v = init.contains("params") ? init["params"] : init["best"]["params"];
    if (v.size() != np)
        throw std::runtime_error("--init-params does not carry 4k+1 coefficients");
    Eigen::VectorXd p = Eigen::VectorXd::Zero(long(np));
    for (size_t i = 0; i < np; ++i) p[long(i)] = v[i].get<double>();
    return p;
}

std::vector<double> taps_of(const Json& bank, int rate) {
    std::vector<double> taps;
    for (const auto& v : bank["channels"]["Left"][std::to_string(rate)]["taps"])
        taps.push_back(v.get<double>());
    return taps;
}

std::vector<Complex> captured(const Json& capture, int rate) {
    const Json& d = capture["rates"][std::to_string(rate)];
    std::vector<Complex> h;
    h.reserve(d["re"].size());
    for (size_t i = 0; i < d["re"].size(); ++i)
        h.emplace_back(d["re"][i].get<double>(), d["im"][i].get<double>());
    return h;
}

Measured measured(const Json& inputs, int rate) {
    // The measurement file is the fitter's whole input, so its shape is checked rather
    // than assumed: a missing rate or a short curve would otherwise index past the grid,
    // and an unexpected field could carry a coefficient table in unnoticed.
    if (!inputs.is_object() || inputs.value("format", "") != "diracfit-inputs/2")
        throw std::runtime_error("inputs: not a diracfit-inputs/2 file");
    if (!inputs.contains("rates") || !inputs["rates"].contains(std::to_string(rate)))
        throw std::runtime_error("inputs: no measurement for this rate");
    const Json& d = inputs["rates"][std::to_string(rate)];
    for (auto it = d.begin(); it != d.end(); ++it)
        if (it.key() != "taps" && it.key() != "taps_sha256" && it.key() != "hd" &&
            it.key() != "hd_sha256")
            throw std::runtime_error("inputs: unexpected field " + it.key());
    Measured m;
    for (const auto& v : d.at("taps")) m.taps.push_back(v.get<double>());
    const Json& re = d.at("hd").at("re");
    const Json& im = d.at("hd").at("im");
    if (m.taps.empty() || re.size() != size_t(kGridSize) || im.size() != re.size())
        throw std::runtime_error("inputs: taps empty or curve not the grid's length");
    m.hd.reserve(re.size());
    for (size_t i = 0; i < re.size(); ++i)
        m.hd.emplace_back(re[i].get<double>(), im[i].get<double>());
    return m;
}

Grid make_grid(int rate, const std::vector<double>& taps, const std::vector<Complex>& hd,
               const std::string& which) {
    Grid g;
    g.rate = rate;
    g.f.resize(kGridSize);
    g.q.resize(kGridSize);
    g.q2.resize(kGridSize);
    for (int i = 0; i < kGridSize; ++i) {
        g.f[i] = 1.0 + i;
        g.q[i] = std::polar(1.0, -2.0 * M_PI * g.f[i] / rate);
        g.q2[i] = g.q[i] * g.q[i];
    }
    std::vector<Complex> fir(kGridSize, Complex(0.0, 0.0));
    // Tap t is q^t, so step one power per tap instead of one polar per tap.
    for (int i = 0; i < kGridSize; ++i) {
        Complex power(1.0, 0.0);
        for (double tap : taps) {
            fir[size_t(i)] += tap * power;
            power *= g.q[size_t(i)];
        }
    }
    g.h.resize(kGridSize);
    g.rhs.resize(2 * kGridSize);
    for (int i = 0; i < kGridSize; ++i) {
        if (which == "fir") g.h[i] = fir[i];
        else if (which == "hd") g.h[i] = hd[i];
        else if (which == "sum") g.h[i] = fir[i] + hd[i];
        else throw std::invalid_argument("inputs: unknown target " + which);
        g.rhs[size_t(i)] = g.h[i].real();
        g.rhs[size_t(kGridSize + i)] = g.h[i].imag();
    }
    double best = 1e9;
    for (int i = 0; i < kGridSize; ++i)
        if (std::abs(g.f[i] - kAnchor) < best) {
            best = std::abs(g.f[i] - kAnchor);
            g.anchor = size_t(i);
        }
    const double a0 = std::abs(g.h[g.anchor]);
    g.ref.resize(kGridSize);
    for (int i = 0; i < kGridSize; ++i)
        g.ref[i] = 20.0 * std::log10(std::abs(g.h[i]) / a0);
    return g;
}

}  // namespace diracfit
