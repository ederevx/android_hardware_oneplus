/*
 * Copyright (C) 2026 The LineageOS Project
 * Copyright (C) 2026 Edrick Sinsuan <evcsinsuan@gmail.com>
 * SPDX-License-Identifier: Apache-2.0
 */
#include "test_camera_hal.h"

#include <atomic>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <mutex>
#include <thread>
#include <vector>

#include "opcamera/camera_forwarder.h"

namespace {

int g_failures = 0;
constexpr auto kTestWaitBudget = std::chrono::seconds(5);

void Check(bool condition, const char* message) {
    if (!condition) {
        std::printf("FAIL %s\n", message);
        ++g_failures;
    } else {
        std::printf("PASS %s\n", message);
    }
}

using opcamera::CameraForwarder;
using opcamera::OutputAccounting;
using test_hal::FakeDevice;
using test_hal::FrameworkRecorder;
using test_hal::g_recorder;
using test_hal::InitVendorModule;

struct OpenFixture {
    camera_module_t vendor{};
    OutputAccounting accounting{};
    FakeDevice fake{};
    FrameworkRecorder framework{};
    hw_device_t* wrapper = nullptr;
    camera3_device_t* device = nullptr;
};

void OpenFixtureDevice(OpenFixture& fixture, uint32_t version,
                       bool optional_ops) {
    g_recorder = test_hal::Recorder{};
    InitVendorModule(&fixture.vendor);
    fixture.fake.Init(version, optional_ops);
    fixture.framework.Init();
    g_recorder.next_device = &fixture.fake.device.common;
}

int OpenWrapper(CameraForwarder& forwarder, hw_device_t** out) {
    return forwarder.module().common.methods->open(
        &forwarder.module().common, "0", out);
}

void TestDeviceOperations() {
    OpenFixture f;
    OpenFixtureDevice(f, CAMERA_DEVICE_API_VERSION_3_5, true);
    CameraForwarder forwarder(f.vendor, f.accounting);
    Check(OpenWrapper(forwarder, &f.wrapper) == 0, "HAL3 open succeeds");
    f.device = reinterpret_cast<camera3_device_t*>(f.wrapper);
    Check(f.device != nullptr && f.device->ops != nullptr,
          "wrapper device has ops");
    Check(f.device->ops->reserved[0] == f.fake.ops.reserved[0] &&
              f.device->ops->reserved[5] == f.fake.ops.reserved[5],
          "wrapper ops reserved words match vendor");
    Check(f.device->priv == f.fake.device.priv,
          "wrapper preserves vendor device priv");

    f.fake.initialize_rc = -EAGAIN;
    const int init_rc = f.device->ops->initialize(f.device, &f.framework.ops);
    Check(init_rc == -EAGAIN && f.fake.initialize_calls == 1,
          "initialize forwards error code and vendor device pointer");
    Check(f.fake.callbacks != nullptr &&
              f.fake.callbacks != &f.framework.ops &&
              f.fake.callbacks->process_capture_result != nullptr &&
              f.fake.callbacks->notify != nullptr,
          "initialize installs forwarding callback ops");
    f.fake.initialize_rc = 0;
    Check(f.device->ops->initialize(f.device, &f.framework.ops) == 0,
          "initialize success forwards");

    camera3_stream_t stream_a{};
    stream_a.stream_type = CAMERA3_STREAM_OUTPUT;
    stream_a.format = HAL_PIXEL_FORMAT_YCbCr_420_888;
    stream_a.priv = reinterpret_cast<void*>(static_cast<uintptr_t>(0x1100));
    stream_a.usage = 0x33;
    stream_a.max_buffers = 4;
    camera3_stream_t stream_b{};
    stream_b.stream_type = CAMERA3_STREAM_OUTPUT;
    stream_b.format = HAL_PIXEL_FORMAT_BLOB;
    stream_b.priv = reinterpret_cast<void*>(static_cast<uintptr_t>(0x1200));
    camera3_stream_t* stream_ptrs[2] = {&stream_a, &stream_b};
    camera3_stream_configuration_t config{};
    config.num_streams = 2;
    config.streams = stream_ptrs;
    f.fake.configure_rc = -EINVAL;
    Check(f.device->ops->configure_streams(f.device, &config) == -EINVAL &&
              f.fake.configure_calls == 1 &&
              f.fake.last_stream_list == &config,
          "configure_streams forwards error and exact stream list");
    f.fake.configure_rc = 0;
    config.operation_mode =
        CAMERA3_STREAM_CONFIGURATION_CONSTRAINED_HIGH_SPEED_MODE;
    const int configure_rc = f.device->ops->configure_streams(f.device, &config);
    Check(configure_rc == 0 &&
              f.fake.configure_calls == 2 &&
              f.fake.last_stream_list == &config &&
              f.fake.last_operation_mode ==
                  CAMERA3_STREAM_CONFIGURATION_CONSTRAINED_HIGH_SPEED_MODE,
          "configure_streams forwards success and constrained high-speed mode");
    Check(stream_a.priv == reinterpret_cast<void*>(static_cast<uintptr_t>(0x1100)) &&
              stream_a.usage == 0x33 && stream_a.max_buffers == 4 &&
              stream_b.priv == reinterpret_cast<void*>(static_cast<uintptr_t>(0x1200)) &&
              config.streams == stream_ptrs,
          "configure_streams preserves stream pointers, priv and fields");

    camera3_stream_configuration_t rejected_config = config;
    f.fake.configure_rc = -EINVAL;
    Check(f.device->ops->configure_streams(f.device, &rejected_config) == -EINVAL &&
              f.fake.configure_calls == 3 &&
              f.fake.last_stream_list == &rejected_config &&
              f.fake.last_operation_mode ==
                  CAMERA3_STREAM_CONFIGURATION_CONSTRAINED_HIGH_SPEED_MODE &&
              rejected_config.operation_mode ==
                  CAMERA3_STREAM_CONFIGURATION_CONSTRAINED_HIGH_SPEED_MODE &&
              rejected_config.streams == stream_ptrs,
          "configure_streams preserves rejected high-speed configuration");
    config.operation_mode = CAMERA3_STREAM_CONFIGURATION_NORMAL_MODE;
    f.fake.configure_rc = 0;
    Check(f.device->ops->configure_streams(f.device, &config) == 0 &&
              f.fake.configure_calls == 4 &&
              f.fake.last_stream_list == &config &&
              f.fake.last_operation_mode ==
                  CAMERA3_STREAM_CONFIGURATION_NORMAL_MODE &&
              config.streams == stream_ptrs,
          "configure_streams forwards normal configuration after rejection");

    const camera_metadata_t* settings =
        reinterpret_cast<const camera_metadata_t*>(static_cast<uintptr_t>(0x2100));
    f.fake.settings_ptr = settings;
    Check(f.device->ops->construct_default_request_settings(
              f.device, CAMERA3_TEMPLATE_PREVIEW) == settings &&
              f.fake.construct_calls == 1 &&
              f.fake.last_type == CAMERA3_TEMPLATE_PREVIEW,
          "construct_default_request_settings forwards exact pointer and type");

    const camera_metadata_t* rejected_settings =
        reinterpret_cast<const camera_metadata_t*>(
            static_cast<uintptr_t>(0x2101));
    constexpr uint32_t first_frame = 17;
    constexpr uint32_t repeating_frame = first_frame + 1;
    constexpr uint32_t rejected_frame = repeating_frame + 1;

    camera3_capture_request_t first{};
    first.frame_number = first_frame;
    first.settings = settings;

    f.fake.process_rc = 0;
    Check(f.device->ops->process_capture_request(f.device, &first) == 0 &&
              f.fake.process_calls == 1 &&
              f.fake.last_request == &first &&
              f.fake.last_request_settings == settings &&
              f.fake.last_request_frame_number == first_frame &&
              first.frame_number == first_frame &&
              first.settings == settings,
          "process_capture_request preserves explicit settings");

    camera3_capture_request_t repeating{};
    repeating.frame_number = repeating_frame;

    Check(f.device->ops->process_capture_request(f.device, &repeating) == 0 &&
              f.fake.process_calls == 2 &&
              f.fake.last_request == &repeating &&
              f.fake.last_request_settings == nullptr &&
              f.fake.last_request_frame_number == repeating_frame &&
              repeating.frame_number == repeating_frame &&
              repeating.settings == nullptr,
          "process_capture_request preserves null repeating settings");

    camera3_stream_buffer_set_t buffer_set{};
    f.fake.register_rc = -EINVAL;
    Check(f.device->ops->register_stream_buffers(f.device, &buffer_set) == -EINVAL &&
              f.fake.register_calls == 1 &&
              f.fake.last_buffer_set == &buffer_set,
          "register_stream_buffers forwards exact pointer and error");

    vendor_tag_query_ops_t tag_ops{};
    f.device->ops->get_metadata_vendor_tag_ops(f.device, &tag_ops);
    Check(f.fake.vendor_tag_calls == 1 &&
              f.fake.last_vendor_tag_ops == &tag_ops,
          "get_metadata_vendor_tag_ops forwards exact pointer");

    f.device->ops->dump(f.device, 42);
    Check(f.fake.dump_calls == 1 && f.fake.last_fd == 42,
          "dump forwards fd");

    f.fake.flush_rc = -EBUSY;
    Check(f.device->ops->flush(f.device) == -EBUSY &&
              f.fake.flush_calls == 1,
          "flush forwards vendor return code");

    f.device->ops->signal_stream_flush(f.device, 2, stream_ptrs);
    Check(f.fake.signal_calls == 1 && f.fake.last_signal_num == 2 &&
              f.fake.last_signal_streams == stream_ptrs,
          "signal_stream_flush forwards exact arguments");

    const camera_metadata_t* old_params =
        reinterpret_cast<const camera_metadata_t*>(static_cast<uintptr_t>(0x3100));
    const camera_metadata_t* new_params =
        reinterpret_cast<const camera_metadata_t*>(static_cast<uintptr_t>(0x3200));
    f.fake.reconfig_rc = -ENOSYS;
    Check(f.device->ops->is_reconfiguration_required(
              f.device, old_params, new_params) == -ENOSYS &&
              f.fake.reconfig_calls == 1 &&
              f.fake.last_old_params == old_params &&
              f.fake.last_new_params == new_params,
          "is_reconfiguration_required forwards exact parameters and error");

    camera3_capture_request_t rejected{};
    rejected.frame_number = rejected_frame;
    rejected.settings = rejected_settings;
    f.fake.process_rc = -ENODEV;

    Check(f.device->ops->process_capture_request(f.device, &rejected) == -ENODEV &&
              f.fake.process_calls == 3 &&
              f.fake.last_request == &rejected &&
              f.fake.last_request_settings == rejected_settings &&
              f.fake.last_request_frame_number == rejected_frame &&
              rejected.frame_number == rejected_frame &&
              rejected.settings == rejected_settings,
          "process_capture_request preserves settings and vendor error");

    f.fake.close_rc = -EIO;
    Check(f.wrapper->close(f.wrapper) == -EIO && f.fake.close_calls == 1,
          "close forwards vendor return code");
    Check(forwarder.live_sessions() == 0, "close frees wrapped session");
}

void TestOptionalOpsMirroring() {
    OpenFixture f32;
    OpenFixtureDevice(f32, CAMERA_DEVICE_API_VERSION_3_2, false);
    CameraForwarder forwarder32(f32.vendor, f32.accounting);
    hw_device_t* out32 = nullptr;
    Check(OpenWrapper(forwarder32, &out32) == 0, "HAL3.2 opens");
    camera3_device_t* d32 = reinterpret_cast<camera3_device_t*>(out32);
    Check(d32->ops->register_stream_buffers == nullptr &&
              d32->ops->signal_stream_flush == nullptr &&
              d32->ops->is_reconfiguration_required == nullptr,
          "HAL3.2 keeps optional ops null");
    Check(d32->ops->initialize != nullptr &&
              d32->ops->configure_streams != nullptr &&
              d32->ops->flush != nullptr,
          "HAL3.2 keeps required ops set");
    out32->close(out32);

    OpenFixture f36;
    OpenFixtureDevice(f36, CAMERA_DEVICE_API_VERSION_3_6, true);
    CameraForwarder forwarder36(f36.vendor, f36.accounting);
    hw_device_t* out36 = nullptr;
    Check(OpenWrapper(forwarder36, &out36) == 0, "HAL3.6 opens");
    camera3_device_t* d36 = reinterpret_cast<camera3_device_t*>(out36);
    Check(d36->ops->register_stream_buffers != nullptr &&
              d36->ops->signal_stream_flush != nullptr &&
              d36->ops->is_reconfiguration_required != nullptr,
          "HAL3.6 keeps optional ops set");
    out36->close(out36);
}

void TestIndependentSessions() {
    g_recorder = test_hal::Recorder{};
    camera_module_t vendor;
    InitVendorModule(&vendor);
    OutputAccounting accounting;
    CameraForwarder forwarder(vendor, accounting);
    FakeDevice fake0;
    FakeDevice fake1;
    fake0.Init(CAMERA_DEVICE_API_VERSION_3_5, true);
    fake1.Init(CAMERA_DEVICE_API_VERSION_3_5, true);
    FrameworkRecorder fw0;
    FrameworkRecorder fw1;
    fw0.Init();
    fw1.Init();
    g_recorder.next_device = &fake0.device.common;
    hw_device_t* out0 = nullptr;
    CameraForwarder unused(vendor, accounting);
    (void)unused;
    hw_device_t* tmp = nullptr;
    Check(OpenWrapper(forwarder, &tmp) == 0, "session zero opens");
    out0 = tmp;
    g_recorder.next_device = &fake1.device.common;
    hw_device_t* out1 = nullptr;
    Check(OpenWrapper(forwarder, &out1) == 0, "session one opens");
    Check(out0 != out1 && forwarder.live_sessions() == 2,
          "two independent wrapper sessions are live");
    camera3_device_t* d0 = reinterpret_cast<camera3_device_t*>(out0);
    camera3_device_t* d1 = reinterpret_cast<camera3_device_t*>(out1);
    Check(d0->ops->initialize(d0, &fw0.ops) == 0 &&
              d1->ops->initialize(d1, &fw1.ops) == 0,
          "independent initialize calls");
    Check(fake0.callbacks != fake1.callbacks,
          "sessions install distinct callback shims");
    camera3_stream_t s0{};
    s0.format = HAL_PIXEL_FORMAT_YCbCr_420_888;
    camera3_stream_t s1{};
    s1.format = HAL_PIXEL_FORMAT_BLOB;
    camera3_stream_t* list0[1] = {&s0};
    camera3_stream_t* list1[1] = {&s1};
    camera3_stream_configuration_t c0{1, list0, 0, nullptr};
    camera3_stream_configuration_t c1{1, list1, 0, nullptr};
    Check(d0->ops->configure_streams(d0, &c0) == 0 &&
              d1->ops->configure_streams(d1, &c1) == 0 &&
              fake0.last_stream_list == &c0 &&
              fake1.last_stream_list == &c1,
          "independent configure_streams calls");
    out0->close(out0);
    out1->close(out1);
    Check(forwarder.live_sessions() == 0, "independent sessions close");
}

struct DumpCapture {
    int calls = 0;
    int fd = -1;
    void* context = nullptr;
    opcamera::DumpSnapshot snapshot{};
};

void CaptureDump(int fd, const opcamera::DumpSnapshot& snapshot,
                 void* context) {
    auto* capture = static_cast<DumpCapture*>(context);
    ++capture->calls;
    capture->fd = fd;
    capture->context = context;
    capture->snapshot = snapshot;
}

void TestAbsentDumpWithObserver() {
    OpenFixture f;
    OpenFixtureDevice(f, CAMERA_DEVICE_API_VERSION_3_5, true);
    f.fake.ops.dump = nullptr;
    DumpCapture capture;
    CameraForwarder forwarder(f.vendor, f.accounting, nullptr, &CaptureDump,
                              &capture);
    Check(OpenWrapper(forwarder, &f.wrapper) == 0 && f.wrapper != nullptr,
          "absent-dump fixture open");
    if (f.wrapper != nullptr) {
        f.device = reinterpret_cast<camera3_device_t*>(f.wrapper);
        Check(f.device->ops->dump == nullptr,
              "absent vendor dump remains absent with observer");
        f.wrapper->close(f.wrapper);
    }
    Check(capture.calls == 0,
          "observer is not invoked when vendor dump is absent");
}

void TestDumpObserverAndCounters() {
    OpenFixture f;
    OpenFixtureDevice(f, CAMERA_DEVICE_API_VERSION_3_5, true);
    DumpCapture capture;
    CameraForwarder forwarder(f.vendor, f.accounting, nullptr, &CaptureDump,
                              &capture);
    Check(OpenWrapper(forwarder, &f.wrapper) == 0, "observer fixture open");
    f.device = reinterpret_cast<camera3_device_t*>(f.wrapper);
    Check(f.device != nullptr && f.device->ops->initialize(f.device, &f.framework.ops) == 0,
          "observer fixture initialize");

    camera3_stream_t stream{};
    stream.stream_type = CAMERA3_STREAM_OUTPUT;
    stream.format = HAL_PIXEL_FORMAT_YCbCr_420_888;
    camera3_stream_t* streams[1] = {&stream};
    camera3_stream_configuration_t config{};
    config.num_streams = 1;
    config.streams = streams;
    Check(f.device->ops->configure_streams(f.device, &config) == 0,
          "observer fixture configure");

    camera3_stream_buffer_t buffer{};
    buffer.stream = &stream;
    buffer.status = CAMERA3_BUFFER_STATUS_OK;
    camera3_capture_result_t result{};
    result.frame_number = 3;
    result.num_output_buffers = 1;
    result.output_buffers = &buffer;
    f.fake.callbacks->process_capture_result(f.fake.callbacks, &result);

    f.device->ops->dump(f.device, 91);
    Check(f.fake.dump_calls == 1 && f.fake.last_fd == 91,
          "vendor dump receives the same fd");
    Check(capture.calls == 1 && capture.fd == 91 && capture.context == &capture,
          "dump observer receives fd and context once");
    Check(capture.snapshot.output.result_callbacks == 1 &&
              capture.snapshot.output.output_buffers == 1 &&
              capture.snapshot.output.kinds[static_cast<size_t>(
                  opcamera::OutputKind::Yuv420)] == 1 &&
              capture.snapshot.wrapped_devices == 1 &&
              capture.snapshot.stream_config_overflow == 0 &&
              capture.snapshot.session_capacity_passthroughs == 0 &&
              capture.snapshot.unsupported_version_passthroughs == 0,
          "dump snapshot includes accounting and wrap counters");

    constexpr size_t kOverflowStreams = opcamera::kMaxStreams + 1;
    camera3_stream_t many[kOverflowStreams]{};
    camera3_stream_t* many_ptrs[kOverflowStreams];
    for (size_t i = 0; i < kOverflowStreams; ++i) {
        many[i].stream_type = CAMERA3_STREAM_OUTPUT;
        many[i].format = HAL_PIXEL_FORMAT_YCbCr_420_888;
        many_ptrs[i] = &many[i];
    }
    camera3_stream_configuration_t overflow_config{};
    overflow_config.num_streams = kOverflowStreams;
    overflow_config.streams = many_ptrs;
    Check(f.device->ops->configure_streams(f.device, &overflow_config) == 0,
          "overflow configure forwards");

    FakeDevice old_fake;
    old_fake.Init(CAMERA_DEVICE_API_VERSION_3_1, true);
    g_recorder.next_device = &old_fake.device.common;
    hw_device_t* old_out = nullptr;
    Check(OpenWrapper(forwarder, &old_out) == 0 &&
              old_out == &old_fake.device.common,
          "unsupported version device passes through raw");
    if (old_out != nullptr) {
        old_out->close(old_out);
    }

    g_recorder.next_device = &f.fake.device.common;
    hw_device_t* extras[opcamera::kMaxDevices] = {};
    for (size_t i = 0; i < opcamera::kMaxDevices; ++i) {
        Check(OpenWrapper(forwarder, &extras[i]) == 0 && extras[i] != nullptr,
              "capacity open succeeds");
    }
    Check(extras[opcamera::kMaxDevices - 1] == &f.fake.device.common,
          "session capacity overflow passes vendor device through");
    for (size_t i = 0; i < opcamera::kMaxDevices; ++i) {
        extras[i]->close(extras[i]);
    }

    f.device->ops->dump(f.device, 92);
    Check(capture.calls == 2 && capture.snapshot.stream_config_overflow == 1 &&
              capture.snapshot.unsupported_version_passthroughs == 1 &&
              capture.snapshot.session_capacity_passthroughs == 1 &&
              capture.snapshot.wrapped_devices == opcamera::kMaxDevices,
          "dump snapshot reports overflow and passthrough counters");
    f.wrapper->close(f.wrapper);
}

void TestRetiredCallbacksCannotReachReopenedDevice() {
    OpenFixture first;
    OpenFixtureDevice(first, CAMERA_DEVICE_API_VERSION_3_5, true);
    CameraForwarder forwarder(first.vendor, first.accounting);
    Check(OpenWrapper(forwarder, &first.wrapper) == 0 &&
              first.wrapper != nullptr,
          "retired-callback first open succeeds");
    first.device = reinterpret_cast<camera3_device_t*>(first.wrapper);
    Check(first.device->ops->initialize(first.device, &first.framework.ops) == 0 &&
              first.fake.callbacks != nullptr,
          "retired-callback first initialize succeeds");
    const camera3_callback_ops_t* old_callbacks = first.fake.callbacks;
    Check(first.wrapper->close(first.wrapper) == 0 &&
              forwarder.live_sessions() == 0,
          "retired-callback first close succeeds");

    OpenFixture second;
    OpenFixtureDevice(second, CAMERA_DEVICE_API_VERSION_3_5, true);
    Check(OpenWrapper(forwarder, &second.wrapper) == 0 &&
              second.wrapper != nullptr,
          "retired-callback reopen succeeds");
    second.device = reinterpret_cast<camera3_device_t*>(second.wrapper);
    Check(second.device->ops->initialize(second.device,
                                         &second.framework.ops) == 0 &&
              second.fake.callbacks != nullptr,
          "retired-callback second initialize succeeds");
    const camera3_callback_ops_t* fresh_callbacks = second.fake.callbacks;
    Check(old_callbacks != nullptr && fresh_callbacks != nullptr &&
              old_callbacks != fresh_callbacks,
          "reopen installs a distinct callback shim");

    camera3_capture_result_t stale_result{};
    stale_result.result = reinterpret_cast<const camera_metadata_t*>(
        static_cast<uintptr_t>(0x70));
    stale_result.partial_result = 1;
    old_callbacks->process_capture_result(old_callbacks, &stale_result);
    camera3_notify_msg_t stale_msg{};
    stale_msg.type = CAMERA3_MSG_SHUTTER;
    old_callbacks->notify(old_callbacks, &stale_msg);
    camera3_buffer_request_t request{};
    camera3_stream_buffer_ret_t returned{};
    uint32_t returned_count = 99;
    const camera3_buffer_request_status_t request_status =
        old_callbacks->request_stream_buffers(
            old_callbacks, 1, &request, &returned_count, &returned);
    const camera3_stream_buffer_t* buffers[1] = {nullptr};
    old_callbacks->return_stream_buffers(old_callbacks, 1, buffers);
    Check(second.framework.result_calls.load() == 0 &&
              second.framework.notify_calls.load() == 0 &&
              second.framework.request_calls == 0 &&
              second.framework.return_calls == 0 &&
              request_status == CAMERA3_BUF_REQ_FAILED_UNKNOWN &&
              returned_count == 0,
          "retired callbacks are dropped before reaching the reopened session");

    camera3_capture_result_t fresh_result{};
    fresh_result.result = reinterpret_cast<const camera_metadata_t*>(
        static_cast<uintptr_t>(0x71));
    fresh_result.partial_result = 1;
    fresh_callbacks->process_capture_result(fresh_callbacks, &fresh_result);
    fresh_callbacks->notify(fresh_callbacks, &stale_msg);
    returned_count = 99;
    fresh_callbacks->request_stream_buffers(
        fresh_callbacks, 1, &request, &returned_count, &returned);
    fresh_callbacks->return_stream_buffers(fresh_callbacks, 1, buffers);
    Check(second.framework.result_calls.load() == 1 &&
              second.framework.notify_calls.load() == 1 &&
              second.framework.request_calls == 1 &&
              second.framework.return_calls == 1 &&
              returned_count == 7,
          "fresh callbacks still reach their own session");
    Check(second.wrapper->close(second.wrapper) == 0 &&
              forwarder.live_sessions() == 0,
          "retired-callback second close succeeds");
}

struct BlockingFramework {
    camera3_callback_ops_t ops{};
    std::mutex mutex;
    std::condition_variable cv;
    bool entered = false;
    bool release = false;
    int result_calls = 0;

