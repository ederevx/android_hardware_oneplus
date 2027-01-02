/*
 * Copyright (C) 2026 The LineageOS Project
 * Copyright (C) 2026 Edrick Sinsuan <evcsinsuan@gmail.com>
 * SPDX-License-Identifier: Apache-2.0
 */
#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <dlfcn.h>
#include <pthread.h>
#include <signal.h>
#include <string>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <hardware/camera3.h>
#include <hardware/camera_common.h>
#include <hardware/hardware.h>

#include "opcamera/camera_forwarder.h"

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

struct Framework {
    camera3_callback_ops_t ops{};
    std::atomic<int> results{0};
    std::atomic<int> notifies{0};
    const camera3_capture_result_t* last_result = nullptr;
    uint32_t last_frame_number = 0;
    const camera_metadata_t* last_metadata = nullptr;
    uint32_t last_partial_result = 0;
    uint32_t last_num_output_buffers = 0;
    const camera3_stream_buffer_t* last_output_buffers = nullptr;
    const camera3_stream_t* last_output_stream = nullptr;
    bool received_result = false;

    static Framework* FromOps(const camera3_callback_ops_t* ops) {
        return reinterpret_cast<Framework*>(
            const_cast<camera3_callback_ops_t*>(ops));
    }

    static void Result(const camera3_callback_ops_t* ops,
                       const camera3_capture_result_t* result) {
        Framework* self = FromOps(ops);
        self->results.fetch_add(1, std::memory_order_relaxed);
        if (result != nullptr) {
            const camera3_stream_buffer_t* first = nullptr;
            if (result->output_buffers != nullptr &&
                result->num_output_buffers > 0) {
                first = &result->output_buffers[0];
            }
            self->last_result = result;
            self->last_frame_number = result->frame_number;
            self->last_metadata = result->result;
            self->last_partial_result = result->partial_result;
            self->last_num_output_buffers = result->num_output_buffers;
            self->last_output_buffers = result->output_buffers;
            self->last_output_stream = first != nullptr ? first->stream : nullptr;
            self->received_result = true;
        }
    }

    static void Notify(const camera3_callback_ops_t* ops,
                       const camera3_notify_msg_t*) {
        Framework::FromOps(ops)->notifies.fetch_add(1, std::memory_order_relaxed);
    }

    void Init() {
        ops = camera3_callback_ops_t{};
        ops.process_capture_result = &Framework::Result;
        ops.notify = &Framework::Notify;
    }
};

using ControlInt = int (*)();
using ControlConfig = camera3_stream_configuration_t* (*)();
using ControlRequest = camera3_capture_request_t* (*)();
using ControlSettings = const camera_metadata_t* (*)();
using ControlFrameNumber = uint32_t (*)();
using ControlConfigureResult = void (*)(int);
using ControlProcessResult = void (*)(int);

void* OpenWrapper(const std::string& path) {
    return dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
}

const camera_module_t* LookupHmi(void* handle) {
    return static_cast<const camera_module_t*>(
        dlsym(handle, HAL_MODULE_INFO_SYM_AS_STR));
}

int CallOpen(const camera_module_t* module, hw_device_t** device) {
    if (module == nullptr || module->common.methods == nullptr ||
        module->common.methods->open == nullptr) {
        return -100;
    }
    return module->common.methods->open(&module->common, "0", device);
}

