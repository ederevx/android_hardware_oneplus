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

#include "Bank.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace diracfit {

namespace {

double clamp_coordinate(double v) {
    return std::clamp(v, -1.0 + kBankDelta, 1.0 - kBankDelta);
}

// Two roots this close, relative to the largest radius in the set, are one conjugate pair: a
// realization of a real system returns them as such up to its own arithmetic.
constexpr double kConjugateTolerance = 1e-9;

}  // namespace

Bank::Bank(int sections, double cap) : k_(sections), cap_(cap) {}

Eigen::VectorXd Bank::zeros() const { return Eigen::VectorXd::Zero(4 * k_ + 1); }

void Bank::place(int s, double a1, double a2, Eigen::VectorXd& p) const {
    const double v = clamp_coordinate(a2 / (cap_ * cap_));
    p[k_ + s] = v;
    p[s] = clamp_coordinate(a1 / (cap_ * (1.0 + v)));
}

void Bank::place(const std::vector<Pole>& poles, Eigen::VectorXd& p) const {
    for (int i = 0; i < k_ && size_t(i) < poles.size(); ++i) {
        const double a2 = poles[size_t(i)].radius * poles[size_t(i)].radius;
        const double a1 = -2.0 * poles[size_t(i)].radius * std::cos(poles[size_t(i)].angle);
        place(i, a1, a2, p);
    }
}

void Bank::place(const std::vector<Section>& sections, Eigen::VectorXd& p) const {
    for (int i = 0; i < k_ && size_t(i) < sections.size(); ++i)
        place(i, sections[size_t(i)].a1, sections[size_t(i)].a2, p);
}

std::vector<Section> Bank::sections_of(const std::vector<Pole>& poles) {
    std::vector<Section> out(poles.size());
    for (size_t i = 0; i < poles.size(); ++i) {
        const double a2 = poles[i].radius * poles[i].radius;
        Section section;
        section.a1 = -2.0 * poles[i].radius * std::cos(poles[i].angle);
        section.a2 = a2;
        out[i] = section;
    }
    return out;
}

std::vector<Section> Bank::sections(const Eigen::VectorXd& p) const {
    std::vector<Section> out(static_cast<size_t>(k_));
    for (int i = 0; i < k_; ++i) {
        out[size_t(i)].a1 = cap_ * (1.0 + p[k_ + i]) * p[i];
        out[size_t(i)].a2 = cap_ * cap_ * p[k_ + i];
    }
    return out;
}

bool Bank::sections_of(std::span<const std::complex<double>> poles, std::vector<Section>& out,
                       int* stabilised) const {
    if (int(poles.size()) != 2 * k_) return false;
    double scale = 0.0;
    for (const std::complex<double>& pole : poles) {
        if (!std::isfinite(pole.real()) || !std::isfinite(pole.imag())) return false;
        scale = std::max(scale, std::abs(pole));
    }
    const double tolerance = kConjugateTolerance * std::max(1.0, scale);
    std::vector<std::complex<double>> upper;
    std::vector<std::complex<double>> lower;
    std::vector<double> real;
    for (const std::complex<double>& pole : poles) {
        if (std::abs(pole.imag()) <= tolerance)
            real.push_back(pole.real());
        else if (pole.imag() > 0.0)
            upper.push_back(pole);
        else
            lower.push_back(pole);
    }
    if (upper.size() != lower.size() || real.size() % 2 != 0) return false;
    std::vector<Section> sections;
    sections.reserve(size_t(k_));
    int moved = 0;
    std::vector<bool> matched(lower.size(), false);
    for (const std::complex<double>& pole : upper) {
        // Each upper root takes its nearest unmatched reflection; a pair whose gap is beyond
        // the tolerance is a set no real bank describes.
        size_t chosen = lower.size();
        double nearest = tolerance;
        for (size_t i = 0; i < lower.size(); ++i) {
            if (matched[i]) continue;
            const double gap = std::abs(lower[i] - std::conj(pole));
            if (gap <= nearest) {
                nearest = gap;
                chosen = i;
            }
        }
        if (chosen == lower.size()) return false;
        matched[chosen] = true;
        std::complex<double> root = 0.5 * (pole + std::conj(lower[chosen]));
        if (std::abs(root) >= 1.0) {
            root = 1.0 / std::conj(root);
            ++moved;
        }
        if (std::abs(root) > cap_) {
            root *= cap_ / std::abs(root);
            ++moved;
        }
        Section section;
        section.a1 = -2.0 * root.real();
        section.a2 = std::norm(root);
        sections.push_back(section);
    }
    std::sort(real.begin(), real.end());
    for (size_t i = 0; i + 1 < real.size(); i += 2) {
        double first = real[i];
        double second = real[i + 1];
        for (double* value : {&first, &second}) {
            if (std::abs(*value) >= 1.0) {
                *value = 1.0 / *value;
                ++moved;
            }
            if (std::abs(*value) > cap_) {
                *value = std::copysign(cap_, *value);
                ++moved;
            }
        }
        Section section;
        section.a1 = -(first + second);
        section.a2 = first * second;
        sections.push_back(section);
    }
    if (sections.size() != size_t(k_)) return false;
    out = std::move(sections);
    if (stabilised != nullptr) *stabilised = moved;
    return true;
}

}  // namespace diracfit
