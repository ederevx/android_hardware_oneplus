/*
 * Copyright (C) 2026 The LineageOS Project
 * Copyright (C) 2026 Edrick Sinsuan <evcsinsuan@gmail.com>
 * SPDX-License-Identifier: Apache-2.0
 */
#include "test_camera_hal.h"

#include <atomic>
#include <cstdio>
#include <thread>
#include <vector>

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
using opcamera::kMaxStreams;
using opcamera::OutputAccounting;
using opcamera::OutputSnapshot;
using opcamera::OutputKind;
using test_hal::FakeDevice;
using test_hal::FrameworkRecorder;
using test_hal::g_recorder;
using test_hal::InitVendorModule;

std::atomic<int> g_concurrent_result_calls{0};

void ConcurrentResult(const camera3_callback_ops_t*,
                      const camera3_capture_result_t*) {
    g_concurrent_result_calls.fetch_add(1, std::memory_order_relaxed);
}

void ConcurrentNotify(const camera3_callback_ops_t*,
                      const camera3_notify_msg_t*) {}

struct Session {
    camera_module_t vendor{};
    OutputAccounting accounting{};
    FakeDevice fake{};
    FrameworkRecorder framework{};
    hw_device_t* out = nullptr;
    camera3_device_t* dev = nullptr;
};

void InitSession(Session& session, uint32_t version = CAMERA_DEVICE_API_VERSION_3_5) {
    g_recorder = test_hal::Recorder{};
    InitVendorModule(&session.vendor);
    session.fake.Init(version, true);
    session.framework.Init();
    session.out = nullptr;
    session.dev = nullptr;
}

void OpenSession(CameraForwarder& forwarder, Session& session) {
    g_recorder.next_device = &session.fake.device.common;
    g_recorder.next_open_rc = 0;
    const int rc = forwarder.module().common.methods->open(
        &forwarder.module().common, "0", &session.out);
    Check(rc == 0 && session.out != nullptr, "session opens");
    session.dev = reinterpret_cast<camera3_device_t*>(session.out);
}

void InitializeSession(Session& session,
                       const camera3_callback_ops_t& callbacks) {
    Check(session.dev->ops->initialize(session.dev, &callbacks) == 0 &&
              session.fake.callbacks != nullptr &&
              session.fake.callbacks != &callbacks,
          "session initialize installs callback shim");
}

struct StreamFixture {
    camera3_stream_t yuv{};
    camera3_stream_t blob{};
    camera3_stream_t input{};
    camera3_stream_t* ptrs[3] = {};
    camera3_stream_configuration_t config{};
};

void ConfigureStreams(Session& session, StreamFixture& streams,
                      bool with_input = false) {
    streams.yuv = camera3_stream_t{};
    streams.yuv.stream_type = CAMERA3_STREAM_OUTPUT;
    streams.yuv.format = HAL_PIXEL_FORMAT_YCbCr_420_888;
    streams.blob = camera3_stream_t{};
    streams.blob.stream_type = CAMERA3_STREAM_OUTPUT;
    streams.blob.format = HAL_PIXEL_FORMAT_BLOB;
    streams.input = camera3_stream_t{};
    streams.input.stream_type = CAMERA3_STREAM_INPUT;
    streams.input.format = HAL_PIXEL_FORMAT_IMPLEMENTATION_DEFINED;
    streams.ptrs[0] = &streams.yuv;
    streams.ptrs[1] = &streams.blob;
    streams.ptrs[2] = &streams.input;
    streams.config = camera3_stream_configuration_t{};
    streams.config.num_streams = with_input ? 3 : 2;
    streams.config.streams = streams.ptrs;
    Check(session.dev->ops->configure_streams(session.dev, &streams.config) == 0,
          "configure_streams succeeds");
}

