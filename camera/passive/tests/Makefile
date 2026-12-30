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
CXXFLAGS ?= -std=c++17 -Wall -Wextra -Werror -pthread -I../include
ROM_INCLUDES := -I$(TOP)/system/core/libsystem/include
SAN_FLAGS := -fsanitize=address,undefined -fno-omit-frame-pointer -g
TSAN_FLAGS := -fsanitize=thread -fno-omit-frame-pointer -g

.PHONY: all test test-asan-ubsan test-tsan run clean clean-unlocked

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

run: clean-unlocked
	mkdir -p "$(TEST_OUT)"
	timeout "$(COMPILE_TIMEOUT_SECONDS)" $(CXX) $(CXXFLAGS) $(ROM_INCLUDES) \
	    -o "$(TEST_OUT)/output_accounting_test" \
	    ../output_accounting.cpp output_accounting_test.cpp
	timeout "$(RUN_TIMEOUT_SECONDS)" "$(TEST_OUT)/output_accounting_test"

run-asan-ubsan: clean-unlocked
	mkdir -p "$(TEST_OUT)"
	timeout "$(COMPILE_TIMEOUT_SECONDS)" $(CXX) $(CXXFLAGS) $(ROM_INCLUDES) $(SAN_FLAGS) \
	    -o "$(TEST_OUT)/output_accounting_test_asan" \
	    ../output_accounting.cpp output_accounting_test.cpp
	timeout "$(RUN_TIMEOUT_SECONDS)" "$(TEST_OUT)/output_accounting_test_asan"

run-tsan: clean-unlocked
	mkdir -p "$(TEST_OUT)"
	timeout "$(COMPILE_TIMEOUT_SECONDS)" $(CXX) $(CXXFLAGS) $(ROM_INCLUDES) $(TSAN_FLAGS) \
	    -o "$(TEST_OUT)/output_accounting_test_tsan" \
	    ../output_accounting.cpp output_accounting_test.cpp
	timeout "$(RUN_TIMEOUT_SECONDS)" "$(TEST_OUT)/output_accounting_test_tsan"

clean:
	mkdir -p "$(HOME)/.tmp"
	flock -w "$(LOCK_TIMEOUT_SECONDS)" "$(TEST_LOCK)" \
	    $(MAKE) --no-print-directory clean-unlocked

clean-unlocked:
	rm -rf -- "$(TEST_OUT)"
