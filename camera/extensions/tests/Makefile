# SPDX-FileCopyrightText: 2026 Edrick Sinsuan
# SPDX-License-Identifier: Apache-2.0

TOP := $(abspath ../../../../..)
override TEST_OUT := $(HOME)/.tmp/opcamera-extension-test
JAVA_HOME := $(TOP)/prebuilts/jdk/jdk21/linux-x86
KOTLINC := $(TOP)/external/kotlinc/bin/kotlinc
EXT_KOTLIN_SRCS := \
	../src/java/androidx/camera/extensions/impl/ProcessorReadiness.kt \
	../src/java/androidx/camera/extensions/impl/ProcessingSelfCheck.kt \
	../src/java/androidx/camera/extensions/impl/advanced/OnePlusOutputConfig.kt \
	../src/java/androidx/camera/extensions/impl/advanced/OnePlusSessionConfig.kt \
	../src/java/androidx/camera/extensions/impl/advanced/OnePlusRequest.kt \
	../src/java/androidx/camera/extensions/impl/advanced/SessionLifecycle.kt \
	../src/java/androidx/camera/extensions/impl/advanced/OnePlusSessionProcessor.kt
CLIENT_SRCS := ../../client/src/org/lineageos/opcamera/client/ProcessingSelfCheckFrame.kt
INITIALIZER_JAVA := ../src/java/androidx/camera/extensions/impl/InitializerImpl.java
TEST_SRCS := \
	ProcessorReadinessTest.kt \
	OnePlusSessionConfigTest.kt \
	SessionLifecycleStateTest.kt \
	SessionLifecycleRequestTest.kt \
	SessionLifecycleCallbackTest.kt \
	fakes/OnePlusTestDoubles.kt
STUBS := $(shell find stubs -type f -name '*.kt' | sort)

export JAVA_HOME

.PHONY: all test clean

all: test

test: clean
	mkdir -p "$(TEST_OUT)/classes"
	"$(KOTLINC)" $(EXT_KOTLIN_SRCS) $(CLIENT_SRCS) $(INITIALIZER_JAVA) $(STUBS) $(TEST_SRCS) -include-runtime -d "$(TEST_OUT)/extension-test.jar"
	"$(JAVA_HOME)/bin/javac" -cp "$(TEST_OUT)/extension-test.jar" -d "$(TEST_OUT)/classes" $(INITIALIZER_JAVA)
	"$(JAVA_HOME)/bin/java" -cp "$(TEST_OUT)/extension-test.jar:$(TEST_OUT)/classes" androidx.camera.extensions.impl.ProcessorReadinessTestKt

clean:
	rm -rf -- "$(TEST_OUT)"