void TestValidResultsAndFences() {
    Session session;
    InitSession(session);
    CameraForwarder forwarder(session.vendor, session.accounting);
    OpenSession(forwarder, session);
    InitializeSession(session, session.framework.ops);
    StreamFixture streams;
    ConfigureStreams(session, streams, false);
    session.framework.accounting = &session.accounting;

    camera3_stream_buffer_t buffers[2] = {};
    buffers[0].stream = &streams.yuv;
    buffers[0].buffer = reinterpret_cast<buffer_handle_t*>(static_cast<uintptr_t>(0x1));
    buffers[0].status = CAMERA3_BUFFER_STATUS_OK;
    buffers[0].acquire_fence = 123;
    buffers[0].release_fence = 456;
    buffers[1].stream = &streams.blob;
    buffers[1].buffer = reinterpret_cast<buffer_handle_t*>(static_cast<uintptr_t>(0x2));
    buffers[1].status = CAMERA3_BUFFER_STATUS_ERROR;
    buffers[1].acquire_fence = 789;
    buffers[1].release_fence = 890;
    camera3_capture_result_t result{};
    result.frame_number = 1;
    result.result = reinterpret_cast<const camera_metadata_t*>(
        static_cast<uintptr_t>(0x3));
    result.num_output_buffers = 2;
    result.output_buffers = buffers;
    result.partial_result = 1;

    session.fake.callbacks->process_capture_result(session.fake.callbacks, &result);
    Check(session.framework.result_calls.load() == 1 &&
              session.framework.last_result == &result,
          "result pointer is forwarded exactly");
    Check(buffers[0].acquire_fence == 123 && buffers[0].release_fence == 456 &&
              buffers[1].acquire_fence == 789 && buffers[1].release_fence == 890 &&
              buffers[0].buffer == reinterpret_cast<buffer_handle_t*>(static_cast<uintptr_t>(0x1)) &&
              buffers[1].buffer == reinterpret_cast<buffer_handle_t*>(static_cast<uintptr_t>(0x2)),
          "opaque handles and fences are only preserved, never dereferenced");
    Check(session.framework.accounting_result_callbacks_at_downstream == 1 &&
              session.framework.accounting_output_buffers_at_downstream == 2,
          "observation happens before downstream callback");
    OutputSnapshot snapshot = session.accounting.Snapshot();
    Check(snapshot.result_callbacks == 1 &&
              snapshot.metadata_only_callbacks == 0 &&
              snapshot.output_buffers == 2 &&
              snapshot.error_buffers == 1 &&
              snapshot.invalid_results == 0 &&
              snapshot.kinds[static_cast<size_t>(OutputKind::Yuv420)] == 1 &&
              snapshot.kinds[static_cast<size_t>(OutputKind::Blob)] == 1,
          "valid result accounting matches buffers and statuses");

    camera3_capture_result_t metadata_only{};
    metadata_only.frame_number = 2;
    metadata_only.result = reinterpret_cast<const camera_metadata_t*>(
        static_cast<uintptr_t>(0x4));
    metadata_only.partial_result = 1;
    session.fake.callbacks->process_capture_result(session.fake.callbacks,
                                                   &metadata_only);
    snapshot = session.accounting.Snapshot();
    Check(snapshot.result_callbacks == 2 &&
              snapshot.metadata_only_callbacks == 1 &&
              snapshot.output_buffers == 2 &&
              snapshot.invalid_results == 0,
          "metadata-only result is counted");

    camera3_capture_result_t partial{};
    partial.frame_number = 3;
    partial.result = reinterpret_cast<const camera_metadata_t*>(
        static_cast<uintptr_t>(0x5));
    partial.partial_result = 2;
    partial.num_output_buffers = 1;
    partial.output_buffers = &buffers[0];
    session.fake.callbacks->process_capture_result(session.fake.callbacks, &partial);
    camera3_capture_result_t buffers_only{};
    buffers_only.frame_number = 3;
    buffers_only.partial_result = 0;
    buffers_only.num_output_buffers = 1;
    buffers_only.output_buffers = &buffers[1];
    session.fake.callbacks->process_capture_result(session.fake.callbacks,
                                                   &buffers_only);
    snapshot = session.accounting.Snapshot();
    Check(snapshot.result_callbacks == 4 &&
              snapshot.metadata_only_callbacks == 1 &&
              snapshot.output_buffers == 4 &&
              snapshot.error_buffers == 2 &&
              snapshot.invalid_results == 0,
          "partial and buffers-only results are counted");
    session.out->close(session.out);
}

