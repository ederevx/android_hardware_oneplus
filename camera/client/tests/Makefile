# SPDX-FileCopyrightText: 2026 Edrick Sinsuan
# SPDX-License-Identifier: Apache-2.0

TOP := $(abspath ../../../../..)
override TEST_OUT := $(HOME)/.tmp/opcamera-client-test
TEST_LOCK := $(HOME)/.tmp/opcamera-client-test.harness.lock
COMPILE_TIMEOUT_SECONDS ?= 120
RUN_TIMEOUT_SECONDS ?= 120
LOCK_TIMEOUT_SECONDS ?= $(COMPILE_TIMEOUT_SECONDS)
TEST_TIMEOUT_SECONDS ?= 5
# Short Binder timeout intentionally remains in milliseconds.
REQUEST_TIMEOUT_MILLIS ?= 250
JAVA_HOME := $(TOP)/prebuilts/jdk/jdk21/linux-x86
KOTLINC := $(TOP)/external/kotlinc/bin/kotlinc
CLIENT_DIR := ../src/org/lineageos/opcamera/client
CLIENT_SRCS := \
	$(CLIENT_DIR)/HdrCapabilityClient.kt \
	$(CLIENT_DIR)/HdrProcessingRequestBuilder.kt \
	$(CLIENT_DIR)/ProcessorConnection.kt \
	$(CLIENT_DIR)/ProcessingSessionClient.kt
PROCESSING_SRCS := $(shell find ../../processing/src -type f -name '*.kt' | sort)
STUBS := $(shell find stubs -type f -name '*.kt' | sort)
SHARED_STUBS := $(shell find ../../processing/tests/stubs -type f -name '*.kt' | sort)
TEST_SRCS := ProcessorConnectionTest.kt ProcessingSessionClientTest.kt HdrCapabilityClientTest.kt

export JAVA_HOME

.PHONY: all test run clean clean-unlocked

all: test

test:
	mkdir -p "$(HOME)/.tmp"
	flock -w "$(LOCK_TIMEOUT_SECONDS)" "$(TEST_LOCK)" $(MAKE) --no-print-directory run

run: clean-unlocked
	mkdir -p "$(TEST_OUT)"
	timeout "$(COMPILE_TIMEOUT_SECONDS)" "$(KOTLINC)" $(PROCESSING_SRCS) $(CLIENT_SRCS) $(SHARED_STUBS) $(STUBS) $(TEST_SRCS) -include-runtime -d "$(TEST_OUT)/client-test.jar"
	timeout "$(RUN_TIMEOUT_SECONDS)" "$(JAVA_HOME)/bin/java" \
	    -Dopcamera.test.timeoutSeconds="$(TEST_TIMEOUT_SECONDS)" \
	    -Dopcamera.request.timeoutMillis="$(REQUEST_TIMEOUT_MILLIS)" \
	    -cp "$(TEST_OUT)/client-test.jar" \
	    org.lineageos.opcamera.client.ProcessingSessionClientTestKt
	timeout "$(RUN_TIMEOUT_SECONDS)" "$(JAVA_HOME)/bin/java" \
	    -Dopcamera.request.timeoutMillis="$(REQUEST_TIMEOUT_MILLIS)" \
	    -cp "$(TEST_OUT)/client-test.jar" \
	    org.lineageos.opcamera.client.HdrCapabilityClientTestKt

clean:
	mkdir -p "$(HOME)/.tmp"
	flock -w "$(LOCK_TIMEOUT_SECONDS)" "$(TEST_LOCK)" $(MAKE) --no-print-directory clean-unlocked

clean-unlocked:
	rm -rf -- "$(TEST_OUT)"
