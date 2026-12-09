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
nothing else: two isolated runs of the built binary agree with each other bit for bit and,
for a magnitude selection, with the qualified payload; the artifact carries the fixed plan's
own identity and the criterion that ranked it; the table the HAL compiles carries the coefficients this run
selected - for a magnitude selection that is the qualified fixture, for a phase selection
the lane's own records held to their budgets and to a strict phase gain; and every way a
caller can make the tool lose that result exits nonzero without replacing an artifact
already standing at the output path.

Run from the fitter's directory after `make build`; `make check` does both under one lock.
"""

import hashlib
import json
import math
import os
import re
import shutil
import struct
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BINARY = os.path.join(ROOT, "fitter")
INPUTS = os.path.join(ROOT, "inputs.json")
PHASE_PLAN = os.path.join(ROOT, "phase-plan.json")
GOLDEN = os.path.join(ROOT, "gate", "qualified-payload.json")
PHASE_GOLDEN = os.path.join(ROOT, "gate", "phase-qualified-payload.json")
TABLE = os.path.abspath(os.path.join(ROOT, "..", "..", "DiracSignatureTable.h"))
WORK = os.path.join(ROOT, ".check")
PUBLISHED = os.path.join("out", "signature.json")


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
        directories = {}
        for name in ("run1", "run2"):
            directory = self.stage(name)
            directories[name] = directory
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
            self.check_budget(artifact, directories["run1"])
            self.check_selection(artifact, directories["run1"])
            self.check_phase_fixture("run1", directories["run1"])
            self.check_phase_fixture("run2", directories["run2"])
            self.check_table(artifact)
            self.check_records(artifact, directories["run1"])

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

    def check_budget(self, artifact, directory):
        """The artifact's recorded budget is the owner input this run was staged with."""
        path = os.path.join(directory, "phase-plan.json")
        self.check(os.path.exists(path), "the staged run carries the owner's phase plan")
        if not os.path.exists(path):
            return
        plan = json.load(open(path))
        budget = artifact.get("phase_budget") or {}
        for key in ("peak_db", "sigma_db", "sweep"):
            self.check(budget.get(key) == plan.get(key),
                       "the artifact records the owner's %s" % key)

    def check_selection(self, artifact, directory):
        """Each rate publishes the lane the staged plan selected."""
        path = os.path.join(directory, "phase-plan.json")
        if not os.path.exists(path):
            return
        selection = json.load(open(path)).get("selection")
        self.check(selection in ("magnitude", "phase"),
                   "the staged plan names the lane it selects")
        for rate, design in artifact["designs"].items():
            self.check(design.get("selected") == selection,
                       "%s Hz publishes the lane the plan selected" % rate)

    def check_phase_fixture(self, name, directory):
        """A plan that selects the phase lane reproduces the pinned phase artifact."""
        plan = os.path.join(directory, "phase-plan.json")
        if not os.path.exists(plan) or json.load(open(plan)).get("selection") != "phase":
            return
        self.check(os.path.exists(PHASE_GOLDEN),
                   "the phase fixture at %s exists" % PHASE_GOLDEN)
        if not os.path.exists(PHASE_GOLDEN):
            return
        published = os.path.join(directory, PUBLISHED)
        self.check(open(published, "rb").read() == open(PHASE_GOLDEN, "rb").read(),
                   "%s publishes the qualified phase artifact byte for byte" % name)

    def check_table(self, artifact):
        """The table the HAL compiles carries the coefficients this run selected."""
        if not os.path.exists(TABLE):
            self.check(False, "the table at %s exists" % TABLE)
            return
        words = table_words(TABLE, artifact["designs"])
        for rate, design in artifact["designs"].items():
            selected = words.get(rate)
            self.check(selected is not None, "the table carries %s Hz" % rate)
            if selected is None:
                continue
            self.check(selected == payload_words(design["payload"]),
                       "the table's %s Hz words are this run's selected coefficients" % rate)

    def check_records(self, artifact, directory):
        """Every selected design names a record on disk, and that record agrees with it."""
        installed = {}
        for root, _, names in os.walk(directory):
            for name in names:
                if not name.endswith(".json"):
                    continue
                path = os.path.join(root, name)
                installed[hashlib.sha256(open(path, "rb").read()).hexdigest()] = path
        for rate, design in artifact["designs"].items():
            digest = design.get("record_sha256")
            self.check(digest in installed, "%s Hz selected record is on disk" % rate)
            if digest not in installed:
                continue
            record = json.load(open(installed[digest]))
            self.check(payload_words(record["payload"]) == payload_words(design["payload"]),
                       "%s Hz the record's coefficients are the published ones" % rate)
            self.check(record["stage"] == design["stage"],
                       "%s Hz the record is stage %d" % (rate, design["stage"]))
            self.check(record["payload_score"]["peak"] == design["peak"],
                       "%s Hz the record agrees on the peak" % rate)
            self.check(record["payload_score"]["weighted_sigma"] == design["ranked"],
                       "%s Hz the record agrees on the spread" % rate)
            self.check(record["payload_score"]["at"] == design["at"],
                       "%s Hz the record agrees on where the peak sits" % rate)
            if design.get("selected") == "phase":
                score = record.get("phase_score") or {}
                self.check(score.get("loss") == design["phase"]["loss"],
                           "%s Hz the record agrees on the phase loss" % rate)

    def check_artifact(self, artifact, golden):
        self.check(artifact["inputs_sha256"] == golden["inputs_sha256"],
                   "the artifact names the pinned measurement by content")
        self.check(artifact["inputs"] == golden["inputs"],
                   "the artifact names the instrument's own digest of the measurement")
        self.check(artifact["sections"] == golden["sections"], "the plan fits 24 sections")
        self.check(artifact["cap"] == golden["cap"], "the plan runs at the pinned cap")
        self.check(artifact["peak_ceiling"] > 0.0,
                   "the artifact states the %.17g dB output peak ceiling"
                   % artifact["peak_ceiling"])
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
            # A phase selection is a different model from the magnitude fixture, so it is held to
            # its own budgets and to the output ceiling rather than to that fixture's bytes.
            if design.get("selected") != "magnitude":
                self.check(design.get("selected") == "phase",
                           "%s Hz names which lane it published" % rate)
                phase = design.get("phase") or {}
                self.check(
                    sorted(phase) == ["baseline_loss", "loss", "peak_limit", "sigma_limit"],
                    "%s Hz states the lane's loss, its baseline and both budgets" % rate)
                if sorted(phase) == ["baseline_loss", "loss", "peak_limit", "sigma_limit"]:
                    self.check(
                        math.isfinite(phase["loss"]) and math.isfinite(phase["baseline_loss"]),
                        "%s Hz both phase losses are finite" % rate)
                    self.check(0.0 <= phase["loss"] < phase["baseline_loss"],
                               "%s Hz phase loss %.17g is below the magnitude result's %.17g"
                               % (rate, phase["loss"], phase["baseline_loss"]))
                    self.check(design["peak"] <= phase["peak_limit"],
                               "%s Hz phase peak %.17g is inside the lane's %.17g dB"
                               % (rate, design["peak"], phase["peak_limit"]))
                    self.check(design["peak"] <= artifact["peak_ceiling"],
                               "%s Hz phase peak %.17g is inside the %.17g dB output ceiling"
                               % (rate, design["peak"], artifact["peak_ceiling"]))
                    self.check(design["ranked"] <= phase["sigma_limit"],
                               "%s Hz phase spread %.17g is inside the lane's %.17g"
                               % (rate, design["ranked"], phase["sigma_limit"]))
                    self.check(phase["loss"] >= 0.0,
                               "%s Hz phase loss %.17g is a chord loss" % (rate, phase["loss"]))
                self.check(payload_words(design["payload"]) != payload_words(reference["payload"]),
                           "%s Hz phase selection is its own model, not the magnitude fixture"
                           % rate)
                self.check(design["pole_max"] < artifact["cap"],
                           "%s Hz poles stay inside the cap" % rate)
                self.check(design["payload_score"]["peak"] == design["peak"],
                           "%s Hz the exported score agrees on the peak" % rate)
                self.check(design["payload_score"]["weighted_sigma"] == design["ranked"],
                           "%s Hz the exported score agrees on the spread" % rate)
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
        shutil.copy2(BINARY, os.path.join(directory, "fitter"))
        if measurement:
            target = os.path.join(directory, "inputs.json")
            shutil.copy2(INPUTS, target)
            shutil.copy2(PHASE_PLAN, os.path.join(directory, "phase-plan.json"))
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
            [os.path.join(directory, "fitter")] + list(argv),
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
    global TABLE
    argv = sys.argv[1:]
    if "--table" in argv:
        index = argv.index("--table")
        if index + 1 >= len(argv):
            print("gate: --table needs a path")
            return 2
        TABLE = os.path.abspath(argv[index + 1])
    if not os.access(BINARY, os.X_OK):
        print("gate: %s is missing; run 'make check'" % BINARY)
        return 2
    return Gate().run()


if __name__ == "__main__":
    sys.exit(main())
