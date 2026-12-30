# Copyright (C) 2026 The LineageOS Project
# SPDX-FileCopyrightText: 2026 Edrick Sinsuan
# SPDX-License-Identifier: Apache-2.0

TOP := $(abspath ../../../../..)
override TEST_OUT := $(HOME)/.tmp/opcamera-wrapper-test
TEST_LOCK := $(HOME)/.tmp/opcamera-wrapper-test.harness.lock
COMPILE_TIMEOUT_SECONDS ?= 120
RUN_TIMEOUT_SECONDS ?= 120
LOCK_TIMEOUT_SECONDS ?= $(COMPILE_TIMEOUT_SECONDS)
CXX ?= g++
CXXFLAGS ?= -std=c++17 -Wall -Wextra -Werror -pthread
ROM_INCLUDES := \
	-I$(TOP)/hardware/libhardware/include \
	-I$(TOP)/hardware/libhardware/include/hardware \
	-I$(TOP)/system/core/libsystem/include \
	-I$(TOP)/system/core/libcutils/include \
	-I$(TOP)/system/media/camera/include
WRAPPER_INCLUDES := -I.. -I../../passive/include -I../../passive/tests
FIXTURES := valid24 valid25_b missing_hmi bad_tag null_id other_id bad_api \
	missing_methods missing_open missing_enum missing_info missing_callbacks \
	no_legacy valid_anchor
SAN_FLAGS := -fsanitize=address,undefined -fno-omit-frame-pointer -g
TSAN_FLAGS := -fsanitize=thread -fno-omit-frame-pointer -g

.PHONY: all test test-asan-ubsan test-tsan run run-asan-ubsan run-tsan clean clean-unlocked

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

define BUILD_FIXTURE
	timeout "$(COMPILE_TIMEOUT_SECONDS)" $(CXX) $(CXXFLAGS) $(ROM_INCLUDES) \
	    -fPIC -shared -fvisibility=hidden -fno-gnu-unique \
	    -Wl,-soname,$(1).so $(2) vendor_module_fixture.cpp \
	    -o "$(TEST_OUT)/fixtures/$(1).so"
endef

build-fixtures:
	mkdir -p "$(TEST_OUT)/fixtures"
	$(call BUILD_FIXTURE,valid24,)
	$(call BUILD_FIXTURE,valid25_b,-DFIXTURE_API_25 -DFIXTURE_VARIANT_B)
	$(call BUILD_FIXTURE,missing_hmi,-DFIXTURE_MISSING_HMI)
	$(call BUILD_FIXTURE,bad_tag,-DFIXTURE_BAD_TAG)
	$(call BUILD_FIXTURE,null_id,-DFIXTURE_NULL_ID)
	$(call BUILD_FIXTURE,other_id,-DFIXTURE_OTHER_ID)
	$(call BUILD_FIXTURE,bad_api,-DFIXTURE_BAD_API)
	$(call BUILD_FIXTURE,missing_methods,-DFIXTURE_MISSING_METHODS)
	$(call BUILD_FIXTURE,missing_open,-DFIXTURE_MISSING_OPEN)
	$(call BUILD_FIXTURE,missing_enum,-DFIXTURE_MISSING_ENUM)
	$(call BUILD_FIXTURE,missing_info,-DFIXTURE_MISSING_INFO)
	$(call BUILD_FIXTURE,missing_callbacks,-DFIXTURE_MISSING_CALLBACKS)
	$(call BUILD_FIXTURE,no_legacy,-DFIXTURE_NO_LEGACY)
	$(call BUILD_FIXTURE,valid_anchor,-DFIXTURE_EXPORT_ANCHOR)
	timeout "$(COMPILE_TIMEOUT_SECONDS)" $(CXX) $(CXXFLAGS) $(ROM_INCLUDES) \
	    -fPIC -shared -fvisibility=hidden -fno-gnu-unique \
	    -Wl,-soname,dependency_only.so \
	    -L"$(TEST_OUT)/fixtures" -Wl,--no-as-needed -l:valid_anchor.so \
	    -Wl,-rpath,'$$ORIGIN' \
	    vendor_module_dependency_only.cpp \
	    -o "$(TEST_OUT)/fixtures/dependency_only.so"

define RUN_LOADER_TEST
	mkdir -p "$(TEST_OUT)"
	timeout "$(COMPILE_TIMEOUT_SECONDS)" $(CXX) $(CXXFLAGS) $(ROM_INCLUDES) \
	    $(WRAPPER_INCLUDES) $(1) \
	    -Wl,--export-dynamic -rdynamic -ldl \
	    ../vendor_module_loader.cpp vendor_module_loader_test.cpp \
	    -o "$(TEST_OUT)/vendor_module_loader_test$(2)"
	timeout "$(RUN_TIMEOUT_SECONDS)" "$(TEST_OUT)/vendor_module_loader_test$(2)" \
	    "$(TEST_OUT)/fixtures"
endef

run: clean-unlocked build-fixtures
	$(call RUN_LOADER_TEST,,)

run-asan-ubsan: clean-unlocked build-fixtures
	$(call RUN_LOADER_TEST,$(SAN_FLAGS),_asan)

run-tsan: clean-unlocked build-fixtures
	$(call RUN_LOADER_TEST,$(TSAN_FLAGS),_tsan)

clean:
	mkdir -p "$(HOME)/.tmp"
	flock -w "$(LOCK_TIMEOUT_SECONDS)" "$(TEST_LOCK)" \
	    $(MAKE) --no-print-directory clean-unlocked

clean-unlocked:
	rm -rf -- "$(TEST_OUT)"