void TestInputAndInvalidResults() {
    Session session;
    InitSession(session);
    CameraForwarder forwarder(session.vendor, session.accounting);
    OpenSession(forwarder, session);
    InitializeSession(session, session.framework.ops);
    StreamFixture streams;
    ConfigureStreams(session, streams, true);
    camera3_stream_buffer_t input{};
    input.stream = &streams.input;
    input.buffer = reinterpret_cast<buffer_handle_t*>(static_cast<uintptr_t>(0x9));
    input.status = CAMERA3_BUFFER_STATUS_OK;
    input.acquire_fence = 11;
    input.release_fence = 12;
    camera3_capture_result_t result{};
    result.frame_number = 10;
    result.result = reinterpret_cast<const camera_metadata_t*>(
        static_cast<uintptr_t>(0xa));
    result.partial_result = 1;
    result.input_buffer = &input;
    session.fake.callbacks->process_capture_result(session.fake.callbacks, &result);
    OutputSnapshot snapshot = session.accounting.Snapshot();
    Check(snapshot.result_callbacks == 1 &&
              snapshot.input_buffers == 1 &&
              snapshot.metadata_only_callbacks == 0 &&
              snapshot.invalid_results == 0,
          "input buffer is accepted with configured input stream");
    session.out->close(session.out);

    Session invalid_session;
    InitSession(invalid_session);
    CameraForwarder invalid_forwarder(invalid_session.vendor,
                                      invalid_session.accounting);
    OpenSession(invalid_forwarder, invalid_session);
    InitializeSession(invalid_session, invalid_session.framework.ops);
    StreamFixture invalid_streams;
    ConfigureStreams(invalid_session, invalid_streams, false);
    camera3_stream_t unknown{};
    unknown.format = HAL_PIXEL_FORMAT_BLOB;
    unknown.stream_type = CAMERA3_STREAM_OUTPUT;
    camera3_stream_buffer_t invalid_output{};
    invalid_output.stream = &unknown;
    invalid_output.status = CAMERA3_BUFFER_STATUS_OK;
    camera3_stream_buffer_t bad_status{};
    bad_status.stream = &invalid_streams.yuv;
    bad_status.status = 99;
    camera3_stream_buffer_t extra_buffers[3] = {};
    for (camera3_stream_buffer_t& buffer : extra_buffers) {
        buffer.stream = &invalid_streams.yuv;
        buffer.status = CAMERA3_BUFFER_STATUS_OK;
    }
    camera3_capture_result_t metadata_no_partial{};
    metadata_no_partial.result = reinterpret_cast<const camera_metadata_t*>(
        static_cast<uintptr_t>(0xb));
    metadata_no_partial.partial_result = 0;
    camera3_capture_result_t empty{};
    camera3_capture_result_t null_outputs{};
    null_outputs.result = reinterpret_cast<const camera_metadata_t*>(
        static_cast<uintptr_t>(0xc));
    null_outputs.partial_result = 1;
    null_outputs.num_output_buffers = 1;
    null_outputs.output_buffers = nullptr;
    camera3_capture_result_t too_many{};
    too_many.result = reinterpret_cast<const camera_metadata_t*>(
        static_cast<uintptr_t>(0xd));
    too_many.partial_result = 1;
    too_many.num_output_buffers = 3;
    too_many.output_buffers = extra_buffers;
    camera3_capture_result_t unknown_stream{};
    unknown_stream.result = reinterpret_cast<const camera_metadata_t*>(
        static_cast<uintptr_t>(0xe));
    unknown_stream.partial_result = 1;
    unknown_stream.num_output_buffers = 1;
    unknown_stream.output_buffers = &invalid_output;
    camera3_capture_result_t bad_status_result{};
    bad_status_result.result = reinterpret_cast<const camera_metadata_t*>(
        static_cast<uintptr_t>(0xf));
    bad_status_result.partial_result = 1;
    bad_status_result.num_output_buffers = 1;
    bad_status_result.output_buffers = &bad_status;
    camera3_capture_result_t unauthorised_input{};
    unauthorised_input.result = reinterpret_cast<const camera_metadata_t*>(
        static_cast<uintptr_t>(0x10));
    unauthorised_input.partial_result = 1;
    unauthorised_input.input_buffer = &input;
    const camera3_capture_result_t* invalid_results[] = {
        nullptr, &metadata_no_partial, &empty, &null_outputs, &too_many,
        &unknown_stream, &bad_status_result, &unauthorised_input,
    };
    for (const camera3_capture_result_t* invalid : invalid_results) {
        invalid_session.fake.callbacks->process_capture_result(
            invalid_session.fake.callbacks, invalid);
    }
    snapshot = invalid_session.accounting.Snapshot();
    Check(snapshot.invalid_results ==
              static_cast<uint32_t>(sizeof(invalid_results) / sizeof(invalid_results[0])),
          "every invalid result case is counted once");
    Check(snapshot.result_callbacks == 0 && snapshot.output_buffers == 0,
          "invalid results do not increment valid result/buffer counters");
    Check(invalid_session.framework.result_calls.load() ==
              static_cast<int>(sizeof(invalid_results) / sizeof(invalid_results[0])),
          "invalid results are still forwarded exactly");
    invalid_session.out->close(invalid_session.out);
}

