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

#include "../jni/opcamera_loader.h"

#include <cstring>
#include <iostream>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace {

struct FakeState {
    std::set<std::string> available_libraries;
    std::set<std::string> missing_symbols;
    std::vector<std::string> opens;
    std::vector<std::string> logs;
    std::map<void *, std::string> handle_sources;
    std::map<void *, std::string> symbol_sources;
    std::string error;
    bool has_error = false;
    int next_handle = 1;
    int next_symbol = 1;
};

const char *BaseName(const char *path) {
    if (path == nullptr) {
        return "unknown";
    }
    const char *slash = std::strrchr(path, '/');
    return slash == nullptr ? path : slash + 1;
}

void *FakeOpen(void *ctx, const char *name, int) {
    FakeState *state = static_cast<FakeState *>(ctx);
    state->opens.push_back(name);
    if (state->available_libraries.count(name) == 0) {
        state->error = std::string("cannot open ") + name;
        state->has_error = true;
        return nullptr;
    }
    const int id = state->next_handle++;
    void *handle = reinterpret_cast<void *>(static_cast<uintptr_t>(id));
    state->handle_sources[handle] = BaseName(name);
    return handle;
}

void *FakeSym(void *ctx, void *handle, const char *name) {
    FakeState *state = static_cast<FakeState *>(ctx);
    if (state->missing_symbols.count(name) != 0) {
        state->error = std::string("undefined symbol: ") + name;
        state->has_error = true;
        return nullptr;
    }
    auto source = state->handle_sources.find(handle);
    if (source == state->handle_sources.end()) {
        state->error = "invalid handle";
        state->has_error = true;
        return nullptr;
    }
    const int id = state->next_symbol++;
    void *symbol = reinterpret_cast<void *>(static_cast<uintptr_t>(0x1000 + id));
    state->symbol_sources[symbol] = "/vendor/lib/" + source->second;
    return symbol;
}

const char *FakeError(void *ctx) {
    FakeState *state = static_cast<FakeState *>(ctx);
    if (!state->has_error) {
        return nullptr;
    }
    state->has_error = false;
    return state->error.c_str();
}

const char *FakeSymbolSource(void *ctx, void *symbol) {
    FakeState *state = static_cast<FakeState *>(ctx);
    auto source = state->symbol_sources.find(symbol);
    if (source == state->symbol_sources.end()) {
        return nullptr;
    }
    return source->second.c_str();
}

void FakeLog(void *ctx, int, const char *message) {
    static_cast<FakeState *>(ctx)->logs.push_back(message);
}

opcamera::LoaderOps FakeOps() {
    return {FakeOpen, FakeSym, FakeError, FakeSymbolSource, FakeLog};
}

const char *kRequiredLibraries[] = {
    "libVDSuperPhotoAPI.so",
    "libVDBlurlessAPI_v2.so",
    "libstblur_capture_api.so",
    "libVDHDRAPI.so",
    "lib_oneplus_facebeauty.so",
    "lib_oneplus_watermark.so",
    "libmpbase.so",
    "libarcsoft_hdr_denoise_api.so",
    "libarcsoft_dualcam_bokeh_api.so",
};

void AddAllAvailable(FakeState &state) {
    for (const char *library : kRequiredLibraries) {
        state.available_libraries.insert(library);
    }
    state.available_libraries.insert("libopcamera_native_modules.so");
    state.missing_symbols.insert("do_watermark");
}

bool ContainsLog(const FakeState &state, const std::string &needle) {
    for (const std::string &line : state.logs) {
        if (line.find(needle) != std::string::npos) {
            return true;
        }
    }
    return false;
}

bool OpensExcluded(const FakeState &state) {
    for (const std::string &path : state.opens) {
        const std::string name = BaseName(path.c_str());
        if (name == "libmmjpeg_interface.so" || name == "libcamera_oneplus_bokeh_wrapper.so") {
            return true;
        }
    }
    return false;
}

void PrintDiagnostics(const FakeState &state) {
    for (const std::string &open : state.opens) {
        std::cerr << "  open: " << open << "\n";
    }
    for (const std::string &line : state.logs) {
        std::cerr << "  log: " << line << "\n";
    }
}

int failures = 0;

void ExpectCase(const char *name, bool ok, const FakeState &state, int expected, int actual) {
    if (ok && actual == expected) {
        std::cout << "PASS " << name << "\n";
        return;
    }
    ++failures;
    std::cerr << "FAIL " << name << " expected=" << expected << " actual=" << actual << "\n";
    PrintDiagnostics(state);
}

