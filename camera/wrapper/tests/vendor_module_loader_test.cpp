/*
 * Copyright (C) 2026 The LineageOS Project
 * Copyright (C) 2026 Edrick Sinsuan <evcsinsuan@gmail.com>
 * SPDX-License-Identifier: Apache-2.0
 */
#include "vendor_module_loader.h"

#include <cstdio>
#include <cstring>
#include <dlfcn.h>
#include <string>
#include <unistd.h>

namespace {

int g_failures = 0;

void Check(bool condition, const char* message) {
    if (!condition) {
        std::printf("FAIL %s\n", message);
        ++g_failures;
    } else {
        std::printf("PASS %s\n", message);
    }
}

using opcamera::LoadedVendorModule;
using opcamera::LoadVendorCameraModule;
using opcamera::ModuleLoadStatus;

extern "C" {
__attribute__((visibility("default")))
camera_module_t g_public_module = {};
}

std::string FixturePath(const std::string& dir, const char* name) {
    return dir + "/" + name;
}

bool NotLoaded(const std::string& path) {
    void* probe = dlopen(path.c_str(), RTLD_NOLOAD);
    if (probe == nullptr) {
        return true;
    }
    dlclose(probe);
    return false;
}

void ExpectFailure(const std::string& path, ModuleLoadStatus expected,
                   const char* label) {
    LoadedVendorModule result;
    const auto status = LoadVendorCameraModule(
        path.c_str(), &g_public_module, &result);
    Check(status == expected && result.handle == nullptr &&
              result.module == nullptr,
          label);
    Check(NotLoaded(path), "failed load releases the dynamic handle");
}

void TestInvalidArguments(const std::string& valid_path) {
    LoadedVendorModule result;
    Check(LoadVendorCameraModule(nullptr, &g_public_module, &result) ==
              ModuleLoadStatus::InvalidArgument,
          "null path is rejected");
    Check(LoadVendorCameraModule("", &g_public_module, &result) ==
              ModuleLoadStatus::InvalidArgument,
          "empty path is rejected");
    Check(LoadVendorCameraModule(valid_path.c_str(), nullptr, &result) ==
              ModuleLoadStatus::InvalidArgument,
          "null public module is rejected");
    Check(LoadVendorCameraModule(valid_path.c_str(), &g_public_module,
                                 nullptr) ==
              ModuleLoadStatus::InvalidArgument,
          "null result is rejected");
    result.handle = reinterpret_cast<void*>(static_cast<uintptr_t>(1));
    Check(LoadVendorCameraModule(valid_path.c_str(), &g_public_module,
                                 &result) == ModuleLoadStatus::InvalidArgument,
          "non-empty handle result is rejected");
    result = LoadedVendorModule{};
    result.module = &g_public_module;
    Check(LoadVendorCameraModule(valid_path.c_str(), &g_public_module,
                                 &result) == ModuleLoadStatus::InvalidArgument,
          "non-empty module result is rejected");
}

void TestLoaderFixtures(const std::string& dir) {
    ExpectFailure(FixturePath(dir, "missing.so"),
                  ModuleLoadStatus::OpenFailed,
                  "missing file is rejected");
    ExpectFailure(FixturePath(dir, "missing_hmi.so"),
                  ModuleLoadStatus::MissingSymbol,
                  "missing HMI is rejected");
    ExpectFailure(FixturePath(dir, "bad_tag.so"),
                  ModuleLoadStatus::InvalidTag,
                  "bad tag is rejected");
    ExpectFailure(FixturePath(dir, "null_id.so"),
                  ModuleLoadStatus::InvalidId,
                  "null id is rejected");
    ExpectFailure(FixturePath(dir, "other_id.so"),
                  ModuleLoadStatus::InvalidId,
                  "wrong id is rejected");
    ExpectFailure(FixturePath(dir, "bad_api.so"),
                  ModuleLoadStatus::UnsupportedApi,
                  "unsupported module API is rejected");
    ExpectFailure(FixturePath(dir, "missing_methods.so"),
                  ModuleLoadStatus::MissingOperation,
                  "missing methods table is rejected");
    ExpectFailure(FixturePath(dir, "missing_open.so"),
                  ModuleLoadStatus::MissingOperation,
                  "missing open operation is rejected");
    ExpectFailure(FixturePath(dir, "missing_enum.so"),
                  ModuleLoadStatus::MissingOperation,
                  "missing enumeration operation is rejected");
    ExpectFailure(FixturePath(dir, "missing_info.so"),
                  ModuleLoadStatus::MissingOperation,
                  "missing camera info operation is rejected");
    ExpectFailure(FixturePath(dir, "missing_callbacks.so"),
                  ModuleLoadStatus::MissingOperation,
                  "missing callback operation is rejected");
    ExpectFailure(FixturePath(dir, "dependency_only.so"),
                  ModuleLoadStatus::OriginMismatch,
                  "dependency-provided HMI is rejected");
}

void TestValidModules(const std::string& dir) {
    LoadedVendorModule first;
    const std::string first_path = FixturePath(dir, "valid24.so");
    Check(LoadVendorCameraModule(first_path.c_str(), &g_public_module,
                                 &first) == ModuleLoadStatus::Ok &&
              first.handle != nullptr && first.module != nullptr,
          "valid API 2.4 module loads");
    Check(first.module->get_number_of_cameras != nullptr &&
              first.module->get_camera_info != nullptr &&
              first.module->set_callbacks != nullptr,
          "required module operations are preserved");
    void* probe = dlopen(first_path.c_str(), RTLD_NOLOAD | RTLD_NOW);
    Check(probe != nullptr, "successful loader handle keeps module loaded");
    if (probe != nullptr) {
        dlclose(probe);
    }
    hw_device_t* device = nullptr;
    const int open_rc = first.module->common.methods->open(
        &first.module->common, "0", &device);
    Check(open_rc == -33, "vendor open return is preserved");
    using OpenCalls = int (*)();
    using OpenModule = const hw_module_t* (*)();
    using Reset = void (*)();
    auto open_calls = reinterpret_cast<OpenCalls>(
        dlsym(first.handle, "FixtureOpenCalls"));
    auto open_module = reinterpret_cast<OpenModule>(
        dlsym(first.handle, "FixtureOpenModule"));
    auto reset = reinterpret_cast<Reset>(dlsym(first.handle, "FixtureReset"));
    Check(open_calls != nullptr && open_module != nullptr &&
              reset != nullptr,
          "fixture controls resolve");
    if (open_calls != nullptr && open_module != nullptr && reset != nullptr) {
        reset();
        first.module->common.methods->open(&first.module->common, "0",
                                            &device);
        Check(open_calls() == 1 &&
                  open_module() == &first.module->common,
              "vendor open receives its own HMI pointer");
    }
    LoadedVendorModule second;
    const std::string second_path = FixturePath(dir, "valid25_b.so");
    Check(LoadVendorCameraModule(second_path.c_str(), &g_public_module,
                                 &second) == ModuleLoadStatus::Ok &&
              second.module != nullptr,
          "valid API 2.5 module B loads");
    Check(first.module != second.module &&
              std::strcmp(first.module->common.name,
                          second.module->common.name) != 0,
          "two valid module fixtures are distinct");
    dlclose(first.handle);
    Check(NotLoaded(first_path), "explicit close releases loaded module");

    LoadedVendorModule no_legacy;
    const std::string no_legacy_path = FixturePath(dir, "no_legacy.so");
    Check(LoadVendorCameraModule(no_legacy_path.c_str(), &g_public_module,
                                 &no_legacy) == ModuleLoadStatus::Ok &&
              no_legacy.module->open_legacy == nullptr,
          "absent optional open_legacy stays null");
    dlclose(no_legacy.handle);

    LoadedVendorModule alias;
    const std::string link_path = FixturePath(dir, "valid24-link.so");
    unlink(link_path.c_str());
    Check(symlink(first_path.c_str(), link_path.c_str()) == 0,
          "symlink alias fixture is created");
    Check(LoadVendorCameraModule(link_path.c_str(), &g_public_module,
                                 &alias) == ModuleLoadStatus::Ok,
          "same-file symlink alias is accepted");
    if (alias.handle != nullptr) {
        dlclose(alias.handle);
    }
    unlink(link_path.c_str());

    void* self_handle = dlopen(first_path.c_str(), RTLD_NOW | RTLD_LOCAL);
    Check(self_handle != nullptr, "self-reference probe opens fixture");
    if (self_handle != nullptr) {
        const auto* self_hmi = static_cast<const camera_module_t*>(
            dlsym(self_handle, HAL_MODULE_INFO_SYM_AS_STR));
        LoadedVendorModule self_result;
        Check(LoadVendorCameraModule(first_path.c_str(), self_hmi,
                                     &self_result) ==
                  ModuleLoadStatus::RecursiveModule,
              "public module in the loaded fixture is rejected recursively");
        dlclose(self_handle);
    }
    dlclose(second.handle);
}

}  // namespace

int main(int argc, char** argv) {
    if (argc != 2) {
        std::printf("usage: %s <fixture-dir>\n", argv[0]);
        return 2;
    }
    g_public_module = camera_module_t{};
    g_public_module.common.tag = HARDWARE_MODULE_TAG;
    g_public_module.common.id = "opcamera-public";
    const std::string dir = argv[1];
    TestInvalidArguments(FixturePath(dir, "valid24.so"));
    TestLoaderFixtures(dir);
    TestValidModules(dir);
    if (g_failures != 0) {
        std::printf("%d failed\n", g_failures);
        return 1;
    }
    std::printf("ALL PASS\n");
    return 0;
}
