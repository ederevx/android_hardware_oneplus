# SPDX-FileCopyrightText: 2026 Edrick Sinsuan
# SPDX-License-Identifier: Apache-2.0

override TEST_OUT := $(HOME)/.tmp/opcamera-loader-test
TEST_LOCK := $(HOME)/.tmp/opcamera-loader-test.harness.lock
CXX ?= g++
CXXFLAGS ?= -std=c++17 -Wall -Wextra -Werror -D_GNU_SOURCE -I../jni
COMPILE_TIMEOUT_SECONDS ?= 120
RUN_TIMEOUT_SECONDS ?= 120
LOCK_TIMEOUT_SECONDS ?= $(COMPILE_TIMEOUT_SECONDS)

.PHONY: all test run clean clean-unlocked

all: test

test:
	mkdir -p "$(HOME)/.tmp"
	flock -w "$(LOCK_TIMEOUT_SECONDS)" "$(TEST_LOCK)" \
	    $(MAKE) --no-print-directory run

run: clean-unlocked
	mkdir -p "$(TEST_OUT)"
	timeout "$(COMPILE_TIMEOUT_SECONDS)" $(CXX) $(CXXFLAGS) \
	    -o "$(TEST_OUT)/opcamera_loader_test" \
	    opcamera_loader_test.cpp ../jni/opcamera_loader.cpp
	timeout "$(COMPILE_TIMEOUT_SECONDS)" $(CXX) $(CXXFLAGS) \
	    -o "$(TEST_OUT)/superphoto_fixture_test" \
	    superphoto/superphoto_fixture_test.cpp \
	    superphoto/superphoto_fixture.cpp
	timeout "$(COMPILE_TIMEOUT_SECONDS)" $(CXX) $(CXXFLAGS) \
	    -I../jni/include \
	    -o "$(TEST_OUT)/hdr_fixture_test" \
	    hdr/hdr_fixture_test.cpp \
	    hdr/hdr_fixture.cpp \
	    hdr/hdr_vendor.cpp \
	    -ldl
	timeout "$(COMPILE_TIMEOUT_SECONDS)" $(CXX) $(CXXFLAGS) \
	    -I../jni \
	    -o "$(TEST_OUT)/hdr_engine_test" \
	    engine/hdr_engine_test.cpp ../jni/opcamera_hdr_engine.cpp -ldl
	timeout "$(RUN_TIMEOUT_SECONDS)" \
	    "$(TEST_OUT)/opcamera_loader_test"
	timeout "$(RUN_TIMEOUT_SECONDS)" \
	    "$(TEST_OUT)/superphoto_fixture_test"
	timeout "$(RUN_TIMEOUT_SECONDS)" \
	    "$(TEST_OUT)/hdr_engine_test"
	timeout "$(RUN_TIMEOUT_SECONDS)" \
	    "$(TEST_OUT)/hdr_fixture_test"

clean:
	mkdir -p "$(HOME)/.tmp"
	flock -w "$(LOCK_TIMEOUT_SECONDS)" "$(TEST_LOCK)" \
	    $(MAKE) --no-print-directory clean-unlocked

clean-unlocked:
	rm -rf -- "$(TEST_OUT)"