void AllRequiredLibrariesAndSymbolsAvailable() {
    FakeState state;
    AddAllAvailable(state);
    opcamera::Loader loader(FakeOps(), &state);
    loader.RunChecks();
    ExpectCase("AllRequiredLibrariesAndSymbolsAvailable", true, state, 0, loader.Result());
}

void MissingDiagnosticJpegInterface() {
    FakeState state;
    AddAllAvailable(state);
    state.available_libraries.insert("libcamera_oneplus_bokeh_wrapper.so");
    opcamera::Loader loader(FakeOps(), &state);
    loader.RunChecks();
    loader.LoadDiagnosticDependencies();
    const bool logged = ContainsLog(state, "PROBE libmmjpeg_interface.so FAIL error=");
    ExpectCase("MissingDiagnosticJpegInterface", logged, state, 0, loader.Result());
}

void MissingDiagnosticBokehWrapper() {
    FakeState state;
    AddAllAvailable(state);
    state.available_libraries.insert("libmmjpeg_interface.so");
    opcamera::Loader loader(FakeOps(), &state);
    loader.RunChecks();
    loader.LoadDiagnosticDependencies();
    const bool logged = ContainsLog(state, "PROBE libcamera_oneplus_bokeh_wrapper.so FAIL error=");
    ExpectCase("MissingDiagnosticBokehWrapper", logged, state, 0, loader.Result());
}

void BothDiagnosticLibrariesMissing() {
    FakeState state;
    AddAllAvailable(state);
    opcamera::Loader loader(FakeOps(), &state);
    loader.RunChecks();
    loader.LoadDiagnosticDependencies();
    const bool logged = ContainsLog(state, "PROBE libmmjpeg_interface.so FAIL error=") &&
                        ContainsLog(state, "PROBE libcamera_oneplus_bokeh_wrapper.so FAIL error=");
    ExpectCase("BothDiagnosticLibrariesMissing", logged, state, 0, loader.Result());
}

void MissingRequiredVendorLibrary() {
    FakeState state;
    AddAllAvailable(state);
    state.available_libraries.erase("libmpbase.so");
    opcamera::Loader loader(FakeOps(), &state);
    loader.RunChecks();
    const bool logged = ContainsLog(state, "LIB libmpbase.so FAIL error=");
    ExpectCase("MissingRequiredVendorLibrary", logged, state, 2, loader.Result());
}

void MissingCoreLibrary() {
    FakeState state;
    AddAllAvailable(state);
    state.available_libraries.erase("libopcamera_native_modules.so");
    opcamera::Loader loader(FakeOps(), &state);
    loader.RunChecks();
    const bool logged = ContainsLog(state, "LIB libopcamera_native_modules.so FAIL error=");
    ExpectCase("MissingCoreLibrary", logged, state, 2, loader.Result());
}

void MissingRequiredSymbol() {
    FakeState state;
    AddAllAvailable(state);
    state.missing_symbols.insert("do_hdr");
    opcamera::Loader loader(FakeOps(), &state);
    loader.RunChecks();
    const bool logged = ContainsLog(state, "SYM do_hdr MISSING ");
    ExpectCase("MissingRequiredSymbol", logged, state, 3, loader.Result());
}

void MissingWatermarkSymbol() {
    FakeState state;
    AddAllAvailable(state);
    state.missing_symbols.insert("op_watermark");
    opcamera::Loader loader(FakeOps(), &state);
    loader.RunChecks();
    const bool logged = ContainsLog(state, "SYM op_watermark MISSING ");
    ExpectCase("MissingWatermarkSymbol", logged, state, 3, loader.Result());
}

void RequiredLibraryAndSymbolFailure() {
    FakeState state;
    AddAllAvailable(state);
    state.available_libraries.erase("libmpbase.so");
    state.missing_symbols.insert("do_hdr");
    opcamera::Loader loader(FakeOps(), &state);
    loader.RunChecks();
    const bool logged = ContainsLog(state, "LIB libmpbase.so FAIL error=") &&
                        ContainsLog(state, "SYM do_hdr MISSING ");
    ExpectCase("RequiredLibraryAndSymbolFailure", logged, state, 2, loader.Result());
}

void DiagnosticFailureCannotClearRequiredFailure() {
    FakeState state;
    AddAllAvailable(state);
    state.available_libraries.erase("libmpbase.so");
    opcamera::Loader loader(FakeOps(), &state);
    loader.RunChecks();
    loader.LoadDiagnosticDependencies();
    const bool logged = ContainsLog(state, "LIB libmpbase.so FAIL error=") &&
                        ContainsLog(state, "PROBE libmmjpeg_interface.so FAIL error=");
    ExpectCase("DiagnosticFailureCannotClearRequiredFailure", logged, state, 2,
               loader.Result());
}

