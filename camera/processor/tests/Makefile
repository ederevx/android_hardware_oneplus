# SPDX-FileCopyrightText: 2026 Edrick Sinsuan
# SPDX-License-Identifier: Apache-2.0

OUT ?= $(HOME)/.tmp/opcamera-loader-test
FIXTURE_OUT ?= $(HOME)/.tmp/opcamera-superphoto-fixture-test
CXX ?= g++
CXXFLAGS ?= -std=c++17 -Wall -Wextra -Werror -D_GNU_SOURCE -I../jni
RUN_TIMEOUT_SECONDS ?= 120

.PHONY: all test clean build

all: test

test: clean
	$(MAKE) build
	timeout "$(RUN_TIMEOUT_SECONDS)" $(OUT)/opcamera_loader_test
	timeout "$(RUN_TIMEOUT_SECONDS)" $(FIXTURE_OUT)/superphoto_fixture_test

build: $(OUT)/opcamera_loader_test $(FIXTURE_OUT)/superphoto_fixture_test

$(OUT)/opcamera_loader_test: opcamera_loader_test.cpp ../jni/opcamera_loader.cpp ../jni/opcamera_loader.h
	mkdir -p $(OUT)
	$(CXX) $(CXXFLAGS) -o $@ opcamera_loader_test.cpp ../jni/opcamera_loader.cpp

$(FIXTURE_OUT)/superphoto_fixture_test: superphoto/superphoto_fixture_test.cpp superphoto/superphoto_fixture.cpp superphoto/superphoto_fixture.h
	mkdir -p $(FIXTURE_OUT)
	$(CXX) $(CXXFLAGS) -o $@ superphoto/superphoto_fixture_test.cpp superphoto/superphoto_fixture.cpp

clean:
	rm -rf $(OUT) $(FIXTURE_OUT)