void TestVariantModules(void* dumpling_handle, void* cheeseburger_handle) {
    const camera_module_t* dumpling = LookupHmi(dumpling_handle);
    const camera_module_t* cheeseburger = LookupHmi(cheeseburger_handle);
    Check(dumpling != nullptr && cheeseburger != nullptr,
          "both wrapper HMIs resolve");
    if (dumpling == nullptr || cheeseburger == nullptr) {
        return;
    }
    Check(dumpling != cheeseburger &&
              dumpling->common.dso == nullptr &&
              cheeseburger->common.dso == nullptr,
          "both wrappers have distinct HMI storage and null dso");
    Check(dumpling->common.tag == HARDWARE_MODULE_TAG &&
              cheeseburger->common.tag == HARDWARE_MODULE_TAG &&
              std::strcmp(dumpling->common.id, CAMERA_HARDWARE_MODULE_ID) == 0 &&
              std::strcmp(cheeseburger->common.id, CAMERA_HARDWARE_MODULE_ID) == 0,
          "both public HMIs preserve tag and camera id");
    Check(dumpling->common.module_api_version ==
              CAMERA_MODULE_API_VERSION_2_4 &&
              cheeseburger->common.module_api_version ==
                  CAMERA_MODULE_API_VERSION_2_5,
          "each wrapper exposes its vendor module API version");
    Check(std::strcmp(dumpling->common.name, "wrapper-fixture-A") == 0 &&
              std::strcmp(cheeseburger->common.name, "wrapper-fixture-B") == 0,
          "each wrapper preserves its vendor module name");
    Check(dumpling->common.methods != nullptr &&
              dumpling->common.methods->open != nullptr &&
              dumpling->open_legacy != nullptr &&
              dumpling->get_number_of_cameras != nullptr &&
              dumpling->get_camera_info != nullptr &&
              dumpling->set_callbacks != nullptr &&
              dumpling->get_vendor_tag_ops != nullptr &&
              dumpling->set_torch_mode != nullptr &&
              dumpling->init != nullptr &&
              dumpling->get_physical_camera_info != nullptr &&
              dumpling->is_stream_combination_supported != nullptr &&
              dumpling->notify_device_state_change != nullptr,
          "public module preserves all vendor operations");
    Check(dumpling->common.hal_api_version == HARDWARE_HAL_API_VERSION,
          "public module preserves HAL API version");
}

