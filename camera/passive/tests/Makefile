# Copyright (C) 2026 The LineageOS Project
# SPDX-FileCopyrightText: 2026 Edrick Sinsuan
# SPDX-License-Identifier: Apache-2.0

TOP := $(abspath ../../../../..)
override TEST_OUT := $(HOME)/.tmp/opcamera-passive-test
TEST_LOCK := $(HOME)/.tmp/opcamera-passive-test.harness.lock
COMPILE_TIMEOUT_SECONDS ?= 120
RUN_TIMEOUT_SECONDS ?= 120
LOCK_TIMEOUT_SECONDS ?= $(COMPILE_TIMEOUT_SECONDS)
CXX ?= g++
CXXFLAGS ?= -std=c++17 -Wall -Wextra -Werror -pthread -I../include -DOPCAMERA_HOST_TEST
ROM_INCLUDES := \
	-I$(TOP)/hardware/libhardware/include \
	-I$(TOP)/hardware/libhardware/include/hardware \
	-I$(TOP)/system/core/libsystem/include \
	-I$(TOP)/system/core/libcutils/include \
	-I$(TOP)/system/media/camera/include
FORWARDER_SRCS := \
	../camera_module.cpp \
	../camera_device.cpp \
	../camera_callbacks.cpp \
	../output_accounting.cpp
SAN_FLAGS := -fsanitize=address,undefined -fno-omit-frame-pointer -g
TSAN_FLAGS := -fsanitize=thread -fno-omit-frame-pointer -g
HEAP_BANNED := _Zn[wa]|_Zd[la]|malloc|calloc|realloc

.PHONY: all test test-asan-ubsan test-tsan run run-asan-ubsan run-tsan \
	check-forwarder-objects clean clean-unlocked

all: test

test:
	mkdir -p "$(HOME)/.tmp"
	flock -w "$(LOCK_TIMEOUT_SECONDS)" "$(TEST_LOCK)" \
	    $(MAKE) --no-print-directory run

test-asan-ubsan:
	mkdir -p "$(HOME)/.tmp"
	flock -w "$(LOCK_TIMEOUT_SECONDS)" "$(TEST_LOCK)" \
	    $(MAKE) --no-print-directory run-asan-ubsan

test-tsan:
	mkdir -p "$(HOME)/.tmp"
	flock -w "$(LOCK_TIMEOUT_SECONDS)" "$(TEST_LOCK)" \
	    $(MAKE) --no-print-directory run-tsan

check-forwarder-objects:
	mkdir -p "$(TEST_OUT)/objects"
	for src in $(FORWARDER_SRCS); do \
	    base=$$(basename "$$src" .cpp); \
	    timeout "$(COMPILE_TIMEOUT_SECONDS)" $(CXX) $(CXXFLAGS) $(ROM_INCLUDES) \
	        -c "$$src" -o "$(TEST_OUT)/objects/$$base.o" || exit 1; \
	done
	! nm -u "$(TEST_OUT)/objects/"*.o | grep -E '$(HEAP_BANNED)'

run: clean-unlocked check-forwarder-objects
	mkdir -p "$(TEST_OUT)"
	timeout "$(COMPILE_TIMEOUT_SECONDS)" $(CXX) $(CXXFLAGS) $(ROM_INCLUDES) \
	    -o "$(TEST_OUT)/output_accounting_test" \
	    ../output_accounting.cpp output_accounting_test.cpp
	timeout "$(RUN_TIMEOUT_SECONDS)" "$(TEST_OUT)/output_accounting_test"
	timeout "$(COMPILE_TIMEOUT_SECONDS)" $(CXX) $(CXXFLAGS) $(ROM_INCLUDES) \
	    -o "$(TEST_OUT)/camera_module_test" $(FORWARDER_SRCS) camera_module_test.cpp
	timeout "$(RUN_TIMEOUT_SECONDS)" "$(TEST_OUT)/camera_module_test"
	timeout "$(COMPILE_TIMEOUT_SECONDS)" $(CXX) $(CXXFLAGS) $(ROM_INCLUDES) \
	    -o "$(TEST_OUT)/camera_device_test" $(FORWARDER_SRCS) camera_device_test.cpp
	timeout "$(RUN_TIMEOUT_SECONDS)" "$(TEST_OUT)/camera_device_test"
	timeout "$(COMPILE_TIMEOUT_SECONDS)" $(CXX) $(CXXFLAGS) $(ROM_INCLUDES) \
	    -o "$(TEST_OUT)/camera_callbacks_test" $(FORWARDER_SRCS) camera_callbacks_test.cpp
	timeout "$(RUN_TIMEOUT_SECONDS)" "$(TEST_OUT)/camera_callbacks_test"