    void Init() {
        ops = camera3_callback_ops_t{};
        ops.process_capture_result = &BlockingFramework::Result;
        ops.notify = &BlockingFramework::Notify;
    }

    static BlockingFramework* FromOps(const camera3_callback_ops_t* ops) {
        return reinterpret_cast<BlockingFramework*>(
            const_cast<camera3_callback_ops_t*>(ops));
    }

    static void Result(const camera3_callback_ops_t* ops,
                       const camera3_capture_result_t*) {
        BlockingFramework* self = FromOps(ops);
        std::unique_lock<std::mutex> lock(self->mutex);
        self->entered = true;
        self->cv.notify_all();
        self->cv.wait(lock, [self] { return self->release; });
        ++self->result_calls;
    }

    static void Notify(const camera3_callback_ops_t*, const camera3_notify_msg_t*) {}

    void Release() {
        std::lock_guard<std::mutex> lock(mutex);
        release = true;
        cv.notify_all();
    }
};

struct CloseSync {
    std::mutex mutex;
    std::condition_variable cv;
    bool drain_entered = false;
    bool drain_release = false;
    bool close_done = false;
    int close_rc = -999;

    static void WaitForDrain(void* context) {
        CloseSync* self = static_cast<CloseSync*>(context);
        std::unique_lock<std::mutex> lock(self->mutex);
        self->drain_entered = true;
        self->cv.notify_all();
        self->cv.wait(lock, [self] { return self->drain_release; });
    }
};

void TestCloseWaitsForDownstreamResult() {
    OpenFixture f;
    OpenFixtureDevice(f, CAMERA_DEVICE_API_VERSION_3_5, true);
    CameraForwarder forwarder(f.vendor, f.accounting);
    Check(OpenWrapper(forwarder, &f.wrapper) == 0 && f.wrapper != nullptr,
          "close-wait open succeeds");
    f.device = reinterpret_cast<camera3_device_t*>(f.wrapper);
    BlockingFramework blocking;
    blocking.Init();
    Check(f.device->ops->initialize(f.device, &blocking.ops) == 0,
          "close-wait initialize succeeds");
    CloseSync sync;
    forwarder.SetDrainWait(&CloseSync::WaitForDrain, &sync);
    camera3_capture_result_t result{};
    result.result = reinterpret_cast<const camera_metadata_t*>(
        static_cast<uintptr_t>(0x72));
    result.partial_result = 1;

    std::thread callback_thread([&]() {
        f.fake.callbacks->process_capture_result(f.fake.callbacks, &result);
    });
    bool callback_entered = false;
    {
        std::unique_lock<std::mutex> lock(blocking.mutex);
        callback_entered = blocking.cv.wait_for(
            lock, kTestWaitBudget, [&] { return blocking.entered; });
    }
    Check(callback_entered, "close-wait callback enters within test deadline");
    if (!callback_entered) {
        blocking.Release();
        callback_thread.join();
        return;
    }
    std::thread close_thread([&]() {
        const int rc = f.wrapper->close(f.wrapper);
        std::lock_guard<std::mutex> lock(sync.mutex);
        sync.close_rc = rc;
        sync.close_done = true;
        sync.cv.notify_all();
    });
    bool waited_for_callback = false;
    {
        std::unique_lock<std::mutex> lock(sync.mutex);
        const bool progressed = sync.cv.wait_for(
            lock, kTestWaitBudget, [&] {
                return sync.drain_entered || sync.close_done;
            });
        waited_for_callback =
            progressed && sync.drain_entered && !sync.close_done;
    }
    Check(waited_for_callback,
          "close enters bounded drain while a downstream callback is active");
    blocking.Release();
    callback_thread.join();
    {
        std::lock_guard<std::mutex> lock(sync.mutex);
        sync.drain_release = true;
        sync.cv.notify_all();
    }
    close_thread.join();
    Check(sync.close_rc == 0 && sync.close_done &&
              f.fake.close_calls == 1 && blocking.result_calls == 1 &&
              forwarder.live_sessions() == 0,
          "close waits until the active downstream callback finishes");
}

struct ReentrantFramework {
    camera3_callback_ops_t ops{};
    CameraForwarder* forwarder = nullptr;
    hw_device_t* device = nullptr;
    hw_device_t* nested_out = nullptr;
    int close_rc = -999;
    int nested_open_rc = -999;
    bool live_after_close = false;
    FakeDevice other_fake{};

