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
| `etc/camera/ashdr/ncf_pack.ncf` | `d174dce2f1c88fa173e3393989be9c8ba4029223cc53348d723e58eefbc40c95` | ELF_VERIFIED (legacy interface copy only; not read by ArcSoft HDR) |
| `etc/camera/ashdr/ncf_pack_imx398.ncf` | absent in inspected tree corpus | ELF_VERIFIED absent |

The native module exports the wrapper entry points (`do_hdr`, `do_vdhdr`) and
route-specific initializers (`init_op_hdr_module`,
`init_op_vdhdr_module`). `do_hdr`/`do_vdhdr` take a job context, an output
descriptor and a non-null pointer-shaped third argument; the fixture passes a
guarded live opaque context, never null or an integer mode. ArcSoft `hdrApi*`
names are ELF `OBJECT` symbols in the native module; the executable functions
`hdrApiInit`, `hdrApiParameterDetect`, `hdrApiProcess` and `hdrApiUninit` are
resolved from `libarcsoft_hdr_denoise_api.so` and use the observed detection
argument sequence `-3, 3, 1`. Visidon symbols
`VDHDRGetDefaultParams`, `VDInitializeHDRWithCores`, `VDHDR_AddFrame`,
`VDHDR_SetFaceProcessingReferenceFrameMode`, `VDHDR_Process` and `VDReleaseHDR`
are resolved from `libVDHDRAPI.so`. The module release callback is the second
word of the returned module record; its calling convention remains unresolved
and is observed by provenance only, never invoked.

Stock ArcSoft HDR NCF selection was observed in
`libopcamera_native_modules.so`: the per-sensor table marks `imx398`,
`imx519` and `imx371` with `nfc=1` (`imx376k` is `0`). When `nfc=1`, an ISO
value of zero reads `/vendor/etc/camera/ashdr/iso617_4608x3456.ncf`; a nonzero
ISO tries `/vendor/etc/camera/ashdr/ncf_pack_%s.ncf` using the 8-byte sensor
name and falls back to `iso617_4608x3456.ncf` when the sensor pack cannot be
opened. The generic `ncf_pack.ncf` is referenced only by the legacy
`libmmcamera_interface` `/data/misc/camera/ashdr` bootstrap, never by this
ArcSoft HDR path.

Fixture NCF policy is fail-closed while matching that fallback: rear
`sensor-pack` requests `ncf_pack_imx398.ncf`, and because the inspected stock
corpus has no such file it resolves the verified, hash-pinned
`iso617_4608x3456.ncf` fallback and reports `fallback_used:true`. An existing
unpinned `ncf_pack_imx398.ncf` is still rejected; missing both files fails
closed. `iso617-control` models the vendor ISO-zero selection directly. No
calibration pack is invented or bundled.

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
  usable for preliminary shell checks. Before the fixture loads vendor
  libraries, debug dump properties must be readable and disabled: the
  property service is checked through a required control property
  (`ro.build.version.sdk`), each dump property is read with
  `__system_property_find`/`__system_property_read_callback`, absence is
  treated as disabled, and unreadable/overflowing properties report
  `evidence_missing`.
- Vendor execution (processing and initialization) requires the device-measured
  adb shell identity `u:r:shell:s0`, pinned in `hdr_fixture.h` as
  `kApprovedVendorContext`; there is no command-line or environment override.
  The production OpCameraProcessor runs in its app-specific `opcamera_processor`
  domain, which this standalone adb-executed fixture does not reproduce. Processing and `init` report `wrong_domain` before loading vendor
  code in any other context.
- `arc-process` returns `unknown_abi` before loading. Decompilation now shows
  `hdrApiInit(&engine, 1, unknown_arg)` and
  `hdrApiProcess(engine, &count, &image0, &result_ptr)` with a vendor-allocated
  result freed by `MMemFree`; direct processing remains blocked until the
  `hdrApiInit` third argument and result ownership are complete.
- `vd-defaults` runs the common `RequestValidator` preflight before any
  environment, loader or vendor call, then calls the disassembled
  `VDHDRGetDefaultParams(&config0x3c, width, height)` shape through a guarded
  sentinel-prefilled record after opening the front route library. It reports
  the observed write mask (`0x7fbf`), unresolved mask (`0x0040`), and validates
  width/height/frame-count against the requested dimensions and
  `abi::kFrameCount`; mask extraction is shared through
  `VisidonDefaultsPolicy::Observe`. A sentinel value written explicitly would
  be indistinguishable from an unwritten word, but the pinned candidate
  values are known. `vd-process` still returns `unknown_abi` before loading
  until the direct Visidon stage success semantics (including the observed
  `VDHDR_Process=2` return) are qualified.
