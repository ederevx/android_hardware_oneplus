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

#ifndef DIRACFIT_LADDER_H
#define DIRACFIT_LADDER_H

#include <string>

namespace diracfit {

struct Options;

// Seeds each continuation from the accepted record and decides when the descent ends.
class Ladder {
  public:
    explicit Ladder(Options& options) : options_(options) {}

    // The next stage's seed is the record this stage published, re-read from disk under
    // this run's own cap; the record names its producer, so no caller has to.
    // A stage overwrites `--out` with its own record, so the seed it read is kept beside it:
    // lineage must name bytes that still exist and still hash to what the record claims.
    // Prepares the next stage's seed policy and cap from the record at `path`.
    void continue_from_record(const std::string& path);

    // Compare the stage's measured criterion with the accepted record's criterion.
    bool note_stage(double previous, double now);

  private:
    Options& options_;
};

}  // namespace diracfit

#endif  // DIRACFIT_LADDER_H
