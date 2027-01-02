# HDR ABI static and compiled-code evidence

This note records the static ARM/ELF inspection performed for the Phase 1.1
fixture and the compiled ARM call sequences of the fixture itself. It does not
promote a candidate to `DEVICE_CONFIRMED`; device execution under an approved
context is still required.

## Pinned vendor ELF exports

Verified with `readelf --dyn-syms -W` against the hash-pinned vendor corpus:

| Library | Export | Observed kind |
|---|---|---|
| `libopcamera_native_modules.so` | `init_op_hdr_module` | FUNC |
| `libopcamera_native_modules.so` | `init_op_vdhdr_module` | FUNC |
| `libopcamera_native_modules.so` | `do_hdr` | FUNC |
| `libopcamera_native_modules.so` | `do_vdhdr` | FUNC |
| `libarcsoft_hdr_denoise_api.so` | `hdrApiInit` | FUNC |
| `libarcsoft_hdr_denoise_api.so` | `hdrApiParameterDetect` | FUNC |
| `libarcsoft_hdr_denoise_api.so` | `hdrApiProcess` | FUNC |
| `libarcsoft_hdr_denoise_api.so` | `hdrApiUninit` | FUNC |
| `libVDHDRAPI.so` | `VDHDRGetDefaultParams` | FUNC |
| `libVDHDRAPI.so` | `VDInitializeHDRWithCores` | FUNC |
| `libVDHDRAPI.so` | `VDHDR_AddFrame` | FUNC |
| `libVDHDRAPI.so` | `VDHDR_SetFaceProcessingReferenceFrameMode` | FUNC |
| `libVDHDRAPI.so` | `VDHDR_Process` | FUNC |
| `libVDHDRAPI.so` | `VDReleaseHDR` | FUNC |

The native module also exposes `hdrApiInit`, `hdrApiParameterDetect`,
`hdrApiProcess` and `hdrApiUninit` as ELF `OBJECT` entries; those are data
records, not callable functions. Callable ArcSoft functions are resolved from
`libarcsoft_hdr_denoise_api.so`. `NativeSymbolNamesMatchPinnedElf` in the host
test suite re-checks every literal name above against the pinned libraries.

## Observed vendor call shapes

From the pinned disassembly/decompilation logs (`ghidra-native-hdr.log`,
`ghidra-native-workers.log`):

- `do_vdhdr(job, output, context)` and `do_hdr(job, output, context)` return
  void and reject a null first or third argument before dispatching
  (`if (param_1 != 0 && param_3 != 0)`). The third argument is only checked as
  a non-null opaque pointer by these wrappers; the fixture passes a guarded
  live 256-byte context allocation, never null.
- `do_hdr` copies `job->frameCount` frame descriptors from `job + 0xac` and
  the output descriptor from the second argument, builds `ArcMessage32`
  (`0xabe4` bytes) and calls the module dispatch slot with `(module, 1, msg)`.
  `do_vdhdr` builds `VdMessage32` (`0xb4` bytes) and calls the dispatch slot
  with `(module, 0, msg)`.
- The native worker calls `hdrApiParameterDetect` with the observed sequence
  `(&image, -3, 3, 1, &shot_count, shots)`.
- `hdrApiProcess` takes four pointer-shaped arguments; the fourth argument's
  object graph is still unresolved, so direct `arc-process` stays `unknown_abi`.
- `VDHDRGetDefaultParams` is an ARM-mode function at `0x10ef0` in
  `libVDHDRAPI.so` (112 bytes). Direct disassembly confirms its write contract:
  it stores constant `8` to `words[0]`, `r1` (requested width) to `words[1]`,
  `r2` (requested height) to `words[2]`, zero to `words[3]` and `words[4]`,
  constant `3` to `words[5]`, leaves `words[6]` untouched, and stores constant
  blocks `{1,2,1,1}` to `words[7..10]` and `{5,1,2,1}` to `words[11..14]`.
  It returns void/ignored after advancing `r0` to `r0+0x2c`. The fixture
  prefills a sentinel and reports the observed write mask `0x7fbf` (written
  words 0-5 and 7-14) plus the unresolved mask `0x0040` (word 6), rejecting
  incomplete writes and validating width, height and frame count `3` against
  the requested dimensions and `abi::kFrameCount`. `VDHDR_SetFaceProcessingReferenceFrameMode(r0 mode,
  r1 context)` clears/sets the reference mode field at `context+0xdbc+0x2c`
  and returns 0 or 1. `VDInitializeHDRWithCores` consumes a config structure
  plus several register/stack arguments and returns a pointer/status; exact
  types and ownership remain unresolved. Direct Visidon processing therefore
  stays disabled at `unknown_abi`.