void TestOpenAndCallbacks(const camera_module_t* module,
                          const std::string& fixture_path) {
    hw_device_t* out = nullptr;
    Check(CallOpen(module, &out) == 0 && out != nullptr,
          "public open dispatches to the internal module and succeeds");
    if (out == nullptr) {
        return;
    }
    Check(out->module == &module->common,
          "wrapped device advertises the public HMI");
    camera3_device_t* device = reinterpret_cast<camera3_device_t*>(out);
    Check(device->common.version == CAMERA_DEVICE_API_VERSION_3_5 &&
              device->priv == reinterpret_cast<void*>(
                  static_cast<uintptr_t>(0x700)) &&
              device->ops != nullptr && device->ops->initialize != nullptr &&
              device->ops->configure_streams != nullptr &&
              device->ops->process_capture_request != nullptr &&
              device->ops->construct_default_request_settings != nullptr,
          "wrapped device preserves version, priv and operation pointers");

    Framework framework;
    framework.Init();
    Check(device->ops->initialize(device, &framework.ops) == 0,
          "initialize reaches the vendor device");
    camera3_stream_t stream{};
    stream.stream_type = CAMERA3_STREAM_OUTPUT;
    stream.format = HAL_PIXEL_FORMAT_YCbCr_420_888;
    camera3_stream_t* streams[1] = {&stream};
    camera3_stream_configuration_t config{};
    config.num_streams = 1;
    config.streams = streams;
    config.operation_mode =
        CAMERA3_STREAM_CONFIGURATION_CONSTRAINED_HIGH_SPEED_MODE;
    const int configure_rc = device->ops->configure_streams(device, &config);
    Check(configure_rc == 0,
          "configure_streams reaches the vendor device");
    const camera_metadata_t* default_settings =
        device->ops->construct_default_request_settings(
            device, CAMERA3_TEMPLATE_PREVIEW);
    Check(default_settings ==
              reinterpret_cast<const camera_metadata_t*>(
                  static_cast<uintptr_t>(0x2100)),
          "metadata pointer is preserved through the wrapper");

    void* fixture = dlopen(fixture_path.c_str(), RTLD_NOLOAD | RTLD_NOW);
    Check(fixture != nullptr, "vendor fixture remains loaded");
    using ControlResult = const camera3_capture_result_t* (*)();
    using ControlBuffers = const camera3_stream_buffer_t* (*)();
    auto last_fixture_result = fixture != nullptr
        ? reinterpret_cast<ControlResult>(
              dlsym(fixture, "WrapperFixtureLastResult"))
        : nullptr;
    auto fixture_buffers = fixture != nullptr
        ? reinterpret_cast<ControlBuffers>(
              dlsym(fixture, "WrapperFixtureOutputBuffers"))
        : nullptr;
    auto open_calls = fixture != nullptr
        ? reinterpret_cast<ControlInt>(
              dlsym(fixture, "WrapperFixtureOpenCalls"))
        : nullptr;
    auto configure_calls = fixture != nullptr
        ? reinterpret_cast<ControlInt>(
              dlsym(fixture, "WrapperFixtureConfigureCalls"))
        : nullptr;
    auto process_calls = fixture != nullptr
        ? reinterpret_cast<ControlInt>(
              dlsym(fixture, "WrapperFixtureProcessCalls"))
        : nullptr;
    auto close_calls = fixture != nullptr
        ? reinterpret_cast<ControlInt>(
              dlsym(fixture, "WrapperFixtureCloseCalls"))
        : nullptr;
    auto dump_calls = fixture != nullptr
        ? reinterpret_cast<ControlInt>(
              dlsym(fixture, "WrapperFixtureDumpCalls"))
        : nullptr;
    auto last_config = fixture != nullptr
        ? reinterpret_cast<ControlConfig>(
              dlsym(fixture, "WrapperFixtureLastConfig"))
        : nullptr;
    auto last_operation_mode = fixture != nullptr
        ? reinterpret_cast<uint32_t (*)()>(
              dlsym(fixture, "WrapperFixtureLastOperationMode"))
        : nullptr;
    auto set_configure_result = fixture != nullptr
        ? reinterpret_cast<ControlConfigureResult>(
              dlsym(fixture, "WrapperFixtureSetConfigureResult"))
        : nullptr;
    auto last_request = fixture != nullptr
        ? reinterpret_cast<ControlRequest>(
              dlsym(fixture, "WrapperFixtureLastRequest"))
        : nullptr;
    auto last_request_settings = fixture != nullptr
        ? reinterpret_cast<ControlSettings>(
              dlsym(fixture, "WrapperFixtureLastRequestSettings"))
        : nullptr;
    auto last_request_frame_number = fixture != nullptr
        ? reinterpret_cast<ControlFrameNumber>(
              dlsym(fixture, "WrapperFixtureLastRequestFrameNumber"))
        : nullptr;
    auto set_process_result = fixture != nullptr
        ? reinterpret_cast<ControlProcessResult>(
              dlsym(fixture, "WrapperFixtureSetProcessResult"))
        : nullptr;
    const camera3_capture_result_t* result_storage =
        last_fixture_result != nullptr ? last_fixture_result() : nullptr;
    const camera3_stream_buffer_t* buffer_storage =
        fixture_buffers != nullptr ? fixture_buffers() : nullptr;
    Check(last_fixture_result != nullptr && fixture_buffers != nullptr &&
              result_storage != nullptr && buffer_storage != nullptr,
          "vendor fixture result controls resolve");
    Check(open_calls != nullptr && configure_calls != nullptr &&
              process_calls != nullptr && close_calls != nullptr &&
              dump_calls != nullptr && last_config != nullptr &&
              last_operation_mode != nullptr &&
              last_request != nullptr && last_request_settings != nullptr &&
              last_request_frame_number != nullptr &&
              set_configure_result != nullptr &&
              set_process_result != nullptr,
          "vendor fixture controls resolve");
    Check(last_config != nullptr &&
              last_operation_mode != nullptr &&
              last_config() == &config &&
              last_operation_mode() ==
                  CAMERA3_STREAM_CONFIGURATION_CONSTRAINED_HIGH_SPEED_MODE,
          "vendor receives the original constrained high-speed configuration");

    camera3_stream_configuration_t rejected_config = config;
    if (set_configure_result != nullptr) {
        set_configure_result(-EINVAL);
    }
    const int rejected_configure_rc =
        device->ops->configure_streams(device, &rejected_config);
    Check(rejected_configure_rc == -EINVAL &&
              configure_calls != nullptr && configure_calls() == 2 &&
              last_config != nullptr && last_config() == &rejected_config &&
              last_operation_mode != nullptr &&
              last_operation_mode() ==
                  CAMERA3_STREAM_CONFIGURATION_CONSTRAINED_HIGH_SPEED_MODE &&
              rejected_config.operation_mode ==
                  CAMERA3_STREAM_CONFIGURATION_CONSTRAINED_HIGH_SPEED_MODE &&
              rejected_config.streams == streams,
          "vendor preserves rejected constrained high-speed configuration");
    if (set_configure_result != nullptr) {
        set_configure_result(0);
    }
    config.operation_mode = CAMERA3_STREAM_CONFIGURATION_NORMAL_MODE;
    const int normal_configure_rc =
        device->ops->configure_streams(device, &config);
    Check(normal_configure_rc == 0 &&
              configure_calls != nullptr && configure_calls() == 3 &&
              last_config != nullptr && last_config() == &config &&
              last_operation_mode != nullptr &&
              last_operation_mode() ==
                  CAMERA3_STREAM_CONFIGURATION_NORMAL_MODE &&
              config.operation_mode ==
                  CAMERA3_STREAM_CONFIGURATION_NORMAL_MODE &&
              config.streams == streams,
          "vendor receives normal configuration after rejection");

    const camera_metadata_t* expected_metadata =
        reinterpret_cast<const camera_metadata_t*>(
            static_cast<uintptr_t>(0x2200));
    constexpr uint32_t first_frame = 17;
    constexpr uint32_t repeating_frame = first_frame + 1;
    constexpr uint32_t rejected_frame = repeating_frame + 1;
    camera3_capture_request_t request{};
    request.frame_number = first_frame;
    request.settings = default_settings;
    const int first_rc =
        device->ops->process_capture_request(device, &request);
    Check(first_rc == 0 && process_calls != nullptr &&
              process_calls() == 1 && last_request != nullptr &&
              last_request() == &request &&
              last_request_settings != nullptr &&
              last_request_settings() == default_settings &&
              last_request_frame_number != nullptr &&
              last_request_frame_number() == first_frame &&
              request.frame_number == first_frame &&
              request.settings == default_settings,
          "first request preserves pointer, settings and frame number");
    const bool callback_ok =
        first_rc == 0 &&
        framework.results.load() == 1 && framework.received_result &&
        framework.last_result == result_storage &&
        framework.last_frame_number == first_frame &&
        framework.last_metadata == expected_metadata &&
        framework.last_partial_result == 1 &&
        framework.last_num_output_buffers == 1 &&
        framework.last_output_buffers == buffer_storage &&
        framework.last_output_stream == &stream;
    const bool storage_ok =
        result_storage != nullptr && buffer_storage != nullptr &&
        result_storage->frame_number == 17 &&
        result_storage->result == expected_metadata &&
        result_storage->partial_result == 1 &&
        result_storage->num_output_buffers == 1 &&
        result_storage->output_buffers == buffer_storage &&
        buffer_storage->stream == &stream &&
        buffer_storage->status == CAMERA3_BUFFER_STATUS_OK;
    Check(callback_ok && storage_ok,
          "vendor callback preserves result, metadata, stream and buffer pointers");
    int pipe_fds[2] = {-1, -1};
    Check(::pipe(pipe_fds) == 0, "dump pipe created");
    if (pipe_fds[0] >= 0 && pipe_fds[1] >= 0) {
        device->ops->dump(device, pipe_fds[1]);
        ::close(pipe_fds[1]);
        char dump_buffer[1024] = {};
        const ssize_t dump_length =
            ::read(pipe_fds[0], dump_buffer, sizeof(dump_buffer) - 1);
        ::close(pipe_fds[0]);
        const std::string dump = dump_length > 0 ? dump_buffer : "";
        Check(dump.rfind("VENDOR_DUMP\nOpCameraHAL coverage:", 0) == 0 &&
                  dump.find("result_callbacks=1 metadata_only=0 output=1") !=
                      std::string::npos &&
                  dump.find("wrapped_devices=1") != std::string::npos,
              "vendor dump is preserved before bounded coverage counters");
    }

    camera3_capture_request_t repeating{};
    repeating.frame_number = repeating_frame;
    const int repeating_rc =
        device->ops->process_capture_request(device, &repeating);
    Check(repeating_rc == 0 && process_calls != nullptr &&
              process_calls() == 2 && last_request != nullptr &&
              last_request() == &repeating &&
              last_request_settings != nullptr &&
              last_request_settings() == nullptr &&
              last_request_frame_number != nullptr &&
              last_request_frame_number() == repeating_frame &&
              repeating.frame_number == repeating_frame &&
              repeating.settings == nullptr &&
              framework.results.load() == 2 &&
              framework.received_result &&
              framework.last_frame_number == repeating_frame,
          "null repeating settings forward without a settings pointer");

    camera3_capture_request_t rejected{};
    rejected.frame_number = rejected_frame;
    rejected.settings = default_settings;
    if (set_process_result != nullptr) {
        set_process_result(-EINVAL);
    }
    const int rejected_rc =
        device->ops->process_capture_request(device, &rejected);
    Check(rejected_rc == -EINVAL && process_calls != nullptr &&
              process_calls() == 3 && last_request != nullptr &&
              last_request() == &rejected &&
              last_request_settings != nullptr &&
              last_request_settings() == default_settings &&
              last_request_frame_number != nullptr &&
              last_request_frame_number() == rejected_frame &&
              rejected.frame_number == rejected_frame &&
              rejected.settings == default_settings &&
              framework.results.load() == 2 &&
              framework.last_frame_number == repeating_frame,
          "rejected request forwards settings and error without callback");
    if (set_process_result != nullptr) {
        set_process_result(0);
    }

    Check(device->ops->flush(device) == 0, "flush forwards");
    Check(out->close(out) == 0, "close forwards");

    if (open_calls != nullptr && configure_calls != nullptr &&
        process_calls != nullptr && close_calls != nullptr &&
        dump_calls != nullptr && last_config != nullptr &&
        last_operation_mode != nullptr && last_request != nullptr) {
        Check(open_calls() == 1 && configure_calls() == 3 &&
                  process_calls() == 3 && dump_calls() == 1 &&
                  close_calls() == 1,
              "vendor operations received exactly three process calls through wrapper");
        Check(last_config() == &config && last_request() == &rejected,
              "configure and final process request pointers are preserved");
    }
    if (fixture != nullptr) {
        dlclose(fixture);
    }
}

