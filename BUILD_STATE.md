# BUILD_STATE — EDEN Planetary Workbench

Last updated: 2026-12-06 (session `claude/serene-johnson-acikui`)

## Current gate

**Gate A, in progress.** Built: the portable coordinate core, the cube-sphere quadtree, the
cooked atlas, the single world sampler and the tile mesh generator. Now: LOD streaming and the
headless Gate A verifier.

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
# Cook the atlas (about 3 s on 4 cores; writes eden/content/eden_atlas_g7_s00000ede7a7e5a11_r512.bin)
eden/build-linux/eden_cook --out eden/content --overview overview.png
```

## Verified so far (real outputs)

* Atlas bake (generator v7, seed 0x00EDE7A7E5A11, 512²×6):
  `depressions: kept lakes=25 sediment-filled=1147` /
  `atlas bake: n=512 cells=1572864 land=30.6211% lakes=4674 riverCells=26768 sinks=3 majorRivers=48 in 3.05751 s`
* The core library, the cooker and the Jolt library build with no errors on GCC 13.3.

## Not yet verified

All of Gates A–D. Nothing below is claimed until the verifier reports it.

## Artifact paths

| Artifact | Path |
|---|---|
| Spec (verbatim) | `Claude-MONOLITH-Build-Prompt.md` |
| Atlas assumptions | `eden/docs/ATLAS_ASSUMPTIONS.md` |
| Source | `eden/core`, `eden/tools`, (soon) `eden/app`, `eden/tests`, `eden/physics` |
| Cooked atlas | `eden/content/*.bin` (generated, not in git; shipped inside the package) |

## Next tasks

1. Streaming LOD selector (SSE, hysteresis, horizon/frustum culling, parent kept until its
   children are ready, 2:1 balance, worker threads, budgets, LRU, disk cache).
2. The `eden_verify` Gate A suite: 120 random coordinates across faces and altitude bands, plus
   poles, cube edges and corners and the antimeridian; border matching; stable heights after
   shuffled load/evict/revisit; bounded memory over a long run.
3. Native viewer, then Gates B, C, D.