- The module release slot is `module[1]` in the returned `Module32` record; its
  calling convention and ownership remain unresolved, so the fixture checks
  that both `module[0]` and `module[1]` point into executable mappings of the
  pinned native module and never invokes the release slot.

## Compiled fixture ARM verification

Built with the maintained ARM32 vendor target (`opcamera_hdr_abi_smoke`) at
commit `1353c60`: artifact SHA-256
`88b57f65687e884af95b128cb31aa9649f2906c437c513ac051e8c57d30b2af7`, ELF32 LSB
PIE ARM EABI5, `DT_NEEDED` only `libc.so`, `libm.so`, `libdl.so`.

Disassembly of `hdr_vendor.o` (`llvm-objdump -d`) confirms:

- `WrapperProbe::RunJob`: range-checks the route, rejects null job/output/
  service-context/evidence, initializes `CompletionEvidence`, checks the
  wrapper function pointer, then loads `r0 = job`, `r1 = output`,
  `r2 = service_context` and calls `blx` through the resolved symbol. It does
  not pass a null third argument and returns `EvidenceMissing` with
  `call_returned = true` and the other completion flags false.
- `CompletionPolicy::RecordThreadBaseline` records only the diagnostic
  `thread_baseline_restored` telemetry bit; it never promotes a restored
  thread count into `worker_quiescent` or `ownership_released`. Those bits
  remain false until independent release-semantics evidence exists, so
  `wrapper` and `lifecycle` stop at `evidence_missing` before any reuse.
  `CompletionPolicy::MayInspectBuffers` additionally gates every output and
  guard inspection on `call_returned && worker_quiescent &&
  ownership_released`, keeping inspection separate from
  `processing_succeeded`.
- `SyntheticFrames::ObserveOutput` measures changed-byte density over both Y
  and chroma planes, expected VU pair coverage, per-Y-tile coverage, and
  differences against each complete input frame. Structural validation can
  accept an output candidate only when those checks pass; it leaves
  `processing_stage_confirmed` false, so output acceptance never sets
  `processing_succeeded`.
- `ArcSoftProbe::RunDetect`: copies the prepared image into a guarded record,
  loads `r0 = guarded image`, `r1 = -3` (`mvn r1, #2`), `r2 = 3`, `r3 = 1`,
  passes guarded count/shots pointers on the stack, calls `blx`, then checks
  guard canaries before preserving raw status/count/shots. Counts outside
  `0..3` return `unknown_abi`; counts 0..2 return `evidence_missing`; only 3
  can return pass.
- The compiled object contains the fourteen required symbol-name literals
  (`do_hdr`, `do_vdhdr`, `init_op_hdr_module`, `init_op_vdhdr_module`,
  `hdrApiInit`, `hdrApiParameterDetect`, `hdrApiProcess`, `hdrApiUninit`,
  `VDHDRGetDefaultParams`, `VDInitializeHDRWithCores`, `VDHDR_AddFrame`,
  `VDHDR_SetFaceProcessingReferenceFrameMode`, `VDHDR_Process`, `VDReleaseHDR`)
  and the three pinned vendor library paths.


## Stock ArcSoft NCF selection

Decompilation of `libopcamera_native_modules.so` `process_image_analyzed`
(`ghidra-native-workers.log`, function `process_image_analyzed_arcsoft`)
shows the rear ArcSoft NCF selection:

- The per-sensor table at file/vaddr `0x2f9004` has stride `0x18c` for
  `imx398`, `imx376k`, `imx519` and `imx371`; the byte at offset `0x188`
  (`nfc`) is `1` for `imx398`, `imx519`, `imx371` and `0` for `imx376k`.
- With `nfc == 1`, `param_1[0x26]` (logged as `iso value`) zero selects
  `/vendor/etc/camera/ashdr/iso617_4608x3456.ncf` directly.
- A nonzero ISO value first opens
  `/vendor/etc/camera/ashdr/ncf_pack_%s.ncf` with the sensor name at
  `param_1 + 0x27`; when `fopen` fails it opens the same
  `iso617_4608x3456.ncf` fallback and logs `Use default path`. The fallback
  `fopen` result is not null-checked, so the fixture requires the hash-pinned
  fallback to exist before any vendor call.
- The generic `/vendor/etc/camera/ashdr/ncf_pack.ncf` appears only in
  `libmmcamera_interface.so` legacy bootstrap/copy strings
  (`/system/etc/camera/ashdr/ncf_pack.ncf` to
  `/data/misc/camera/ashdr/ncf_pack.ncf`) and is not read by
  `libopcamera_native_modules.so` or the ArcSoft HDR path.