void NormalRunDoesNotOpenExcludedLibraries() {
    FakeState state;
    AddAllAvailable(state);
    state.available_libraries.insert("libmmjpeg_interface.so");
    state.available_libraries.insert("libcamera_oneplus_bokeh_wrapper.so");
    opcamera::Loader loader(FakeOps(), &state);
    loader.RunChecks();
    const bool ok = !OpensExcluded(state) && state.opens.size() == 13;
    ExpectCase("NormalRunDoesNotOpenExcludedLibraries", ok, state, 0, loader.Result());
}

void ResolveCoreSymbolBeforeChecksFails() {
    FakeState state;
    AddAllAvailable(state);
    opcamera::Loader loader(FakeOps(), &state);
    const bool ok = loader.ResolveCoreSymbol("do_superphoto") == nullptr;
    ExpectCase("ResolveCoreSymbolBeforeChecksFails", ok, state, 0, 0);
}

void ResolveCoreSymbolReturnsVerifiedAddress() {
    FakeState state;
    AddAllAvailable(state);
    opcamera::Loader loader(FakeOps(), &state);
    loader.RunChecks();
    void *symbol = loader.ResolveCoreSymbol("do_superphoto");
    const auto source = state.symbol_sources.find(symbol);
    const bool ok =
            symbol != nullptr &&
            source != state.symbol_sources.end() &&
            source->second ==
                    "/vendor/lib/libopcamera_native_modules.so";
    ExpectCase("ResolveCoreSymbolReturnsVerifiedAddress", ok, state, 0, loader.Result());
}

void ResolveCoreSymbolRejectsMissingSymbol() {
    FakeState state;
    AddAllAvailable(state);
    opcamera::Loader loader(FakeOps(), &state);
    loader.RunChecks();
    state.missing_symbols.insert("do_absent_symbol");
    const bool ok = loader.ResolveCoreSymbol("do_absent_symbol") == nullptr &&
                    ContainsLog(state, "SYM do_absent_symbol MISSING ");
    ExpectCase("ResolveCoreSymbolRejectsMissingSymbol", ok, state, 0, loader.Result());
}

void ResolveCoreSymbolRejectsWrongSource() {
    FakeState state;
    AddAllAvailable(state);
    opcamera::Loader loader(FakeOps(), &state);
    loader.RunChecks();
    for (auto &entry : state.handle_sources) {
        if (entry.second == "libopcamera_native_modules.so") {
            entry.second = "libwrong_source.so";
        }
    }
    const bool ok = loader.ResolveCoreSymbol("do_superphoto") == nullptr &&
                    ContainsLog(state, "SYM do_superphoto WRONG_SOURCE libwrong_source.so");
    ExpectCase("ResolveCoreSymbolRejectsWrongSource", ok, state, 0, loader.Result());
}

void ResolveCoreSymbolRejectsFailedInventory() {
    FakeState state;
    AddAllAvailable(state);
    state.available_libraries.erase("libmpbase.so");
    opcamera::Loader loader(FakeOps(), &state);
    loader.RunChecks();
    const bool ok = loader.Result() == 2 &&
                    loader.ResolveCoreSymbol("do_superphoto") == nullptr;
    ExpectCase("ResolveCoreSymbolRejectsFailedInventory", ok, state, 2, loader.Result());
}

}  // namespace

int main() {
    AllRequiredLibrariesAndSymbolsAvailable();
    MissingDiagnosticJpegInterface();
    MissingDiagnosticBokehWrapper();
    BothDiagnosticLibrariesMissing();
    MissingRequiredVendorLibrary();
    MissingCoreLibrary();
    MissingRequiredSymbol();
    MissingWatermarkSymbol();
    RequiredLibraryAndSymbolFailure();
    DiagnosticFailureCannotClearRequiredFailure();
    NormalRunDoesNotOpenExcludedLibraries();
    ResolveCoreSymbolBeforeChecksFails();
    ResolveCoreSymbolReturnsVerifiedAddress();
    ResolveCoreSymbolRejectsMissingSymbol();
    ResolveCoreSymbolRejectsWrongSource();
    ResolveCoreSymbolRejectsFailedInventory();

    if (failures != 0) {
        std::cerr << failures << " failed\n";
        return 1;
    }
    std::cout << "16 passed\n";
    return 0;
}
