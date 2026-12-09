# Generates DiracBandGridSignatureTable.h: the signature's magnitude at the band
# grid's own points, per rate. The header carries the digests of everything the
# samples derive from, so a stale artifact is visible in the artifact itself.
#
#   make generate RATES='44100 48000 88200 96000' OUT=DiracBandGridSignatureTable.h
#
# Everything the samples depend on is an input here: a signature refit, a change
# to the grid, or a change to the evaluator all regenerate the header.
MOD := ../..

CXX ?= g++
CXXFLAGS := -O2 -std=c++17 -ffp-contract=off -Wall -Wextra
CPPFLAGS := -I$(MOD)

RATES ?= 44100 48000 88200 96000
OUT ?= DiracBandGridSignatureTable.h

BIN := emit_signature_samples
OBJECTS := $(BIN).o Biquad.o DiracBandGrid.o DiracCurveDesign.o DiracSignatureBank.o

SOURCES := $(MOD)/Biquad.cpp $(MOD)/DiracBandGrid.cpp $(MOD)/DiracCurveDesign.cpp \
           $(MOD)/DiracSignatureBank.cpp
HEADERS := $(MOD)/Biquad.h $(MOD)/DiracBandGrid.h $(MOD)/DiracCurveDesign.h \
           $(MOD)/DiracBandPlanner.h $(MOD)/DiracBandPlan.h $(MOD)/DiracChainStages.h \
           $(MOD)/DiracLimiter.h $(MOD)/DiracSignatureBank.h $(MOD)/DiracSignatureTable.h
INPUTS := $(SOURCES) $(HEADERS) $(BIN).cpp Makefile
NTOOLCHAIN := $(shell $(CXX) --version | head -1)

DIGEST_ARGS := $(foreach file,$(INPUTS),--digest $(file)=$(shell sha256sum $(file) | cut -d' ' -f1))
PROVENANCE := --toolchain "$(NTOOLCHAIN)" --flags "$(CXXFLAGS)"

all: build

build: clean
	$(MAKE) $(BIN)

$(BIN): $(OBJECTS)
	$(CXX) $(CXXFLAGS) -o $@ $(OBJECTS)

$(BIN).o: $(BIN).cpp
	$(CXX) $(CXXFLAGS) $(CPPFLAGS) -c -o $@ $<

%.o: $(MOD)/%.cpp
	$(CXX) $(CXXFLAGS) $(CPPFLAGS) -c -o $@ $<

# A failed run leaves the checked-in header untouched: the emitter writes a
# scratch file that only replaces OUT once it has finished.
# Clean-first: the digests stamped into the header describe a fresh build of the
# sources in this tree, never objects left from an earlier run.
generate: build
	./$(BIN) --out $(OUT).tmp $(PROVENANCE) $(DIGEST_ARGS) $(RATES)
	mv $(OUT).tmp $(OUT)

clean:
	rm -f $(OBJECTS) $(BIN) $(OUT).tmp

.PHONY: all build generate clean
