# BUILD_STATE — EDEN Planetary Workbench

Last updated: 2026-12-07 (branch `claude/serene-johnson-acikui`)

## Status: building (owner resumed EDEN on 2026-12-07)

On 2026-12-07 the owner asked to "make the whole thing", with Unreal Engine as a reference
(https://github.com/EpicGames/UnrealEngine). The build run is active again, working toward the
standing goal: a packaged Windows EDEN Planetary Workbench that passes gates A–D.

* **Current gate: B** (ground detail: settlements, streets, buildings). Gate A passes on the
  traced atlas. The native viewer runs: globe, map, search, coordinates, inspector, descents,
  scripts and traces.
* **Unreal reference: external blocker, recorded.** The EpicGames/UnrealEngine repository is not
  accessible to this session. Adding it was refused: the session's GitHub access does not cover
  it, and UE source access needs an Epic-linked GitHub account. No user computer is attached.
  This Linux container has no GPU, and Unreal cannot package a Windows build from Linux. Unreal
  is therefore used only as a **design reference**: public documentation on Large World
  Coordinates, world partition / HLOD streaming, georeferencing (ENU, 1 uu = 1 cm) and
  packaging. No Unreal code is copied. The product is the native C++ host described below.
* The Stage 0 advisory (Rust/wgpu sprint) is delivered separately: `stage0/ANTEVA_STAGE0_ADVISORY.md`.

## What exists and what is verified

* **Gate A: 8 of 8 pass on the traced atlas** (latest run 2026-12-07, generator 8, seed
  `0x66fe9bc2e0799a40`, 165.6 s, peak RSS 763.5 MiB, 4 threads, Linux). Report:
  `eden/docs/baseline/gateA-report-2026-12-07-g8c.json`, log:
  `eden/docs/baseline/gateA-log-2026-12-07-g8c.txt`. The earlier run before the tile-error
  change (`gateA-*-2026-12-07-g8.*`, peak RSS 494 MiB) is kept for comparison.
  * 120 random coordinates (6 faces × 5 altitude bands) plus poles, cube edges, corners and the
    antimeridian: 4,097 checks pass. Coverage (land 45.2 %), bounded shoreline, bitwise tile
    borders, and shuffled load/evict/revisit stability also pass.
  * Three continuous descents to fresh random coordinates in three regions, one from a cold
    cache, all with 0 holes (35,465 / 35,474 / 35,497 rays). Each settles at level 19, with tile
    latency p95 of 50–66 ms.
  * Long navigation/revisit run: resident memory bounded and revisited tiles identical.
  * The old transient descent hole (2 / 25,322 rays, generator 7) did not recur in two full
    runs on generator 8.
  * Tile error metric: a texel term that fades out below ~10 km vertex spacing makes the globe
    refine to level 3 at the home view. Its first form (linear, faded at 2 km) raised demand
    too far: a descent reported 3 holes and GPU use near budget. The softened form passes.
  * Hole test fix: the descent check finds each ray's surface hit with a fixed-point step. On
    rough ground near the camera that step did not converge and reported holes the mesh did
    not have (seed `0xd1a7a6317bb50c25`, descent 1). The check now falls back to a conservative
    march with bisection; that seed shows 0 holes.
* **Concept atlas traced** (generator 8). `eden/tools/trace_concept_atlas.py` turns the owner's
  map (`eden/reference/`) into equirectangular rasters in `eden/content/trace/`: land mask,
  8 climate classes, relief and regions. The rasters use a Mercator georeference anchored on
  Hullfall at 24° S, 114° E. The bake uses them as priors for land, relief belts, temperature
  and moisture. Named anchors, basins, volcanoes, trenches and the crash scar come from
  `eden/core/src/layout.cpp`. Side-by-side comparison: `eden/docs/trace/compare_concept_vs_g8.png`.
  Notes: `eden/docs/CONCEPT_TRACE_NOTES.md`.
* **Cooked atlas**: `eden_atlas_g8_s00000ede7a7e5a11_r512.bin`, 75,497,648 bytes, SHA-256
  `a32bd07f21de641847a860c2b89dc2a20e039f604bcdf03876cd714e4fd4dd55`, 48 catalogued rivers.
  Overview: `eden/docs/baseline/eden_atlas_overview_g8.png`.
* **Native viewer** (`eden/app`, `EdenWorkbench`) builds without warnings on Linux and runs
  under Xvfb with Mesa llvmpipe:
  * globe streaming from the same `TileStreamer` and `WorldSampler` the verifier uses
  * atlas panel: place search, coordinate entry, fly-to, and a continuous descent to 2 m above
    ground at any coordinate
  * inspector: elevation or depth, biome, region, settlement, coast, climate
  * equirectangular map projection from the same sampler
  * labels, graticule, scale and altitude bar; settings and last view saved; key/mouse reference (F1)
  * capture scripts, UI manifest for external UI drivers, and a multi-location performance trace
  * First captures (llvmpipe, 1280×720): orbit 13–21 fps, ground 9–11 fps.
* **Windows build** (MinGW-w64 GCC 13 posix, `eden/cmake/mingw-w64-x86_64.cmake`):
  `EdenWorkbench.exe` and `eden_verify.exe` build without warnings. Under Wine 9.0 + Xvfb +
  llvmpipe the viewer opens, streams the globe and writes a screenshot whose globe region is
  pixel-identical to the Linux build's. Wine must be started with a clean environment
  (`env -i HOME=/root PATH=/usr/bin:/bin DISPLAY=:99 WINEPREFIX=... WINEARCH=win64
  WINEDEBUG=-all /usr/lib/wine/wine64 ...`); with the session's environment it aborts with
  "free(): invalid pointer".
* **Not started**: Gates B, C, D and uncut captures.

## Engine decision

The prompt prefers Unreal Engine 5. UE is unavailable here (see the blocker above), so the
product is built as a native C++17 application with the same layering the prompt asks for:

* **Portable core** (`eden/core`): coordinates, atlas, sampler, tiles, streaming, and later
  settlements and hazards. It has no engine dependency. The viewer, the tests and the package
  all use the same code.
* **Native host** (`eden/app`): SDL2 + OpenGL 3.3 + Dear ImGui. It is cross-compiled for Windows
  with MinGW-w64 and tested under Wine 9.0 + Xvfb + Mesa llvmpipe.
* **Physics**: Jolt Physics 5.2 (MIT), cross-platform deterministic mode.
* **Unreal boundary**: `toUnrealUnits` / `fromUnrealUnits` (1 uu = 1 cm, X=E, Y=S, Z=U) live in
  `planet.h`, so a UE adapter can be added later. No UE adapter has been built or verified.
* GPU frame times here come from a software rasteriser and say nothing about a 1080p/60 target
  on real hardware. A comparison with GTA VI footage needs that hardware and reference footage;
  neither is available, and reports will say so.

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
| Vendored libs | see `eden/third_party/VERSIONS.md` (ImGui 1.91.5, Jolt 5.2.0, SDL2 2.30.9, stb_image 2.30, stb_image_write 1.16, DejaVu Sans, JetBrains Mono) |

## Reproducible commands

```bash
# Linux build (tools, verifier, viewer)
cmake -S eden -B eden/build-linux -G Ninja
ninja -C eden/build-linux
# Trace the concept atlas (numpy + Pillow; about 64 s; writes eden/content/trace/)
python3 eden/tools/trace_concept_atlas.py
# Cook the atlas from the trace (writes eden/content/eden_atlas_g8_s00000ede7a7e5a11_r512.bin)
eden/build-linux/eden_cook --out eden/content --overview overview.png
# Gate A verifier (unfixed coordinates: a fresh random seed per run unless --seed is given)
eden/build-linux/eden_verify --gate A --out eden/verify-out/gateA --content eden/content --cache <empty dir>
# Viewer (Linux; any X display, e.g. Xvfb :99 with Mesa llvmpipe)
eden/build-linux/EdenWorkbench --content eden/content
eden/build-linux/EdenWorkbench --content eden/content --view -24,114,2500,30,-35 --screenshot shot.png --exit
eden/build-linux/EdenWorkbench --content eden/content --script capture.txt   # commands: eden/app/app_auto.cpp
eden/build-linux/EdenWorkbench --content eden/content --trace trace.json --trace-stops 8
# Windows cross-build (MinGW-w64; SDL2 MinGW development files vendored in eden/third_party/sdl2-mingw)
cmake -S eden -B eden/build-win -G Ninja -DCMAKE_TOOLCHAIN_FILE=eden/cmake/mingw-w64-x86_64.cmake -DCMAKE_BUILD_TYPE=Release
ninja -C eden/build-win
```

## Artifact paths

| Artifact | Path |
|---|---|
| Spec (verbatim) | `Claude-MONOLITH-Build-Prompt.md` |
| Owner reference images | `eden/reference/` |
| Concept-atlas trace (tool, rasters, notes) | `eden/tools/trace_concept_atlas.py`, `eden/content/trace/`, `eden/docs/CONCEPT_TRACE_NOTES.md` |
| Baseline evidence | `eden/docs/baseline/` |
| Source | `eden/core`, `eden/tools`, `eden/tests`, `eden/app` |
| Cooked atlas | `eden/content/*.bin` (generated, not in git; see the SHA-256 above) |
| Stage 0 advisory (Rust/wgpu sprint) | `stage0/ANTEVA_STAGE0_ADVISORY.md` |

## Next tasks

1. Gate B: a settlement catalogue of at least 1,000 places, with coastal anchors snapped to the
   shore and the anchors as major cities. Then roads between settlements, street grids,
   parcels, building exteriors, docks, bridges and ferries, and collision (Jolt). Then the
   sampler structure layer and `tests/gate_b.cpp`.
2. Ground look: procedural ground materials per biome, vegetation instances, sun shadows near
   the camera.
3. Gate C: quake field, ocean travel time, finite-volume wet/dry shallow-water solver with an
   analytical benchmark, coupling, debris and structure collision, operator UI, presets.
4. Gate D: Windows package (MinGW + Wine verification), offline clean launch, uncut captures,
   long performance trace.
