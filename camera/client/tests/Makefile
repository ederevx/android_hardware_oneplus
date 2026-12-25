# SPDX-FileCopyrightText: 2026 Edrick Sinsuan
# SPDX-License-Identifier: Apache-2.0

TOP := $(abspath ../../../../..)
override TEST_OUT := $(HOME)/.tmp/opcamera-client-test
JAVA_HOME := $(TOP)/prebuilts/jdk/jdk21/linux-x86
KOTLINC := $(TOP)/external/kotlinc/bin/kotlinc
CLIENT := ../src/org/lineageos/opcamera/client/ProcessorConnection.kt
STUBS := $(shell find stubs -type f -name '*.kt' | sort)

export JAVA_HOME

.PHONY: all test clean

all: test

test: clean
	mkdir -p "$(TEST_OUT)"
	"$(KOTLINC)" $(CLIENT) $(STUBS) ProcessorConnectionTest.kt -include-runtime -d "$(TEST_OUT)/client-test.jar"
	"$(JAVA_HOME)/bin/java" -jar "$(TEST_OUT)/client-test.jar"

clean:
	rm -rf -- "$(TEST_OUT)"
