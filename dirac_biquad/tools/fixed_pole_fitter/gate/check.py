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

The fitter exists to reproduce one published result, so the gate proves four things and
nothing else: two isolated runs of the built binary agree with each other and with the
qualified payload bit for bit; the artifact carries the fixed plan's own identity and the
criterion that ranked it; the table the HAL compiles carries those same coefficients; and
every way a caller can make the tool lose that result exits nonzero without replacing an
artifact already standing at the output path.

Run from the fitter's directory after `make build`; `make check` does both under one lock.
"""

import json
import os
import re
import shutil
import struct
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BINARY = os.path.join(ROOT, "fixed-pole-fitter")
INPUTS = os.path.join(ROOT, "inputs.json")
GOLDEN = os.path.join(ROOT, "gate", "qualified-payload.json")
TABLE = os.path.abspath(os.path.join(ROOT, "..", "..", "DiracSignatureTable.h"))
WORK = os.path.join(ROOT, ".check")
PUBLISHED = os.path.join("out", "fixed-pole-signature.json")


class Gate:
    """One run of the gate: every check it makes and the ones that failed."""

    def __init__(self):
        self.checks = 0
        self.failures = []

    def check(self, ok, what):
        self.checks += 1
        if not ok:
            self.failures.append(what)
            print("FAIL %s" % what)

    def run(self):
        golden = json.load(open(GOLDEN))
        shutil.rmtree(WORK, ignore_errors=True)
        os.makedirs(WORK)

        # Two isolated runs: the published result is the artifact of a run that started with
        # no record of its own, and two such runs must agree byte for byte.
        artifacts = {}
        for name in ("run1", "run2"):
            directory = self.stage(name)
            status, output = self.invoke(directory)
            self.check(status == 0, "%s exits 0" % name)
            path = os.path.join(directory, PUBLISHED)
            self.check(os.path.exists(path), "%s publishes the artifact" % name)
            if os.path.exists(path):
                artifacts[name] = open(path, "rb").read()
            tail = output.strip().splitlines()[-1] if output.strip() else "no output"
            print("%s: %s" % (name, tail))
        self.check(len(artifacts) == 2 and artifacts["run1"] == artifacts["run2"],
                   "the two runs publish the same artifact")

        if "run1" in artifacts:
            artifact = json.loads(artifacts["run1"])
            self.check_artifact(artifact, golden)
            self.check_table(golden)

            # Every refusal runs in a directory that already holds the verified artifact, and
            # must leave it exactly as it was.
            for name, argv, corrupt in (("bad-inputs", (), True),
                                        ("bad-args", ("--k", "16"), False)):
                directory = self.stage(name, artifact=artifacts["run1"], corrupt=corrupt)
                before = self.read(os.path.join(directory, PUBLISHED))
                status, output = self.invoke(directory, argv)
                self.check(status != 0, "%s is refused" % name)
                self.check(self.read(os.path.join(directory, PUBLISHED)) == before,
                           "%s leaves the published artifact intact" % name)
                if corrupt:
                    self.check("does not hash to the measured file" in output,
                               "the refusal names the measurement")

            directory = self.stage("no-inputs", measurement=False, artifact=artifacts["run1"])
            before = self.read(os.path.join(directory, PUBLISHED))
            status, _ = self.invoke(directory)
            self.check(status != 0, "a missing measurement is refused")
            self.check(self.read(os.path.join(directory, PUBLISHED)) == before,
                       "a missing measurement leaves the published artifact intact")

        print("%d checks, %d failed" % (self.checks, len(self.failures)))
        return 1 if self.failures else 0

    def check_table(self, golden):
        """The table the HAL compiles carries the coefficients this gate qualified."""
        words = table_words(TABLE, golden["designs"])
        for rate, reference in golden["designs"].items():
            published = words.get(rate)
            self.check(published is not None, "the table carries %s Hz" % rate)
            if published is None:
                continue
            self.check(published == payload_words(reference["payload"]),
                       "the table's %s Hz words are the qualified coefficients" % rate)

    def check_artifact(self, artifact, golden):
        self.check(artifact["inputs_sha256"] == golden["inputs_sha256"],
                   "the artifact names the pinned measurement by content")
        self.check(artifact["inputs"] == golden["inputs"],
                   "the artifact names the instrument's own digest of the measurement")
        self.check(artifact["sections"] == golden["sections"], "the plan fits 24 sections")
        self.check(artifact["cap"] == golden["cap"], "the plan runs at the pinned cap")
        self.check(artifact["ladder_starts"] == golden["ladder_starts"],
                   "the plan compares %d offset ladders" % golden["ladder_starts"])
        self.check(artifact["start_offset"] == golden["start_offset"],
                   "the plan's first ladder is offset %d" % golden["start_offset"])
        self.check(set(artifact["designs"]) == set(golden["designs"]),
                   "the artifact carries exactly the two fitted rates")
        for rate, reference in golden["designs"].items():
            design = artifact["designs"].get(rate)
            self.check(design is not None, "%s Hz is published" % rate)
            if design is None:
                continue
            self.check(payload_words(design["payload"]) == payload_words(reference["payload"]),
                       "%s Hz coefficients are bit-identical to the qualified fixture" % rate)
            self.check(design["stage"] == reference["stage"],
                       "%s Hz publishes stage %d" % (rate, reference["stage"]))
            self.check(design["winning_offset"] == reference["winning_offset"],
                       "%s Hz selects offset %d" % (rate, reference["winning_offset"]))
            self.check(design["stages_run"] == reference["stages_run"],
                       "%s Hz selected a ladder that ran %d stages"
                       % (rate, reference["stages_run"]))
            self.check(design["criterion"] == reference["criterion"],
                       "%s Hz ranked on %s" % (rate, reference["criterion"]))
            self.check(design["ranked"] == reference["ranked"],
                       "%s Hz ranks at %.17g" % (rate, reference["ranked"]))
            self.check(design["peak"] == reference["peak"],
                       "%s Hz peak is %.17g" % (rate, reference["peak"]))
            self.check(design["at"] == reference["at"],
                       "%s Hz peak sits at %.0f Hz" % (rate, reference["at"]))
            self.check(design["pole_max"] == reference["pole_max"],
                       "%s Hz pole maximum is %.17g" % (rate, reference["pole_max"]))
            self.check(design["pole_max"] < artifact["cap"],
                       "%s Hz poles stay inside the cap" % rate)
            score = design["payload_score"]
            self.check(sorted(score) == sorted(reference["payload_score"]),
                       "%s Hz exported score carries the seven measured fields" % rate)
            self.check(score["peak"] == reference["peak"],
                       "%s Hz exported score agrees on the peak" % rate)
            self.check(score["weighted_sigma"] == reference["payload_score"]["weighted_sigma"],
                       "%s Hz exported spread is %.17g"
                       % (rate, reference["payload_score"]["weighted_sigma"]))
            self.check(score["criterion"] == reference["payload_score"]["criterion"],
                       "%s Hz exported score names the criterion" % rate)
            self.check(score["reload_delta"] == reference["payload_score"]["reload_delta"],
                       "%s Hz reload delta is %.17g"
                       % (rate, reference["payload_score"]["reload_delta"]))

    def stage(self, name, measurement=True, artifact=None, corrupt=False):
        """A directory with the binary, the measurement and, when asked, a published artifact."""
        directory = os.path.join(WORK, name)
        shutil.rmtree(directory, ignore_errors=True)
        os.makedirs(directory)
        shutil.copy2(BINARY, os.path.join(directory, "fixed-pole-fitter"))
        if measurement:
            target = os.path.join(directory, "inputs.json")
            shutil.copy2(INPUTS, target)
            if corrupt:
                with open(target, "ab") as handle:
                    handle.write(b" ")
        if artifact is not None:
            os.makedirs(os.path.join(directory, "out"))
            with open(os.path.join(directory, PUBLISHED), "wb") as handle:
                handle.write(artifact)
        return directory

    def invoke(self, directory, argv=()):
        done = subprocess.run(
            [os.path.join(directory, "fixed-pole-fitter")] + list(argv),
            cwd=directory,
            capture_output=True,
            text=True,
        )
        return done.returncode, done.stdout + done.stderr

    @staticmethod
    def read(path):
        return open(path, "rb").read() if os.path.exists(path) else None


def payload_words(payload):
    """The 97 binary64 values a rate publishes: the direct term, then every section."""
    out = [bits(payload["direct"])]
    for term in payload["terms"]:
        out.extend(bits(value) for value in term)
    return out


def table_words(path, designs):
    """The compiled table's words per rate, read from its exact binary64 literals."""
    if not os.path.exists(path):
        return {}
    text = open(path).read()
    words = {}
    for rate in designs:
        term = re.search(r"kTerms%s\[\d+\] = \{(.*?)\n\};" % rate, text, re.S)
        design = re.search(r"\{%su, ([-+0-9a-fx.p]+), " % rate, text)
        if not term or not design:
            continue
        values = re.findall(r"[-+]?0x[0-9a-fp.+-]+", term.group(1))
        words[rate] = [bits(float.fromhex(design.group(1)))] + [
            bits(float.fromhex(value)) for value in values
        ]
    return words


def bits(value):
    return struct.unpack("<Q", struct.pack("<d", value))[0]


def main():
    if not os.access(BINARY, os.X_OK):
        print("gate: %s is missing; run 'make check'" % BINARY)
        return 2
    return Gate().run()


if __name__ == "__main__":
    sys.exit(main())
