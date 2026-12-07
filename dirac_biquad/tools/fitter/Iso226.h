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

// ISO 226:2003 normal equal-loudness-level contours: Table 1 and its two equations, and the
// loudness-level sensitivity a weighted score needs. Nothing here fits anything; it answers
// only what the standard says about a frequency and a loudness level.
#ifndef DIRACFIT_ISO226_H
#define DIRACFIT_ISO226_H

#include <vector>

namespace diracfit {

class Iso226 {
public:
    static constexpr int kPoints = 29;
    static constexpr double kAnchorHz = 1000.0;
    // The standard's Equation (1) holds from 20 phon, and to 90 phon at 20 Hz to 4 kHz or
    // 80 phon above; the default level sits inside every band.
    static constexpr double kDefaultPhon = 70.0;

    // Equation (1): the sound pressure level of a pure tone at f whose loudness level is
    // `phon`. The table spans 20 Hz to 12.5 kHz; outside it the nearest band's constants
    // are held rather than extrapolated, and no frequency is left unweighted.
    static double spl(double phon, double f);

    // Equation (2): the loudness level of a pure tone at f whose level is `spl_db`.
    static double loudness_level(double spl_db, double f);

    // Phon per dB: the loudness level a 1 dB change at f buys, normalised to 1.0 at 1 kHz, so
    // a weight of 2 says a decibel there counts twice what a decibel at the anchor counts.
    static double sensitivity(double f, double phon);

    // One weight per frequency, from the band slope at the same loudness level. The 29 band
    // slopes and the anchor normalisation are formed once per call, not once per row.
    static std::vector<double> weights(const std::vector<double>& f, double phon);

    // The standard's own tabulated frequency for a band, so callers can report the hold.
    static double band_centre(int band);
};

}  // namespace diracfit

#endif