- `wrapper` and `lifecycle` record thread-count restoration as diagnostic
  telemetry only; it never establishes worker quiescence or ownership release.
  `CompletionPolicy::MayInspectBuffers` requires `call_returned`,
  `worker_quiescent`, and `ownership_released`, and every path exits
  `evidence_missing` before `ValidateOutput` or any guard scan until that gate
  opens. Once open, output validation checks Y/chroma coverage, VU-dominant
  chroma layout (HDR tone mapping shifts values, so exact synthetic pair
  counts are diagnostic only), per-tile Y coverage, guarded source inputs
  intact, and differences from every source input frame; structural
  acceptance never sets `processing_succeeded`. Vendor input descriptors
  point at guarded working copies, matching production `repack` isolation:
  vendor APIs may modify those working copies in place (both ArcSoft and
  Visidon did in device runs), while the guarded source frames stay intact and
  are used for output comparison. Completion stays `evidence_missing` for
  any job lacking ownership release, worker quiescence or correlated
  processing-stage log evidence. Rear wrapper jobs set the `ArcMessage` type
  byte (`job+0x1c4`) to 2 so the ArcSoft path is exercised instead of
  Fotonation's type 0 path.
- `arc-detect` is a candidate direct probe using guarded image/count/shot
  records, the prepared reference frame (never the output poison), and the
  observed `-3, 3, 1` argument sequence; it is gated by the approved context,
  preserves the raw return status, rejects invalid shot counts, and accepts
  only the observed three-shot result as pass.
- `init` observes module initialization in the disposable child, validates
  that module callbacks map into the verified native module, and does not
  invoke the unresolved release callback; in an approved context it reports
  `evidence_missing`.
- `wrapper` and `lifecycle` call the wrapper in a disposable child with a
  guarded non-null service context and report explicit completion evidence.
  A void wrapper return does not establish processing success, worker
  quiescence, or ownership release. Immediately after the call, before any
  buffer inspection, reuse or descriptor rewrite, the child stops and exits 9
  `evidence_missing` when completion is not established. Lifecycle emits the
  actual `vendor_calls`, `completed_jobs`, per-resource states
  (`loader_balanced`, `module_released`, `context_released`,
  `gpu_handles_released`, `per_job_buffers_released`,
  `runtime_sampling_passed`), `resource_evaluated:false` and
  `resource_result:"not_evaluated"` in that state; only proven completion and
  ownership release unlock output validation and the next iteration. After
  the final proven-quiescent job the fixture closes its loader handle and
  reports `loader_balanced` from the fixture ledger; `module_released`,
  `context_released`, `gpu_handles_released` and `per_job_buffers_released`
  remain `not_evaluated` because vendor release is unobservable. The result
  passes only when `runtime_sampling_passed` is `pass` and no field is `fail`.
  Fixture loader accounting is separate from unobserved vendor-internal
  `dlopen` references.

Detailed static ELF/disassembly and compiled-fixture ARM verification notes are in `ABI_EVIDENCE.md`.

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

Do not run `-i clean` (global clean) or override `OUT_DIR`. Record the fixture
object absence between the scoped clean and the compilation build, then verify
each fixture object was produced from the current sources:

```bash
find out -path '*opcamera_hdr_abi_smoke*' -name 'hdr_*.o'
find out -path '*opcamera_hdr_abi_smoke*' \
    \( -name 'hdr_fixture.o' -o -name 'hdr_vendor.o' -o -name 'hdr_smoke.o' \)
find out -path '*opcamera_hdr_abi_smoke*' -name 'hdr_fixture.o' \
    -newer hardware/oneplus/camera/processor/tests/hdr/hdr_fixture.cpp
find out -path '*opcamera_hdr_abi_smoke*' -name 'hdr_vendor.o' \
    -newer hardware/oneplus/camera/processor/tests/hdr/hdr_vendor.cpp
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
builds and runs `hdr_fixture_test` (76 host cases) together with the other
fixture tests.

## Device matrix (Windows-side qualification)

The fixture binary is installed by the diagnostic target as a vendor 32-bit
`cc_test`; the expected installed path is
`/data/nativetest/vendor/opcamera_hdr_abi_smoke/opcamera_hdr_abi_smoke`
(verify the actual installed path from the Android build artifact before
treating the commands as executable qualification instructions). Run it
directly with a case and options, for example:

```bash
BIN=/data/nativetest/vendor/opcamera_hdr_abi_smoke/opcamera_hdr_abi_smoke
adb shell "$BIN --case validate --camera rear --sensor imx398 --width 3840 --height 2160"
adb shell "$BIN --case ncf --camera rear --sensor imx398"
```

(If the device tree uses a different vendor test directory, locate the
installed binary under `/data/nativetest*/` and invoke it directly; the CLI is
`--case <name> [--camera rear|front] [--sensor imx398|imx371]
[--width N --height N] [--iterations N] [--timeout-seconds N]
[--job-timeout-seconds N] [--seed N]
[--calibration sensor-pack|iso617-control|not-applicable]`.)

Every emitted line is a JSON object; validate captures before parsing results:

```bash
adb shell "$BIN --case inventory" \
    | python3 -c 'import sys,json; [json.loads(line) for line in sys.stdin]'
