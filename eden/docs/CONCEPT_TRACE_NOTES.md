# Concept atlas trace: notes

Status, 2026-12-07: **implemented** (generator v8). The owner resumed EDEN on 2026-12-07. The
cooked atlas is now baked from the traced concept map: land and coastlines, regions, relief belts
and biome families follow `reference/eden_concept_atlas.webp`. Heights, depths, rivers and all
finer detail are still generated; the trace is only a prior.

## What was built

* `tools/trace_concept_atlas.py` (numpy + Pillow) writes `content/trace/{landness,class,relief,region}.png`
  (equirectangular 2048×1024) and `trace.json`, plus review images in `docs/trace/`.
* Clean-up before classification: label text, leader lines, title, legend, painted clouds and
  smoke are inpainted from their surroundings. City icons (drawn 600–2,500 km wide) get the
  surrounding lowland class and no relief.
* Land/ocean: red-channel threshold, plus smooth teal water connected to the ocean, plus authored
  water for the Hullfall inlet, Redglass harbour, Undertide lagoon, Drowned Archive lagoon and the
  Wavegate strait, plus the authored Hullfall headland so that 24° S, 114° E is coastal.
* Biome class: nearest prototype colour on a 7×7 mean, mode filtered; pale salt flats inside the
  deserts are desert, not highland; tidal marsh is kept only within 14 px of water.
* Relief: highland/frost/volcanic share plus texture energy.
* Bake (`core/src/atlas.cpp`, `core/src/trace.cpp`): land from `landness > 0.5` after a small
  domain warp (≈25 km, suppressed near coastal anchors); region from the nearest traced land
  texel; ridged mountain belts up to 3.5 km from the relief raster; temperature and moisture
  pulled toward per-class targets (`kClassTemp`, `kClassMoist`); volcanic field from the volcanic
  class. The trace files' hash is stored in the cooked atlas and folded into every content key.
* Layout (`core/src/layout.cpp`): anchors at the measured dots, the Saltglass Basin on the pale
  salt flat and the Ochre Pan in the Vesper desert (both endorheic), the map's four volcanoes as
  peaks, and the Hullfall crash scar. Eden's southern hemisphere uses a milder latitude
  temperature profile, because the map places deserts and forests at 55–80° S.

## Result (seed `0x00EDE7A7E5A11`)

Land 45.2 % of the sphere, 48 catalogued rivers, 2 endorheic sinks. Side-by-side check:
`docs/trace/compare_concept_vs_g8.png`. Probe (`eden_cook --probe`):

| Anchor | Elevation | Biome | Coast distance |
|---|---|---|---|
| Hullfall (−24, 114) | 190 m | Redbelt | 5.3 km (shore just south; the wreck lies in the shallows) |
| Saltglass Basin centre | 120 m | Saltglass (salt pan) | inland |
| Saltglass Terraces | 194 m | Silicate Desert | inland |
| Lumen Relay | 4,278 m | Rime Ice | inland |

The other named cities sit 50–700 km from water at their map dots, because the icons are not to
scale. The settlement layer therefore places each coastal city on the nearest shore to its dot.

## Reference files (supplied by the owner on 2026-12-06)

