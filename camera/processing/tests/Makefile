# Copyright (C) 2026 The LineageOS Project
# SPDX-FileCopyrightText: 2026 Edrick Sinsuan
# SPDX-License-Identifier: Apache-2.0

TOP := $(abspath ../../../../..)
override TEST_OUT := $(HOME)/.tmp/opcamera-processing-test
TEST_LOCK := $(HOME)/.tmp/opcamera-processing-test.harness.lock
COMPILE_TIMEOUT_SECONDS ?= 120
RUN_TIMEOUT_SECONDS ?= 120
LOCK_TIMEOUT_SECONDS ?= $(COMPILE_TIMEOUT_SECONDS)
JAVA_HOME := $(TOP)/prebuilts/jdk/jdk21/linux-x86
KOTLINC := $(TOP)/external/kotlinc/bin/kotlinc
PROCESSING_SRCS := $(shell find ../src -type f -name '*.kt' | sort)
STUBS := $(shell find stubs -type f -name '*.kt' | sort)

export JAVA_HOME

.PHONY: all test run clean clean-unlocked

all: test

test:
	mkdir -p "$(HOME)/.tmp"
	flock -w "$(LOCK_TIMEOUT_SECONDS)" "$(TEST_LOCK)" $(MAKE) --no-print-directory run

run: clean-unlocked
	mkdir -p "$(TEST_OUT)"
	 timeout "$(COMPILE_TIMEOUT_SECONDS)" "$(KOTLINC)" $(PROCESSING_SRCS) $(STUBS) ProcessingFramesTest.kt -include-runtime -d "$(TEST_OUT)/processing-test.jar"
	timeout "$(RUN_TIMEOUT_SECONDS)" "$(JAVA_HOME)/bin/java" -jar "$(TEST_OUT)/processing-test.jar"
	timeout "$(COMPILE_TIMEOUT_SECONDS)" "$(KOTLINC)" $(PROCESSING_SRCS) $(STUBS) PlaneProbeTest.kt -include-runtime -d "$(TEST_OUT)/plane-probe-test.jar"
	timeout "$(RUN_TIMEOUT_SECONDS)" "$(JAVA_HOME)/bin/java" -jar "$(TEST_OUT)/plane-probe-test.jar"

clean:
	mkdir -p "$(HOME)/.tmp"
	flock -w "$(LOCK_TIMEOUT_SECONDS)" "$(TEST_LOCK)" $(MAKE) --no-print-directory clean-unlocked

clean-unlocked:
	rm -rf -- "$(TEST_OUT)"