Pinned stock fallback: `iso617_4608x3456.ncf`, 4096 bytes, SHA-256
`230f0bdf1a9fce04c17560f642274d99afc6b3d9fd219e8b60d75a8d29e92dca`. The stock
OOS and current vendor corpus contains no `ncf_pack_imx398.ncf`; rear
`do_hdr` therefore uses the stock `iso617_4608x3456.ncf` fallback unless an
approved `ncf_pack_imx398.ncf` appears with a pinned hash. Generic
`ncf_pack.ncf` cannot substitute for it and is not invented as calibration.

The pinned ISO617 fallback is qualified as a raw NCF for the zero-ISO worker
branch. Nonzero ISO additionally selects sensor-pack handling. Successful
fallback file opening does not establish a compatible sensor-pack structure.
A nonzero IMX398 invocation requires independently authenticated and
format-qualified calibration data or a corrected vendor worker.

## Device run 932316d and remaining ABI evidence

Device run outputs in `device-run-932316d` established:

- Shell `u:r:shell:s0` is the approved fixture identity; `ncf` rear resolved
  the pinned `iso617_4608x3456.ncf` fallback; `arc-detect` returned raw
  status 0, three shots `[0,-1,1]`.
- Rear `wrapper` ran `process_image_analyzed: HDR type 0` (Fotonation) because
  `do_hdr` copies `job+0x1c4` into `ArcMessage.prefix00` and the fixture left
  it zero. Setting `job+0x1c4 = 2` selects the ArcSoft branch
  (`process_image_analyzed_arcsoft`), which requires the NCF path.
- Decompiled `do_hdr` calls module dispatch then the module release slot before
  returning; rear/front logcat confirm `init_module`, worker processing,
  `deinit_module` complete, and no fatal error. The fixture now waits for
  thread count to return to the pre-job baseline and validates guarded output
  before setting completion flags; `WrapperProbe::RunJob` only records
  `call_returned`.
- Direct ArcSoft process call shape observed:
  `hdrApiInit(&engine, 1, iVar20)` and
  `hdrApiProcess(engine, &count, &image0, &result_ptr)`, where `count=3`,
  `image0` is the first `ArcImage32` record and `result_ptr` is allocated by
  the vendor and released with `MMemFree`; output is copied from the caller's
  output frame descriptor. The third `hdrApiInit` argument remains unresolved,
  so direct `arc-process` stays `unknown_abi`.
- Direct Visidon call shape observed:
  `VDHDRGetDefaultParams(&config, width, height)` returns void/ignored and
  fills the 15-word/0x3c config; `VDInitializeHDRWithCores` takes the 15 config
  words, `cores`, and `void** context`; `VDHDR_AddFrame(frame_data, context)`,
  `VDHDR_SetFaceProcessingReferenceFrameMode(1, context)`,
  `VDHDR_Process(out_buffer, context)` (device wrapper log returned 2, then
  copied output), and `VDReleaseHDR(&context)`. `vd-defaults` now uses the
  guarded 3-argument call; `vd-process` stays `unknown_abi` until raw return
  semantics and buffer ownership are qualified.

## Remaining device qualifications

The approved execution context, property accessibility, debug-property state,
NCF file presence, wrapper completion/quiescence/ownership, vendor-internal
loader reference balance, ArcSoft detection shot result, fourth `hdrApiProcess`
argument graph, Visidon call/return contracts, release ABI and resource/leak
acceptance remain device evidence gates. The fixture fails closed on each.

## Cheeseburger shared provenance

The OOS 10.0.1 OnePlus 5 and OnePlus 5T vendor images contain identical
SHA-256 values for the pinned processing corpus:

| File | SHA-256 |
|---|---|
| `lib/libopcamera_native_modules.so` | `af31ff17eface3edfa9768ae841a3367a354472e944935c7c5db5ce294dd9a90` |
| `lib/libarcsoft_hdr_denoise_api.so` | `38876378ea626de311e9f71b4c6789903e37246033b631ed8b4390608e3e2ec9` |
| `lib/libVDHDRAPI.so` | `30ca7de7beeb5596afb4e3578182b344bf1a5dbb9b7b735d51518a30c7356fbb` |
| `etc/camera/ashdr/iso617_4608x3456.ncf` | `230f0bdf1a9fce04c17560f642274d99afc6b3d9fd219e8b60d75a8d29e92dca` |
| `etc/camera/ashdr/ncf_pack_imx371.ncf` | `3a8a697555ca202c0eb911c856a02b7cfe0c1885e5252fe314cda489bef9f676` |
| `etc/camera/ashdr/ncf_pack.ncf` | `d174dce2f1c88fa173e3393989be9c8ba4029223cc53348d723e58eefbc40c95` |

This supports shared candidate digests but not shared qualification flags.
Cheeseburger rear and front records remain disabled until a physical OnePlus 5
run establishes variant identity, camera mapping, dispatch, completion,
quiescence/ownership, valid output, lifecycle behavior and release-domain
production capture. Front Visidon additionally requires `VDHDR_Process=2`
semantics to be established.