void TestStreamOverflow() {
    Session session;
    InitSession(session);
    CameraForwarder forwarder(session.vendor, session.accounting);
    OpenSession(forwarder, session);
    InitializeSession(session, session.framework.ops);
    camera3_stream_t streams[kMaxStreams + 1] = {};
    camera3_stream_t* ptrs[kMaxStreams + 1] = {};
    for (size_t i = 0; i <= kMaxStreams; ++i) {
        streams[i].stream_type = CAMERA3_STREAM_OUTPUT;
        streams[i].format = HAL_PIXEL_FORMAT_YCbCr_420_888;
        ptrs[i] = &streams[i];
    }
    camera3_stream_configuration_t config{};
    config.num_streams = static_cast<uint32_t>(kMaxStreams + 1);
    config.streams = ptrs;
    Check(session.dev->ops->configure_streams(session.dev, &config) == 0,
          "overflow stream configuration forwards");
    camera3_stream_buffer_t buffer{};
    buffer.stream = &streams[0];
    buffer.status = CAMERA3_BUFFER_STATUS_OK;
    camera3_capture_result_t result{};
    result.result = reinterpret_cast<const camera_metadata_t*>(
        static_cast<uintptr_t>(0x11));
    result.partial_result = 1;
    result.num_output_buffers = 1;
    result.output_buffers = &buffer;
    session.fake.callbacks->process_capture_result(session.fake.callbacks, &result);
    OutputSnapshot snapshot = session.accounting.Snapshot();
    Check(snapshot.invalid_results == 1 && snapshot.result_callbacks == 0 &&
              snapshot.output_buffers == 0,
          "result with buffers is invalid when stream table overflowed");
    camera3_capture_result_t metadata_only{};
    metadata_only.result = reinterpret_cast<const camera_metadata_t*>(
        static_cast<uintptr_t>(0x12));
    metadata_only.partial_result = 1;
    session.fake.callbacks->process_capture_result(session.fake.callbacks,
                                                   &metadata_only);
    snapshot = session.accounting.Snapshot();
    Check(snapshot.result_callbacks == 1 && snapshot.metadata_only_callbacks == 1 &&
              snapshot.invalid_results == 1,
          "metadata-only result remains valid on overflowed stream table");
    session.out->close(session.out);
}

