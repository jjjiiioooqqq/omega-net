# Omega-class capital ship: Blender + Unreal Engine 5

A procedural reconstruction of the capital-ship concept art: a white, weathered carrier with a split "jaw" bow,
three glowing reactor cores in an open midsection and a five-engine cluster, seen above a planet's horizon.

![Hero render](renders/omega_hero.jpg)

*Blender Cycles render from the camera solved against the concept.*

![Concept (top) vs. render (bottom)](renders/omega_vs_concept.jpg)

*Concept (top) and render (bottom) at the same framing.*

![Turnaround](renders/omega_views.jpg)

*Review views: front quarter, rear quarter, top, underside, port side, starboard low.*

## What is in this folder

| Path | What it is |
| --- | --- |
| `blender/build_omega_ship.py` | Generator. Builds the whole ship from code, synthesises its PBR textures, stages the concept shot (camera, sun, planet, escort fighters), renders, and exports for Unreal. |
| `unreal/import_omega_ship.py` | Unreal Editor script. Imports the export, builds the materials, and stages the shot in the open level. |
| `export/` | Ready-to-import output of `--export`: `SM_OmegaShip_Hull.fbx`, `SM_OmegaShip_Glass.fbx`, `textures/` and `omega_manifest.json`. |
| `renders/` | The images above. |

The model:

- **Size:** about 378 m long. That is 95 design units at 4 m each; `--scale` changes it.
- **Meshes:**
  - `SM_OmegaShip_Hull`: 136,692 triangles, 19 material slots.
  - `SM_OmegaShip_Glass`: 2,304 triangles. These are the reactor glass tubes, kept separate because they are translucent.
- **Textures:** one tiling 2048² armour-plate set for the whole ship.
  - BaseColor.
  - ORM (R = ambient occlusion, G = roughness).
  - Normal (OpenGL convention).

  Each material tints the set, so there are no per-part UV atlases to manage.
- **Axes:** in Blender the bow points +X, +Z is up and port is +Y. In Unreal that becomes (x, −y, z) in centimetres, with the bow along +X.

## How it was built and matched

1. **Shape.** The hull is lofted from keyed cross-sections:
   - upper and lower jaws;
   - spine and keel;
   - rear hull.

   Each section has two-facet armour chamfers and recessed window grooves. Lathes add the reactor rings, collars and engine drums. Bevelled boxes add the superstructure, armour slabs, radiators and the hangar mouth. Seeded scatters add the greebles, hazard stripes and window runs, so the detail is the same on every run.
2. **Camera.** The camera was solved by least squares against 17 landmarks marked on the concept, to 12 px RMS on the 1672×941 frame. The sides of the hull only constrained the vertical position. The planet's radius and centre were fitted to the concept's horizon curve.
3. **Look.**
   - Weathered off-white plating with red bands.
   - Warm windows and blue reactor glow.
   - A low sun.
   - An ocean planet: a procedural cloud and ocean shader, with an atmosphere glow and horizon haze computed from each view ray's closest approach to the planet.

   Cycles light linking keeps the ship's sun and the planet's sun separate, as concept artists effectively do.

**How close is it?** This is a close interpretation, not a pixel match. AI-style concept art is not geometrically consistent: the bow is drawn as if seen from above and the stern from below, and no real camera reproduces both. Overall proportions, layout, colour scheme and framing follow the concept. Small details (individual greebles, plate layout, exact window rows) are procedural stand-ins.

## Blender

You need Blender 4.2 or newer; it was developed and tested with Blender 5.3. Run from the repository root:

```bash
blender -b -P assets/omega_ship/blender/build_omega_ship.py -- --render --views --export --save-blend
```

The same works with the `bpy` module from PyPI (`pip install bpy`):

```bash
python assets/omega_ship/blender/build_omega_ship.py --render --export
```

You can also open the script in Blender's Text Editor and press **Run Script**. That only builds the scene, and it clears the current scene first.