    void Init(CameraForwarder* owner, hw_device_t* wrapper) {
        ops = camera3_callback_ops_t{};
        ops.process_capture_result = &ReentrantFramework::Result;
        ops.notify = &ReentrantFramework::Notify;
        forwarder = owner;
        device = wrapper;
    }

    static ReentrantFramework* FromOps(const camera3_callback_ops_t* ops) {
        return reinterpret_cast<ReentrantFramework*>(
            const_cast<camera3_callback_ops_t*>(ops));
    }

    static void Result(const camera3_callback_ops_t* ops,
                       const camera3_capture_result_t*) {
        ReentrantFramework* self = FromOps(ops);
        self->close_rc = self->device->close(self->device);
        self->live_after_close = self->forwarder->live_sessions() == 0;
        self->other_fake.Init(CAMERA_DEVICE_API_VERSION_3_5, true);
        g_recorder.next_device = &self->other_fake.device.common;
        g_recorder.next_open_rc = 0;
        self->nested_open_rc = self->forwarder->module().common.methods->open(
            &self->forwarder->module().common, "1", &self->nested_out);
    }

    static void Notify(const camera3_callback_ops_t*, const camera3_notify_msg_t*) {}
};

void TestReentrantCloseDefersSlotReuse() {
    OpenFixture f;
    OpenFixtureDevice(f, CAMERA_DEVICE_API_VERSION_3_5, true);
    CameraForwarder forwarder(f.vendor, f.accounting);
    Check(OpenWrapper(forwarder, &f.wrapper) == 0 && f.wrapper != nullptr,
          "reentrant-open fixture opens");
    f.device = reinterpret_cast<camera3_device_t*>(f.wrapper);
    ReentrantFramework framework;
    framework.Init(&forwarder, f.wrapper);
    Check(f.device->ops->initialize(f.device, &framework.ops) == 0,
          "reentrant-open initialize succeeds");
    camera3_capture_result_t result{};
    result.result = reinterpret_cast<const camera_metadata_t*>(
        static_cast<uintptr_t>(0x73));
    result.partial_result = 1;
    f.fake.callbacks->process_capture_result(f.fake.callbacks, &result);
    Check(framework.close_rc == 0 && framework.live_after_close &&
              framework.nested_open_rc == 0 &&
              framework.nested_out != nullptr &&
              framework.nested_out != f.wrapper,
          "reentrant close defers reuse until the callback unwinds");
    Check(framework.nested_out != nullptr &&
              framework.nested_out->close(framework.nested_out) == 0 &&
              forwarder.live_sessions() == 0,
          "nested session closes independently");
    hw_device_t* reused = nullptr;
    g_recorder.next_device = &f.fake.device.common;
    g_recorder.next_open_rc = 0;
    Check(OpenWrapper(forwarder, &reused) == 0 && reused == f.wrapper,
          "original slot is reusable after the callback unwinds");
    if (reused != nullptr) {
        reused->close(reused);
    }
}

struct NestedCloseFramework {
    camera3_callback_ops_t ops{};
    CameraForwarder* forwarder = nullptr;
    hw_device_t* device_a = nullptr;
    const camera3_callback_ops_t* vendor_callbacks_b = nullptr;
    FakeDevice fake_c{};
    hw_device_t* nested_c = nullptr;
    int close_a_rc = -999;
    int open_c_rc = -999;
    bool a_closing = false;

