# SPDX-FileCopyrightText: 2026 Edrick Sinsuan
# SPDX-License-Identifier: Apache-2.0

OUT ?= $(HOME)/.tmp/opcamera-loader-test
CXX ?= g++
CXXFLAGS ?= -std=c++17 -Wall -Werror -D_GNU_SOURCE -I../jni

.PHONY: all test clean build

all: test

test: clean
	$(MAKE) build
	$(OUT)/opcamera_loader_test

build: $(OUT)/opcamera_loader_test

$(OUT)/opcamera_loader_test: opcamera_loader_test.cpp ../jni/opcamera_loader.cpp ../jni/opcamera_loader.h
	mkdir -p $(OUT)
	$(CXX) $(CXXFLAGS) -o $@ opcamera_loader_test.cpp ../jni/opcamera_loader.cpp

clean:
	rm -rf $(OUT)
