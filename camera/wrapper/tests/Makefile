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
CXXFLAGS ?= -std=c++17 -Wall -Wextra -Werror -pthread -DOPCAMERA_HOST_TEST
ROM_INCLUDES := \
	-I$(TOP)/hardware/libhardware/include \
	-I$(TOP)/hardware/libhardware/include/hardware \
	-I$(TOP)/system/core/libsystem/include \
	-I$(TOP)/system/core/libcutils/include \
	-I$(TOP)/system/media/camera/include
WRAPPER_INCLUDES := -I.. -I../../passive/include -I../../passive/tests
WRAPPER_SRCS := \
	../camera_wrapper.cpp \
	../vendor_module_loader.cpp \
	../../passive/camera_module.cpp \
	../../passive/camera_device.cpp \
	../../passive/camera_callbacks.cpp \
	../../passive/output_accounting.cpp
SAN_FLAGS := -fsanitize=address,undefined -fno-omit-frame-pointer -g
TSAN_FLAGS := -fsanitize=thread -fno-omit-frame-pointer -g
FIXTURE_FLAGS ?=

.PHONY: all test test-asan-ubsan test-tsan run run-asan-ubsan run-tsan \
	build-fixtures clean clean-unlocked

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
	timeout "$(COMPILE_TIMEOUT_SECONDS)" $(CXX) $(CXXFLAGS) $(FIXTURE_FLAGS) $(ROM_INCLUDES) \
	    -fPIC -shared -fvisibility=hidden -fno-gnu-unique \
	    -Wl,-soname,$(1).so $(2) vendor_module_fixture.cpp \
	    -o "$(TEST_OUT)/fixtures/$(1).so"
endef

build-fixtures: clean-unlocked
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
	timeout "$(COMPILE_TIMEOUT_SECONDS)" $(CXX) $(CXXFLAGS) $(FIXTURE_FLAGS) $(ROM_INCLUDES) \
	    -fPIC -shared -fvisibility=hidden -fno-gnu-unique \
	    -Wl,-soname,dependency_only.so \
	    -L"$(TEST_OUT)/fixtures" -Wl,--no-as-needed -l:valid_anchor.so \
	    -Wl,-rpath,'$$ORIGIN' \
	    vendor_module_dependency_only.cpp \
	    -o "$(TEST_OUT)/fixtures/dependency_only.so"
	timeout "$(COMPILE_TIMEOUT_SECONDS)" $(CXX) $(CXXFLAGS) $(FIXTURE_FLAGS) $(ROM_INCLUDES) \
	    -fPIC -shared -fvisibility=hidden -fno-gnu-unique \
	    -Wl,-soname,wrapper_vendor_a.so \
	    wrapper_vendor_fixture.cpp \
	    -o "$(TEST_OUT)/fixtures/wrapper_vendor_a.so"
	timeout "$(COMPILE_TIMEOUT_SECONDS)" $(CXX) $(CXXFLAGS) $(FIXTURE_FLAGS) $(ROM_INCLUDES) \
	    -fPIC -shared -fvisibility=hidden -fno-gnu-unique \
	    -Wl,-soname,wrapper_vendor_b.so \
	    -DWRAPPER_FIXTURE_B -DWRAPPER_FIXTURE_API_25 \
	    wrapper_vendor_fixture.cpp \
	    -o "$(TEST_OUT)/fixtures/wrapper_vendor_b.so"

define BUILD_WRAPPER_DSO
	timeout "$(COMPILE_TIMEOUT_SECONDS)" $(CXX) $(CXXFLAGS) $(ROM_INCLUDES) \
	    $(WRAPPER_INCLUDES) $(1) \
	    -fPIC -shared -fvisibility=hidden \
	    -Wl,--version-script=../camera_wrapper.map.txt \
	    -Wl,-soname,$(2).so -ldl \
	    -D$(3) \
	    -DOPCAMERA_WRAPPER_TEST_VENDOR_PATH='"$(4)"' \
	    $(WRAPPER_SRCS) \
	    -o "$(TEST_OUT)/fixtures/$(2).so"
endef

define RUN_ALL_TESTS
	mkdir -p "$(TEST_OUT)"
	timeout "$(COMPILE_TIMEOUT_SECONDS)" $(CXX) $(CXXFLAGS) $(ROM_INCLUDES) \
	    $(WRAPPER_INCLUDES) $(1) \
	    -Wl,--export-dynamic -rdynamic -ldl \
	    ../vendor_module_loader.cpp vendor_module_loader_test.cpp \
	    -o "$(TEST_OUT)/vendor_module_loader_test$(2)"
	timeout "$(RUN_TIMEOUT_SECONDS)" "$(TEST_OUT)/vendor_module_loader_test$(2)" \
	    "$(TEST_OUT)/fixtures"
	$(call BUILD_WRAPPER_DSO,$(1),libopcamera_hal_dumpling,OPCAMERA_VARIANT_DUMPLING,$(TEST_OUT)/fixtures/wrapper_vendor_a.so)
	$(call BUILD_WRAPPER_DSO,$(1),libopcamera_hal_cheeseburger,OPCAMERA_VARIANT_CHEESEBURGER,$(TEST_OUT)/fixtures/wrapper_vendor_b.so)
	$(call BUILD_WRAPPER_DSO,$(1),libopcamera_hal_invalid,OPCAMERA_VARIANT_DUMPLING,/nonexistent/opcamera-missing.so)
	timeout "$(COMPILE_TIMEOUT_SECONDS)" $(CXX) $(CXXFLAGS) $(ROM_INCLUDES) \
	    $(WRAPPER_INCLUDES) $(1) -ldl \
	    camera_wrapper_test.cpp \
	    -o "$(TEST_OUT)/camera_wrapper_test$(2)"
	timeout "$(RUN_TIMEOUT_SECONDS)" "$(TEST_OUT)/camera_wrapper_test$(2)" \
	    "$(TEST_OUT)/fixtures"
endef

run: build-fixtures
	$(call RUN_ALL_TESTS,,)

run-asan-ubsan: FIXTURE_FLAGS := $(SAN_FLAGS)
run-asan-ubsan: build-fixtures
	$(call RUN_ALL_TESTS,$(SAN_FLAGS),_asan)

run-tsan: FIXTURE_FLAGS := $(TSAN_FLAGS)
run-tsan: build-fixtures
	$(call RUN_ALL_TESTS,$(TSAN_FLAGS),_tsan)

clean:
	mkdir -p "$(HOME)/.tmp"
	flock -w "$(LOCK_TIMEOUT_SECONDS)" "$(TEST_LOCK)" \
	    $(MAKE) --no-print-directory clean-unlocked

clean-unlocked:
	rm -rf -- "$(TEST_OUT)"