    void Init(CameraForwarder* owner, hw_device_t* a) {
        ops = camera3_callback_ops_t{};
        ops.process_capture_result = &NestedCloseFramework::OnResult;
        ops.notify = &NestedCloseFramework::OnNotify;
        forwarder = owner;
        device_a = a;
    }

    static NestedCloseFramework* FromOps(const camera3_callback_ops_t* ops) {
        return reinterpret_cast<NestedCloseFramework*>(
            const_cast<camera3_callback_ops_t*>(ops));
    }

    static void OnResult(const camera3_callback_ops_t* ops,
                         const camera3_capture_result_t*) {
        NestedCloseFramework* self = FromOps(ops);
        camera3_notify_msg_t msg{};
        msg.type = CAMERA3_MSG_SHUTTER;
        self->vendor_callbacks_b->notify(self->vendor_callbacks_b, &msg);
    }

    static void OnNotify(const camera3_callback_ops_t* ops,
                         const camera3_notify_msg_t*) {
        NestedCloseFramework* self = FromOps(ops);
        self->close_a_rc = self->device_a->close(self->device_a);
        self->a_closing = self->forwarder->live_sessions() == 1;
        self->fake_c.Init(CAMERA_DEVICE_API_VERSION_3_5, true);
        g_recorder.next_device = &self->fake_c.device.common;
        g_recorder.next_open_rc = 0;
        self->open_c_rc = self->forwarder->module().common.methods->open(
            &self->forwarder->module().common, "1", &self->nested_c);
    }
};

void TestNestedSessionCloseDefersActiveCallback() {
    camera_module_t vendor;
    g_recorder = test_hal::Recorder{};
    InitVendorModule(&vendor);
    OutputAccounting accounting;
    CameraForwarder forwarder(vendor, accounting);
    FakeDevice fake_a;
    fake_a.Init(CAMERA_DEVICE_API_VERSION_3_5, true);
    g_recorder.next_device = &fake_a.device.common;
    hw_device_t* wrapper_a = nullptr;
    Check(OpenWrapper(forwarder, &wrapper_a) == 0 && wrapper_a != nullptr,
          "nested-close opens A");
    camera3_device_t* device_a =
        reinterpret_cast<camera3_device_t*>(wrapper_a);
    NestedCloseFramework nested;
    nested.Init(&forwarder, wrapper_a);
    Check(device_a != nullptr &&
              device_a->ops->initialize(device_a, &nested.ops) == 0,
          "nested-close initializes A");
    FakeDevice fake_b;
    fake_b.Init(CAMERA_DEVICE_API_VERSION_3_5, true);
    g_recorder.next_device = &fake_b.device.common;
    g_recorder.next_open_rc = 0;
    hw_device_t* wrapper_b = nullptr;
    Check(OpenWrapper(forwarder, &wrapper_b) == 0 && wrapper_b != nullptr &&
              wrapper_b != wrapper_a,
          "nested-close opens B");
    camera3_device_t* device_b =
        reinterpret_cast<camera3_device_t*>(wrapper_b);
    Check(device_b != nullptr &&
              device_b->ops->initialize(device_b, &nested.ops) == 0 &&
              fake_b.callbacks != nullptr,
          "nested-close initializes B");
    nested.vendor_callbacks_b = fake_b.callbacks;
    camera3_capture_result_t result{};
    result.result = reinterpret_cast<const camera_metadata_t*>(
        static_cast<uintptr_t>(0x75));
    result.partial_result = 1;
    if (fake_a.callbacks != nullptr && nested.vendor_callbacks_b != nullptr) {
        fake_a.callbacks->process_capture_result(fake_a.callbacks, &result);
    }
    Check(nested.close_a_rc == 0 && nested.a_closing &&
              nested.open_c_rc == 0 && nested.nested_c != nullptr &&
              nested.nested_c != wrapper_a && nested.nested_c != wrapper_b,
          "nested A->B callback close defers A slot while A lease remains active");
    if (nested.nested_c != nullptr) {
        Check(nested.nested_c->close(nested.nested_c) == 0,
              "nested C closes");
    }
    if (wrapper_b != nullptr) {
        Check(wrapper_b->close(wrapper_b) == 0, "nested B closes");
    }
    hw_device_t* reused = nullptr;
    g_recorder.next_device = &fake_a.device.common;
    g_recorder.next_open_rc = 0;
    Check(OpenWrapper(forwarder, &reused) == 0 && reused == wrapper_a,
          "A slot becomes reusable after nested callback chain unwinds");
    if (reused != nullptr) {
        reused->close(reused);
    }
}

void TestDrainTimeoutDefersSlotReuse() {
    OpenFixture f;
    OpenFixtureDevice(f, CAMERA_DEVICE_API_VERSION_3_5, true);
    CameraForwarder forwarder(f.vendor, f.accounting);
    Check(OpenWrapper(forwarder, &f.wrapper) == 0 && f.wrapper != nullptr,
          "drain-timeout open succeeds");
    f.device = reinterpret_cast<camera3_device_t*>(f.wrapper);
    BlockingFramework blocking;
    blocking.Init();
    Check(f.device->ops->initialize(f.device, &blocking.ops) == 0,
          "drain-timeout initialize succeeds");
    forwarder.SetDrainBudgetMs(0);
    camera3_capture_result_t result{};
    result.result = reinterpret_cast<const camera_metadata_t*>(
        static_cast<uintptr_t>(0x74));
    result.partial_result = 1;
    std::thread callback_thread([&]() {
        f.fake.callbacks->process_capture_result(f.fake.callbacks, &result);
    });
    bool callback_entered = false;
    {
        std::unique_lock<std::mutex> lock(blocking.mutex);
        callback_entered = blocking.cv.wait_for(
            lock, kTestWaitBudget, [&] { return blocking.entered; });
    }
    Check(callback_entered, "drain-timeout callback enters within test deadline");
    if (!callback_entered) {
        blocking.Release();
        callback_thread.join();
        return;
    }
    Check(f.wrapper->close(f.wrapper) == 0 && f.fake.close_calls == 1 &&
              forwarder.live_sessions() == 0,
          "zero-budget close returns after detaching the stalled shim");
    FakeDevice other_fake;
    other_fake.Init(CAMERA_DEVICE_API_VERSION_3_5, true);
    g_recorder.next_device = &other_fake.device.common;
    g_recorder.next_open_rc = 0;
    hw_device_t* other = nullptr;
    Check(OpenWrapper(forwarder, &other) == 0 && other != nullptr &&
              other != f.wrapper,
          "timed-out deferred slot is not reused while its callback is blocked");
    if (other != nullptr) {
        other->close(other);
    }
    blocking.Release();
    callback_thread.join();
    Check(forwarder.live_sessions() == 0,
          "deferred slot is released after the blocked callback exits");
    hw_device_t* reused = nullptr;
    g_recorder.next_device = &f.fake.device.common;
    g_recorder.next_open_rc = 0;
    Check(OpenWrapper(forwarder, &reused) == 0 && reused == f.wrapper,
          "deferred slot becomes reusable after callback exit");
    if (reused != nullptr) {
        reused->close(reused);
    }
}

void TestCallbackShimExhaustion() {
    camera_module_t vendor;
    InitVendorModule(&vendor);
    OutputAccounting accounting;
    CameraForwarder forwarder(vendor, accounting);
    FakeDevice fake;
    fake.Init(CAMERA_DEVICE_API_VERSION_3_5, true);
    FrameworkRecorder framework;
    framework.Init();
    g_recorder.next_device = &fake.device.common;
    g_recorder.next_open_rc = 0;
    std::vector<const camera3_callback_ops_t*> callbacks;
    bool distinct = true;
    for (size_t i = 0; i < opcamera::kMaxCallbackShims; ++i) {
        hw_device_t* out = nullptr;
        Check(OpenWrapper(forwarder, &out) == 0 && out != nullptr &&
                  out != &fake.device.common,
              "shim exhaustion cycle wraps a device");
        if (out != nullptr) {
            camera3_device_t* device = reinterpret_cast<camera3_device_t*>(out);
            Check(device->ops->initialize(device, &framework.ops) == 0 &&
                      fake.callbacks != nullptr,
                  "shim exhaustion cycle initializes");
            for (const camera3_callback_ops_t* prior : callbacks) {
                if (prior == fake.callbacks) {
                    distinct = false;
                }
            }
            callbacks.push_back(fake.callbacks);
            Check(out->close(out) == 0 && forwarder.live_sessions() == 0,
                  "shim exhaustion cycle closes");
        }
    }
    Check(distinct, "each wrapped session retains a distinct callback shim");
    hw_device_t* raw = nullptr;
    g_recorder.next_device = &fake.device.common;
    Check(OpenWrapper(forwarder, &raw) == 0 &&
              raw == &fake.device.common && forwarder.live_sessions() == 0,
          "callback-shim exhaustion passes the raw vendor device through");
    if (raw != nullptr) {
        raw->close(raw);
    }
}

}  // namespace

int main() {
    TestDeviceOperations();
    TestOptionalOpsMirroring();
    TestIndependentSessions();
    TestAbsentDumpWithObserver();
    TestDumpObserverAndCounters();
    TestRetiredCallbacksCannotReachReopenedDevice();
    TestCloseWaitsForDownstreamResult();
    TestReentrantCloseDefersSlotReuse();
    TestNestedSessionCloseDefersActiveCallback();
    TestDrainTimeoutDefersSlotReuse();
    TestCallbackShimExhaustion();
    if (g_failures != 0) {
        std::printf("%d failed\n", g_failures);
        return 1;
    }
    std::printf("ALL PASS\n");
    return 0;
}