void TestLegacyAndCapacity(const camera_module_t* module,
                           void* fixture_handle) {
    hw_device_t* out = nullptr;
    Check(module->open_legacy != nullptr &&
              module->open_legacy(&module->common, "1",
                                  CAMERA_DEVICE_API_VERSION_3_2, &out) == 0 &&
              out != nullptr,
          "public open_legacy dispatches to the internal module");
    if (out != nullptr) {
        Check(reinterpret_cast<camera3_device_t*>(out)->common.module ==
                  &module->common,
              "legacy wrapped device advertises the public HMI");
        out->close(out);
    }

    constexpr size_t kCapacityOpenCount = opcamera::kMaxDevices + 1;
    hw_device_t* devices[kCapacityOpenCount] = {};
    for (size_t i = 0; i < opcamera::kMaxDevices; ++i) {
        Check(CallOpen(module, &devices[i]) == 0 && devices[i] != nullptr &&
                  devices[i]->module == &module->common,
              "capacity slot wraps a public device");
    }
    Check(CallOpen(module, &devices[opcamera::kMaxDevices]) == 0 &&
              devices[opcamera::kMaxDevices] != nullptr,
          "fifth open succeeds as passthrough");
    const auto* fixture_hmi = static_cast<const camera_module_t*>(
        dlsym(fixture_handle, HAL_MODULE_INFO_SYM_AS_STR));
    Check(devices[opcamera::kMaxDevices] != nullptr && fixture_hmi != nullptr &&
              devices[opcamera::kMaxDevices]->module == &fixture_hmi->common &&
              devices[opcamera::kMaxDevices]->module != &module->common,
          "capacity passthrough keeps the vendor HMI");
    for (size_t i = 0; i < kCapacityOpenCount; ++i) {
        if (devices[i] != nullptr) {
            devices[i]->close(devices[i]);
        }
    }
    Check(CallOpen(module, &devices[0]) == 0 && devices[0] != nullptr &&
              devices[0]->module == &module->common,
          "slot is reusable after close");
    if (devices[0] != nullptr) {
        devices[0]->close(devices[0]);
    }
}

