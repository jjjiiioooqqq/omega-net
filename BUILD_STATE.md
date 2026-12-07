# BUILD_STATE — EDEN Planetary Workbench

Last updated: 2026-12-07 (branch `claude/serene-johnson-acikui`)

## Status: paused by the owner (2026-12-06)

The owner paused EDEN engine work for Anteva Studios' 48-hour Stage 0 sprint (Rust/wgpu/WGSL,
run by Codex on a Windows RTX 3060 host; cutoff 2026-12-08 05:33 HST). This C++ workbench and its
atlas are kept as a **separate reference** and are not being advanced. Claude's Stage 0 work is
advisory only: `stage0/ANTEVA_STAGE0_ADVISORY.md`.

**Why the build run is stopped (2026-12-07).** EDEN completion is **not** verified: there is no
packaged Windows application, no Gate B, C or D, no uncut captures and no measured streaming
performance, and Gate A has one open defect (below). The run is stopped at an owner-set limit.
The owner asked to "stop advancing engine stages" for this sprint and to keep this work as a
separate reference, so none of the remaining EDEN work is authorised until the sprint ends
(2026-12-08 05:33 HST) or the owner resumes EDEN. The only work authorised meanwhile, the Stage 0
advisory, is delivered (revised in commit `4a8c208`). Its next step is Codex's hardware report,
which is outside this session. On resume, start from "Next tasks" at the end of this file.

## Baseline snapshot (what exists and what is verified)

* **Gate A: 7 of 8 checks pass on the latest full run** (2026-12-06, run seed
  `0xc4abff437c5c97d2`, 164 s, peak RSS 659 MiB, 4 threads, Linux). The verifier exits 1.
  Report: `eden/docs/baseline/gateA-report-2026-12-06.json`, log: `eden/docs/baseline/gateA-log-2026-12-06.txt`.
  * PASS: frames/units, 120 random coordinates plus poles, cube edges, corners and the
    antimeridian (4,079 checks), coverage, bounded shoreline, bitwise tile borders and morph
    stitching, shuffled load/evict/revisit stability, long-run memory bound (6,720 frames).
  * **FAIL (open defect): `A.streaming.descents`.** Descent 1 (warm disk cache) to
    (-12.6853, 133.4196) left 2 of 25,322 coverage rays uncovered in a transient frame. The
    other two descents (one from a cold cache) had 0 holes. Same coordinates with (the gap is
    transient and may depend on worker timing, so it may not recur on every run):
    `eden/build-linux/eden_verify --gate A --only A.streaming.descents --seed 0xc4abff437c5c97d2 --cache <empty dir>`.
    Not investigated, because the owner paused engine work.
* **Cooked atlas** (seeded original layout, generator v7, sampler v2, seed `0x00EDE7A7E5A11`,
  6×512² cells). It regenerates byte for byte in about 4 s:
  `eden_atlas_g7_s00000ede7a7e5a11_r512.bin`, 75,497,640 bytes, SHA-256
  `39ef8b3f7daade2cd44233e620879142ad4954092abbd20edaff3260dd96fc1c`.
  Overview: `eden/docs/baseline/eden_atlas_overview_g7.png`.
* **Concept-atlas trace**: not implemented. The owner's reference images are in
  `eden/reference/`; the georeference decision and measurements are in
  `eden/docs/CONCEPT_TRACE_NOTES.md`. The baseline atlas above does **not** follow the concept map.
* **Viewer** (`eden/app`): uncompiled work in progress (GL loader, shaders, renderer, camera,
  settings, place search, app header). `EDEN_BUILD_APP` now defaults to OFF so the baseline builds.
* **Not started**: Gates B, C and D (settlements, hazards, Windows package).

## Engine decision (blocker recorded)

The prompt prefers Unreal Engine 5. This container has no UE install, no GPU (software Mesa
llvmpipe only) and no Epic account, and UE cannot package a Windows build from Linux. That is an
external blocker for the UE path. To keep moving within the authorised scope, the product is
being built as a native C++17 application:

* **Portable core** (`eden/core`): coordinates, atlas, sampler, tiles, streaming, settlements,
  hazards. It has no engine dependency. The viewer, the tests and the package all use the same
  code.
* **Native host** (`eden/app`): SDL2 + OpenGL 3.3 + Dear ImGui. It is cross-compiled for Windows
  with MinGW-w64 and tested under Wine 9.0 + Xvfb + Mesa llvmpipe.
* **Physics**: Jolt Physics 5.2 (MIT), cross-platform deterministic mode.
* **Unreal boundary**: `toUnrealUnits` / `fromUnrealUnits` (1 uu = 1 cm, X=E, Y=S, Z=U) are
  in `planet.h` so a UE adapter can be added later. No UE adapter has been built or verified.
* GPU frame times reported here are from a software rasteriser. They are not representative
  of a 1080p/60 target on real hardware. The comparison with GTA VI footage is not possible
  without the hardware and the reference footage, and is reported as such.

## Toolchain inventory (measured)

| Tool | Version |
|---|---|
| CPU / RAM / disk | 4 vCPU, 15 GiB RAM, ~58 GiB free |
| GPU | none; Mesa llvmpipe (software GL 4.5) under Xvfb |
| CMake / Ninja | 3.28.3 / 1.11.1 |
| Linux compiler | GCC 13.3.0 |
| Windows cross compiler | x86_64-w64-mingw32 GCC 13-posix (static libgcc/libstdc++) |
| Windows runtime for tests | Wine 9.0 |
| Capture | Xvfb, xdotool, ffmpeg |
| Vendored libs | see `eden/third_party/VERSIONS.md` (ImGui 1.91.5, Jolt 5.2.0, SDL2 2.30.9, stb_image_write 1.16) |

## Reproducible commands

```bash
# Linux build (tools + verifier)
cmake -S eden -B eden/build-linux -G Ninja -DEDEN_BUILD_APP=OFF
ninja -C eden/build-linux
# Cook the atlas (about 4 s on 4 cores; writes eden/content/eden_atlas_g7_s00000ede7a7e5a11_r512.bin)
eden/build-linux/eden_cook --out eden/content --overview overview.png
# Gate A verifier (unfixed coordinates: a fresh random seed per run unless --seed is given)
eden/build-linux/eden_verify --gate A --out eden/verify-out/gateA --content eden/content --cache <empty dir>
```

## Artifact paths

| Artifact | Path |
|---|---|
| Spec (verbatim) | `Claude-MONOLITH-Build-Prompt.md` |
| Owner reference images | `eden/reference/` |
| Atlas assumptions (seeded layout) | `eden/docs/ATLAS_ASSUMPTIONS.md` |
| Concept-atlas trace notes (paused) | `eden/docs/CONCEPT_TRACE_NOTES.md` |
| Baseline evidence | `eden/docs/baseline/` |
| Source | `eden/core`, `eden/tools`, `eden/tests`, `eden/app` (WIP) |
| Cooked atlas | `eden/content/*.bin` (generated, not in git; see the SHA-256 above) |
| Stage 0 advisory (Rust/wgpu sprint) | `stage0/ANTEVA_STAGE0_ADVISORY.md` |

## Next tasks (only when the owner resumes EDEN)

1. Fix the transient descent hole (2/25,322 rays at seed `0xc4abff437c5c97d2`), then re-run
   Gate A several times with fresh seeds.
2. Trace the concept atlas (see `eden/docs/CONCEPT_TRACE_NOTES.md`), re-bake, re-run Gate A.
3. Finish and build the viewer, then Gates B, C and D.