void TestNotifyAndBufferManagement() {
    Session session;
    InitSession(session);
    CameraForwarder forwarder(session.vendor, session.accounting);
    OpenSession(forwarder, session);
    InitializeSession(session, session.framework.ops);
    camera3_notify_msg_t msg1{};
    msg1.type = CAMERA3_MSG_SHUTTER;
    camera3_notify_msg_t msg2{};
    msg2.type = CAMERA3_MSG_ERROR;
    session.fake.callbacks->notify(session.fake.callbacks, &msg1);
    session.fake.callbacks->notify(session.fake.callbacks, &msg2);
    Check(session.framework.notify_calls.load() == 2 &&
              session.framework.notify_history_count == 2 &&
              session.framework.notify_history[0] == &msg1 &&
              session.framework.notify_history[1] == &msg2,
          "notify preserves exact pointers and ordering");

    camera3_buffer_request_t request{};
    camera3_stream_buffer_ret_t returned{};
    uint32_t returned_count = 0;
    session.framework.request_status = CAMERA3_BUF_REQ_FAILED_PARTIAL;
    camera3_buffer_request_status_t status =
        session.fake.callbacks->request_stream_buffers(
            session.fake.callbacks, 3, &request, &returned_count, &returned);
    Check(status == CAMERA3_BUF_REQ_FAILED_PARTIAL &&
              session.framework.request_calls == 1 &&
              session.framework.last_request_num == 3 &&
              session.framework.last_request_reqs == &request &&
              session.framework.last_request_returned == &returned_count &&
              session.framework.last_request_returned_bufs == &returned &&
              returned_count == 7,
          "request_stream_buffers forwards exact arguments and status");

    camera3_stream_buffer_t buffer{};
    const camera3_stream_buffer_t* buffers[1] = {&buffer};
    session.fake.callbacks->return_stream_buffers(session.fake.callbacks, 1, buffers);
    Check(session.framework.return_calls == 1 &&
              session.framework.last_return_num == 1 &&
              session.framework.last_return_buffers == buffers,
          "return_stream_buffers forwards exact arguments");
    session.out->close(session.out);

    Session no_buffer_session;
    InitSession(no_buffer_session);
    CameraForwarder no_buffer_forwarder(no_buffer_session.vendor,
                                        no_buffer_session.accounting);
    OpenSession(no_buffer_forwarder, no_buffer_session);
    FrameworkRecorder no_buffer_framework;
    no_buffer_framework.Init(false);
    InitializeSession(no_buffer_session, no_buffer_framework.ops);
    Check(no_buffer_session.fake.callbacks->request_stream_buffers == nullptr &&
              no_buffer_session.fake.callbacks->return_stream_buffers == nullptr,
          "absent downstream buffer callbacks stay null");
    no_buffer_session.out->close(no_buffer_session.out);
}

void TestLifecycleAndReentrancy() {
    Session session;
    InitSession(session);
    session.fake.close_rc = -EIO;
    CameraForwarder forwarder(session.vendor, session.accounting);
    OpenSession(forwarder, session);
    InitializeSession(session, session.framework.ops);
    session.framework.accounting = &session.accounting;
    session.framework.close_on_result = true;
    session.framework.reentrant_close_device = session.out;
    camera3_capture_result_t result{};
    result.result = reinterpret_cast<const camera_metadata_t*>(
        static_cast<uintptr_t>(0x20));
    result.partial_result = 1;
    session.fake.callbacks->process_capture_result(session.fake.callbacks, &result);
    Check(session.framework.reentrant_close_rc == -EIO &&
              session.fake.close_calls == 1 &&
              forwarder.live_sessions() == 0,
          "reentrant close inside downstream callback is safe");
    Check(session.framework.result_calls.load() == 1 &&
              session.accounting.Snapshot().result_callbacks == 1,
          "reentrant callback still records bounded observation");

    Session close_session;
    InitSession(close_session);
    CameraForwarder close_forwarder(close_session.vendor,
                                    close_session.accounting);
    OpenSession(close_forwarder, close_session);
    InitializeSession(close_session, close_session.framework.ops);
    close_session.fake.notify_on_close = true;
    close_session.fake.close_notify_msg.type = CAMERA3_MSG_SHUTTER;
    Check(close_session.out->close(close_session.out) == 0 &&
              close_session.framework.notify_calls.load() == 1 &&
              close_session.framework.last_msg == &close_session.fake.close_notify_msg &&
              close_forwarder.live_sessions() == 0,
          "callbacks during vendor close are forwarded before slot teardown");
}

