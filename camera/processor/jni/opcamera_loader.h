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

#ifndef OPCAMERA_LOADER_H_
#define OPCAMERA_LOADER_H_

namespace opcamera {

constexpr int kLogInfo = 4;
constexpr int kLogError = 6;

enum class DependencyKind {
    kRequired,
    kDiagnostic,
};

struct LoaderOps {
    void *(*open)(void *ctx, const char *name, int flags);
    void *(*sym)(void *ctx, void *handle, const char *name);
    const char *(*error)(void *ctx);
    const char *(*symbol_source)(void *ctx, void *symbol);
    void (*log)(void *ctx, int level, const char *message);
};

class Loader {
  public:
    Loader(const LoaderOps &ops, void *ctx);
    void RunChecks();
    void LoadDiagnosticDependencies();
    void *ResolveCoreSymbol(const char *name) const;
    int Result() const;

  private:
    void *LoadDependency(const char *name, int flags, DependencyKind kind);
    void LoadCoreLibrary();
    void CheckCoreSymbols();
    void CheckWatermarkSymbols();
    void CheckExpectedAbsent(const char *name);
    void CheckPaths();
    void *ResolveSymbol(void *handle, const char *name,
                        const char *expected_source) const;
    void Log(int level, const char *format, ...) const;

    LoaderOps ops_;
    void *ctx_;
    bool library_failed_ = false;
    bool symbol_failed_ = false;
    void *core_handle_ = nullptr;
    void *watermark_handle_ = nullptr;
};

}  // namespace opcamera

#endif  // OPCAMERA_LOADER_H_