| File | Size | Use |
|---|---|---|
| `eden/reference/eden_concept_atlas.webp` | 1536×1024 | Illustrated world map (the brief's "Eden-World-Map" role) |
| `eden/reference/hullfall_ground_reference.webp` | 1672×941 | Ground-level art target for the Hullfall crash sector |
| `eden/reference/monolith_orbit_reference.webp` | 1672×941 | The MONOLITH ship (shape and markings for the Hullfall wreck) |

## Georeference decision

Mercator projection with a full 360° longitude wrap. The Hullfall label dot is pinned to 24° S,
114° E, which the brief fixes.

* `s = 1536 / (2π) = 244.46 px/rad`
* `lon(x) = 114 + (x − 1223.5) · 360/1536`, wrapped to [−180, 180). The seam is at −172.76°;
  both map edges are open ocean.
* `lat(y) = atan(sinh((301.97 − y) / s))`. The equator is at y = 301.97, the top edge at
  57.57° N and the bottom edge at 84.03° S.

**Why Mercator.** It is the only cylindrical projection that keeps the whole illustrated map on
the globe while putting the Hullfall dot (upper half of the image) at 24° S. Equal-area and Miller
variants either push the bottom of the map past the pole or leave the northern hemisphere empty.
Mercator is conformal, so local shapes match the map.

**Consequence.** Most land lies in the southern hemisphere. The lower part of the map (the
deserts, Undertide, the frostland) falls at 57–80° S and looks compressed towards the pole on
the globe, as Antarctica does on Mercator maps. North of 57.6° N is open ocean and sea ice.

## Measured anchor pixels (leader-line dots)

| Site | Pixel (x, y) | Lat | Lon |
|---|---|---|---|
| Monolith / Hullfall | (1223.5, 407.5) | −24.00 | 114.00 |
| Stormglass | (320, 327.5) | −5.97 | −97.76 |
| Drowned Archive | (807.5, 369) | −15.52 | 16.50 |
| Riftport | (1189, 277.5) | 5.72 | 105.91 |
| Redglass Harbor | (398.5, 596) | −56.56 | −79.36 |
| Wavegate | (992, 586.5) | −55.32 | 59.74 |
| Undertide | (634, 753.5) | −72.08 | −24.16 |

Spec anchors that are not drawn on the map, with proposed placements:

* **Saltglass Terraces**: the pale salt flat in the south-west desert, about (322, 690).
* **Nacre Redbelt**: the red belt in the west of the Riftport continent, about (1000, 262).
* **Lumen Relay**: the Orison snow massif, about (705, 500).

## Findings

* **Land/ocean.** A 5×5 box mean of the red channel above 10 separates open ocean (R ≈ 0–5)
  from land very well. The title, the legend and the label text and leader lines still have to be
  masked out.
* **Shallow teal water inside inlets, harbours and lagoons** is painted in the same colours and
  texture as tidal marsh and forest. Measured mean RGB values: inlet water (56, 119, 105),
  legend marsh (61, 103, 92), lagoon (54, 82, 70), forest (34, 62, 57). Colour alone cannot
  separate them. Plan: author water polygons for the Hullfall inlet, the Redglass bay, the
  Undertide lagoon, the Drowned Archive lagoon, Wavegate harbour and Stormglass bay.
* **City icons are not to scale.** They span 40–100 px, which is about 600–2,500 km. Generated
  cities use realistic sizes centred on the dots.
* **Hullfall.** The dot lies about 9 px (about 210 km) from the drawn inlet shore. An authored
  headland is needed so that 24° S, 114° E is coastal, with the wreck in shallow water against
  a cliffed shore as in `hullfall_ground_reference`.
* **Biome legend (7)**: Bluegreen Forest, Crimson Canopy, Tidal Marsh, Silicate Desert,
  Volcanic Belt, Mineral Highlands and Frostland. These map to the existing families Cyanveld,
  Redbelt, Wetlands, Ochre Steppe (renamed Silicate Desert), Volcanic, Highlands and
  PolarIce/Frostmoss. Keep Saltglass, Umbral Weald and Frostmoss as extra families, since at
  least eight are required. Olive-green lowlands are not in the legend; treat them as Bluegreen
  Forest. Nearest-centroid on the legend colours alone misclassifies olive as marsh, so use
  prototypes sampled from the map.
* **Legend swatch mean RGB**: bluegreen (21, 61, 62), crimson (76, 50, 52), marsh
  (61, 103, 92), desert (167, 134, 97), volcanic (49, 46, 43), highland (133, 136, 137),
  frost (140, 170, 191). Deep ocean is (1, 26, 37).
* **Visible volcanoes**: Riftport continent (about 1108, 185), south-west continent (about
  175, 700), and the north-east of the south-east continent (about 1258, 540, with smoke).
  Painted clouds sit at about (35–170, 690–800). Mask them and fill from the surrounding classes.

## Region plan

* **Vesper**: the south-east continent and the eastern arm (Hullfall, Wavegate)
* **Orison**: the west lobe and the western arm (Undertide)
* **Tarn**: the south-west continent (Redglass Harbor)
* **Kesh**: the north-east continent (Riftport)
* **Morrow**: the Drowned Archive island
* **Aster**: the Stormglass continent
* **Sunder Isles**: the mid-west island and small isles
* **Hoarcap**: the north-west archipelago
* **Rimeshield**: the north-east snowy islands
* **Lantern Archipelago**: the eastern islands
* **Ember Chain**: the far-west island

## Art direction from the references

* Every named city uses ring and radial architecture.
* The MONOLITH wreck has grey-white hull panels, red stripes, blue reactor cylinders and an
  engine cluster. At Hullfall it should be about 3 km long.
* Ground palette: teal ferns and translucent leaves, crimson shrubs, dark wet basalt, clear
  turquoise shallows, waterfalls off cliffs, and a large moon in the sky.

## Original plan (done)

1. Write `tools/trace_concept_atlas.py` (numpy and Pillow only). It produces
   `core/src/generated/concept_trace.inc` (coast polygons, biome raster, relief raster, vents
   and anchors) plus review PNGs.
2. Switch the layout and the bake to the traced polygons and the biome prior, with a much
   smaller domain warp, and bump `kGeneratorVersion`.
3. Re-run Gate A and compare the cooked overview with the map side by side.