void TestConcurrentSessions() {
    g_recorder = test_hal::Recorder{};
    camera_module_t vendor;
    InitVendorModule(&vendor);
    OutputAccounting accounting;
    CameraForwarder forwarder(vendor, accounting);
    FakeDevice fake0;
    FakeDevice fake1;
    fake0.Init(CAMERA_DEVICE_API_VERSION_3_5, true);
    fake1.Init(CAMERA_DEVICE_API_VERSION_3_5, true);
    hw_device_t* out0 = nullptr;
    hw_device_t* out1 = nullptr;
    g_recorder.next_device = &fake0.device.common;
    Check(forwarder.module().common.methods->open(
              &forwarder.module().common, "0", &out0) == 0,
          "concurrent session zero opens");
    g_recorder.next_device = &fake1.device.common;
    Check(forwarder.module().common.methods->open(
              &forwarder.module().common, "1", &out1) == 0,
          "concurrent session one opens");
    camera3_callback_ops_t callbacks{};
    callbacks.process_capture_result = &ConcurrentResult;
    callbacks.notify = &ConcurrentNotify;
    camera3_device_t* d0 = reinterpret_cast<camera3_device_t*>(out0);
    camera3_device_t* d1 = reinterpret_cast<camera3_device_t*>(out1);
    Check(d0->ops->initialize(d0, &callbacks) == 0 &&
              d1->ops->initialize(d1, &callbacks) == 0,
          "concurrent sessions initialize");
    camera3_stream_t stream0{};
    stream0.stream_type = CAMERA3_STREAM_OUTPUT;
    stream0.format = HAL_PIXEL_FORMAT_YCbCr_420_888;
    camera3_stream_t stream1{};
    stream1.stream_type = CAMERA3_STREAM_OUTPUT;
    stream1.format = HAL_PIXEL_FORMAT_BLOB;
    camera3_stream_t* list0[1] = {&stream0};
    camera3_stream_t* list1[1] = {&stream1};
    camera3_stream_configuration_t config0{1, list0, 0, nullptr};
    camera3_stream_configuration_t config1{1, list1, 0, nullptr};
    Check(d0->ops->configure_streams(d0, &config0) == 0 &&
              d1->ops->configure_streams(d1, &config1) == 0,
          "concurrent sessions configure distinct stream tables");
    camera3_stream_buffer_t buffer0{};
    buffer0.stream = &stream0;
    buffer0.status = CAMERA3_BUFFER_STATUS_OK;
    camera3_stream_buffer_t buffer1{};
    buffer1.stream = &stream1;
    buffer1.status = CAMERA3_BUFFER_STATUS_OK;
    camera3_capture_result_t result0{};
    result0.result = reinterpret_cast<const camera_metadata_t*>(
        static_cast<uintptr_t>(0x30));
    result0.partial_result = 1;
    result0.num_output_buffers = 1;
    result0.output_buffers = &buffer0;
    camera3_capture_result_t result1{};
    result1.result = reinterpret_cast<const camera_metadata_t*>(
        static_cast<uintptr_t>(0x31));
    result1.partial_result = 1;
    result1.num_output_buffers = 1;
    result1.output_buffers = &buffer1;
    constexpr int kIterations = 5000;
    std::thread t0([&]() {
        for (int i = 0; i < kIterations; ++i) {
            fake0.callbacks->process_capture_result(fake0.callbacks, &result0);
        }
    });
    std::thread t1([&]() {
        for (int i = 0; i < kIterations; ++i) {
            fake1.callbacks->process_capture_result(fake1.callbacks, &result1);
        }
    });
    t0.join();
    t1.join();
    OutputSnapshot snapshot = accounting.Snapshot();
    Check(g_concurrent_result_calls.load() == 2 * kIterations &&
              snapshot.result_callbacks == static_cast<uint32_t>(2 * kIterations) &&
              snapshot.output_buffers == static_cast<uint32_t>(2 * kIterations) &&
              snapshot.kinds[static_cast<size_t>(OutputKind::Yuv420)] == kIterations &&
              snapshot.kinds[static_cast<size_t>(OutputKind::Blob)] == kIterations &&
              snapshot.invalid_results == 0,
          "concurrent sessions keep independent stream tables and exact totals");
    out0->close(out0);
    out1->close(out1);
}

}  // namespace

int main() {
    TestValidResultsAndFences();
    TestInputAndInvalidResults();
    TestStreamOverflow();
    TestNotifyAndBufferManagement();
    TestLifecycleAndReentrancy();
    TestConcurrentSessions();
    if (g_failures != 0) {
        std::printf("%d failed\n", g_failures);
        return 1;
    }
    std::printf("ALL PASS\n");
    return 0;
}
