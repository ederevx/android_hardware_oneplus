/*
 * Copyright (C) 2026 The LineageOS Project
 * Copyright (C) 2026 Edrick Sinsuan <evcsinsuan@gmail.com>
 * SPDX-License-Identifier: Apache-2.0
 */
#include "test_camera_hal.h"

#include <cerrno>
#include <cstdio>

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
    Check(f.device->ops->configure_streams(f.device, &config) == 0 &&
              f.fake.configure_calls == 2,
          "configure_streams forwards success");
    Check(stream_a.priv == reinterpret_cast<void*>(static_cast<uintptr_t>(0x1100)) &&
              stream_a.usage == 0x33 && stream_a.max_buffers == 4 &&
              stream_b.priv == reinterpret_cast<void*>(static_cast<uintptr_t>(0x1200)) &&
              config.streams == stream_ptrs,
          "configure_streams preserves stream pointers, priv and fields");

    const camera_metadata_t* settings =
        reinterpret_cast<const camera_metadata_t*>(static_cast<uintptr_t>(0x2100));
    f.fake.settings_ptr = settings;
    Check(f.device->ops->construct_default_request_settings(
              f.device, CAMERA3_TEMPLATE_PREVIEW) == settings &&
              f.fake.construct_calls == 1 &&
              f.fake.last_type == CAMERA3_TEMPLATE_PREVIEW,
          "construct_default_request_settings forwards exact pointer and type");

    camera3_capture_request_t request{};
    request.frame_number = 17;
    f.fake.process_rc = -ENODEV;
    Check(f.device->ops->process_capture_request(f.device, &request) == -ENODEV &&
              f.fake.process_calls == 1 &&
              f.fake.last_request == &request,
          "process_capture_request forwards exact request and error");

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

}  // namespace

int main() {
    TestDeviceOperations();
    TestOptionalOpsMirroring();
    TestIndependentSessions();
    TestAbsentDumpWithObserver();
    TestDumpObserverAndCounters();
    if (g_failures != 0) {
        std::printf("%d failed\n", g_failures);
        return 1;
    }
    std::printf("ALL PASS\n");
    return 0;
}