```

Run from the approved adb shell identity `u:r:shell:s0` pinned in
`kApprovedVendorContext`; any other context fails closed with `wrong_domain`.
All processing cases default to 4608x3456 and one in-flight job; `lifecycle`
requires exactly 100 iterations. The child reports job start/after-call/end
progress over a pipe; parent supervision maintains independent per-job and
overall deadlines and kills/reaps on either timeout. No teardown, `dlclose`,
`free` or `munmap` is requested while processing may still be active.

| Order | Case | Current required outcome |
|---:|---|---|
| 1 | `inventory` | Identity, SELinux context, library/NCF hashes (including generic `ncf_pack.ncf`) and inodes, debug props, symbols; shell approved; fails closed if props unreadable/enabled |
| 2 | `validate --camera rear --sensor imx398 --width 3840 --height 2160` | exit 3, unsupported resolution, zero vendor calls |
| 3 | `validate --camera front --sensor imx371 --width 3840 --height 2160` | exit 3, unsupported resolution |
| 4 | `validate --camera rear --sensor imx398` | exit 0, geometry accepted |
| 5 | `validate --camera front --sensor imx371` | exit 0, geometry accepted |
| 6 | `ncf --camera rear --sensor imx398` | stock fallback resolves hash-pinned `iso617_4608x3456.ncf`, `fallback_permitted:true`, `fallback_used:true`, zero vendor calls |
| 7 | `ncf --camera front --sensor imx371` | front pack inventory; Visidon consumption `not_observed` |
| 8 | `init --camera rear` | shell approved; initialization observed in disposable child, release not called, `evidence_missing` (exit 9) |
| 9 | `init --camera front` | same as order 8 |
| 10 | `arc-detect --camera rear` | shell approved; guarded `-3,3,1` detection, raw return and valid three-shot count |
| 11 | `arc-process --camera rear` | explicit `unknown_abi` before loading until parameter graph is complete |
| 12 | `wrapper --camera rear --sensor imx398 --calibration iso617-control` | shell approved; controlled rear wrapper call and output observation, exit 9 `evidence_missing` until completion evidence exists |
| 13 | `vd-defaults --camera front` | guarded direct `VDHDRGetDefaultParams` call, 15 config words, observed write/unresolved masks, width/height/frame-count validation; zero vendor calls when route is not front |
| 14 | `vd-process --camera front --sensor imx371` | explicit `unknown_abi` before loading; per-stage masks remain zero until direct stage semantics are qualified |
| 15 | `wrapper --camera front --sensor imx371` | required front wrapper call; same wrong-domain/completion-evidence gate as order 12 |
| 16 | `lifecycle --camera rear --iterations 100 --calibration iso617-control` | shell approved; stops immediately with exit 9 `evidence_missing`, `completed_jobs:0`, `resource_evaluated:false`, `resource_result:"not_evaluated"` when completion is unresolved; 100 settled iterations only when completion/ownership evidence is proven |
| 17 | `lifecycle --camera front --iterations 100` | same wrong-domain/completion-evidence gate as order 16 |

The fixture emits one unbuffered JSON record per result and per lifecycle
iteration, with heartbeats while a child is alive. Rear sensor-pack uses the
hash-pinned stock `iso617_4608x3456.ncf` fallback because no
`ncf_pack_imx398.ncf` exists in the stock corpus; front worst-case memory
budget is 350,355,456 bytes and is checked before allocation. Separate device
evidence is still required for the mandatory front camera capability and
manual-bracket run.

## Cheeseburger (OnePlus 5) qualification

The production candidate table now includes Cheeseburger rear ArcSoft and
front Visidon records using the same stock module (`af31ff17...`), rear
calibration (`230f0bdf...`) and front calibration (`3a8a6975...`) hashes as
Dumpling. The stock OOS 10.0.1 OnePlus 5 and 5T vendor images contain
byte-identical copies of `libopcamera_native_modules.so`,
`libarcsoft_hdr_denoise_api.so`, `libVDHDRAPI.so`, `iso617_4608x3456.ncf`,
`ncf_pack_imx371.ncf` and `ncf_pack.ncf`.

Cheeseburger records remain fail-closed (`wrapperCompletionProven=false`,
`outputValidated=false`) until a physical OnePlus 5 (`ro.boot.project_name`
16859) produces independent completion, ownership, calibration, output and
lifecycle evidence. Matching library hashes do not transfer Dumpling device
qualification. The production engine also refuses to load the vendor module
when no record is qualified for the running variant.
