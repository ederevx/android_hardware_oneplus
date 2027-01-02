#!/usr/bin/env python3
# Copyright (C) 2026 The LineageOS Project
# Copyright (C) 2026 Edrick Sinsuan <evcsinsuan@gmail.com>
# SPDX-License-Identifier: Apache-2.0

import argparse
import copy
import hashlib
import json
import os
import re
import shutil
import stat
import subprocess
import sys
import tempfile
import xml.etree.ElementTree as ET
from pathlib import Path, PurePosixPath

SCHEMA_VERSION = 1
VENDOR_PROJECT = "vendor/oneplus/msm8998-common"
DOTFIX_COMMIT = "a555e02971935460a61de3f07f8dab09131eb025"
DOTFIX_SUBJECT = "msm8998-common: Import dotfix front camera fix"
SHA256_RE = re.compile(r"^[0-9a-f]{64}$")

EXPECTED_LIBRARIES = {
    "libmmcamera_imx371.so": {
        "source_relative_path": "proprietary/vendor/lib/libmmcamera_imx371.so",
        "installed_paths": ("/vendor/lib/libmmcamera_imx371.so",),
        "variant_stage_symlinks": (),
        "stock_sha256": "3790f299e16f62db0677f805f45e44bd9e23566e79fbbdfb96e3ed9685a053c6",
        "known_dotfix_sha256": (
            "f03dedd1b1c4e387ba458d1f8205134e2624edc4cbb003440faf9e1b6a960a7e",
        ),
        "baseline_commit": "becaa0af2688e001569bc584cc7bf0bd460a0c19",
        "baseline_subject": "Import msm8998-common from lineage-19.1 (022df07)",
    },
    "libmmcamera_imx376k.so": {
        "source_relative_path": "proprietary/vendor/lib/libmmcamera_imx376k.so",
        "installed_paths": ("/vendor/lib/libmmcamera_imx376k.so",),
        "variant_stage_symlinks": (),
        "stock_sha256": "09fe1ec9061aafb42329db45edfd0e26a22152768c951e7204b5a95e4676e198",
        "known_dotfix_sha256": (),
        "baseline_commit": "becaa0af2688e001569bc584cc7bf0bd460a0c19",
        "baseline_subject": "Import msm8998-common from lineage-19.1 (022df07)",
    },
    "libmmcamera_imx398.so": {
        "source_relative_path": "proprietary/vendor/oneplus5/dumpling/lib/libmmcamera_imx398.so",
        "installed_paths": ("/vendor/lib/oneplus/dumpling/libmmcamera_imx398.so",),
        "variant_stage_symlinks": (
            {
                "path": "/vendor/oneplus/dumpling/lib/libmmcamera_imx398.so",
                "target": "/vendor/lib/oneplus/dumpling/libmmcamera_imx398.so",
            },
        ),
        "stock_sha256": "44471a4f15ea48a3c4a67a556ab5c9945d033421e75df6698eaf6ab8d751b581",
        "known_dotfix_sha256": (),
        "baseline_commit": "e96b23528662145f513a05ff9c85d6cca6188182",
        "baseline_subject": "msm8998-common: Import the OnePlus 5 and 5T variant blobs",
    },
}
EXPECTED_NAMES = tuple(EXPECTED_LIBRARIES)
CHEESEBURGER_IMX398_SOURCE = (
    "proprietary/vendor/oneplus5/cheeseburger/lib/libmmcamera_imx398.so"
)
CHEESEBURGER_IMX398_INSTALLED = (
    "/vendor/lib/oneplus/cheeseburger/libmmcamera_imx398.so"
)
CHEESEBURGER_IMX398_STAGE_SYMLINK = (
    "/vendor/oneplus/cheeseburger/lib/libmmcamera_imx398.so"
)
CHEESEBURGER_IMX398_SOURCE_EXCEPTIONS = frozenset({CHEESEBURGER_IMX398_SOURCE})
CHEESEBURGER_IMX398_INSTALLED_EXCEPTIONS = frozenset({
    CHEESEBURGER_IMX398_INSTALLED,
    CHEESEBURGER_IMX398_STAGE_SYMLINK,
})
ANCESTRY_ANCESTOR = "ancestor"
ANCESTRY_NOT_ANCESTOR = "not_ancestor"
ANCESTRY_UNVERIFIED = "unverified"


class ProvenanceError(ValueError):
    pass


class DuplicateKeyError(ProvenanceError):
    pass


def no_duplicate_keys(pairs):
    result = {}
    for key, value in pairs:
        if key in result:
            raise DuplicateKeyError(f"duplicate JSON key: {key}")
        result[key] = value
    return result


