# Copyright (C) 2026 The LineageOS Project
# SPDX-FileCopyrightText: 2026 Edrick Sinsuan
# SPDX-License-Identifier: Apache-2.0

TOP := $(abspath ../../../../../..)
override TEST_OUT := $(HOME)/.tmp/opcamera-session-test
TEST_LOCK := $(HOME)/.tmp/opcamera-session-test.harness.lock
COMPILE_TIMEOUT_SECONDS ?= 120
RUN_TIMEOUT_SECONDS ?= 120
LOCK_TIMEOUT_SECONDS ?= $(COMPILE_TIMEOUT_SECONDS)
JAVA_HOME := $(TOP)/prebuilts/jdk/jdk21/linux-x86
KOTLINC := $(TOP)/external/kotlinc/bin/kotlinc
PROCESSING_SRCS := $(shell find ../../../processing/src -type f -name '*.kt' | sort)
PROCESSOR_SRCS := \
	../../src/org/lineageos/opcamera/processor/FrameProcessorProvider.kt \
	../../src/org/lineageos/opcamera/processor/RequestFrameProcessorProvider.kt \
	../../src/org/lineageos/opcamera/processor/HdrJobMetadata.kt \
	../../src/org/lineageos/opcamera/processor/HdrFrameBridge.kt \
	../../src/org/lineageos/opcamera/processor/HdrFrameCodec.kt \
	../../src/org/lineageos/opcamera/processor/HdrJobGate.kt \
	../../src/org/lineageos/opcamera/processor/HdrCapabilityProvider.kt \
	../../src/org/lineageos/opcamera/processor/HdrFrameProcessor.kt \
	../../src/org/lineageos/opcamera/processor/HdrBackendFactory.kt \
	../../src/org/lineageos/opcamera/processor/ProcessingSessionRegistry.kt \
	../../src/org/lineageos/opcamera/processor/ProcessingSession.kt \
	../../src/org/lineageos/opcamera/processor/ProcessingSessionBinder.kt \
	../../src/org/lineageos/opcamera/processor/ProcessingSessionFactoryBinder.kt \
	../../src/org/lineageos/opcamera/processor/OpCameraProcessingService.kt \
	../../src/org/lineageos/opcamera/processor/ProxyCallerPolicy.kt \
	../../src/org/lineageos/opcamera/processor/ProxyCallerAuthorizer.kt
LOCAL_STUBS := $(shell find stubs -type f -name '*.kt' | sort)
SHARED_STUBS := \
	../../../processing/tests/stubs/android/os/Parcel.kt \
	../../../processing/tests/stubs/android/os/Parcelable.kt \
	../authorization/stubs/android/content/Context.kt \
	../authorization/stubs/android/content/SharedPreferences.kt \
	../authorization/stubs/android/content/pm/ApplicationInfo.kt \
	../authorization/stubs/android/content/pm/PackageManager.kt \
	../authorization/stubs/android/os/Binder.kt
TEST_SRCS := \
	ProcessingSessionTest.kt \
	SyntheticFrameProcessor.kt

export JAVA_HOME

.PHONY: all test run clean clean-unlocked

all: test

test:
	mkdir -p "$(HOME)/.tmp"
	flock -w "$(LOCK_TIMEOUT_SECONDS)" "$(TEST_LOCK)" $(MAKE) --no-print-directory run

run: clean-unlocked
	mkdir -p "$(TEST_OUT)"
	timeout "$(COMPILE_TIMEOUT_SECONDS)" "$(KOTLINC)" $(PROCESSING_SRCS) $(PROCESSOR_SRCS) $(SHARED_STUBS) $(LOCAL_STUBS) $(TEST_SRCS) -include-runtime -d "$(TEST_OUT)/session-test.jar"
	timeout "$(RUN_TIMEOUT_SECONDS)" "$(JAVA_HOME)/bin/java" -jar "$(TEST_OUT)/session-test.jar"
	timeout "$(COMPILE_TIMEOUT_SECONDS)" "$(KOTLINC)" $(PROCESSING_SRCS) $(PROCESSOR_SRCS) $(SHARED_STUBS) $(LOCAL_STUBS) HdrFrameProcessorTest.kt -include-runtime -d "$(TEST_OUT)/hdr-frame-processor-test.jar"
	timeout "$(RUN_TIMEOUT_SECONDS)" "$(JAVA_HOME)/bin/java" -Xmx1g -jar "$(TEST_OUT)/hdr-frame-processor-test.jar"

clean:
	mkdir -p "$(HOME)/.tmp"
	flock -w "$(LOCK_TIMEOUT_SECONDS)" "$(TEST_LOCK)" $(MAKE) --no-print-directory clean-unlocked

clean-unlocked:
	rm -rf -- "$(TEST_OUT)"
