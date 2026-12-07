# Third-party components (pinned)

| Component | Version / commit | License | Source | Use |
|---|---|---|---|---|
| Dear ImGui | v1.91.5 (`f401021d5a5d56fe2304056c391e78f81c8d4b8f`) | MIT (`imgui/LICENSE.txt`) | https://github.com/ocornut/imgui | Workbench / atlas UI in the native host |
| Jolt Physics | v5.2.0 (`a63aa3b8e24cf95f3fab2613f9a3015b164ef62c`) | MIT (`jolt/LICENSE`) | https://github.com/jrouwe/JoltPhysics | Local rigid-body physics, colliders, joints, buoyancy in the active region |
| SDL2 (MinGW x86_64 devel) | 2.30.9 release tarball, sha256 `b188d165dc4a0372042bff3d0c18e9bb90772581e92a7b8b47b521b47714f75c` | zlib (`sdl2-mingw/LICENSE.txt`) | https://github.com/libsdl-org/SDL/releases/tag/release-2.30.9 | Window, input, GL context on Windows (Linux builds use the distro libsdl2-dev 2.30.0) |
| stb_image_write | v1.16 (nothings/stb `5c205738c191bcb0abc65c4febfa9bd25ff35234`) | Public domain / MIT | https://github.com/nothings/stb | PNG capture output |
| stb_image | v2.30 (nothings/stb `5c205738c191bcb0abc65c4febfa9bd25ff35234`, built with `STBI_ONLY_PNG`) | Public domain / MIT | https://github.com/nothings/stb | Reads the traced concept-atlas rasters (`content/trace/*.png`) in the atlas bake |
| DejaVu Sans | 2.37 (Debian fonts-dejavu-core 2.37-8) | Bitstream Vera / public-domain changes (`content/fonts/LICENSE-DejaVu.txt`) | https://dejavu-fonts.github.io | Workbench interface font (`content/fonts/DejaVuSans.ttf`) |
| JetBrains Mono | 2.304 (Debian fonts-jetbrains-mono 2.304+ds-4) | SIL OFL 1.1 (`content/fonts/LICENSE-JetBrainsMono.txt`) | https://github.com/JetBrains/JetBrainsMono | Monospaced readouts (`content/fonts/JetBrainsMono-Regular.ttf`) |

Only the files needed to build are vendored. Nothing is fetched at build time, so the build works offline.