def load_json(path: Path):
    try:
        text = path.read_text(encoding="utf-8")
    except OSError as exc:
        raise ProvenanceError(f"cannot read manifest: {exc}") from exc
    try:
        return json.loads(text, object_pairs_hook=no_duplicate_keys)
    except (json.JSONDecodeError, DuplicateKeyError) as exc:
        raise ProvenanceError(f"malformed manifest JSON: {exc}") from exc


def safe_relative_path(value) -> bool:
    if not isinstance(value, str) or not value or "\\" in value:
        return False
    path = PurePosixPath(value)
    return (
        not path.is_absolute()
        and ".." not in path.parts
        and "." not in path.parts
        and str(path) == value
    )


def safe_vendor_path(value) -> bool:
    if not isinstance(value, str) or "\\" in value or ".." in value:
        return False
    path = PurePosixPath(value)
    return path.is_absolute() and str(path) == value and (
        value == "/vendor" or value.startswith("/vendor/")
    )


def validate_hash(value, label: str) -> None:
    if not isinstance(value, str) or SHA256_RE.fullmatch(value) is None:
        raise ProvenanceError(f"{label} must be a full lowercase 64-hex sha256")


def validate_document(document) -> None:
    if not isinstance(document, dict):
        raise ProvenanceError("manifest root must be an object")
    if set(document) != {"schema_version", "vendor_project", "dotfix_reference", "libraries"}:
        raise ProvenanceError("manifest has missing or extra top-level keys")
    if document["schema_version"] != SCHEMA_VERSION:
        raise ProvenanceError("manifest schema_version must be 1")
    if document["vendor_project"] != VENDOR_PROJECT:
        raise ProvenanceError("manifest vendor_project does not match the guarded project")
    reference = document["dotfix_reference"]
    if not isinstance(reference, dict) or set(reference) != {
        "commit", "subject", "must_not_be_ancestor_of_head"
    }:
        raise ProvenanceError("dotfix_reference is malformed")
    if (
        reference["commit"] != DOTFIX_COMMIT
        or reference["subject"] != DOTFIX_SUBJECT
        or reference["must_not_be_ancestor_of_head"] is not True
    ):
        raise ProvenanceError("dotfix_reference does not match the recorded commit")

    libraries = document["libraries"]
    if not isinstance(libraries, list) or len(libraries) != len(EXPECTED_LIBRARIES):
        raise ProvenanceError("manifest must contain exactly three guarded libraries")
    seen_names = set()
    seen_sources = set()
    seen_installed = set()
    seen_symlinks = set()
    for entry in libraries:
        if not isinstance(entry, dict):
            raise ProvenanceError("library entry must be an object")
        expected_keys = {
            "name", "source_relative_path", "installed_paths",
            "variant_stage_symlinks", "stock_sha256", "known_dotfix_sha256",
            "baseline_commit", "baseline_subject",
        }
        if set(entry) != expected_keys:
            raise ProvenanceError("library entry has missing or extra keys")
        name = entry["name"]
        if name not in EXPECTED_LIBRARIES:
            raise ProvenanceError(f"unexpected guarded library: {name}")
        if name in seen_names:
            raise ProvenanceError(f"duplicate guarded library: {name}")
        seen_names.add(name)
        expected = EXPECTED_LIBRARIES[name]
        source = entry["source_relative_path"]
        if not safe_relative_path(source):
            raise ProvenanceError(f"{name}: unsafe source_relative_path")
        if source in seen_sources:
            raise ProvenanceError(f"{name}: duplicate source_relative_path")
        seen_sources.add(source)
        if source != expected["source_relative_path"]:
            raise ProvenanceError(f"{name}: source_relative_path is not the guarded path")
        installed = entry["installed_paths"]
        if not isinstance(installed, list) or list(expected["installed_paths"]) != installed:
            raise ProvenanceError(f"{name}: installed_paths are not the guarded paths")
        for path in installed:
            if not safe_vendor_path(path):
                raise ProvenanceError(f"{name}: unsafe installed path")
            if path in seen_installed:
                raise ProvenanceError(f"{name}: duplicate installed path")
            seen_installed.add(path)
        symlinks = entry["variant_stage_symlinks"]
        expected_symlinks = list(expected["variant_stage_symlinks"])
        if not isinstance(symlinks, list) or expected_symlinks != symlinks:
            raise ProvenanceError(f"{name}: variant_stage_symlinks are not the guarded entries")
        for symlink in symlinks:
            if not isinstance(symlink, dict) or set(symlink) != {"path", "target"}:
                raise ProvenanceError(f"{name}: malformed variant stage symlink")
            if not safe_vendor_path(symlink["path"]) or not safe_vendor_path(symlink["target"]):
                raise ProvenanceError(f"{name}: unsafe variant stage symlink path")
            if symlink["path"] in seen_symlinks:
                raise ProvenanceError(f"{name}: duplicate variant stage symlink")
            seen_symlinks.add(symlink["path"])
            if symlink["target"] not in installed:
                raise ProvenanceError(f"{name}: variant symlink target is not an installed path")
        validate_hash(entry["stock_sha256"], f"{name}: stock_sha256")
        if entry["stock_sha256"] != expected["stock_sha256"]:
            raise ProvenanceError(f"{name}: stock_sha256 is not the guarded baseline")
        known = entry["known_dotfix_sha256"]
        if not isinstance(known, list):
            raise ProvenanceError(f"{name}: known_dotfix_sha256 must be a list")
        if list(expected["known_dotfix_sha256"]) != known:
            raise ProvenanceError(f"{name}: known_dotfix_sha256 is not the recorded diagnostic set")
        for digest in known:
            validate_hash(digest, f"{name}: known_dotfix_sha256")
            if digest == entry["stock_sha256"]:
                raise ProvenanceError(f"{name}: dotfix digest cannot be the stock digest")
        if entry["baseline_commit"] != expected["baseline_commit"]:
            raise ProvenanceError(f"{name}: baseline_commit is not the guarded reference")
        if entry["baseline_subject"] != expected["baseline_subject"]:
            raise ProvenanceError(f"{name}: baseline_subject is not the guarded reference")
    if seen_names != set(EXPECTED_LIBRARIES):
        raise ProvenanceError("guarded library set is incomplete")


def sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as handle:
        for chunk in iter(lambda: handle.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def path_is_within(base: Path, candidate: Path) -> bool:
    try:
        candidate.resolve().relative_to(base.resolve())
        return True
    except (OSError, ValueError):
        return False


def collect_manifest_projects(rom_root: Path) -> list[str]:
    repo_dir = rom_root / ".repo"
    manifest_root = repo_dir / "manifests"
    seen: set[Path] = set()
    projects: list[str] = []

    def visit(path: Path) -> None:
        try:
            resolved = path.resolve()
        except OSError:
            return
        if resolved in seen or not resolved.is_file():
            return
        seen.add(resolved)
        try:
            root = ET.parse(resolved).getroot()
        except (ET.ParseError, OSError) as exc:
            raise ProvenanceError(f"cannot parse manifest {path}: {exc}") from exc
        for include in root.findall("include"):
            name = include.attrib.get("name")
            if not name:
                continue
            for parent in (resolved.parent, manifest_root, repo_dir):
                candidate = parent / name
                if candidate.is_file():
                    visit(candidate)
                    break
        for project in root.findall("project"):
            value = project.attrib.get("path")
            if value:
                projects.append(value)

    visit(repo_dir / "manifest.xml")
    local_dir = repo_dir / "local_manifests"
    if local_dir.is_dir():
        for path in sorted(local_dir.glob("*.xml")):
            visit(path)
    if manifest_root.is_dir():
        for path in sorted(manifest_root.glob("*.xml")):
            visit(path)
        snippets = manifest_root / "snippets"
        if snippets.is_dir():
            for path in sorted(snippets.glob("*.xml")):
                visit(path)
    return projects


def git_output(repo: Path, *args: str):
    return subprocess.run(
        ["git", "-C", str(repo), *args],
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
    )


def classify_ancestry(object_exists: bool, shallow_result, ancestor_result):
    if not object_exists:
        return ANCESTRY_UNVERIFIED, "reference commit object is unavailable"
    if shallow_result.returncode != 0:
        return ANCESTRY_UNVERIFIED, (
            f"shallow-history check failed with exit {shallow_result.returncode}"
        )
    shallow = shallow_result.stdout.decode("utf-8", "replace").strip()
    if shallow != "false":
        return ANCESTRY_UNVERIFIED, (
            f"rev-parse --is-shallow-repository returned {shallow!r}, not 'false'"
        )
    if ancestor_result is None:
        return ANCESTRY_UNVERIFIED, "ancestry check was not run"
    if ancestor_result.returncode == 0:
        return ANCESTRY_ANCESTOR, "reference commit is in vendor HEAD ancestry"
    if ancestor_result.returncode == 1:
        return ANCESTRY_NOT_ANCESTOR, (
            "complete history confirms reference commit is not in vendor HEAD ancestry"
        )
    return ANCESTRY_UNVERIFIED, (
        f"ancestry check failed with exit {ancestor_result.returncode}"
    )


def dotfix_ancestry_decision(object_exists: bool, shallow_result, ancestor_result):
    state, detail = classify_ancestry(object_exists, shallow_result, ancestor_result)
    if state == ANCESTRY_NOT_ANCESTOR:
        return True, "dotfix commit is not in vendor HEAD ancestry"
    if state == ANCESTRY_ANCESTOR:
        return False, "dotfix commit is in vendor HEAD ancestry"
    return False, f"dotfix commit ancestry unverified: {detail}"


def check_git_provenance(repo: Path, document, checks: list[tuple[bool, str]]) -> None:
    head = git_output(repo, "rev-parse", "--verify", "HEAD^{commit}")
    if head.returncode != 0:
        checks.append((False, "vendor repository has a resolvable git HEAD"))
        return
    checks.append((True, "vendor repository has a resolvable git HEAD"))
    head_text = head.stdout.decode("utf-8", "replace").strip()
    shallow_result = git_output(repo, "rev-parse", "--is-shallow-repository")
    dotfix = document["dotfix_reference"]["commit"]
    dotfix_exists = git_output(repo, "cat-file", "-e", f"{dotfix}^{{commit}}").returncode == 0
    dotfix_ancestor = (
        git_output(repo, "merge-base", "--is-ancestor", dotfix, head_text)
        if dotfix_exists else None
    )
    passed, message = dotfix_ancestry_decision(
        dotfix_exists, shallow_result, dotfix_ancestor
    )
    checks.append((passed, message))
    for entry in document["libraries"]:
        name = entry["name"]
        relative = entry["source_relative_path"]
        baseline = entry["baseline_commit"]
        baseline_exists = (
            git_output(repo, "cat-file", "-e", f"{baseline}^{{commit}}").returncode == 0
        )
        baseline_ancestor = (
            git_output(repo, "merge-base", "--is-ancestor", baseline, head_text)
            if baseline_exists else None
        )
        state, detail = classify_ancestry(
            baseline_exists, shallow_result, baseline_ancestor
        )
        if state == ANCESTRY_ANCESTOR:
            checks.append((True, f"{name}: baseline commit is in vendor HEAD ancestry"))
        elif state == ANCESTRY_NOT_ANCESTOR:
            checks.append((False, f"{name}: baseline commit is not in vendor HEAD ancestry"))
        else:
            checks.append((False, f"{name}: baseline commit ancestry unverified: {detail}"))
        baseline_blob = git_output(repo, "show", f"{baseline}:{relative}")
        if baseline_blob.returncode == 0:
            digest = hashlib.sha256(baseline_blob.stdout).hexdigest()
            checks.append((
                digest == entry["stock_sha256"],
                f"{name}: baseline commit blob matches stock sha256",
            ))
        else:
            checks.append((False, f"{name}: baseline commit contains guarded source path"))
        head_blob = git_output(repo, "show", f"{head_text}:{relative}")
        if head_blob.returncode == 0:
            digest = hashlib.sha256(head_blob.stdout).hexdigest()
            checks.append((
                digest == entry["stock_sha256"],
                f"{name}: vendor HEAD blob matches stock sha256",
            ))
        else:
            checks.append((False, f"{name}: vendor HEAD contains guarded source path"))


def check_source_tree(
    rom_root: Path,
    document,
    checks: list[tuple[bool, str]],
    verify_git: bool = True,
) -> None:
    projects = collect_manifest_projects(rom_root)
    if VENDOR_PROJECT not in projects:
        checks.append((False, "manifest maps vendor/oneplus/msm8998-common"))
        return
    checks.append((True, "manifest maps vendor/oneplus/msm8998-common"))
    repo = rom_root / VENDOR_PROJECT
    if not repo.is_dir() or not path_is_within(rom_root, repo):
        checks.append((False, "manifest vendor repository exists inside ROM root"))
        return
    checks.append((True, "manifest vendor repository exists inside ROM root"))
    guarded_names = {entry["name"] for entry in document["libraries"]}
    expected_sources = {
        entry["source_relative_path"] for entry in document["libraries"]
    }
    for entry in document["libraries"]:
        name = entry["name"]
        relative = entry["source_relative_path"]
        source = repo / relative
        if not safe_relative_path(relative) or not path_is_within(repo, source):
            checks.append((False, f"{name}: source path stays inside vendor repository"))
            continue
        if not os.path.lexists(source):
            checks.append((False, f"{name}: guarded source file exists"))
            continue
        st = os.lstat(source)
        if not stat.S_ISREG(st.st_mode):
            checks.append((False, f"{name}: guarded source file is a regular file"))
            continue
        digest = sha256_file(source)
        if digest in entry["known_dotfix_sha256"]:
            checks.append((False, f"{name}: guarded source is not a known dotfix blob"))
        elif digest != entry["stock_sha256"]:
            checks.append((False, f"{name}: guarded source matches stock sha256"))
        else:
            checks.append((True, f"{name}: guarded source matches stock sha256"))
    unaccounted: list[str] = []
    for dirpath, dirnames, filenames in os.walk(repo):
        dirnames[:] = [name for name in dirnames if name != ".git"]
        for filename in filenames:
            if filename not in guarded_names:
                continue
            relative = (
                Path(dirpath, filename).relative_to(repo).as_posix()
            )
            if relative in CHEESEBURGER_IMX398_SOURCE_EXCEPTIONS:
                continue
            if relative not in expected_sources:
                unaccounted.append(f"{VENDOR_PROJECT}/{relative}")
    checks.append((
        not unaccounted,
        "no unaccounted guarded sensor library copies in vendor repository"
        + (f": {', '.join(sorted(unaccounted))}" if unaccounted else ""),
    ))
    if verify_git:
        check_git_provenance(repo, document, checks)


def installed_candidate(product_out: Path, vendor_path: str) -> Path:
    return product_out / vendor_path.lstrip("/")


def check_product_out(
    product_out: Path,
    document,
    checks: list[tuple[bool, str]],
) -> None:
    if not product_out.is_dir():
        checks.append((False, "product-out directory exists"))
        return
    checks.append((True, "product-out directory exists"))
    guarded_names = {entry["name"] for entry in document["libraries"]}
    accounted: set[str] = set()
    for entry in document["libraries"]:
        name = entry["name"]
        if not entry["installed_paths"]:
            checks.append((False, f"{name}: installed path declared"))
            continue
        for installed in entry["installed_paths"]:
            candidate = installed_candidate(product_out, installed)
            if not safe_vendor_path(installed) or not path_is_within(product_out, candidate):
                checks.append((False, f"{name}: installed path stays inside product-out"))
                continue
            if not os.path.lexists(candidate):
                checks.append((False, f"{name}: installed file exists at {installed}"))
                continue
            st = os.lstat(candidate)
            if not stat.S_ISREG(st.st_mode):
                checks.append((False, f"{name}: installed location is a regular file at {installed}"))
                continue
            digest = sha256_file(candidate)
            if digest in entry["known_dotfix_sha256"]:
                checks.append((False, f"{name}: installed blob is not a known dotfix blob at {installed}"))
            elif digest != entry["stock_sha256"]:
                checks.append((False, f"{name}: installed blob matches stock sha256 at {installed}"))
            else:
                checks.append((True, f"{name}: installed blob matches stock sha256 at {installed}"))
            accounted.add(installed)
        for symlink in entry["variant_stage_symlinks"]:
            link_path = symlink["path"]
            target = symlink["target"]
            candidate = installed_candidate(product_out, link_path)
            accounted.add(link_path)
            if (
                not safe_vendor_path(link_path)
                or not safe_vendor_path(target)
                or not path_is_within(product_out, candidate.parent)
            ):
                checks.append((False, f"{name}: variant stage symlink stays inside product-out"))
                continue
            if not os.path.lexists(candidate):
                checks.append((False, f"{name}: variant stage symlink exists at {link_path}"))
                continue
            if not os.path.islink(candidate):
                checks.append((False, f"{name}: variant stage entry is a symlink at {link_path}"))
                continue
            actual_target = os.readlink(candidate)
            if actual_target != target:
                checks.append((
                    False,
                    f"{name}: variant stage symlink target is {target} at {link_path}",
                ))
            elif target not in entry["installed_paths"]:
                checks.append((False, f"{name}: variant stage symlink targets an installed path"))
            else:
                checks.append((
                    True,
                    f"{name}: variant stage symlink targets {target} at {link_path}",
                ))
    unaccounted: list[str] = []
    for partition in ("vendor", "system"):
        base = product_out / partition
        if not base.is_dir():
            continue
        for dirpath, dirnames, filenames in os.walk(base):
            for filename in filenames:
                if filename not in guarded_names:
                    continue
                relative = "/" + Path(dirpath, filename).relative_to(product_out).as_posix()
                if relative in CHEESEBURGER_IMX398_INSTALLED_EXCEPTIONS:
                    continue
                if relative not in accounted:
                    unaccounted.append(relative)
    checks.append((
        not unaccounted,
        "no unaccounted guarded sensor library files in installed partitions"
        + (f": {', '.join(sorted(unaccounted))}" if unaccounted else ""),
    ))


def report(checks: list[tuple[bool, str]]) -> int:
    failures = 0
    for passed, message in checks:
        print(f"{'PASS' if passed else 'FAIL'} {message}")
        if not passed:
            failures += 1
    if failures:
        print(f"{failures} failed")
        return 1
    print("ALL PASS")
    return 0


def manifest_path() -> Path:
    return Path(__file__).resolve().with_name("camera_blob_provenance.json")


def _test_duplicate_json():
    try:
        json.loads('{"a": 1, "a": 2}', object_pairs_hook=no_duplicate_keys)
    except DuplicateKeyError:
        return True
    return False


def _test_malformed_json():
    try:
        json.loads('{"a":', object_pairs_hook=no_duplicate_keys)
    except json.JSONDecodeError:
        return True
    return False


def _git_result(returncode: int, stdout: bytes = b""):
    return subprocess.CompletedProcess(["git"], returncode, stdout, b"")


def run_self_test() -> int:
    base = load_json(manifest_path())
    validate_document(base)

    def invalid_case(mutate) -> bool:
        document = copy.deepcopy(base)
        mutate(document)
        try:
            validate_document(document)
        except ProvenanceError:
            return True
        return False

    cases: list[tuple[str, bool]] = [
        ("accepts the guarded stock manifest", True),
        ("rejects abbreviated sha256", invalid_case(
            lambda d: d["libraries"][0].__setitem__("stock_sha256", d["libraries"][0]["stock_sha256"][:40])
        )),
        ("rejects malformed sha256", invalid_case(
            lambda d: d["libraries"][0].__setitem__("stock_sha256", "z" * 64)
        )),
        ("rejects uppercase sha256", invalid_case(
            lambda d: d["libraries"][0].__setitem__("stock_sha256", d["libraries"][0]["stock_sha256"].upper())
        )),
        ("rejects unexpected digest", invalid_case(
            lambda d: d["libraries"][0].__setitem__("stock_sha256", "0" * 64)
        )),
        ("rejects dotfix digest as stock", invalid_case(
            lambda d: d["libraries"][0].__setitem__("stock_sha256", d["libraries"][0]["known_dotfix_sha256"][0])
        )),
        ("rejects duplicate library", invalid_case(
            lambda d: d["libraries"].append(copy.deepcopy(d["libraries"][0]))
        )),
        ("rejects duplicate source path", invalid_case(
            lambda d: d["libraries"][1].__setitem__("source_relative_path", d["libraries"][0]["source_relative_path"])
        )),
        ("rejects missing library", invalid_case(
            lambda d: d["libraries"].pop()
        )),
        ("rejects unexpected library", invalid_case(
            lambda d: d["libraries"][0].__setitem__("name", "libmmcamera_other.so")
        )),
        ("rejects path escape in source path", invalid_case(
            lambda d: d["libraries"][0].__setitem__("source_relative_path", "../escape.so")
        )),
        ("rejects path escape in installed path", invalid_case(
            lambda d: d["libraries"][0].__setitem__("installed_paths", ["/vendor/../lib/libmmcamera_imx371.so"])
        )),
        ("rejects duplicate installed path", invalid_case(
            lambda d: d["libraries"][0].__setitem__("installed_paths", [
                "/vendor/lib/libmmcamera_imx371.so", "/vendor/lib/libmmcamera_imx371.so"
            ])
        )),
        ("rejects malformed stage symlink", invalid_case(
            lambda d: d["libraries"][2]["variant_stage_symlinks"][0].__setitem__("target", "/vendor/../escape.so")
        )),
        ("rejects missing manifest field", invalid_case(
            lambda d: d["libraries"][0].pop("baseline_commit")
        )),
        ("rejects duplicate JSON keys", _test_duplicate_json()),
        ("rejects malformed JSON", _test_malformed_json()),
        ("git ancestry accepts available object with complete history and exit 1",
         dotfix_ancestry_decision(True, _git_result(0, b"false\n"), _git_result(1))[0]),
        ("git ancestry rejects exit 0 ancestor result",
         not dotfix_ancestry_decision(True, _git_result(0, b"false\n"), _git_result(0))[0]),
        ("git ancestry rejects unavailable object",
         not dotfix_ancestry_decision(False, _git_result(0, b"false\n"), _git_result(1))[0]),
        ("git ancestry rejects shallow history",
         not dotfix_ancestry_decision(True, _git_result(0, b"true\n"), _git_result(1))[0]),
        ("git ancestry rejects exit 128",
         not dotfix_ancestry_decision(True, _git_result(0, b"false\n"), _git_result(128))[0]),
        ("git ancestry rejects failed shallow-history check",
         not dotfix_ancestry_decision(True, _git_result(128), _git_result(1))[0]),
    ]

    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        source_root = root / "source"
        repo = source_root / VENDOR_PROJECT
        local_manifest = source_root / ".repo/local_manifests/roomservice.xml"
        local_manifest.parent.mkdir(parents=True)
        local_manifest.write_text(
            '<manifest><project path="vendor/oneplus/msm8998-common" name="vendor"/></manifest>\n',
            encoding="utf-8",
        )
        fixture = {
            "schema_version": 1,
            "vendor_project": VENDOR_PROJECT,
            "dotfix_reference": base["dotfix_reference"],
            "libraries": [],
        }
        for index, name in enumerate(EXPECTED_NAMES):
            content = f"stock-fixture-{index}\n".encode()
            digest = hashlib.sha256(content).hexdigest()
            entry = copy.deepcopy(EXPECTED_LIBRARIES[name])
            entry["name"] = name
            entry["installed_paths"] = list(entry["installed_paths"])
            entry["variant_stage_symlinks"] = list(entry["variant_stage_symlinks"])
            entry["stock_sha256"] = digest
            entry["known_dotfix_sha256"] = []
            fixture["libraries"].append(entry)
            source = repo / entry["source_relative_path"]
            source.parent.mkdir(parents=True, exist_ok=True)
            source.write_bytes(content)
        source_checks: list[tuple[bool, str]] = []
        check_source_tree(source_root, fixture, source_checks, verify_git=False)
        cases.append(("accepts fixture source tree with valid manifest and hashes",
                      all(passed for passed, _ in source_checks)))

        unaccounted = repo / "proprietary/vendor/lib/unaccounted"
        unaccounted.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(
            repo / fixture["libraries"][0]["source_relative_path"],
            unaccounted / "libmmcamera_imx371.so",
        )
        bad_source_checks: list[tuple[bool, str]] = []
        check_source_tree(source_root, fixture, bad_source_checks, verify_git=False)
        cases.append(("rejects unaccounted source copy",
                      any(not passed for passed, _ in bad_source_checks)))
        (unaccounted / "libmmcamera_imx371.so").unlink()
        (repo / fixture["libraries"][0]["source_relative_path"]).write_bytes(b"replacement\n")
        bad_hash_checks: list[tuple[bool, str]] = []
        check_source_tree(source_root, fixture, bad_hash_checks, verify_git=False)
        cases.append(("rejects replaced source digest",
                      any(not passed for passed, _ in bad_hash_checks)))
        (repo / fixture["libraries"][0]["source_relative_path"]).write_bytes(b"stock-fixture-0\n")

        cheeseburger_source = repo / CHEESEBURGER_IMX398_SOURCE
        cheeseburger_source.parent.mkdir(parents=True, exist_ok=True)
        cheeseburger_source.write_bytes(b"cheeseburger-imx398\n")
        cheeseburger_source_checks: list[tuple[bool, str]] = []
        check_source_tree(source_root, fixture, cheeseburger_source_checks, verify_git=False)
        cases.append(("accepts verified cheeseburger IMX398 source exception",
                      all(passed for passed, _ in cheeseburger_source_checks)))
        for bad_name in ("libmmcamera_imx371.so", "libmmcamera_imx376k.so"):
            bad_source = cheeseburger_source.parent / bad_name
            bad_source.write_bytes(b"unexpected\n")
            bad_source_checks: list[tuple[bool, str]] = []
            check_source_tree(source_root, fixture, bad_source_checks, verify_git=False)
            cases.append((f"rejects unexpected cheeseburger {bad_name} source",
                          any(not passed for passed, _ in bad_source_checks)))
            bad_source.unlink()
        extra_cheeseburger_source = (
            cheeseburger_source.parent / "extra" / "libmmcamera_imx398.so"
        )
        extra_cheeseburger_source.parent.mkdir(parents=True)
        extra_cheeseburger_source.write_bytes(b"unexpected extra\n")
        extra_cheeseburger_source_checks: list[tuple[bool, str]] = []
        check_source_tree(source_root, fixture, extra_cheeseburger_source_checks, verify_git=False)
        cases.append(("rejects additional cheeseburger IMX398 source copy outside exact exception",
                      any(not passed for passed, _ in extra_cheeseburger_source_checks)))
        extra_cheeseburger_source.unlink()
        extra_cheeseburger_source.parent.rmdir()

        product_out = root / "product_out"
        for entry in fixture["libraries"]:
            content = f"stock-fixture-{EXPECTED_NAMES.index(entry['name'])}\n".encode()
            for installed in entry["installed_paths"]:
                candidate = installed_candidate(product_out, installed)
                candidate.parent.mkdir(parents=True, exist_ok=True)
                candidate.write_bytes(content)
            for symlink in entry["variant_stage_symlinks"]:
                candidate = installed_candidate(product_out, symlink["path"])
                candidate.parent.mkdir(parents=True, exist_ok=True)
                candidate.symlink_to(symlink["target"])
        product_checks: list[tuple[bool, str]] = []
        check_product_out(product_out, fixture, product_checks)
        cases.append(("accepts fixture product-out with installed blobs and stage symlink",
                      all(passed for passed, _ in product_checks)))

        cheeseburger_installed = installed_candidate(
            product_out, CHEESEBURGER_IMX398_INSTALLED
        )
        cheeseburger_installed.parent.mkdir(parents=True, exist_ok=True)
        cheeseburger_installed.write_bytes(b"cheeseburger-imx398\n")
        cheeseburger_stage = installed_candidate(
            product_out, CHEESEBURGER_IMX398_STAGE_SYMLINK
        )
        cheeseburger_stage.parent.mkdir(parents=True, exist_ok=True)
        cheeseburger_stage.symlink_to(CHEESEBURGER_IMX398_INSTALLED)
        cheeseburger_product_checks: list[tuple[bool, str]] = []
        check_product_out(product_out, fixture, cheeseburger_product_checks)
        cases.append(("accepts verified cheeseburger IMX398 installed file and stage symlink",
                      all(passed for passed, _ in cheeseburger_product_checks)))
        for bad_name in ("libmmcamera_imx371.so", "libmmcamera_imx376k.so"):
            for label, bad_path in (
                ("installed", f"/vendor/lib/oneplus/cheeseburger/{bad_name}"),
                ("staged", f"/vendor/oneplus/cheeseburger/lib/{bad_name}"),
            ):
                bad_product = installed_candidate(product_out, bad_path)
                bad_product.parent.mkdir(parents=True, exist_ok=True)
                bad_product.write_bytes(b"unexpected\n")
                bad_product_checks: list[tuple[bool, str]] = []
                check_product_out(product_out, fixture, bad_product_checks)
                cases.append((f"rejects unexpected cheeseburger {bad_name} {label} copy",
                              any(not passed for passed, _ in bad_product_checks)))
                bad_product.unlink()
        extra_cheeseburger_product = installed_candidate(
            product_out, "/vendor/lib/oneplus/cheeseburger/extra/libmmcamera_imx398.so"
        )
        extra_cheeseburger_product.parent.mkdir(parents=True, exist_ok=True)
        extra_cheeseburger_product.write_bytes(b"unexpected extra\n")
        extra_cheeseburger_product_checks: list[tuple[bool, str]] = []
        check_product_out(product_out, fixture, extra_cheeseburger_product_checks)
        cases.append(("rejects additional cheeseburger IMX398 product-out copy outside exact exception",
                      any(not passed for passed, _ in extra_cheeseburger_product_checks)))
        extra_cheeseburger_product.unlink()

        extra = installed_candidate(product_out, "/vendor/lib/hw/libmmcamera_imx371.so")
        extra.parent.mkdir(parents=True, exist_ok=True)
        extra.write_bytes(b"extra\n")
        bad_product_checks: list[tuple[bool, str]] = []
        check_product_out(product_out, fixture, bad_product_checks)
        cases.append(("rejects unaccounted product-out replacement",
                      any(not passed for passed, _ in bad_product_checks)))
        extra.unlink()

        stage = installed_candidate(product_out, "/vendor/oneplus/dumpling/lib/libmmcamera_imx398.so")
        stage.unlink()
        stage.symlink_to("/vendor/lib/oneplus/dumpling/wrong.so")
        bad_symlink_checks: list[tuple[bool, str]] = []
        check_product_out(product_out, fixture, bad_symlink_checks)
        cases.append(("rejects wrong variant stage symlink target",
                      any(not passed for passed, _ in bad_symlink_checks)))
        stage.unlink()
        stage.symlink_to("/vendor/lib/oneplus/dumpling/libmmcamera_imx398.so")

        installed = installed_candidate(
            product_out, "/vendor/lib/libmmcamera_imx371.so"
        )
        installed.write_bytes(b"wrong\n")
        bad_digest_checks: list[tuple[bool, str]] = []
        check_product_out(product_out, fixture, bad_digest_checks)
        cases.append(("rejects wrong installed product-out digest",
                      any(not passed for passed, _ in bad_digest_checks)))

    failures = 0
    for name, passed in cases:
        print(f"{'PASS' if passed else 'FAIL'} {name}")
        if not passed:
            failures += 1
    if failures:
        print(f"{failures} failed")
        return 1
    print("ALL PASS")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--rom-root", type=Path)
    parser.add_argument("--product-out", type=Path)
    parser.add_argument("--self-test", action="store_true")
    args = parser.parse_args()
    if args.self_test:
        return run_self_test()
    if (args.rom_root is None) == (args.product_out is None):
        parser.error("specify exactly one of --rom-root or --product-out, or --self-test")
    try:
        document = load_json(manifest_path())
        validate_document(document)
    except ProvenanceError as exc:
        print(f"FAIL {exc}")
        return 1
    checks: list[tuple[bool, str]] = []
    if args.rom_root is not None:
        check_source_tree(args.rom_root, document, checks)
    else:
        check_product_out(args.product_out, document, checks)
    return report(checks)


if __name__ == "__main__":
    sys.exit(main())
