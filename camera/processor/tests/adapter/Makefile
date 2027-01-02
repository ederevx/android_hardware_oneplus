# Copyright (C) 2026 The LineageOS Project
# SPDX-FileCopyrightText: 2026 Edrick Sinsuan
# SPDX-License-Identifier: Apache-2.0

TOP := $(abspath ../../../../../..)
override TEST_OUT := $(HOME)/.tmp/opcamera-adapter-test
TEST_LOCK := $(HOME)/.tmp/opcamera-adapter-test.harness.lock
COMPILE_TIMEOUT_SECONDS ?= 120
RUN_TIMEOUT_SECONDS ?= 120
LOCK_TIMEOUT_SECONDS ?= $(COMPILE_TIMEOUT_SECONDS)
JAVA_HOME := $(TOP)/prebuilts/jdk/jdk21/linux-x86
KOTLINC := $(TOP)/external/kotlinc/bin/kotlinc
JNI_INCLUDE := $(TOP)/libnativehelper/include_jni
CXX ?= g++
CXXFLAGS ?= -std=c++17 -Wall -Wextra -Werror -I../../jni
PROCESSING_SRCS := $(shell find ../../../processing/src -type f -name '*.kt' | sort)
ADAPTER_SRCS := \
	../../src/org/lineageos/opcamera/processor/NativeFrameBridge.kt \
	../../src/org/lineageos/opcamera/processor/JniFrameBridge.kt \
	../../src/org/lineageos/opcamera/processor/NativeFrameProcessor.kt
STUBS := $(shell find ../../../processing/tests/stubs -type f -name '*.kt' | sort)

export JAVA_HOME

.PHONY: all test run clean clean-unlocked

all: test

test:
	mkdir -p "$(HOME)/.tmp"
	flock -w "$(LOCK_TIMEOUT_SECONDS)" "$(TEST_LOCK)" \
	    $(MAKE) --no-print-directory run

run: clean-unlocked
	mkdir -p "$(TEST_OUT)"
	timeout "$(COMPILE_TIMEOUT_SECONDS)" $(CXX) $(CXXFLAGS) \
	    -o "$(TEST_OUT)/frame_adapter_test" \
	    ../../jni/opcamera_frame_adapter.cpp \
	    ../../jni/opcamera_frame_engine.cpp \
	    frame_adapter_test.cpp
	timeout "$(RUN_TIMEOUT_SECONDS)" "$(TEST_OUT)/frame_adapter_test"
	timeout "$(COMPILE_TIMEOUT_SECONDS)" $(CXX) $(CXXFLAGS) -fPIC -shared \
	    -I$(JNI_INCLUDE) \
	    -o "$(TEST_OUT)/libopcamera_adapter_test.so" \
	    ../../jni/opcamera_frame_adapter.cpp \
	    ../../jni/opcamera_frame_jni.cpp \
	    copy_engine.cpp
	! nm -u "$(TEST_OUT)/libopcamera_adapter_test.so" | grep -E '_Zn[wa]|_Zd[la]'
	timeout "$(COMPILE_TIMEOUT_SECONDS)" "$(KOTLINC)" \
	    $(PROCESSING_SRCS) $(ADAPTER_SRCS) $(STUBS) \
	    RecordingFrameBridge.kt NativeFrameProcessorTest.kt \
	    -include-runtime -d "$(TEST_OUT)/native-frame-processor-test.jar"
	timeout "$(RUN_TIMEOUT_SECONDS)" "$(JAVA_HOME)/bin/java" \
	    -jar "$(TEST_OUT)/native-frame-processor-test.jar"
	timeout "$(COMPILE_TIMEOUT_SECONDS)" "$(KOTLINC)" \
	    $(PROCESSING_SRCS) $(ADAPTER_SRCS) $(STUBS) \
	    JniFrameBridgeTest.kt \
	    -include-runtime -d "$(TEST_OUT)/jni-frame-bridge-test.jar"
	timeout "$(RUN_TIMEOUT_SECONDS)" "$(JAVA_HOME)/bin/java" \
	    -Dopcamera.adapter.lib="$(abspath $(TEST_OUT)/libopcamera_adapter_test.so)" \
	    -jar "$(TEST_OUT)/jni-frame-bridge-test.jar"

clean:
	mkdir -p "$(HOME)/.tmp"
	flock -w "$(LOCK_TIMEOUT_SECONDS)" "$(TEST_LOCK)" \
	    $(MAKE) --no-print-directory clean-unlocked

clean-unlocked:
	rm -rf -- "$(TEST_OUT)"