void TestInvalidInitialization(void* invalid_handle) {
    const camera_module_t* invalid = LookupHmi(invalid_handle);
    Check(invalid != nullptr && invalid->common.id != nullptr &&
              std::strcmp(invalid->common.id, "opcamera-invalid") == 0,
          "failed initialization leaves a bounded non-null mismatched id");
    hw_device_t* out = nullptr;
    Check(CallOpen(invalid, &out) == -100,
          "failed initialization provides no public open dispatch");
}

}  // namespace

void TestDumpClosedConsumer(const char* executable,
                            const std::string& fixture_dir) {
    for (int mode = 0; mode < 6; ++mode) {
        const pid_t child = ::fork();
        Check(child >= 0, "dump child forks");
        if (child == 0) {
            char mode_text[2] = {static_cast<char>('0' + mode), '\0'};
            char* args[] = {const_cast<char*>(executable),
                            const_cast<char*>("--dump-child"),
                            mode_text,
                            const_cast<char*>(fixture_dir.c_str()),
                            nullptr};
            ::execv(executable, args);
            ::_exit(127);
        }
        if (child < 0) {
            return;
        }
        int status = 0;
        Check(::waitpid(child, &status, 0) == child,
              "dump child is reaped");
        const char* message = mode == 0
            ? "early-closed observer-only dump does not terminate provider"
            : mode == 1
                ? "blocked observer-only dump leaves no leaked SIGPIPE pending"
                : mode == 2
                    ? "pre-existing pending SIGPIPE is preserved and consumed by observer-only dump"
                    : mode == 3
                        ? "full dump with vendor write survives early-closed consumer"
                        : mode == 4
                            ? "full dump with vendor write leaves no leaked pending SIGPIPE"
                            : "full dump with vendor write preserves pre-existing pending SIGPIPE";
        Check(!(WIFSIGNALED(status) && WTERMSIG(status) == SIGPIPE),
              "dump child does not terminate with SIGPIPE");
        Check(WIFEXITED(status) && WEXITSTATUS(status) == 0, message);
    }
}

