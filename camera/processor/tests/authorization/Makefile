# SPDX-FileCopyrightText: 2026 Edrick Sinsuan
# SPDX-License-Identifier: Apache-2.0

TOP := $(abspath ../../../../../..)
override TEST_OUT := $(HOME)/.tmp/opcamera-authorization-test
JAVA_HOME := $(TOP)/prebuilts/jdk/jdk21/linux-x86
KOTLINC := $(TOP)/external/kotlinc/bin/kotlinc
SOURCES := \
	../../src/org/lineageos/opcamera/processor/ProxyCallerPolicy.kt \
	../../src/org/lineageos/opcamera/processor/ProxyCallerAuthorizer.kt \
	../../src/org/lineageos/opcamera/processor/NativeLoader.kt \
	../../src/org/lineageos/opcamera/processor/OpCameraProcessorApplication.kt \
	../../src/org/lineageos/opcamera/processor/OpCameraProcessorService.kt
STUBS := $(shell find stubs -type f -name '*.kt' | sort)

export JAVA_HOME

.PHONY: all test clean

all: test

test: clean
	mkdir -p "$(TEST_OUT)"
	"$(KOTLINC)" $(SOURCES) $(STUBS) ProxyCallerAuthorizationTest.kt -include-runtime -d "$(TEST_OUT)/authorization-test.jar"
	"$(JAVA_HOME)/bin/java" -jar "$(TEST_OUT)/authorization-test.jar"

clean:
	rm -rf -- "$(TEST_OUT)"
