/*
 * Copyright (C) 2026 The LineageOS Project
 * Copyright (C) 2026 Edrick Sinsuan <evcsinsuan@gmail.com>
 * SPDX-License-Identifier: Apache-2.0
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

#if !defined(__arm__) || defined(__aarch64__)
#error "OpCamera HDR smoke requires 32-bit ARM"
#endif
#if !defined(__BYTE_ORDER__) || \
        (__BYTE_ORDER__ != __ORDER_LITTLE_ENDIAN__)
#error "OpCamera HDR smoke requires little-endian ARM32"
#endif

#include "hdr_fixture.h"
#include "hdr_log_capture.h"
#include "hdr_vendor.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/system_properties.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

namespace {

using namespace opcamera::hdr;

enum ProgressKind : uint32_t {
    kProgressJobStart = 1,
    kProgressJobAfterCall = 2,
    kProgressJobEnd = 3,
};

struct ProgressMessage {
    uint32_t kind;
    uint32_t iteration;
    uint32_t stage;
};

int g_progress_fd = -1;

void ReportProgress(ProgressKind kind, uint32_t iteration,
                    uint32_t stage) {
    if (g_progress_fd < 0) {
        return;
    }
    ProgressMessage message = {kind, iteration, stage};
    const ssize_t written = write(g_progress_fd, &message,
                                  sizeof(message));
    (void)written;
}

struct Options {
    const char* case_name = "inventory";
    Route route = Route::RearArcSoft;
    bool front = false;
    bool sensor_set = false;
    char sensor[abi::kSensorBytes + 1] = "imx398";
    uint32_t width = abi::kWidth;
    uint32_t height = abi::kHeight;
    bool iterations_set = false;
    uint32_t iterations = 0;
    bool timeout_set = false;
    uint32_t timeout_seconds = 0;
    bool job_timeout_set = false;
    uint32_t job_timeout_seconds = 0;
    uint32_t seed = 1;
    bool calibration_set = false;
    CalibrationMode calibration = CalibrationMode::SensorPack;
    bool vd_success_code_set = false;
    int vd_success_code = 0;
    bool valid = true;
    const char* error = nullptr;
};

constexpr size_t kGuardCanaryBytes = 16;
constexpr uint8_t kGuardCanary = 0x7c;

bool IsKnownCase(const char* name) {
    const char* cases[] = {
        "inventory", "validate", "ncf", "init", "wrapper",
        "arc-detect", "arc-process", "vd-defaults", "vd-process",
        "lifecycle",
    };
    for (const char* candidate : cases) {
        if (strcmp(name, candidate) == 0) {
            return true;
        }
    }
    return false;
}

uint32_t ParseUnsigned(const char* text, bool* ok) {
    *ok = false;
    if (text == nullptr || text[0] == '\0' || text[0] < '0' ||
        text[0] > '9') {
        return 0;
    }
    for (size_t i = 0; text[i] != '\0'; ++i) {
        if (text[i] < '0' || text[i] > '9') {
            return 0;
        }
    }
    errno = 0;
    char* end = nullptr;
    const unsigned long value = strtoul(text, &end, 10);
    if (errno == ERANGE || end == nullptr || *end != '\0' ||
        value > 0xffffffffUL) {
        return 0;
    }
    *ok = true;
    return static_cast<uint32_t>(value);
}

bool ParseCalibration(const char* text, CalibrationMode* mode) {
    if (text == nullptr) {
        return false;
    }
    if (strcmp(text, "sensor-pack") == 0) {
        *mode = CalibrationMode::SensorPack;
        return true;
    }
    if (strcmp(text, "iso617-control") == 0) {
        *mode = CalibrationMode::Iso617Control;
        return true;
    }
    if (strcmp(text, "not-applicable") == 0) {
        *mode = CalibrationMode::NotApplicable;
        return true;
    }
    return false;
}

Options ParseOptions(int argc, char** argv) {
    Options options;
    for (int i = 1; i < argc; ++i) {
        const char* arg = argv[i];
        if (i + 1 >= argc) {
            options.valid = false;
            options.error = "missing_value";
            return options;
        }
        const char* value = argv[++i];
        bool ok = true;
        if (strcmp(arg, "--case") == 0) {
            options.case_name = value;
        } else if (strcmp(arg, "--camera") == 0) {
            if (strcmp(value, "rear") == 0) {
                options.front = false;
                options.route = Route::RearArcSoft;
            } else if (strcmp(value, "front") == 0) {
                options.front = true;
                options.route = Route::FrontVisidon;
            } else {
                options.valid = false;
                options.error = "bad_camera";
                return options;
            }
        } else if (strcmp(arg, "--sensor") == 0) {
            if (strlen(value) > abi::kSensorBytes) {
                options.valid = false;
                options.error = "bad_sensor";
                return options;
            }
            memset(options.sensor, 0, sizeof(options.sensor));
            memcpy(options.sensor, value, strlen(value));
            options.sensor_set = true;
        } else if (strcmp(arg, "--width") == 0) {
            options.width = ParseUnsigned(value, &ok);
        } else if (strcmp(arg, "--height") == 0) {
            options.height = ParseUnsigned(value, &ok);
        } else if (strcmp(arg, "--iterations") == 0) {
            options.iterations = ParseUnsigned(value, &ok);
            options.iterations_set = true;
        } else if (strcmp(arg, "--timeout-seconds") == 0) {
            options.timeout_seconds = ParseUnsigned(value, &ok);
            options.timeout_set = true;
            if (ok && (options.timeout_seconds == 0 ||
                       options.timeout_seconds > 86400)) {
                ok = false;
            }
        } else if (strcmp(arg, "--job-timeout-seconds") == 0) {
            options.job_timeout_seconds = ParseUnsigned(value, &ok);
            options.job_timeout_set = true;
            if (ok && (options.job_timeout_seconds == 0 ||
                       options.job_timeout_seconds > 86400)) {
                ok = false;
            }
        } else if (strcmp(arg, "--seed") == 0) {
            options.seed = ParseUnsigned(value, &ok);
        } else if (strcmp(arg, "--calibration") == 0) {
            if (!ParseCalibration(value, &options.calibration)) {
                ok = false;
            } else {
                options.calibration_set = true;
            }
        } else if (strcmp(arg, "--vd-success-code") == 0) {
            const uint32_t parsed = ParseUnsigned(value, &ok);
            if (ok && parsed > 0x7fffffffU) {
                ok = false;
            }
            if (ok) {
                options.vd_success_code = static_cast<int>(parsed);
                options.vd_success_code_set = true;
            }
        } else {
            options.valid = false;
            options.error = "unknown_option";
            return options;
        }
        if (!ok) {
            options.valid = false;
            options.error = "bad_value";
            return options;
        }
    }
    if (!IsKnownCase(options.case_name)) {
        options.valid = false;
        options.error = "bad_case";
        return options;
    }
    const bool lifecycle = strcmp(options.case_name, "lifecycle") == 0;
    if (options.iterations_set) {
        if (lifecycle && options.iterations != 100) {
            options.valid = false;
            options.error = "bad_iterations";
            return options;
        }
        if (!lifecycle && options.iterations != 1) {
            options.valid = false;
            options.error = "bad_iterations";
            return options;
        }
    } else {
        options.iterations = lifecycle ? 100 : 1;
    }
    if (options.timeout_set) {
        if (options.timeout_seconds == 0 ||
            options.timeout_seconds > 86400) {
            options.valid = false;
            options.error = "bad_timeout";
            return options;
        }
    } else {
        options.timeout_seconds = lifecycle ? 7200 : 60;
    }
    if (options.job_timeout_set) {
        if (options.job_timeout_seconds == 0 ||
            options.job_timeout_seconds > 86400) {
            options.valid = false;
            options.error = "bad_job_timeout";
            return options;
        }
    } else {
        options.job_timeout_seconds = lifecycle ? 300 : 60;
    }
    if (!options.sensor_set) {
        memcpy(options.sensor, options.front ?
               abi::kFrontSensor : abi::kRearSensor, abi::kSensorBytes);
        options.sensor[abi::kSensorBytes] = '\0';
    } else {
        char expected[abi::kSensorBytes + 1] = {};
        memcpy(expected, options.front ?
               abi::kFrontSensor : abi::kRearSensor, abi::kSensorBytes);
        if (memcmp(options.sensor, expected, abi::kSensorBytes) != 0) {
            options.valid = false;
            options.error = "bad_sensor";
            return options;
        }
    }
    const bool rear_only = strcmp(options.case_name, "arc-detect") == 0 ||
                           strcmp(options.case_name, "arc-process") == 0;
    const bool front_only = strcmp(options.case_name, "vd-defaults") == 0 ||
                            strcmp(options.case_name, "vd-process") == 0;
    if ((rear_only && options.front) || (front_only && !options.front)) {
        options.valid = false;
        options.error = "bad_case_camera";
        return options;
    }
    if (!options.calibration_set) {
        if (strcmp(options.case_name, "ncf") == 0) {
            options.calibration = CalibrationMode::SensorPack;
        } else if (options.front) {
            options.calibration = CalibrationMode::NotApplicable;
        } else {
            options.calibration = CalibrationMode::SensorPack;
        }
    }
    if (options.front &&
        options.calibration == CalibrationMode::Iso617Control) {
        options.valid = false;
        options.error = "bad_calibration";
        return options;
    }
    if (!options.front &&
        options.calibration == CalibrationMode::NotApplicable) {
        options.valid = false;
        options.error = "bad_calibration";
        return options;
    }
    return options;
}

int ExitFor(Result result) {
    switch (result) {
        case Result::Pass: return 0;
        case Result::InvalidRequest: return 2;
        case Result::UnsupportedResolution: return 3;
        case Result::UnsupportedSensor: return 3;
        case Result::MissingCalibration: return 3;
        case Result::CalibrationMismatch: return 3;
        case Result::UnknownAbi: return 4;
        case Result::WrongDomain: return 5;
        case Result::SymbolMismatch: return 5;
        case Result::VendorFailure: return 5;
        case Result::OutputUnproven: return 5;
        case Result::Corruption: return 6;
        case Result::Timeout: return 7;
        case Result::ResourceFailure: return 8;
        case Result::EvidenceMissing: return 9;
    }
    return 9;
}

const char* CameraName(const Options& options) {
    return options.front ? "front" : "rear";
}

void PrintQuoted(const char* value) {
    char buffer[4096];
    if (FormatJsonString(value != nullptr ? value : "",
                         buffer, sizeof(buffer))) {
        fputs(buffer, stdout);
    } else {
        fputs("\"\"", stdout);
    }
}

void PrintRecord(const Options& options, const char* detail,
                 Result result, uint32_t vendor_calls) {
    printf("{\"case\":");
    PrintQuoted(options.case_name);
    printf(",\"camera\":");
    PrintQuoted(CameraName(options));
    printf(",\"sensor\":");
    PrintQuoted(options.sensor);
    printf(",\"width\":%u,\"height\":%u,\"calibration\":",
           static_cast<unsigned>(options.width),
           static_cast<unsigned>(options.height));
    PrintQuoted(CalibrationModeName(options.calibration));
    printf(",\"result\":\"%s\",\"vendor_calls\":%u,\"exit\":%d",
           ResultName(result), static_cast<unsigned>(vendor_calls),
           ExitFor(result));
    if (detail != nullptr && detail[0] != '\0') {
        printf(",%s", detail);
    }
    printf("}\n");
}

void PrintHex(const uint8_t* bytes, size_t size) {
    for (size_t i = 0; i < size; ++i) {
        printf("%02x", bytes[i]);
    }
}

bool ReadSelinuxContext(char* buffer, size_t size) {
    if (buffer == nullptr || size == 0) {
        return false;
    }
    memset(buffer, 0, size);
    FILE* file = fopen("/proc/self/attr/current", "r");
    if (file == nullptr) {
        return false;
    }
    bool ok = fgets(buffer, static_cast<int>(size), file) != nullptr;
    fclose(file);
    if (!ok) {
        buffer[0] = '\0';
        return false;
    }
    const size_t length = strlen(buffer);
    if (length > 0 && buffer[length - 1] == '\n') {
        buffer[length - 1] = '\0';
    }
    if (buffer[0] == '\0' || strcmp(buffer, "unknown") == 0) {
        return false;
    }
    return true;
}

struct PropertyReadState {
    char* buffer;
    size_t size;
    bool called;
    bool overflow;
};

void PropertyReadCallback(void* cookie, const char* name,
                          const char* value, uint32_t serial) {
    (void)name;
    (void)serial;
    PropertyReadState* state = static_cast<PropertyReadState*>(cookie);
    if (state == nullptr || state->buffer == nullptr || state->size == 0 ||
        value == nullptr) {
        return;
    }
    state->called = true;
    const size_t length = strlen(value);
    if (length + 1 > state->size) {
        state->overflow = true;
        state->buffer[0] = '\0';
        return;
    }
    memcpy(state->buffer, value, length + 1);
}

bool ReadProperty(const char* name, char* buffer, size_t size,
                  bool* present) {
    if (buffer == nullptr || size == 0 || name == nullptr ||
        present == nullptr) {
        return false;
    }
    memset(buffer, 0, size);
    *present = false;
    const prop_info* info = __system_property_find(name);
    if (info == nullptr) {
        return true;
    }
    *present = true;
    PropertyReadState state = {buffer, size, false, false};
    __system_property_read_callback(info, PropertyReadCallback, &state);
    return state.called && !state.overflow;
}

struct EnvironmentPreflight {
    EnvironmentState state = {};
    char ashdr_debug[PROP_VALUE_MAX] = {};
    char ashdr[PROP_VALUE_MAX] = {};
    char vdhdr[PROP_VALUE_MAX] = {};
    char hdrdump[PROP_VALUE_MAX] = {};
};

EnvironmentPreflight ReadEnvironment() {
    EnvironmentPreflight env;
    env.state.context_ok = ReadSelinuxContext(
            env.state.context, sizeof(env.state.context));
    if (!env.state.context_ok) {
        snprintf(env.state.context, sizeof(env.state.context), "unknown");
    }
    char control[32] = {};
    bool control_present = false;
    const bool control_ok = ReadProperty(
            "ro.build.version.sdk", control, sizeof(control),
            &control_present) && control_present && control[0] != '\0';
    bool a_present = false;
    bool v_present = false;
    bool h_present = false;
    bool d_present = false;
    const bool d = ReadProperty("persist.camera.ashdr.debug",
                                env.ashdr_debug, sizeof(env.ashdr_debug),
                                &d_present);
    const bool a = ReadProperty("persist.camera.ashdrdump",
                                env.ashdr, sizeof(env.ashdr), &a_present);
    const bool v = ReadProperty("persist.camera.vdhdrdump",
                                env.vdhdr, sizeof(env.vdhdr), &v_present);
    const bool h = ReadProperty("persist.camera.hdrdump",
                                env.hdrdump, sizeof(env.hdrdump), &h_present);
    env.state.control_prop_readable = control_ok;
    env.state.props_readable = control_ok && d && a && v && h;
    const bool a_disabled = !a_present || env.ashdr[0] == '\0' ||
                            strcmp(env.ashdr, "0") == 0;
    const bool v_disabled = !v_present || env.vdhdr[0] == '\0' ||
                            strcmp(env.vdhdr, "0") == 0;
    const bool h_disabled = !h_present || env.hdrdump[0] == '\0' ||
                            strcmp(env.hdrdump, "0") == 0;
    const bool d_disabled = !d_present || env.ashdr_debug[0] == '\0' ||
                            strcmp(env.ashdr_debug, "0") == 0;
    env.state.props_disabled = env.state.props_readable &&
                               a_disabled && v_disabled && h_disabled &&
                               d_disabled;
    return env;
}

Result CheckEnvironment(const Options& options,
                        const EnvironmentPreflight& env,
                        bool processing,
                        bool abi_verified) {
    return CheckVendorGate(options.route, abi_verified, processing,
                           env.state, kApprovedVendorContext);
}

bool ReadAvailableBytes(uint64_t* available) {
    if (available == nullptr) {
        return false;
    }
    FILE* file = fopen("/proc/meminfo", "r");
    if (file == nullptr) {
        return false;
    }
    char line[256];
    bool found = false;
    while (fgets(line, sizeof(line), file) != nullptr) {
        unsigned long long kb = 0;
        if (sscanf(line, "MemAvailable: %llu kB", &kb) == 1) {
            *available = static_cast<uint64_t>(kb) * 1024;
            found = true;
            break;
        }
    }
    fclose(file);
    return found;
}

bool GuardedAllocate(size_t size,
                     size_t* mapping_bytes,
                     void** mapping,
                     uint8_t** data,
                     size_t* accessible) {
    if (size == 0 || mapping_bytes == nullptr || mapping == nullptr ||
        data == nullptr || accessible == nullptr) {
        return false;
    }
    const long page_value = sysconf(_SC_PAGESIZE);
    if (page_value <= 0 || page_value > 65536) {
        return false;
    }
    const size_t page_size = static_cast<size_t>(page_value);
    if (size > SIZE_MAX - kGuardCanaryBytes) {
        return false;
    }
    const size_t padded = size + kGuardCanaryBytes;
    if (padded > SIZE_MAX - (page_size - 1)) {
        return false;
    }
    *accessible = (padded + page_size - 1) & ~(page_size - 1);
    if (*accessible == 0 || *accessible > SIZE_MAX - page_size * 2) {
        return false;
    }
    *mapping_bytes = page_size + *accessible + page_size;
    void* region = mmap(nullptr, *mapping_bytes,
                        PROT_READ | PROT_WRITE,
                        MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (region == MAP_FAILED) {
        return false;
    }
    uint8_t* base = static_cast<uint8_t*>(region);
    if (mprotect(base, page_size, PROT_NONE) != 0 ||
        mprotect(base + page_size + *accessible, page_size,
                 PROT_NONE) != 0) {
        munmap(region, *mapping_bytes);
        return false;
    }
    *mapping = region;
    *data = base + page_size;
    memset(*data, 0, *accessible);
    memset(*data + size, kGuardCanary, *accessible - size);
    return true;
}

bool GuardedIntact(const uint8_t* data, size_t size, size_t accessible) {
    if (data == nullptr || accessible < size + kGuardCanaryBytes) {
        return false;
    }
    for (size_t i = size; i < accessible; ++i) {
        if (data[i] != kGuardCanary) {
            return false;
        }
    }
    return true;
}

constexpr uint32_t kOwnershipQuarantineMs = 2000;
constexpr uint32_t kQuiescenceHoldMs = 1000;

bool ProtectGuardedRegion(uint8_t* data, size_t accessible, int prot) {
    return data != nullptr && accessible > 0 &&
           mprotect(data, accessible, prot) == 0;
}

bool RunOwnershipQuarantine(SyntheticFrames* frames,
                            uint8_t* descriptors_data,
                            size_t descriptors_size,
                            size_t descriptors_accessible,
                            uint8_t* job_data,
                            size_t job_size,
                            size_t job_accessible,
                            uint8_t* context_data,
                            size_t context_size,
                            size_t context_accessible) {
    if (frames == nullptr) {
        return false;
    }
    const bool quarantined =
            frames->QuarantineBuffers() == Result::Pass &&
            ProtectGuardedRegion(descriptors_data, descriptors_accessible,
                                 PROT_NONE) &&
            ProtectGuardedRegion(job_data, job_accessible, PROT_NONE) &&
            ProtectGuardedRegion(context_data, context_accessible,
                                 PROT_NONE);
    if (!quarantined) {
        frames->RestoreBuffers();
        ProtectGuardedRegion(descriptors_data, descriptors_accessible,
                             PROT_READ | PROT_WRITE);
        ProtectGuardedRegion(job_data, job_accessible,
                             PROT_READ | PROT_WRITE);
        ProtectGuardedRegion(context_data, context_accessible,
                             PROT_READ | PROT_WRITE);
        return false;
    }
    usleep(kOwnershipQuarantineMs * 1000U);
    const bool restored =
            frames->RestoreBuffers() == Result::Pass &&
            ProtectGuardedRegion(descriptors_data, descriptors_accessible,
                                 PROT_READ | PROT_WRITE) &&
            ProtectGuardedRegion(job_data, job_accessible,
                                 PROT_READ | PROT_WRITE) &&
            ProtectGuardedRegion(context_data, context_accessible,
                                 PROT_READ | PROT_WRITE);
    if (!restored) {
        return false;
    }
    return frames->CheckGuards() == Result::Pass &&
           GuardedIntact(descriptors_data, descriptors_size,
                         descriptors_accessible) &&
           GuardedIntact(job_data, job_size, job_accessible) &&
           GuardedIntact(context_data, context_size, context_accessible);
}

bool EvaluateProcessingLog(const Options& options,
                           bool* vd_found,
                           int* vd_code) {
    if (vd_found != nullptr) {
        *vd_found = false;
    }
    if (vd_code != nullptr) {
        *vd_code = 0;
    }
    if (options.front) {
        int code = 0;
        const bool found = opcamera_log_capture_find_int(
                "OPCAMERA_VDHDR", "VDHDR_Process=", &code);
        if (vd_found != nullptr) {
            *vd_found = found;
        }
        if (vd_code != nullptr) {
            *vd_code = code;
        }
        return options.vd_success_code_set && found &&
               code == options.vd_success_code &&
               !opcamera_log_capture_contains(
                       "OPCAMERA_VDHDR",
                       "VDInitializeHDRWithCores fail") &&
               !opcamera_log_capture_contains(
                       "OPCAMERA_VDHDR", "Error in release") &&
               !opcamera_log_capture_contains(
                       "OPCAM_SERVICE_PROC", "process hdr failed");
    }
    return opcamera_log_capture_contains(
                   "OPCAMERA_HDR", "process PASS, result 0") &&
           !opcamera_log_capture_contains(
                   "OPCAMERA_HDR", "process error ") &&
           !opcamera_log_capture_contains(
                   "OPCAM_SERVICE_PROC", "process hdr failed");
}

Result BuildRequest(const Options& options, abi::RequestV1* request) {
    if (request == nullptr) {
        return Result::InvalidRequest;
    }
    memset(request, 0, sizeof(*request));
    request->size = sizeof(*request);
    request->version = abi::kVersion;
    request->cameraId = options.front ? 1 : 0;
    request->facing = options.front ?
            abi::kFacingFront : abi::kFacingBack;
    request->width = options.width;
    request->height = options.height;
    request->format = abi::kRequestFormatProjectCandidate;
    request->yStride = options.width;
    request->yScanlines = options.height;
    request->uvStride = options.width;
    request->uvScanlines = options.height / 2;
    request->frameCount = abi::kFrameCount;
    request->exposureNs[0] = 1000000;
    request->exposureNs[1] = 4000000;
    request->exposureNs[2] = 16000000;
    request->sensitivity[0] = 100;
    request->sensitivity[1] = 400;
    request->sensitivity[2] = 1600;
    request->aeCompIndex[0] = -2;
    request->aeCompIndex[1] = 0;
    request->aeCompIndex[2] = 2;
    request->aeLocked = 1;
    request->awbLocked = 1;
    request->flashFired = 0;
    request->rotation = 0;
    const uint64_t frame = static_cast<uint64_t>(options.width) *
            options.height * 3 / 2;
    request->outputMaxBytes = frame > UINT32_MAX ?
            UINT32_MAX : static_cast<uint32_t>(frame);
    memcpy(request->sensorName, options.sensor, abi::kSensorBytes);
    memcpy(request->nativeModuleSha256, abi::kNativeModuleSha256,
           sizeof(request->nativeModuleSha256));
    request->reserved = 0;
    return Result::Pass;
}

Result BuildJob(const Options& options,
                const abi::RequestV1& request,
                CalibrationMode calibration,
                const abi::Frame32* descriptors,
                abi::JobPrefix32* job,
                abi::Frame32** output) {
    if (job == nullptr || output == nullptr || descriptors == nullptr) {
        return Result::InvalidRequest;
    }
    const Result calibration_result =
            CalibrationPolicy::ValidateWorkerCalibration(options.route,
                                                         calibration);
    if (calibration_result != Result::Pass) {
        return calibration_result;
    }
    memset(job, 0, sizeof(*job));
    memcpy(job->name04, request.sensorName, abi::kSensorBytes);
    memcpy(job->name24, request.sensorName, abi::kSensorBytes);
    job->frameCount = abi::kFrameCount;
    size_t order[abi::kFrameCount] = {};
    const Result order_result =
            FrameOrder::DescriptorOrder(options.route, order);
    if (order_result != Result::Pass) {
        return order_result;
    }
    for (size_t i = 0; i < abi::kFrameCount; ++i) {
        if (order[i] >= abi::kFrameCount) {
            return Result::InvalidRequest;
        }
        abi::Frame32& descriptor =
                const_cast<abi::Frame32&>(descriptors[order[i]]);
        const uintptr_t address =
                reinterpret_cast<uintptr_t>(&descriptor);
        if (!SyntheticFrames::NarrowAddress(address, &job->frames[i])) {
            return Result::ResourceFailure;
        }
    }
    job->rotationCandidate = request.rotation;
    job->word1c4 = options.route == Route::RearArcSoft ? 2u : 0u;
    job->isoCandidate = options.route == Route::RearArcSoft ? 0u : 100u;
    *output = const_cast<abi::Frame32*>(&descriptors[abi::kFrameCount]);
    return Result::Pass;
}

Result OpenAndResolve(const Options& options,
                      VendorLibraries* libraries,
                      bool include_route_library,
                      bool processing,
                      bool abi_verified) {
    if (libraries == nullptr) {
        return Result::InvalidRequest;
    }
    Result result = libraries->VerifyFiles();
    if (result != Result::Pass) {
        return result;
    }
    result = libraries->OpenForRoute(options.route, include_route_library);
    if (result != Result::Pass) {
        return result;
    }
    result = libraries->ResolveForRoute(options.route);
    if (result != Result::Pass) {
        return result;
    }
    (void)processing;
    (void)abi_verified;
    return Result::Pass;
}

Result RunInventory(const Options& options) {
    const EnvironmentPreflight env = ReadEnvironment();
    uint8_t native_digest[32] = {};
    uint64_t size = 0;
    const Result native = VerifyFileHash(
            "/vendor/lib/libopcamera_native_modules.so",
            abi::kNativeModuleSha256, &size, native_digest);
    printf("{\"case\":\"inventory\",\"pid\":%d,\"uid\":%u,\"selinux\":",
           static_cast<int>(getpid()), static_cast<unsigned>(getuid()));
    PrintQuoted(env.state.context);
    printf(",\"native_hash_result\":\"%s\",\"native_sha256\":\"",
           ResultName(native));
    PrintHex(native_digest, sizeof(native_digest));
    printf("\",\"native_size\":%llu,\"props_readable\":%s,"
           "\"props_ok\":%s,\"ashdr_debug\":",
           static_cast<unsigned long long>(size),
           env.state.props_readable ? "true" : "false",
           env.state.props_disabled ? "true" : "false");
    PrintQuoted(env.ashdr_debug);
    printf(",\"ashdrdump\":");
    PrintQuoted(env.ashdr);
    printf(",\"vdhdrdump\":");
    PrintQuoted(env.vdhdr);
    printf(",\"hdrdump\":");
    PrintQuoted(env.hdrdump);
    printf("}\n");
    const char* library_paths[] = {
        "/vendor/lib/libarcsoft_hdr_denoise_api.so",
        "/vendor/lib/libVDHDRAPI.so",
    };
    const uint8_t* library_hashes[] = {
        kArcSoftLibrarySha256,
        kVdLibrarySha256,
    };
    for (size_t i = 0; i < 2; ++i) {
        uint8_t digest[32] = {};
        const Result hashed = VerifyFileHash(library_paths[i],
                                             library_hashes[i],
                                             &size, digest);
        printf("{\"case\":\"inventory\",\"library\":");
        PrintQuoted(library_paths[i]);
        printf(",\"hash_result\":\"%s\",\"library_sha256\":\"",
               ResultName(hashed));
        PrintHex(digest, sizeof(digest));
        printf("\",\"size\":%llu}\n",
               static_cast<unsigned long long>(size));
    }
    CalibrationFileEvidence evidence = {};
    const char* ncf_paths[] = {
        "/vendor/etc/camera/ashdr/ncf_pack_imx398.ncf",
        "/vendor/etc/camera/ashdr/ncf_pack_imx371.ncf",
        "/vendor/etc/camera/ashdr/ncf_pack.ncf",
        "/vendor/etc/camera/ashdr/iso617_4608x3456.ncf",
    };
    for (const char* path : ncf_paths) {
        evidence = CalibrationFileEvidence{};
        const bool probed = ProbeCalibrationFile(nullptr, path, &evidence);
        printf("{\"case\":\"inventory\",\"file\":");
        PrintQuoted(path);
        printf(",\"probed\":%s,\"exists\":%s,\"readable\":%s,"
               "\"regular\":%s,\"size\":%llu,\"inode\":%llu,"
               "\"device\":%llu,\"sha256\":\"",
               probed ? "true" : "false",
               evidence.exists ? "true" : "false",
               evidence.readable ? "true" : "false",
               evidence.regular ? "true" : "false",
               static_cast<unsigned long long>(evidence.size),
               static_cast<unsigned long long>(evidence.inode),
               static_cast<unsigned long long>(evidence.device));
        PrintHex(evidence.sha256, sizeof(evidence.sha256));
        printf("\",\"vendor_open_observed\":false}\n");
    }
    Result result = Result::Pass;
    if (!env.state.props_readable || !env.state.props_disabled) {
        result = Result::EvidenceMissing;
    } else {
        VendorLibraries libraries;
        result = libraries.VerifyFiles();
        if (result == Result::Pass) {
            result = libraries.OpenForRoute(options.route, true);
            if (result == Result::Pass) {
                result = libraries.ResolveForRoute(options.route);
            }
            if (result == Result::Pass) {
                libraries.MarkQuiescent();
                const Result closed = libraries.CloseAfterQuiescence();
                if (closed != Result::Pass) {
                    result = closed;
                }
            }
            char ledger[128] = {};
            snprintf(ledger, sizeof(ledger),
                     ",\"loader_opened\":%u,\"loader_closed\":%u,"
                     "\"loader_outstanding\":%d",
                     static_cast<unsigned>(libraries.Ledger().opened()),
                     static_cast<unsigned>(libraries.Ledger().closed()),
                     static_cast<int>(libraries.Ledger().outstanding()));
            char detail[384] = {};
            snprintf(detail, sizeof(detail),
                     "\"role\":\"inventory\",\"props_ok\":%s%s",
                     env.state.props_disabled ? "true" : "false", ledger);
            PrintRecord(options, detail, result, 0);
            return result;
        }
    }
    PrintRecord(options, "\"role\":\"inventory\"", result, 0);
    return result;
}

Result RunValidate(const Options& options, const abi::RequestV1& request) {
    Geometry geometry = {};
    const Result result = RequestValidator::Validate(
            request, options.route, &geometry);
    char detail[160] = {};
    snprintf(detail, sizeof(detail),
             "\"y_bytes\":%u,\"uv_bytes\":%u,\"frame_bytes\":%u,"
             "\"total_bytes\":%u",
             geometry.yBytes, geometry.uvBytes, geometry.frameBytes,
             geometry.totalBytes);
    PrintRecord(options, detail, result, 0);
    return result;
}

Result RunNcf(const Options& options, const abi::RequestV1& request) {
    Geometry geometry = {};
    Result result = RequestValidator::Validate(
            request, options.route, &geometry);
    char path[128] = {};
    CalibrationFileEvidence evidence = {};
    if (result == Result::Pass) {
        CalibrationContext context = {ProbeCalibrationFile, nullptr};
        result = CalibrationPolicy::Resolve(
                request, options.route, options.calibration,
                path, sizeof(path), &context);
        if (path[0] != '\0') {
            ProbeCalibrationFile(nullptr, path, &evidence);
        }
    }
    const bool fallback_permitted =
            options.route == Route::RearArcSoft &&
            options.calibration == CalibrationMode::SensorPack;
    const bool fallback_used = fallback_permitted &&
            strcmp(path, "/vendor/etc/camera/ashdr/iso617_4608x3456.ncf") == 0;
    char detail[768] = {};
    int offset = snprintf(detail, sizeof(detail),
                          "\"requested_path\":\"%s\","
                          "\"fallback_permitted\":%s,"
                          "\"fallback_used\":%s,"
                          "\"vendor_open_observed\":false,"
                          "\"exists\":%s,\"readable\":%s,"
                          "\"regular\":%s,\"size\":%llu,"
                          "\"inode\":%llu,\"device\":%llu,"
                          "\"sha256\":\"",
                          path,
                          fallback_permitted ? "true" : "false",
                          fallback_used ? "true" : "false",
                          evidence.exists ? "true" : "false",
                          evidence.readable ? "true" : "false",
                          evidence.regular ? "true" : "false",
                          static_cast<unsigned long long>(evidence.size),
                          static_cast<unsigned long long>(evidence.inode),
                          static_cast<unsigned long long>(evidence.device));
    if (offset > 0 && static_cast<size_t>(offset) < sizeof(detail)) {
        for (size_t i = 0; i < sizeof(evidence.sha256); ++i) {
            offset += snprintf(detail + offset, sizeof(detail) - offset,
                               "%02x", evidence.sha256[i]);
        }
    }
    if (offset > 0 && static_cast<size_t>(offset) < sizeof(detail)) {
        snprintf(detail + offset, sizeof(detail) - offset,
                 "\",\"visidon_ncf_consumption\":\"%s\"",
                 options.front ? "not_observed" : "not_applicable");
    }
    PrintRecord(options, detail, result, 0);
    return result;
}

Result RunInit(const Options& options) {
    const EnvironmentPreflight env = ReadEnvironment();
    Result result = CheckEnvironment(options, env, true, true);
    uint32_t calls = 0;
    LoaderLedger ledger = {};
    if (result == Result::Pass) {
        VendorLibraries libraries;
        result = OpenAndResolve(options, &libraries, false, false, true);
        if (result == Result::Pass) {
            WrapperProbe probe(libraries.Symbols());
            result = probe.RunInitOnly(options.route);
            calls = 1;
        }
        ledger = libraries.Ledger();
        const Result closed = libraries.CloseAfterQuiescence();
        if (result == Result::Pass && closed != Result::Pass) {
            result = closed;
        }
    }
    char detail[256] = {};
    snprintf(detail, sizeof(detail),
             "\"stage\":\"init\",\"release_called\":false,"
             "\"loader_opened\":%u,\"loader_closed\":%u,"
             "\"loader_outstanding\":%d",
             static_cast<unsigned>(ledger.opened()),
             static_cast<unsigned>(ledger.closed()),
             static_cast<int>(ledger.outstanding()));
    PrintRecord(options, detail, result, calls);
    return result;
}

Result RunWrapper(const Options& options, const abi::RequestV1& request) {
    Geometry geometry = {};
    Result result = RequestValidator::Validate(
            request, options.route, &geometry);
    uint64_t available = 0;
    if (result == Result::Pass) {
        if (!ReadAvailableBytes(&available)) {
            result = Result::EvidenceMissing;
        } else {
            result = MemoryBudget::Check(options.route, geometry, available);
        }
    }
    CalibrationContext context = {ProbeCalibrationFile, nullptr};
    char path[128] = {};
    if (result == Result::Pass) {
        result = CalibrationPolicy::Resolve(
                request, options.route, options.calibration,
                path, sizeof(path), &context);
    }
    const EnvironmentPreflight env = ReadEnvironment();
    if (result == Result::Pass) {
        result = CheckEnvironment(options, env, true, true);
    }
    if (result != Result::Pass) {
        char detail[768] = {};
        snprintf(detail, sizeof(detail),
                 "\"calibration_path\":\"%s\",\"context\":\"%s\","
                 "\"props_ok\":%s,\"requested_output_bytes\":%u",
                 path, env.state.context,
                 env.state.props_disabled ? "true" : "false",
                 static_cast<unsigned>(geometry.frameBytes));
        PrintRecord(options, detail, result, 0);
        return result;
    }
    VendorLibraries libraries;
    result = OpenAndResolve(options, &libraries, false, true, true);
    uint32_t calls = 0;
    OutputObservation observation = {};
    CompletionEvidence evidence = {};
    Result output_result = Result::EvidenceMissing;
    bool processing_log_confirmed = false;
    bool vd_code_found = false;
    int vd_process_code = 0;
    bool guards_intact = true;
    size_t descriptors_size = sizeof(abi::Frame32) * (abi::kFrameCount + 1);
    size_t job_size = sizeof(abi::JobPrefix32);
    constexpr size_t kServiceContextBytes = 256;
    size_t descriptors_mapping_bytes = 0;
    size_t job_mapping_bytes = 0;
    size_t context_mapping_bytes = 0;
    size_t descriptors_accessible = 0;
    size_t job_accessible = 0;
    size_t context_accessible = 0;
    void* descriptors_mapping = nullptr;
    void* job_mapping = nullptr;
    void* context_mapping = nullptr;
    uint8_t* descriptors_data = nullptr;
    uint8_t* job_data = nullptr;
    uint8_t* context_data = nullptr;
    SyntheticFrames frames;
    if (result == Result::Pass) {
        result = frames.Allocate(geometry);
    }
    if (result == Result::Pass) {
        result = frames.Prepare(options.seed);
    }
    if (result == Result::Pass) {
        if (!GuardedAllocate(descriptors_size, &descriptors_mapping_bytes,
                             &descriptors_mapping, &descriptors_data,
                             &descriptors_accessible) ||
            !GuardedAllocate(job_size, &job_mapping_bytes,
                             &job_mapping, &job_data, &job_accessible) ||
            !GuardedAllocate(kServiceContextBytes, &context_mapping_bytes,
                             &context_mapping, &context_data,
                             &context_accessible)) {
            result = Result::ResourceFailure;
        }
    }
    abi::Frame32* descriptors =
            reinterpret_cast<abi::Frame32*>(descriptors_data);
    abi::JobPrefix32* job =
            reinterpret_cast<abi::JobPrefix32*>(job_data);
    abi::Frame32* output = nullptr;
    if (result == Result::Pass) {
        memset(descriptors, 0, descriptors_size);
        result = frames.BuildDescriptors(descriptors);
    }
    if (result == Result::Pass) {
        result = BuildJob(options, request, options.calibration,
                          descriptors, job, &output);
    }
    if (result == Result::Pass) {
        WrapperProbe probe(libraries.Symbols());
        const bool invoked = libraries.Symbols().run_wrapper != nullptr;
        ResourceSnapshot pre_job = {};
        if (!invoked || CollectResources(&pre_job) != Result::Pass) {
            result = invoked ? Result::ResourceFailure : Result::SymbolMismatch;
        }
        if (result == Result::Pass) {
            ReportProgress(kProgressJobStart, 0, 1);
            opcamera_log_capture_start();
            result = probe.RunJob(options.route, job, output,
                                  context_data, &evidence);
            calls = 1;
            ReportProgress(kProgressJobAfterCall, 0, 1);
            evidence.ownership_released = RunOwnershipQuarantine(
                    &frames, descriptors_data, descriptors_size,
                    descriptors_accessible, job_data, job_size,
                    job_accessible, context_data, kServiceContextBytes,
                    context_accessible);
            WorkerQuiescenceObservation quiescence = {};
            const Result quiescence_result = ProbeWorkerQuiescence(
                    pre_job.threads, kQuiescenceHoldMs, &quiescence);
            evidence.worker_quiescent =
                    quiescence_result == Result::Pass &&
                    quiescence.named_workers_absent &&
                    quiescence.baseline_restored && quiescence.sustained;
            evidence.thread_baseline_restored = quiescence.baseline_restored;
            opcamera_log_capture_stop();
            processing_log_confirmed = EvaluateProcessingLog(
                    options, &vd_code_found, &vd_process_code);
        }
        if (!CompletionPolicy::MayInspectBuffers(evidence)) {
            char missing[1200] = {};
            snprintf(missing, sizeof(missing),
                     "\"calibration_path\":\"%s\",\"context\":\"%s\","
                     "\"output_inspected\":false,"
                     "\"completion\":{\"call_returned\":%s,"
                     "\"processing_succeeded\":%s,\"worker_quiescent\":%s,"
                     "\"ownership_released\":%s,"
                     "\"thread_baseline_restored\":%s},"
                     "\"fixture_loader_opened\":%u,"
                     "\"fixture_loader_closed\":%u,"
                     "\"fixture_loader_outstanding\":%d,"
                     "\"vendor_internal_loader_refs\":\"not_observed\"",
                     path, env.state.context,
                     evidence.call_returned ? "true" : "false",
                     evidence.processing_succeeded ? "true" : "false",
                     evidence.worker_quiescent ? "true" : "false",
                     evidence.ownership_released ? "true" : "false",
                     evidence.thread_baseline_restored ? "true" : "false",
                     static_cast<unsigned>(libraries.Ledger().opened()),
                     static_cast<unsigned>(libraries.Ledger().closed()),
                     static_cast<int>(libraries.Ledger().outstanding()));
            PrintRecord(options, missing, Result::EvidenceMissing, calls);
            fflush(stdout);
            _exit(ExitFor(Result::EvidenceMissing));
        }
        ReportProgress(kProgressJobEnd, 0, 1);
        output_result = frames.ValidateOutput(&observation);
        guards_intact =
                GuardedIntact(descriptors_data, descriptors_size,
                              descriptors_accessible) &&
                GuardedIntact(job_data, job_size, job_accessible) &&
                GuardedIntact(context_data, kServiceContextBytes,
                              context_accessible);
        // Structural output acceptance never confirms the vendor processing
        // stage; processing_stage_confirmed is set only from the correlated
        // per-job vendor log evidence captured by the log interposer.
        observation.processing_stage_confirmed = processing_log_confirmed;
        evidence.processing_succeeded =
                output_result == Result::Pass && guards_intact &&
                observation.inputs_intact &&
                OutputValidationPolicy::ProcessingConfirmed(observation);
        const Result completion = CompletionPolicy::Check(evidence);
        if (!guards_intact) {
            result = Result::Corruption;
        } else if (output_result != Result::Pass) {
            result = output_result;
        } else if (completion != Result::Pass) {
            result = completion;
        } else {
            result = Result::Pass;
        }
    }
    if (evidence.worker_quiescent) {
        libraries.MarkQuiescent();
        libraries.CloseAfterQuiescence();
    }
    char detail[2600] = {};
    snprintf(detail, sizeof(detail),
             "\"calibration_path\":\"%s\",\"context\":\"%s\","
             "\"completion\":{\"call_returned\":%s,"
             "\"processing_succeeded\":%s,\"worker_quiescent\":%s,"
             "\"ownership_released\":%s,"
             "\"thread_baseline_restored\":%s},"
             "\"output\":{\"guards_intact\":%s,"
             "\"inputs_intact\":%s,\"changed_total\":%llu,"
             "\"changed_y\":%llu,\"changed_chroma\":%llu,"
             "\"equals_poison\":%s,\"output_checksum\":%u,"
             "\"y_checksum\":%u,\"chroma_checksum\":%u,"
             "\"y_tiles\":%u,\"y_tiles_total\":%u,"
             "\"chroma_asymmetric\":%s,\"coverage_valid\":%s,"
             "\"chroma_layout_valid\":%s,"
             "\"reference_copy_rejected\":%s,"
             "\"processing_stage_confirmed\":%s,"
             "\"expected_vu_pairs\":%u,\"expected_uv_pairs\":%u,"
             "\"chroma_pairs_total\":%u,"
             "\"input_checksum_pre\":[%u,%u,%u],"
             "\"input_checksum_post\":[%u,%u,%u],"
             "\"input_changed_chunks\":[%u,%u,%u],"
             "\"changed_from_input\":[%llu,%llu,%llu]},"
             "\"loader_opened\":%u,\"loader_closed\":%u,"
             "\"loader_outstanding\":%d",
             path, env.state.context,
             evidence.call_returned ? "true" : "false",
             evidence.processing_succeeded ? "true" : "false",
             evidence.worker_quiescent ? "true" : "false",
             evidence.ownership_released ? "true" : "false",
             evidence.thread_baseline_restored ? "true" : "false",
             guards_intact ? "true" : "false",
             observation.inputs_intact ? "true" : "false",
             static_cast<unsigned long long>(observation.changed_total),
             static_cast<unsigned long long>(observation.changed_y),
             static_cast<unsigned long long>(observation.changed_chroma),
             observation.equals_poison ? "true" : "false",
             static_cast<unsigned>(observation.output_checksum),
             static_cast<unsigned>(observation.y_checksum),
             static_cast<unsigned>(observation.chroma_checksum),
             static_cast<unsigned>(observation.y_tiles_changed),
             static_cast<unsigned>(observation.y_tiles_total),
             observation.chroma_asymmetric ? "true" : "false",
             observation.coverage_valid ? "true" : "false",
             observation.chroma_layout_valid ? "true" : "false",
             observation.reference_copy_rejected ? "true" : "false",
             observation.processing_stage_confirmed ? "true" : "false",
             static_cast<unsigned>(observation.expected_vu_pairs),
             static_cast<unsigned>(observation.expected_uv_pairs),
             static_cast<unsigned>(observation.chroma_pairs_total),
             static_cast<unsigned>(observation.input_checksum[0]),
             static_cast<unsigned>(observation.input_checksum[1]),
             static_cast<unsigned>(observation.input_checksum[2]),
             static_cast<unsigned>(observation.input_checksum_post[0]),
             static_cast<unsigned>(observation.input_checksum_post[1]),
             static_cast<unsigned>(observation.input_checksum_post[2]),
             static_cast<unsigned>(observation.input_changed_chunks[0]),
             static_cast<unsigned>(observation.input_changed_chunks[1]),
             static_cast<unsigned>(observation.input_changed_chunks[2]),
             static_cast<unsigned long long>(observation.changed_from_input[0]),
             static_cast<unsigned long long>(observation.changed_from_input[1]),
             static_cast<unsigned long long>(observation.changed_from_input[2]),
             static_cast<unsigned>(libraries.Ledger().opened()),
             static_cast<unsigned>(libraries.Ledger().closed()),
             static_cast<int>(libraries.Ledger().outstanding()));
    PrintRecord(options, detail, result, calls);
    fflush(stdout);
    if (calls > 0) {
        // Leave loaded objects and buffers intact; OS reclaims on exit.
        _exit(ExitFor(result));
    }
    if (descriptors_mapping != nullptr) {
        munmap(descriptors_mapping, descriptors_mapping_bytes);
    }
    if (job_mapping != nullptr) {
        munmap(job_mapping, job_mapping_bytes);
    }
    if (context_mapping != nullptr) {
        munmap(context_mapping, context_mapping_bytes);
    }
    return result;
}

Result RunArcDetect(const Options& options, const abi::RequestV1& request) {
    Geometry geometry = {};
    Result result = RequestValidator::Validate(
            request, options.route, &geometry);
    uint64_t available = 0;
    if (result == Result::Pass) {
        if (!ReadAvailableBytes(&available)) {
            result = Result::EvidenceMissing;
        } else {
            result = MemoryBudget::Check(options.route, geometry, available);
        }
    }
    const EnvironmentPreflight env = ReadEnvironment();
    if (result == Result::Pass) {
        result = CheckEnvironment(options, env, true, true);
    }
    VendorLibraries libraries;
    uint32_t calls = 0;
    int32_t raw_status = -1;
    int32_t shot_count = -1;
    int32_t shots[3] = {};
    if (result == Result::Pass) {
        result = OpenAndResolve(options, &libraries, true, true, true);
    }
    SyntheticFrames frames;
    if (result == Result::Pass) {
        result = frames.Allocate(geometry);
    }
    if (result == Result::Pass) {
        result = frames.Prepare(options.seed);
    }
    size_t descriptors_size = sizeof(abi::Frame32) * (abi::kFrameCount + 1);
    size_t descriptors_mapping_bytes = 0;
    size_t descriptors_accessible = 0;
    void* descriptors_mapping = nullptr;
    uint8_t* descriptors_data = nullptr;
    if (result == Result::Pass) {
        if (!GuardedAllocate(descriptors_size, &descriptors_mapping_bytes,
                             &descriptors_mapping, &descriptors_data,
                             &descriptors_accessible)) {
            result = Result::ResourceFailure;
        }
    }
    abi::Frame32* descriptors =
            reinterpret_cast<abi::Frame32*>(descriptors_data);
    if (result == Result::Pass) {
        memset(descriptors, 0, descriptors_size);
        result = frames.BuildDescriptors(descriptors);
    }
    if (result == Result::Pass) {
        FormatMapping mapping = {};
        result = FormatPolicy::Resolve(FormatProfile::SelectorZero,
                                       &mapping);
        if (result == Result::Pass) {
            abi::ArcImage32 image = {};
            image.format = mapping.arcFormat;
            image.width = abi::kWidth;
            image.height = abi::kHeight;
            // Reference frame is storage index 1; never the output poison.
            image.planes[0] = descriptors[1].y.data;
            image.planes[1] = descriptors[1].chroma.data;
            image.pitches[0] = abi::kWidth;
            image.pitches[1] = abi::kWidth;
            ArcSoftProbe probe(libraries.Symbols());
            const bool invoked = libraries.Symbols().arc_detect != nullptr;
            ReportProgress(kProgressJobStart, 0, 1);
            result = probe.RunDetect(image, &raw_status,
                                     &shot_count, shots);
            ReportProgress(kProgressJobAfterCall, 0, 1);
            calls = invoked ? 1 : 0;
            ReportProgress(kProgressJobEnd, 0, 1);
            if (!GuardedIntact(descriptors_data, descriptors_size,
                               descriptors_accessible)) {
                result = Result::Corruption;
            }
        }
    }
    char detail[512] = {};
    snprintf(detail, sizeof(detail),
             "\"context\":\"%s\",\"raw_status\":%d,"
             "\"shot_count\":%d,\"shots\":[%d,%d,%d],\"image_source\":"
             "\"reference_storage_1\",\"image_format\":%u",
             env.state.context, raw_status, shot_count,
             shots[0], shots[1], shots[2],
             static_cast<unsigned>(abi::kArcFormatSelectorZero));
    PrintRecord(options, detail, result, calls);
    fflush(stdout);
    if (calls > 0) {
        _exit(ExitFor(result));
    }
    if (descriptors_mapping != nullptr) {
        munmap(descriptors_mapping, descriptors_mapping_bytes);
    }
    return result;
}

Result RunArcProcess(const Options& options) {
    const EnvironmentPreflight env = ReadEnvironment();
    const Result result = CheckEnvironment(options, env, true, false);
    PrintRecord(options,
                "\"stage\":\"arc_process_blocked_unknown_abi\","
                "\"context\":\"unknown\"", result, 0);
    return result;
}

Result RunVdDefaults(const Options& options,
                     const abi::RequestV1& request) {
    Geometry geometry = {};
    Result result = RequestValidator::Validate(
            request, options.route, &geometry);
    if (result != Result::Pass) {
        PrintRecord(options, "\"stage\":\"vd_defaults_preflight\"",
                    result, 0);
        return result;
    }
    const EnvironmentPreflight env = ReadEnvironment();
    result = CheckEnvironment(options, env, true, true);
    if (result == Result::Pass && options.route != Route::FrontVisidon) {
        result = Result::UnknownAbi;
    }
    VendorLibraries libraries;
    uint32_t calls = 0;
    abi::VdConfig32 config = {};
    VisidonDefaultsObservation defaults = {};
    if (result == Result::Pass) {
        result = OpenAndResolve(options, &libraries, true, true, true);
    }
    if (result == Result::Pass) {
        VisidonProbe probe(libraries.Symbols());
        const bool invoked = libraries.Symbols().vd_defaults != nullptr;
        result = probe.RunDefaults(&config, request.width, request.height,
                                   abi::kFrameCount, &defaults);
        calls = invoked ? 1 : 0;
    }
    char detail[640] = {};
    int offset = snprintf(detail, sizeof(detail),
                          "\"write_mask\":%u,\"unresolved_mask\":%u,"
                          "\"words\":[",
                          static_cast<unsigned>(defaults.write_mask),
                          static_cast<unsigned>(defaults.unresolved_mask));
    for (size_t i = 0; i < 15 && offset > 0 &&
                        static_cast<size_t>(offset) < sizeof(detail); ++i) {
        offset += snprintf(detail + offset, sizeof(detail) - offset,
                           "%s%u", i == 0 ? "" : ",",
                           static_cast<unsigned>(config.words[i]));
    }
    if (offset > 0 && static_cast<size_t>(offset) < sizeof(detail)) {
        snprintf(detail + offset, sizeof(detail) - offset,
                 "],\"context\":\"%s\"", env.state.context);
    }
    PrintRecord(options, detail, result, calls);
    fflush(stdout);
    if (calls > 0) {
        _exit(ExitFor(result));
    }
    return result;
}

Result RunVdProcess(const Options& options, const abi::RequestV1& request) {
    Geometry geometry = {};
    Result result = RequestValidator::Validate(
            request, options.route, &geometry);
    const EnvironmentPreflight env = ReadEnvironment();
    if (result == Result::Pass) {
        result = CheckEnvironment(options, env, true, false);
    }
    VdStageResults stages = {};
    OutputObservation observation = {};
    char detail[768] = {};
    snprintf(detail, sizeof(detail),
             "\"stage_results\":{\"initialize\":%d,\"add\":[%d,%d,%d],"
             "\"reference\":%d,\"process\":%d,\"release\":%d,"
             "\"attempted_mask\":%u,\"successful_mask\":%u},"
             "\"output\":{\"changed_total\":%llu,\"equals_poison\":%s,"
             "\"guards_intact\":%s,\"inputs_intact\":%s}",
             stages.initialize, stages.add_frame[0], stages.add_frame[1],
             stages.add_frame[2], stages.reference_mode, stages.process,
             stages.release, static_cast<unsigned>(stages.attempted_mask),
             static_cast<unsigned>(stages.successful_mask),
             static_cast<unsigned long long>(observation.changed_total),
             observation.equals_poison ? "true" : "false",
             observation.guards_intact ? "true" : "false",
             observation.inputs_intact ? "true" : "false");
    PrintRecord(options, detail, result, 0);
    return result;
}

const char* ResourceStateName(ResourceState state) {
    switch (state) {
        case ResourceState::Pass:
            return "pass";
        case ResourceState::Fail:
            return "fail";
        case ResourceState::NotEvaluated:
            return "not_evaluated";
    }
    return "not_evaluated";
}

const char* FormatResourceFields(const ResourceEvidence& resources,
                                 char* output,
                                 size_t capacity) {
    if (output == nullptr || capacity == 0) {
        return "";
    }
    snprintf(output, capacity,
             "\"resource_fields\":{\"loader_balanced\":\"%s\","
             "\"module_released\":\"%s\",\"context_released\":\"%s\","
             "\"gpu_handles_released\":\"%s\","
             "\"per_job_buffers_released\":\"%s\","
             "\"runtime_sampling_passed\":\"%s\"}",
             ResourceStateName(resources.loader_balanced),
             ResourceStateName(resources.module_released),
             ResourceStateName(resources.context_released),
             ResourceStateName(resources.gpu_handles_released),
             ResourceStateName(resources.per_job_buffers_released),
             ResourceStateName(resources.runtime_sampling_passed));
    return output;
}

void PrintLifecycleStopAndExit(const Options& options,
                               const char* path,
                               const char* context,
                               uint32_t iteration,
                               uint32_t completed_jobs,
                               uint32_t succeeded_jobs,
                               uint32_t vendor_calls,
                               const CompletionEvidence& evidence,
                               VendorLibraries& libraries,
                               const OutputObservation& observation,
                               Result stop_result) {
    opcamera_log_capture_stop();
    if (evidence.worker_quiescent && evidence.ownership_released) {
        libraries.MarkQuiescent();
        libraries.CloseAfterQuiescence();
    }
    const LoaderLedger& ledger = libraries.Ledger();
    ResourceEvidence resources = {};
    char fields[256] = {};
    FormatResourceFields(resources, fields, sizeof(fields));
    char detail[2600] = {};
    snprintf(detail, sizeof(detail),
             "\"calibration_path\":\"%s\",\"context\":\"%s\","
             "\"iteration\":%u,\"completed_jobs\":%u,"
             "\"succeeded_jobs\":%u,\"resource_evaluated\":false,"
             "\"resource_result\":\"not_evaluated\",%s,"
             "\"completion_evidence\":false,"
             "\"completion\":{\"call_returned\":%s,"
             "\"processing_succeeded\":%s,\"worker_quiescent\":%s,"
             "\"ownership_released\":%s,"
             "\"thread_baseline_restored\":%s},"
             "\"output\":{\"guards_intact\":%s,\"inputs_intact\":%s,"
             "\"chroma_asymmetric\":%s,\"chroma_layout_valid\":%s,"
             "\"coverage_valid\":%s,\"reference_copy_rejected\":%s,"
             "\"processing_stage_confirmed\":%s,"
             "\"changed_total\":%llu,\"changed_y\":%llu,"
             "\"changed_chroma\":%llu,\"expected_vu_pairs\":%u,"
             "\"expected_uv_pairs\":%u,\"chroma_pairs_total\":%u,"
             "\"y_tiles\":%u,\"y_tiles_total\":%u,"
             "\"output_checksum\":%u,\"y_checksum\":%u,"
             "\"chroma_checksum\":%u},"
             "\"fixture_loader_opened\":%u,"
             "\"fixture_loader_closed\":%u,"
             "\"fixture_loader_outstanding\":%d,"
             "\"vendor_internal_loader_refs\":\"not_observed\"",
             path, context, static_cast<unsigned>(iteration),
             static_cast<unsigned>(completed_jobs),
             static_cast<unsigned>(succeeded_jobs), fields,
             evidence.call_returned ? "true" : "false",
             evidence.processing_succeeded ? "true" : "false",
             evidence.worker_quiescent ? "true" : "false",
             evidence.ownership_released ? "true" : "false",
             evidence.thread_baseline_restored ? "true" : "false",
             observation.guards_intact ? "true" : "false",
             observation.inputs_intact ? "true" : "false",
             observation.chroma_asymmetric ? "true" : "false",
             observation.chroma_layout_valid ? "true" : "false",
             observation.coverage_valid ? "true" : "false",
             observation.reference_copy_rejected ? "true" : "false",
             observation.processing_stage_confirmed ? "true" : "false",
             static_cast<unsigned long long>(observation.changed_total),
             static_cast<unsigned long long>(observation.changed_y),
             static_cast<unsigned long long>(observation.changed_chroma),
             static_cast<unsigned>(observation.expected_vu_pairs),
             static_cast<unsigned>(observation.expected_uv_pairs),
             static_cast<unsigned>(observation.chroma_pairs_total),
             static_cast<unsigned>(observation.y_tiles_changed),
             static_cast<unsigned>(observation.y_tiles_total),
             static_cast<unsigned>(observation.output_checksum),
             static_cast<unsigned>(observation.y_checksum),
             static_cast<unsigned>(observation.chroma_checksum),
             static_cast<unsigned>(ledger.opened()),
             static_cast<unsigned>(ledger.closed()),
             static_cast<int>(ledger.outstanding()));
    PrintRecord(options, detail, stop_result, vendor_calls);
    fflush(stdout);
    _exit(ExitFor(stop_result));
}

Result RunLifecycle(const Options& options, const abi::RequestV1& request) {
    Geometry geometry = {};
    Result result = RequestValidator::Validate(
            request, options.route, &geometry);
    uint64_t available = 0;
    if (result == Result::Pass) {
        if (!ReadAvailableBytes(&available)) {
            result = Result::EvidenceMissing;
        } else {
            result = MemoryBudget::Check(options.route, geometry, available);
        }
    }
    CalibrationContext context = {ProbeCalibrationFile, nullptr};
    char path[128] = {};
    if (result == Result::Pass) {
        result = CalibrationPolicy::Resolve(
                request, options.route, options.calibration,
                path, sizeof(path), &context);
    }
    const EnvironmentPreflight env = ReadEnvironment();
    if (result == Result::Pass) {
        result = CheckEnvironment(options, env, true, true);
    }
    if (result != Result::Pass) {
        ResourceEvidence resources = {};
        char fields[256] = {};
        FormatResourceFields(resources, fields, sizeof(fields));
        char detail[900] = {};
        snprintf(detail, sizeof(detail),
                 "\"calibration_path\":\"%s\",\"context\":\"%s\","
                 "\"props_ok\":%s,\"resource_evaluated\":false,"
                 "\"resource_result\":\"not_evaluated\",%s",
                 path, env.state.context,
                 env.state.props_disabled ? "true" : "false", fields);
        PrintRecord(options, detail, result, 0);
        return result;
    }
    VendorLibraries libraries;
    result = OpenAndResolve(options, &libraries, false, true, true);
    uint32_t calls = 0;
    ResourceSnapshot baseline = {};
    ResourceSnapshot warmup = {};
    ResourceSnapshot samples[100] = {};
    size_t sample_count = 0;
    uint32_t succeeded_jobs = 0;
    SyntheticFrames frames;
    size_t descriptors_size = sizeof(abi::Frame32) * (abi::kFrameCount + 1);
    size_t job_size = sizeof(abi::JobPrefix32);
    constexpr size_t kServiceContextBytes = 256;
    size_t descriptors_mapping_bytes = 0;
    size_t job_mapping_bytes = 0;
    size_t context_mapping_bytes = 0;
    size_t descriptors_accessible = 0;
    size_t job_accessible = 0;
    size_t context_accessible = 0;
    void* descriptors_mapping = nullptr;
    void* job_mapping = nullptr;
    void* context_mapping = nullptr;
    uint8_t* descriptors_data = nullptr;
    uint8_t* job_data = nullptr;
    uint8_t* context_data = nullptr;
    if (result == Result::Pass) {
        result = frames.Allocate(geometry);
    }
    if (result == Result::Pass) {
        if (!GuardedAllocate(descriptors_size, &descriptors_mapping_bytes,
                             &descriptors_mapping, &descriptors_data,
                             &descriptors_accessible) ||
            !GuardedAllocate(job_size, &job_mapping_bytes,
                             &job_mapping, &job_data, &job_accessible) ||
            !GuardedAllocate(kServiceContextBytes, &context_mapping_bytes,
                             &context_mapping, &context_data,
                             &context_accessible)) {
            result = Result::ResourceFailure;
        }
    }
    abi::Frame32* descriptors =
            reinterpret_cast<abi::Frame32*>(descriptors_data);
    abi::JobPrefix32* job =
            reinterpret_cast<abi::JobPrefix32*>(job_data);
    abi::Frame32* output = nullptr;
    WrapperProbe probe(libraries.Symbols());
    bool guards_intact = true;
    CompletionEvidence evidence = {};
    CompletionEvidence completion_evidence = {};
    bool completion_ok = false;
    OutputObservation observation = {};
    bool processing_log_confirmed = false;
    bool vd_code_found = false;
    int vd_process_code = 0;
    if (result == Result::Pass) {
        result = CollectResources(&baseline);
    }
    if (result == Result::Pass) {
        result = frames.Prepare(options.seed);
    }
    if (result == Result::Pass) {
        memset(descriptors, 0, descriptors_size);
        result = frames.BuildDescriptors(descriptors);
    }
    if (result == Result::Pass) {
        result = BuildJob(options, request, options.calibration,
                          descriptors, job, &output);
    }
    if (result == Result::Pass) {
        const bool invoked = libraries.Symbols().run_wrapper != nullptr;
        ReportProgress(kProgressJobStart, 0, 1);
        opcamera_log_capture_start();
        result = probe.RunJob(options.route, job, output,
                              context_data, &evidence);
        calls = invoked ? 1 : 0;
        ReportProgress(kProgressJobAfterCall, 0, 1);
        if (!invoked) {
            PrintLifecycleStopAndExit(options, path, env.state.context, 0,
                                      0, 0, calls, evidence,
                                      libraries, observation,
                                      Result::SymbolMismatch);
        }
        evidence.ownership_released = RunOwnershipQuarantine(
                &frames, descriptors_data, descriptors_size,
                descriptors_accessible, job_data, job_size, job_accessible,
                context_data, kServiceContextBytes, context_accessible);
        WorkerQuiescenceObservation quiescence = {};
        const Result quiescence_result = ProbeWorkerQuiescence(
                baseline.threads, kQuiescenceHoldMs, &quiescence);
        evidence.worker_quiescent =
                quiescence_result == Result::Pass &&
                quiescence.named_workers_absent &&
                quiescence.baseline_restored && quiescence.sustained;
        evidence.thread_baseline_restored = quiescence.baseline_restored;
        opcamera_log_capture_stop();
        processing_log_confirmed = EvaluateProcessingLog(
                options, &vd_code_found, &vd_process_code);
        if (!CompletionPolicy::MayInspectBuffers(evidence)) {
            PrintLifecycleStopAndExit(options, path, env.state.context, 0,
                                      0, 0, calls, evidence,
                                      libraries, observation,
                                      Result::EvidenceMissing);
        }
        ReportProgress(kProgressJobEnd, 0, 1);
        result = frames.ValidateOutput(&observation);
        guards_intact =
                GuardedIntact(descriptors_data, descriptors_size,
                              descriptors_accessible) &&
                GuardedIntact(job_data, job_size, job_accessible) &&
                GuardedIntact(context_data, kServiceContextBytes,
                              context_accessible);
        observation.processing_stage_confirmed = processing_log_confirmed;
        evidence.processing_succeeded =
                result == Result::Pass && guards_intact &&
                observation.inputs_intact &&
                OutputValidationPolicy::ProcessingConfirmed(observation);
        if (!guards_intact) {
            result = Result::Corruption;
        }
        bool may_reuse = false;
        const Result completion = LifecyclePolicy::AfterJob(
                evidence, &may_reuse);
        if (result != Result::Pass || completion != Result::Pass ||
            !may_reuse) {
            PrintLifecycleStopAndExit(
                    options, path, env.state.context, 0, 0, 0, calls,
                    evidence, libraries, observation,
                    result != Result::Pass ? result :
                    (completion != Result::Pass ? completion :
                     Result::EvidenceMissing));
        }
        completion_evidence = evidence;
        completion_ok = CompletionPolicy::Check(completion_evidence) ==
                        Result::Pass;
    }
    if (result == Result::Pass) {
        result = CollectResources(&warmup);
    }
    for (uint32_t iteration = 1;
         result == Result::Pass && iteration <= 100;
         ++iteration) {
        result = frames.Prepare(options.seed + iteration);
        if (result == Result::Pass) {
            memset(descriptors, 0, descriptors_size);
            result = frames.BuildDescriptors(descriptors);
        }
        if (result == Result::Pass) {
            result = BuildJob(options, request, options.calibration,
                              descriptors, job, &output);
        }
        if (result == Result::Pass) {
            CompletionEvidence iteration_evidence = {};
            const bool invoked = libraries.Symbols().run_wrapper != nullptr;
            ReportProgress(kProgressJobStart, iteration, 1);
            opcamera_log_capture_start();
            result = probe.RunJob(options.route, job, output,
                                  context_data, &iteration_evidence);
            if (invoked) {
                ++calls;
            }
            ReportProgress(kProgressJobAfterCall, iteration, 1);
            if (!invoked) {
                PrintLifecycleStopAndExit(
                        options, path, env.state.context, iteration,
                        succeeded_jobs, succeeded_jobs, calls,
                        iteration_evidence, libraries, observation,
                        Result::SymbolMismatch);
            }
            iteration_evidence.ownership_released = RunOwnershipQuarantine(
                    &frames, descriptors_data, descriptors_size,
                    descriptors_accessible, job_data, job_size,
                    job_accessible, context_data, kServiceContextBytes,
                    context_accessible);
            WorkerQuiescenceObservation quiescence = {};
            const Result quiescence_result = ProbeWorkerQuiescence(
                    baseline.threads, kQuiescenceHoldMs, &quiescence);
            iteration_evidence.worker_quiescent =
                    quiescence_result == Result::Pass &&
                    quiescence.named_workers_absent &&
                    quiescence.baseline_restored && quiescence.sustained;
            iteration_evidence.thread_baseline_restored =
                    quiescence.baseline_restored;
            opcamera_log_capture_stop();
            processing_log_confirmed = EvaluateProcessingLog(
                    options, &vd_code_found, &vd_process_code);
            if (!CompletionPolicy::MayInspectBuffers(iteration_evidence)) {
                PrintLifecycleStopAndExit(
                        options, path, env.state.context, iteration,
                        succeeded_jobs, succeeded_jobs, calls,
                        iteration_evidence, libraries, observation,
                        Result::EvidenceMissing);
            }
            ReportProgress(kProgressJobEnd, iteration, 1);
            result = frames.ValidateOutput(&observation);
            guards_intact =
                    GuardedIntact(descriptors_data, descriptors_size,
                                  descriptors_accessible) &&
                    GuardedIntact(job_data, job_size, job_accessible) &&
                    GuardedIntact(context_data, kServiceContextBytes,
                                  context_accessible);
            observation.processing_stage_confirmed = processing_log_confirmed;
            iteration_evidence.processing_succeeded =
                    result == Result::Pass && guards_intact &&
                    observation.inputs_intact &&
                    OutputValidationPolicy::ProcessingConfirmed(observation);
            if (!guards_intact) {
                result = Result::Corruption;
            }
            bool may_reuse = false;
            const Result completion = LifecyclePolicy::AfterJob(
                    iteration_evidence, &may_reuse);
            if (result != Result::Pass || completion != Result::Pass ||
                !may_reuse) {
                PrintLifecycleStopAndExit(
                        options, path, env.state.context, iteration,
                        succeeded_jobs, succeeded_jobs, calls,
                        iteration_evidence, libraries, observation,
                        result != Result::Pass ? result :
                        (completion != Result::Pass ? completion :
                         Result::EvidenceMissing));
            }
            completion_evidence = iteration_evidence;
            completion_ok =
                    CompletionPolicy::Check(completion_evidence) ==
                    Result::Pass;
        }
        if (result == Result::Pass) {
            result = CollectResources(&samples[sample_count]);
        }
        if (result == Result::Pass) {
            ++sample_count;
            ++succeeded_jobs;
            printf("{\"case\":\"lifecycle\",\"iteration\":%u,"
                   "\"result\":\"pass\",\"completed_jobs\":%u,"
                   "\"resource_evaluated\":false,"
                   "\"resource_result\":\"not_evaluated\","
                   "\"completion_evidence\":true,\"rss\":%llu,"
                   "\"hwm\":%llu,\"threads\":%u,\"fds\":%u,"
                   "\"mappings\":%u}\n",
                   static_cast<unsigned>(iteration),
                   static_cast<unsigned>(succeeded_jobs),
                   static_cast<unsigned long long>(
                           samples[sample_count - 1].rss_bytes),
                   static_cast<unsigned long long>(
                           samples[sample_count - 1].hwm_bytes),
                   static_cast<unsigned>(
                           samples[sample_count - 1].threads),
                   static_cast<unsigned>(
                           samples[sample_count - 1].fds),
                   static_cast<unsigned>(
                           samples[sample_count - 1].mappings));
        }
    }
    int64_t drift = 0;
    bool resource_evaluated = false;
    Result resource_result = Result::EvidenceMissing;
    ResourceEvidence resources = {};
    if (result == Result::Pass && completion_ok) {
        libraries.MarkQuiescent();
        libraries.CloseAfterQuiescence();
    }
    if (result == Result::Pass) {
        const Result accepted = LifecycleAcceptance::Evaluate(
                baseline, &warmup, samples, sample_count, 100, &drift);
        resource_evaluated = true;
        resource_result = accepted;
        // The fixture loader was closed after proven quiescence above, so
        // loader_balanced reflects the fixture ledger only. Vendor module,
        // context, GPU-handle and per-job buffer release are not observable
        // and stay NotEvaluated instead of being inferred from acceptance.
        resources.runtime_sampling_passed = accepted == Result::Pass ?
                ResourceState::Pass : ResourceState::Fail;
        resources.loader_balanced = libraries.Ledger().Balanced() ?
                ResourceState::Pass : ResourceState::Fail;
        result = LifecyclePolicy::FinalResult(
                resources, completion_ok, succeeded_jobs, 100);
    }
    char fields[256] = {};
    FormatResourceFields(resources, fields, sizeof(fields));
    char detail[1800] = {};
    snprintf(detail, sizeof(detail),
             "\"calibration_path\":\"%s\",\"context\":\"%s\","
             "\"samples\":%zu,\"completed_jobs\":%u,\"rss_drift\":%lld,"
             "\"resource_evaluated\":%s,\"resource_result\":\"%s\","
             "%s,"
             "\"completion_evidence\":%s,\"guards_intact\":%s,"
             "\"fixture_loader_opened\":%u,\"fixture_loader_closed\":%u,"
             "\"fixture_loader_outstanding\":%d,"
             "\"vendor_internal_loader_refs\":\"not_observed\"",
             path, env.state.context, sample_count,
             static_cast<unsigned>(succeeded_jobs),
             static_cast<long long>(drift),
             resource_evaluated ? "true" : "false",
             resource_evaluated ? ResultName(resource_result) :
                                  "not_evaluated",
             fields,
             completion_ok ? "true" : "false",
             guards_intact ? "true" : "false",
             static_cast<unsigned>(libraries.Ledger().opened()),
             static_cast<unsigned>(libraries.Ledger().closed()),
             static_cast<int>(libraries.Ledger().outstanding()));
    PrintRecord(options, detail, result, calls);
    fflush(stdout);
    _exit(ExitFor(result));
}

Result RunCase(const Options& options, const abi::RequestV1& request) {
    if (strcmp(options.case_name, "inventory") == 0) {
        return RunInventory(options);
    }
    if (strcmp(options.case_name, "validate") == 0) {
        return RunValidate(options, request);
    }
    if (strcmp(options.case_name, "ncf") == 0) {
        return RunNcf(options, request);
    }
    if (strcmp(options.case_name, "init") == 0) {
        return RunInit(options);
    }
    if (strcmp(options.case_name, "wrapper") == 0) {
        return RunWrapper(options, request);
    }
    if (strcmp(options.case_name, "arc-detect") == 0) {
        return RunArcDetect(options, request);
    }
    if (strcmp(options.case_name, "arc-process") == 0) {
        return RunArcProcess(options);
    }
    if (strcmp(options.case_name, "vd-defaults") == 0) {
        return RunVdDefaults(options, request);
    }
    if (strcmp(options.case_name, "vd-process") == 0) {
        return RunVdProcess(options, request);
    }
    if (strcmp(options.case_name, "lifecycle") == 0) {
        return RunLifecycle(options, request);
    }
    return Result::InvalidRequest;
}

double MonotonicSeconds() {
    struct timespec now = {};
    clock_gettime(CLOCK_MONOTONIC, &now);
    return static_cast<double>(now.tv_sec) +
           static_cast<double>(now.tv_nsec) / 1000000000.0;
}

void PrintTimeout(const Options& options, const char* reason) {
    printf("{\"case\":");
    PrintQuoted(options.case_name);
    printf(",\"camera\":");
    PrintQuoted(CameraName(options));
    printf(",\"sensor\":");
    PrintQuoted(options.sensor);
    printf(",\"result\":\"timeout\",\"reason\":");
    PrintQuoted(reason);
    printf(",\"exit\":7}\n");
}

void PrintCrash(const Options& options, int signal_number) {
    printf("{\"case\":");
    PrintQuoted(options.case_name);
    printf(",\"camera\":");
    PrintQuoted(CameraName(options));
    printf(",\"sensor\":");
    PrintQuoted(options.sensor);
    printf(",\"result\":\"corruption\",\"signal\":%d,\"exit\":6}\n",
           signal_number);
}

void PrintHeartbeat(const Options& options, double elapsed) {
    printf("{\"case\":");
    PrintQuoted(options.case_name);
    printf(",\"event\":\"heartbeat\",\"elapsed\":%.1f,"
           "\"phase\":\"child\"}\n", elapsed);
}

bool ReapChild(pid_t child, int* status, double timeout_seconds) {
    const double start = MonotonicSeconds();
    for (;;) {
        const pid_t waited = waitpid(child, status, WNOHANG);
        if (waited == child) {
            return true;
        }
        if (waited < 0) {
            if (errno == EINTR) {
                continue;
            }
            return false;
        }
        if (MonotonicSeconds() - start >= timeout_seconds) {
            return false;
        }
        usleep(10000);
    }
}

}  // namespace

int main(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    const Options options = ParseOptions(argc, argv);
    if (!options.valid) {
        printf("{\"case\":\"invalid\",\"result\":\"invalid_request\","
               "\"reason\":");
        PrintQuoted(options.error != nullptr ?
                    options.error : "invalid");
        printf(",\"exit\":2}\n");
        return 2;
    }
    abi::RequestV1 request = {};
    BuildRequest(options, &request);
    int progress_pipe[2] = {-1, -1};
    if (pipe(progress_pipe) != 0) {
        printf("{\"case\":\"invalid\",\"result\":\"resource_failure\","
               "\"reason\":\"pipe\",\"exit\":8}\n");
        return 8;
    }
    const pid_t child = fork();
    if (child < 0) {
        close(progress_pipe[0]);
        close(progress_pipe[1]);
        printf("{\"case\":\"invalid\",\"result\":\"resource_failure\","
               "\"reason\":\"fork\",\"exit\":8}\n");
        return 8;
    }
    if (child == 0) {
        close(progress_pipe[0]);
        g_progress_fd = progress_pipe[1];
        const Result result = RunCase(options, request);
        fflush(stdout);
        _exit(ExitFor(result));
    }
    close(progress_pipe[1]);
    const int flags = fcntl(progress_pipe[0], F_GETFL, 0);
    if (flags >= 0) {
        fcntl(progress_pipe[0], F_SETFL, flags | O_NONBLOCK);
    }
    const double start = MonotonicSeconds();
    double last_heartbeat = start;
    double last_progress = start;
    bool job_active = false;
    int status = 0;
    for (;;) {
        const pid_t waited = waitpid(child, &status, WNOHANG);
        if (waited == child) {
            close(progress_pipe[0]);
            if (WIFSIGNALED(status)) {
                PrintCrash(options, WTERMSIG(status));
                return 6;
            }
            return WIFEXITED(status) ? WEXITSTATUS(status) : 5;
        }
        if (waited < 0) {
            if (errno == EINTR) {
                continue;
            }
            close(progress_pipe[0]);
            if (!ReapChild(child, &status, 5.0)) {
                printf("{\"case\":\"invalid\",\"result\":"
                       "\"resource_failure\",\"reason\":\"waitpid\","
                       "\"exit\":8}\n");
                return 8;
            }
            return 5;
        }
        const double now = MonotonicSeconds();
        ProgressMessage message = {};
        while (read(progress_pipe[0], &message, sizeof(message)) ==
               static_cast<ssize_t>(sizeof(message))) {
            last_progress = now;
            if (message.kind == kProgressJobStart) {
                job_active = true;
                last_progress = now;
            } else if (message.kind == kProgressJobEnd) {
                job_active = false;
            }
        }
        const double elapsed = now - start;
        const char* timeout_reason = nullptr;
        if (job_active &&
            now - last_progress >= static_cast<double>(
                    options.job_timeout_seconds)) {
            timeout_reason = "job_timeout";
        } else if (elapsed >= static_cast<double>(
                           options.timeout_seconds)) {
            timeout_reason = "overall_timeout";
        }
        if (timeout_reason != nullptr) {
            if (SupervisionPolicy::RequiresKillOnTimeout()) {
                if (kill(child, SIGKILL) != 0 && errno != ESRCH) {
                    close(progress_pipe[0]);
                    printf("{\"case\":\"invalid\",\"result\":"
                           "\"resource_failure\",\"reason\":\"kill\","
                           "\"exit\":8}\n");
                    return 8;
                }
            }
            // Never invoke in-flight teardown; only signal and reap.
            if (!SupervisionPolicy::AllowsTeardownInFlight()) {
                if (!ReapChild(child, &status, 5.0)) {
                    close(progress_pipe[0]);
                    printf("{\"case\":\"invalid\",\"result\":"
                           "\"resource_failure\",\"reason\":"
                           "\"reap_timeout\",\"exit\":8}\n");
                    return 8;
                }
            }
            close(progress_pipe[0]);
            PrintTimeout(options, timeout_reason);
            return 7;
        }
        if (now - last_heartbeat >= 5.0) {
            PrintHeartbeat(options, elapsed);
            last_heartbeat = now;
        }
        usleep(10000);
    }
}
