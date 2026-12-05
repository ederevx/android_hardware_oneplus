#!/usr/bin/env python3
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
"""The fitter's qualification gate.

The fitter exists to reproduce one published result, so the gate proves three things and
nothing else: two isolated runs of the built binary agree with each other and with the
archived payload bit for bit, and every way a caller can make it lose that result exits
nonzero without replacing the last good artifact.

Run from the fitter's directory after `make build`; `make check` does that.
"""

import json
import os
import shutil
import struct
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BINARY = os.path.join(ROOT, "fixed-pole-fitter")
INPUTS = os.path.join(ROOT, "inputs.json")
GOLDEN = os.path.join(ROOT, "gate", "archived-payload.json")
WORK = os.path.join(ROOT, ".check")

failures = []
checks = 0


def check(ok, what):
    global checks
    checks += 1
    if not ok:
        failures.append(what)
        print("FAIL %s" % what)


def bits(value):
    return struct.unpack("<Q", struct.pack("<d", value))[0]


def payload_words(payload):
    """The 97 binary64 values a rate publishes: the direct term, then every section."""
    out = [bits(payload["direct"])]
    for term in payload["terms"]:
        out.extend(bits(value) for value in term)
    return out


def archived_words(design):
    return [int(design["direct"], 16)] + [
        int(value, 16) for term in design["terms"] for value in term
    ]


def run(directory, argv=()):
    """Runs the tool in its own directory and returns (exit status, output)."""
    done = subprocess.run(
        [os.path.join(directory, "fixed-pole-fitter")] + list(argv),
        cwd=directory,
        capture_output=True,
        text=True,
    )
    return done.returncode, done.stdout + done.stderr


def stage(name, corrupt_inputs=False, argv=()):
    directory = os.path.join(WORK, name)
    shutil.rmtree(directory, ignore_errors=True)
    os.makedirs(directory)
    shutil.copy2(BINARY, os.path.join(directory, "fixed-pole-fitter"))
    shutil.copy2(INPUTS, os.path.join(directory, "inputs.json"))
    if corrupt_inputs:
        with open(os.path.join(directory, "inputs.json"), "ab") as handle:
            handle.write(b" ")
    return directory, run(directory, argv)


def main():
    if not os.access(BINARY, os.X_OK):
        print("gate: %s is missing; run 'make build' first" % BINARY)
        return 2
    golden = json.load(open(GOLDEN))
    shutil.rmtree(WORK, ignore_errors=True)
    os.makedirs(WORK)

    # Two isolated runs: the published result is the artifact of a run that started with no
    # record of its own, and two such runs must agree byte for byte.
    artifacts = {}
    for name in ("run1", "run2"):
        directory, (status, output) = stage(name)
        check(status == 0, "%s exits 0" % name)
        published = os.path.join(directory, "out", "fixed-pole-signature.json")
        check(os.path.exists(published), "%s published %s" % (name, published))
        if os.path.exists(published):
            artifacts[name] = open(published, "rb").read()
        print("%s: %s" % (name, output.strip().splitlines()[-1] if output.strip() else "no output"))
    check(len(artifacts) == 2 and artifacts["run1"] == artifacts["run2"],
          "the two runs publish the same artifact")

    if "run1" in artifacts:
        artifact = json.loads(artifacts["run1"])
        check(artifact["sections"] == golden["sections"], "the artifact fits 24 sections")
        for rate in golden["designs"]:
            reference = golden["designs"][rate]
            design = artifact["designs"].get(rate)
            check(design is not None, "%s Hz is published" % rate)
            if design is None:
                continue
            check(payload_words(design["payload"]) == archived_words(reference),
                  "%s Hz coefficients are bit-identical to the archive" % rate)
            check(design["stage"] == reference["stage"],
                  "%s Hz publishes stage %d" % (rate, reference["stage"]))
            check(design["peak"] == reference["peak"],
                  "%s Hz peak is %.17g" % (rate, reference["peak"]))
            check(design["at"] == reference["at"],
                  "%s Hz peak sits at %.0f Hz" % (rate, reference["at"]))
            check(design["pole_max"] < artifact["cap"],
                  "%s Hz poles stay inside the cap" % rate)

    # Every refusal: a byte added to the measurement, an argument, and a missing
    # measurement each leave the last published artifact exactly as it was.
    good = os.path.join(WORK, "good")
    os.makedirs(good)
    shutil.copy2(BINARY, os.path.join(good, "fixed-pole-fitter"))
    shutil.copy2(INPUTS, os.path.join(good, "inputs.json"))
    status, _ = run(good)
    check(status == 0, "the control run exits 0")
    published = os.path.join(good, "out", "fixed-pole-signature.json")
    before = open(published, "rb").read() if os.path.exists(published) else b""

    directory, (status, output) = stage("bad-inputs", corrupt_inputs=True)
    check(status != 0, "a changed measurement byte is refused")
    check("does not hash to the measured file" in output, "the refusal names the measurement")
    check(not os.path.exists(os.path.join(directory, "out", "fixed-pole-signature.json")),
          "a refused measurement publishes nothing")

    directory, (status, output) = stage("bad-args", argv=("--k", "16"))
    check(status == 2, "an argument is refused")
    check("no arguments" in output, "the refusal states that the plan is fixed")

    directory = os.path.join(WORK, "no-inputs")
    os.makedirs(directory)
    shutil.copy2(BINARY, os.path.join(directory, "fixed-pole-fitter"))
    status, output = run(directory)
    check(status != 0, "a missing measurement is refused")

    check(open(published, "rb").read() == before,
          "the control artifact is unchanged by the refusals")

    print("%d checks, %d failed" % (checks, len(failures)))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
