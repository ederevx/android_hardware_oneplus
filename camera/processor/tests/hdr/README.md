# OpCamera HDR ABI fixture (Phase 1.1)

Diagnostic-only, 32-bit vendor-domain fixture for the OnePlus 5/5T HDR vendor
libraries. It does not open a camera, process real captures, change product
packaging, or enable any production HDR route. Host tests validate the
project-owned ABI description and policy logic without loading vendor code.

## Evidence states

- `ELF_VERIFIED`: exported symbol, type, address, or file hash observed in the
  pinned vendor corpus.
- `CALLSITE_OBSERVED`: argument/offset usage observed in disassembly or
  decompilation; not a recovered proprietary declaration.
- `FIXTURE_CANDIDATE`: project-owned layout or call shape exercised only by
  this fixture.
- `DEVICE_CONFIRMED`: observed in a device run with the approved execution
  context.
- `REJECTED`: falsified by a fixture or host test.

Static assertions verify project-owned layouts only; they do not promote a
candidate to `DEVICE_CONFIRMED`.

## Pinned corpus

Paths are under
`vendor/oneplus/msm8998-common/proprietary/vendor/` in the tree; verify the
same hashes on the running device before reading results.

| File | SHA-256 | State |
|---|---|---|
| `lib/libopcamera_native_modules.so` | `af31ff17eface3edfa9768ae841a3367a354472e944935c7c5db5ce294dd9a90` | ELF_VERIFIED |
| `lib/libarcsoft_hdr_denoise_api.so` | `38876378ea626de311e9f71b4c6789903e37246033b631ed8b4390608e3e2ec9` | ELF_VERIFIED |
| `lib/libVDHDRAPI.so` | `30ca7de7beeb5596afb4e3578182b344bf1a5dbb9b7b735d51518a30c7356fbb` | ELF_VERIFIED |
| `etc/camera/ashdr/iso617_4608x3456.ncf` | `230f0bdf1a9fce04c17560f642274d99afc6b3d9fd219e8b60d75a8d29e92dca` | ELF_VERIFIED |
| `etc/camera/ashdr/ncf_pack_imx371.ncf` | `3a8a697555ca202c0eb911c856a02b7cfe0c1885e5252fe314cda489bef9f676` | ELF_VERIFIED |
| `etc/camera/ashdr/ncf_pack.ncf` | `d174dce2f1c88fa173e3393989be9c8ba4029223cc53348d723e58eefbc40c95` | ELF_VERIFIED |
| `etc/camera/ashdr/ncf_pack_imx398.ncf` | absent in inspected tree corpus | ELF_VERIFIED absent |

The native module exports the wrapper entry points and module initializers.
`do_hdr`/`do_vdhdr` take a job context, an output descriptor and a
pointer-shaped third argument; the third argument is passed as a null-gated
opaque context in this fixture, never as an integer mode. ArcSoft
`hdrApi*` names are ELF `OBJECT` symbols in the native module; the executable
functions are resolved from `libarcsoft_hdr_denoise_api.so`. Visidon symbols
are resolved from `libVDHDRAPI.so`.

NCF policy is fixture-owned and fail-closed: the rear sensor-pack route
requires the exact `ncf_pack_imx398.ncf` path and an approved pin. Since the
inspected corpus has no such file and no approved pin, rear sensor-pack
processing reports unavailable; `iso617-control` is an explicitly labelled
diagnostic control only and never qualifies the missing pack route.

## Layout/call candidates

`camera/processor/jni/include/op_hdr_abi.h` holds fixed-width, pointer-free
descriptors and the versioned `RequestV1`. `hdr_fixture.cpp` validates request
geometry, sensor bytes, pins, calibration selection and resource acceptance
without vendor linkage. `hdr_vendor.cpp` owns the 32-bit loader, symbol
provenance checks, guarded probe records and per-stage results.