Output goes to `assets/omega_ship/output/` (ignored by git) unless you pass `--out`. The images in `renders/` were made with `--render --views --res 1672x941 --samples 96`.

| Option | Effect |
| --- | --- |
| `--render` / `--views` | Render the hero shot / six review views. |
| `--export` | Write FBX, GLB, textures and `omega_manifest.json` for Unreal. |
| `--save-blend` | Save `omega_ship.blend` with packed textures. |
| `--res WxH`, `--samples N`, `--preview` | Render size, Cycles samples, fast draft settings. |
| `--scale M` | Metres per design unit on export (default 4.0). |
| `--tex-size N` | Texture resolution (default 2048). |
| `--seed N` | Re-roll the procedural details. |
| `--no-env` | Skip the planet, stars and fighters. |
| `--engines-on` | Light the engine bells. |

## Unreal Engine 5

1. Enable the **Python Editor Script Plugin** (Edit → Plugins), then restart the editor.
2. Open the level you want the ship in.
3. Choose **Tools → Execute Python Script…** and pick `assets/omega_ship/unreal/import_omega_ship.py`. In UE 5.0 and earlier it is under **File**.
4. Pilot the `Omega_ShotCamera` actor to see the concept framing.

The script reads `export/` next to it by default. To use a fresh build instead, it falls back to `output/export`, or you can set the `OMEGA_EXPORT_DIR` environment variable. It then does the following:

1. **Textures.** Imports the textures into `/Game/OmegaShip/Textures`:
   - the normal map as a normal map with its green channel flipped, because Unreal uses the DirectX convention;
   - ORM as linear masks.
2. **Meshes.** Imports the two FBX files as static meshes into `/Game/OmegaShip/Meshes`, converting metres to centimetres. Nanite is enabled on the hull.
3. **Materials.** Creates three master materials:
   - `M_OmegaHull`: plating;
   - `M_OmegaEmissive`: windows, lights and reactor;
   - `M_OmegaGlass`: translucent reactor glass.

   It then creates one material instance per Blender material, with colours and strengths read from the manifest, and assigns them by slot name.
4. **Scene.** Spawns the following, all labelled `Omega_*` (running the script again replaces them):
   - the ship;
   - key, fill and bounce lights at Blender's ratios;
   - a separate atmosphere sun on an unused lighting channel;
   - a `SkyAtmosphere` planet whose horizon sits where the concept's does;
   - a post-process volume with fixed exposure;
   - the CineCamera.

Exposure, sun and planet brightness are constants at the top of the script: `EXPOSURE_EV100`, `SUN_LUX`, `PLANET_SUN_LUX` and `EMISSIVE_BOOST`.

**Manual import.** If you'd rather not run the script, import the two FBX files as static meshes:

- **Import Normals:** on.
- **Convert Scene:** on.
- **Materials:** off.

Set the textures as follows:

- **Normal map:** compression *Normalmap*, *Flip Green Channel* on.
- **ORM:** compression *Masks*, sRGB off.

Then build a material: BaseColor × tint, ORM.G → roughness, ORM.R → AO, normal map → normal. The tint for each slot is listed in `omega_manifest.json`. The GLB that `--export` writes also opens directly in most viewers.

## Limitations

- **The Unreal script has not been run in a real editor.** Unreal isn't available where this was built. The script was only checked against a stub of the `unreal` module, which exercises its control flow and values. Expect to adjust exposure and atmosphere brightness, and to check the slot-name matching in the log, on first run.
- **The planet.**
  - In Blender it is a render backdrop made from shaders.
  - In Unreal it is a `SkyAtmosphere` with a plain ground colour and no clouds. Add a `VolumetricCloud` or a planet mesh if you want them.
- **The escort fighters** exist only in the Blender scene; they are not exported.
- **Fine detail is procedural.** Panel lines and grime come from a tiling texture, not unique per-part texturing.