run-asan-ubsan: clean-unlocked
	mkdir -p "$(TEST_OUT)"
	timeout "$(COMPILE_TIMEOUT_SECONDS)" $(CXX) $(CXXFLAGS) $(ROM_INCLUDES) $(SAN_FLAGS) \
	    -o "$(TEST_OUT)/output_accounting_test_asan" \
	    ../output_accounting.cpp output_accounting_test.cpp
	timeout "$(RUN_TIMEOUT_SECONDS)" "$(TEST_OUT)/output_accounting_test_asan"
	timeout "$(COMPILE_TIMEOUT_SECONDS)" $(CXX) $(CXXFLAGS) $(ROM_INCLUDES) $(SAN_FLAGS) \
	    -o "$(TEST_OUT)/camera_module_test_asan" $(FORWARDER_SRCS) camera_module_test.cpp
	timeout "$(RUN_TIMEOUT_SECONDS)" "$(TEST_OUT)/camera_module_test_asan"
	timeout "$(COMPILE_TIMEOUT_SECONDS)" $(CXX) $(CXXFLAGS) $(ROM_INCLUDES) $(SAN_FLAGS) \
	    -o "$(TEST_OUT)/camera_device_test_asan" $(FORWARDER_SRCS) camera_device_test.cpp
	timeout "$(RUN_TIMEOUT_SECONDS)" "$(TEST_OUT)/camera_device_test_asan"
	timeout "$(COMPILE_TIMEOUT_SECONDS)" $(CXX) $(CXXFLAGS) $(ROM_INCLUDES) $(SAN_FLAGS) \
	    -o "$(TEST_OUT)/camera_callbacks_test_asan" $(FORWARDER_SRCS) camera_callbacks_test.cpp
	timeout "$(RUN_TIMEOUT_SECONDS)" "$(TEST_OUT)/camera_callbacks_test_asan"

run-tsan: clean-unlocked
	mkdir -p "$(TEST_OUT)"
	timeout "$(COMPILE_TIMEOUT_SECONDS)" $(CXX) $(CXXFLAGS) $(ROM_INCLUDES) $(TSAN_FLAGS) \
	    -o "$(TEST_OUT)/output_accounting_test_tsan" \
	    ../output_accounting.cpp output_accounting_test.cpp
	timeout "$(RUN_TIMEOUT_SECONDS)" "$(TEST_OUT)/output_accounting_test_tsan"
	timeout "$(COMPILE_TIMEOUT_SECONDS)" $(CXX) $(CXXFLAGS) $(ROM_INCLUDES) $(TSAN_FLAGS) \
	    -o "$(TEST_OUT)/camera_module_test_tsan" $(FORWARDER_SRCS) camera_module_test.cpp
	timeout "$(RUN_TIMEOUT_SECONDS)" "$(TEST_OUT)/camera_module_test_tsan"
	timeout "$(COMPILE_TIMEOUT_SECONDS)" $(CXX) $(CXXFLAGS) $(ROM_INCLUDES) $(TSAN_FLAGS) \
	    -o "$(TEST_OUT)/camera_device_test_tsan" $(FORWARDER_SRCS) camera_device_test.cpp
	timeout "$(RUN_TIMEOUT_SECONDS)" "$(TEST_OUT)/camera_device_test_tsan"
	timeout "$(COMPILE_TIMEOUT_SECONDS)" $(CXX) $(CXXFLAGS) $(ROM_INCLUDES) $(TSAN_FLAGS) \
	    -o "$(TEST_OUT)/camera_callbacks_test_tsan" $(FORWARDER_SRCS) camera_callbacks_test.cpp
	timeout "$(RUN_TIMEOUT_SECONDS)" "$(TEST_OUT)/camera_callbacks_test_tsan"

clean:
	mkdir -p "$(HOME)/.tmp"
	flock -w "$(LOCK_TIMEOUT_SECONDS)" "$(TEST_LOCK)" \
	    $(MAKE) --no-print-directory clean-unlocked

clean-unlocked:
	rm -rf -- "$(TEST_OUT)"