Initial candidate profile: 4608x3456, 3 NV21 frames, 8-byte sensor names
`imx398` (rear) and `imx371` (front), contiguous 4608x3456 Y plus 4608x1728
interleaved chroma. 3840x2160 is rejected before allocation and is never
downscaled. Unknown region fields are zero for the initial no-face profile.
The request format (`0x1001`) is project-owned and distinct from the
descriptor selector (`0`/`1`) and ArcSoft image format selector
(`0x802`/`0x801`); `FormatPolicy::Resolve` keeps those namespaces separate.
Rear descriptor order is dark/light/reference `{0,2,1}`; front order is
`{0,1,2}` and remains independently qualified.

Current capability gates (fail-closed):

- `inventory`, `validate` and `ncf` do not call vendor exports and remain
  usable for preliminary shell checks; debug dump properties must be readable
  and disabled before the fixture loads vendor libraries.
- Processing is unavailable until an approved vendor-domain execution context
  is supplied. `kApprovedVendorContext` in `hdr_fixture.h` is intentionally
  empty and there is no command-line override; processing cases report
  `wrong_domain` before loading vendor code in shell or unapproved contexts.
- `arc-process` returns `unknown_abi` before loading. Direct `hdrApiProcess`
  remains blocked until the fourth-argument parameter graph is complete.
- `vd-defaults` and `vd-process` return `unknown_abi` before loading. Direct
  Visidon calls remain disabled until the compiled ARM call sequence and
  pixel-buffer argument shapes are inspected.
- `arc-detect` is a candidate direct probe using guarded image/count/shot
  records and the prepared reference frame (never the output poison); it is
  gated by the approved context and preserves the raw return status.
- `init` observes module initialization in the disposable child, validates
  that module callbacks map into the verified native module, and does not
  invoke the unresolved release callback; it reports `evidence_missing`.
- `wrapper` and `lifecycle` call the wrapper in a disposable child and report
  explicit completion evidence. A void wrapper return does not establish
  processing success, worker quiescence, or ownership release, so those cases
  report `evidence_missing` (exit 9) even when output bytes changed. Lifecycle
  still reports the 100-iteration resource and loader ledger measurements for
  follow-up, but cannot pass qualification while completion evidence is
  missing.

## Build and verification

Publish the audited, dependency-complete commits before compiling either the
host tests or the Android target. Host tests use a clean, locked Makefile and
no vendor code:

```bash
cd hardware/oneplus
make -C camera/processor/tests test
make -C camera/processor/tests clean
```

Build the diagnostic target through the maintained script in the default
`out/` tree (after the audit commits are published):

```bash
cd /home/ederevx/roms/infinity-17-4-19
unset OUT_DIR OUT_DIR_COMMON_BASE
~/scripts/build_infinity -d oneplus5 -t user \
    -i clean-opcamera_hdr_abi_smoke_32
~/scripts/build_infinity -d oneplus5 -t user \
    -i opcamera_hdr_abi_smoke
```

Do not run `-i clean` (global clean) or override `OUT_DIR`. Before the first
build verify no fixture objects exist; after the build verify each fixture
object was produced from the current sources:

```bash
find out -path '*opcamera_hdr_abi_smoke*' \
    \( -name 'hdr_fixture.o' -o -name 'hdr_vendor.o' -o -name 'hdr_smoke.o' \)
find out -path '*opcamera_hdr_abi_smoke*' -name 'hdr_fixture.o' \
    -newer hardware/oneplus/camera/processor/tests/hdr/hdr_fixture.cpp
find out -path '*opcamera_hdr_abi_smoke*' -name 'hdr_smoke.o' \
    -newer hardware/oneplus/camera/processor/tests/hdr/hdr_smoke.cpp
```

The object search must list all three objects and each `-newer` check must
print the matching object. Inspect the built binary with
`readelf`/`llvm-objdump`; the module must be ELF32 ARM with no direct
proprietary `DT_NEEDED` entries.

Host test invocation is the locked Makefile at
`hardware/oneplus/camera/processor/tests/Makefile`: from the ROM root run
`make -C hardware/oneplus/camera/processor/tests test`, or from the
`hardware/oneplus` repo root run `make -C camera/processor/tests test`. It
builds and runs `hdr_fixture_test` (46 host cases) together with the other
fixture tests.

## Device matrix (Windows-side qualification)