int RunDumpChild(int mode, const std::string& dir) {
    struct sigaction action{};
    action.sa_handler = SIG_DFL;
    ::sigemptyset(&action.sa_mask);
    if (::sigaction(SIGPIPE, &action, nullptr) != 0) {
        return 10;
    }
    sigset_t pipe_set;
    ::sigemptyset(&pipe_set);
    ::sigaddset(&pipe_set, SIGPIPE);
    const int signal_case = mode % 3;
    const bool vendor_write = mode >= 3;
    if (signal_case == 0) {
        if (::pthread_sigmask(SIG_UNBLOCK, &pipe_set, nullptr) != 0) {
            return 11;
        }
    } else if (::pthread_sigmask(SIG_BLOCK, &pipe_set, nullptr) != 0) {
        return 11;
    }
    if (signal_case == 2) {
        if (::pthread_kill(::pthread_self(), SIGPIPE) != 0) {
            return 19;
        }
        sigset_t pending;
        if (::sigpending(&pending) != 0 ||
            ::sigismember(&pending, SIGPIPE) != 1) {
            return 20;
        }
    }

    void* wrapper_handle = OpenWrapper(dir + "/libopcamera_hal_dumpling.so");
    const camera_module_t* hmi = LookupHmi(wrapper_handle);
    if (wrapper_handle == nullptr || hmi == nullptr) {
        return 12;
    }
    hw_device_t* out = nullptr;
    if (CallOpen(hmi, &out) != 0 || out == nullptr) {
        return 13;
    }
    camera3_device_t* device = reinterpret_cast<camera3_device_t*>(out);
    Framework framework;
    framework.Init();
    if (device->ops->initialize(device, &framework.ops) != 0) {
        return 14;
    }
    void* fixture = dlopen((dir + "/wrapper_vendor_a.so").c_str(),
                           RTLD_NOLOAD | RTLD_NOW);
    auto set_skip = fixture != nullptr
        ? reinterpret_cast<void (*)(int)>(
              dlsym(fixture, "WrapperFixtureSetSkipDumpWrite"))
        : nullptr;
    auto dump_calls = fixture != nullptr
        ? reinterpret_cast<ControlInt>(dlsym(fixture, "WrapperFixtureDumpCalls"))
        : nullptr;
    auto dump_write_calls = fixture != nullptr
        ? reinterpret_cast<ControlInt>(
              dlsym(fixture, "WrapperFixtureDumpWriteCalls"))
        : nullptr;
    if (fixture == nullptr || set_skip == nullptr || dump_calls == nullptr ||
        dump_write_calls == nullptr) {
        return 15;
    }
    set_skip(vendor_write ? 0 : 1);
    int fds[2] = {-1, -1};
    if (::pipe(fds) != 0) {
        return 16;
    }
    ::close(fds[0]);
    device->ops->dump(device, fds[1]);
    ::close(fds[1]);
    if (dump_calls() != 1 ||
        dump_write_calls() != (vendor_write ? 1 : 0)) {
        return 17;
    }
    sigset_t pending;
    sigset_t current;
    sigset_t empty;
    ::sigemptyset(&empty);
    const bool pending_expected = signal_case == 2;
    if (::sigpending(&pending) != 0 ||
        ::sigismember(&pending, SIGPIPE) != (pending_expected ? 1 : 0) ||
        ::pthread_sigmask(SIG_BLOCK, &empty, &current) != 0 ||
        ::sigismember(&current, SIGPIPE) != (signal_case == 0 ? 0 : 1)) {
        return 24 + signal_case;
    }
    if (signal_case == 2) {
        const timespec zero{0, 0};
        if (::sigtimedwait(&pipe_set, nullptr, &zero) != SIGPIPE ||
            ::sigpending(&pending) != 0 ||
            ::sigismember(&pending, SIGPIPE) != 0) {
            return 27;
        }
    }
    out->close(out);
    dlclose(fixture);
    dlclose(wrapper_handle);
    return 0;
}

