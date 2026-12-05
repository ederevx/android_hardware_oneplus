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
#include <system_error>

#include "SignatureRun.h"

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

}  // namespace

int main(int argc, char** argv) {
    if (argc != 1) return Usage(argv[0]);
    const std::filesystem::path here = ExecutableDir();
    if (here.empty()) {
        std::fprintf(stderr, "inputs: cannot resolve the executable's directory\n");
        return kExitFailure;
    }
    diracfit::SignatureRun run(here);
    return run.Run() ? kExitOk : kExitFailure;
}