The fixture binary is installed by the diagnostic target as a vendor 32-bit
`cc_test`; run it directly with a case and options, for example:

```bash
adb shell /data/nativetest/vendor/opcamera_hdr_abi_smoke \
    --case validate --camera rear --sensor imx398 --width 3840 --height 2160
adb shell /data/nativetest/vendor/opcamera_hdr_abi_smoke \
    --case ncf --camera rear --sensor imx398
```

(If the device tree uses a different vendor test directory, locate the
installed binary under `/data/nativetest*/` and invoke it directly; the CLI is
`--case <name> [--camera rear|front] [--sensor imx398|imx371]
[--width N --height N] [--iterations N] [--timeout-seconds N]
[--seed N] [--calibration sensor-pack|iso617-control|not-applicable]`.)

Every emitted line is a JSON object; validate captures before parsing results:

```bash
adb shell /data/nativetest/vendor/opcamera_hdr_abi_smoke --case inventory \
    | python3 -c 'import sys,json; [json.loads(line) for line in sys.stdin]'
```

Run from the approved vendor-domain context once `kApprovedVendorContext` is
filled from device qualification; a shell run is preliminary and may only
pass non-processing inventory/validate/ncf checks. All processing cases
default to 4608x3456 and one in-flight job; `lifecycle` requires exactly 100
iterations. The parent supervisor kills on timeout and reaps with a bounded
wait; no teardown, `dlclose`, `free` or `munmap` is requested while
processing may still be active.

| Order | Case | Current required outcome |
|---:|---|---|
| 1 | `inventory` | Identity, SELinux context, library/NCF hashes and inodes, debug props, symbols; shell permitted; fails closed if props unreadable/enabled |
| 2 | `validate --camera rear --sensor imx398 --width 3840 --height 2160` | exit 3, unsupported resolution, zero vendor calls |
| 3 | `validate --camera front --sensor imx371 --width 3840 --height 2160` | exit 3, unsupported resolution |
| 4 | `validate --camera rear --sensor imx398` | exit 0, geometry accepted |
| 5 | `validate --camera front --sensor imx371` | exit 0, geometry accepted |
| 6 | `ncf --camera rear --sensor imx398` | missing pack rejected, no fallback, requested path vs vendor-open evidence, zero vendor calls |
| 7 | `ncf --camera front --sensor imx371` | front pack inventory; Visidon consumption `not_observed` |
| 8 | `init --camera rear` | initialization observed in disposable child; release not called; `evidence_missing` (exit 9) until release ABI resolved |
| 9 | `init --camera front` | same as order 8 |
| 10 | `arc-detect --camera rear` | `wrong_domain` (exit 5) in shell; in approved context gated guarded exposure list, raw return and count |
| 11 | `arc-process --camera rear` | explicit `unknown_abi` before loading until parameter graph is complete |
| 12 | `wrapper --camera rear --sensor imx398 --calibration iso617-control` | `wrong_domain` (exit 5) in shell; in approved context controlled rear wrapper call and output observation, exit 9 `evidence_missing` until completion evidence exists |
| 13 | `vd-defaults --camera front` | explicit `unknown_abi` before loading until compiled ARM call sequence is inspected |
| 14 | `vd-process --camera front --sensor imx371` | explicit `unknown_abi` before loading; per-stage masks remain zero |
| 15 | `wrapper --camera front --sensor imx371` | required front wrapper call; same wrong-domain/completion-evidence gate as order 12 |
| 16 | `lifecycle --camera rear --iterations 100 --calibration iso617-control` | `wrong_domain` (exit 5) in shell before the loop; in approved context 100-iteration resource/loader ledger report, exit 9 `evidence_missing` until completion evidence exists |
| 17 | `lifecycle --camera front --iterations 100` | same wrong-domain/completion-evidence gate as order 16 |

The fixture emits one unbuffered JSON record per result and per lifecycle
iteration, with heartbeats while a child is alive. Rear sensor-pack positive
qualification remains unavailable until an approved calibration pin exists;
front worst-case memory budget is 350,355,456 bytes and is checked before
allocation. Separate device evidence is still required for the mandatory
front camera capability and manual-bracket run.