int main(int argc, char** argv) {
    if (argc == 4 && std::strcmp(argv[1], "--dump-child") == 0) {
        const int mode = argv[2][0] - '0';
        if (mode < 0 || mode > 5) {
            return 2;
        }
        return RunDumpChild(mode, argv[3]);
    }
    if (argc != 2) {
        std::printf("usage: %s <fixture-dir>\n", argv[0]);
        return 2;
    }
    const std::string dir = argv[1];
    void* dumpling = OpenWrapper(dir + "/libopcamera_hal_dumpling.so");
    void* cheeseburger = OpenWrapper(dir + "/libopcamera_hal_cheeseburger.so");
    void* invalid = OpenWrapper(dir + "/libopcamera_hal_invalid.so");
    Check(dumpling != nullptr && cheeseburger != nullptr && invalid != nullptr,
          "all wrapper host DSOs load");
    if (dumpling != nullptr && cheeseburger != nullptr) {
        TestVariantModules(dumpling, cheeseburger);
        const camera_module_t* dumpling_hmi = LookupHmi(dumpling);
        const camera_module_t* cheeseburger_hmi = LookupHmi(cheeseburger);
        if (dumpling_hmi != nullptr) {
            TestOpenAndCallbacks(dumpling_hmi,
                                 dir + "/wrapper_vendor_a.so");
            TestDumpClosedConsumer(argv[0], dir);
            void* fixture = dlopen((dir + "/wrapper_vendor_a.so").c_str(),
                                   RTLD_NOW | RTLD_LOCAL);
            if (fixture != nullptr) {
                TestLegacyAndCapacity(dumpling_hmi, fixture);
                dlclose(fixture);
            }
        }
        if (cheeseburger_hmi != nullptr) {
            TestOpenAndCallbacks(cheeseburger_hmi,
                                 dir + "/wrapper_vendor_b.so");
        }
    }
    if (invalid != nullptr) {
        TestInvalidInitialization(invalid);
    }
    if (dumpling != nullptr) {
        dlclose(dumpling);
    }
    if (cheeseburger != nullptr) {
        dlclose(cheeseburger);
    }
    if (invalid != nullptr) {
        dlclose(invalid);
    }
    if (g_failures != 0) {
        std::printf("%d failed\n", g_failures);
        return 1;
    }
    std::printf("ALL PASS\n");
    return 0;
}
