# Copyright (C) 2026 The LineageOS Project
# Copyright (C) 2026 Edrick Sinsuan <evcsinsuan@gmail.com>
#
# Licensed under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
#
#      http://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS,
# WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
# See the License for the specific language governing permissions and
# limitations under the License.

# Build the fixed-pole fitter beside its source. The Android build never compiles this: the
# HAL consumes the table the fit emits, so this is a standalone host build with its own
# qualification gate.
#
# The arithmetic is the fitter's, so the compiler flags are part of the plan: `-ffp-contract=off`
# pins fused multiply-add off, because a contraction would change the last bits of a fit that
# must reproduce the published coefficients exactly.
#
# Eigen and nlohmann/json are header dependencies. `deps.sha256` pins the upstream artifacts;
# `make deps-check` verifies the bytes the compiler will read, and every build runs it first.
EIGEN_INCLUDE ?= $(CURDIR)/deps/eigen
JSON_INCLUDE  ?= $(CURDIR)/deps
eigen_archive := $(CURDIR)/deps/eigen-3.4.0.tar.gz

override CPPFLAGS := -I $(EIGEN_INCLUDE) -I $(JSON_INCLUDE) -DEIGEN_DONT_PARALLELIZE -MMD -MP
override CXXFLAGS := -O3 -march=native -std=c++20 -ffp-contract=off
override LDFLAGS :=
override LDLIBS := -lpthread

MAKEFLAGS += -r
ifeq ($(filter -j%,$(MAKEFLAGS)),)
jobs := $(shell nproc)
MAKEFLAGS += -j$(jobs)
endif

sources = main.cpp FixedFitPlan.cpp FixedRunner.cpp FixedPoleRoute.cpp FixedPoleSeed.cpp \
    Bank.cpp Criterion.cpp Engine.cpp Fitter.cpp Inputs.cpp Iso226.cpp Ladder.cpp \
    Payload.cpp PolishRoute.cpp RowPool.cpp Seed.cpp Workspace.cpp Sha256.cpp \
    SignatureRun.cpp
objs = $(sources:.cpp=.o)
deps = $(objs:.o=.d)
binary = fixed-pole-fitter
build_dir = .build

.PHONY: build check clean deps-check _all _clean _deps-check

# Every public goal holds one transaction lock for everything it does, so two callers never
# share this directory's intermediates, its dependency reference tree, its program or its
# gate's working directory; the lock is separate from the link's.
build:
	+@( flock -x 8 && $(MAKE) --no-print-directory _transaction=1 _clean && \
	  $(MAKE) --no-print-directory _transaction=1 _deps-check && \
	  $(MAKE) --no-print-directory _transaction=1 _all ) 8>.lock

check:
	+@( flock -x 8 && $(MAKE) --no-print-directory _transaction=1 _clean && \
	  $(MAKE) --no-print-directory _transaction=1 _deps-check && \
	  $(MAKE) --no-print-directory _transaction=1 _all && \
	  python3 gate/check.py ) 8>.lock

deps-check:
	+@( flock -x 8 && $(MAKE) --no-print-directory _transaction=1 _deps-check ) 8>.lock

clean:
	+@( flock -x 8 && $(MAKE) --no-print-directory _transaction=1 _clean ) 8>.lock

all: build

# The compiler reads these headers, so the bytes are checked rather than trusted: the archive
# is hashed, the single header is hashed, and the include tree is compared byte for byte with
# the archive's own `Eigen/` and `unsupported/Eigen/` trees. A substituted or edited header is
# a different compiler input and fails here, before anything is compiled.
_deps-check:
	@cd $(CURDIR) && sha256sum -c --quiet deps.sha256
	@test -f "$(EIGEN_INCLUDE)/Eigen/Dense" || { \
	  echo "deps: $(EIGEN_INCLUDE)/Eigen/Dense is missing; see deps.sha256" >&2; exit 1; }
	@test -f "$(JSON_INCLUDE)/nlohmann/json.hpp" || { \
	  echo "deps: $(JSON_INCLUDE)/nlohmann/json.hpp is missing; see deps.sha256" >&2; exit 1; }
	@rm -rf "$(build_dir)/eigen-ref" && mkdir -p "$(build_dir)/eigen-ref" && \
	  tar -xzf "$(eigen_archive)" -C "$(build_dir)/eigen-ref" eigen-3.4.0/Eigen eigen-3.4.0/unsupported/Eigen
	@diff -r "$(build_dir)/eigen-ref/eigen-3.4.0/Eigen" "$(EIGEN_INCLUDE)/Eigen" && \
	  diff -r "$(build_dir)/eigen-ref/eigen-3.4.0/unsupported/Eigen" "$(EIGEN_INCLUDE)/unsupported/Eigen"
	@if [ "$(JSON_INCLUDE)" != "$(CURDIR)/deps" ]; then \
	  cmp "$(CURDIR)/deps/nlohmann/json.hpp" "$(JSON_INCLUDE)/nlohmann/json.hpp"; fi

ifeq ($(_transaction),)
# Compiling and linking belong to the transaction above, so a direct invocation of a compile
# or link goal says so rather than racing a caller that is inside it.
$(binary):
	@echo "compile through 'make build': it owns the clean-build transaction" >&2; exit 1

%.o:
	@echo "compile through 'make build': it owns the clean-build transaction" >&2; exit 1
else

_all: $(binary)

%.o: %.cpp
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c -o "$@" "$<"

# A link is atomic: a failed one never leaves the old binary replaced by nothing.
$(binary): $(objs)
	( flock -x 9 && $(CXX) $(LDFLAGS) -o "$@.tmp" $(objs) $(LDLIBS) && mv -f -- "$@.tmp" "$@" ) 9<.

_clean:
	( flock -x 9 && $(RM) -- $(binary) $(binary).tmp $(sort $(objs) $(deps)) ) 9<.

-include $(deps)

endif
