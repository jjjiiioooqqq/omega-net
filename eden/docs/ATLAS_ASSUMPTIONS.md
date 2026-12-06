# Eden atlas assumptions

The build prompt names an approved reference atlas, anchor list and region notes, but no such
files are in the repository, the owner's linked Drive/Gmail, or anywhere else on this machine.
The prompt says that when those files are missing, an original atlas is seeded and the
assumptions are written down. This file is that record. Every choice below is in code
(`core/src/layout.cpp`) and can be replaced by the approved atlas later without touching the
sampler, streaming or hazard code.

## Fixed by the prompt

| Item | Value used | Where |
|---|---|---|
| Planet | Eden, mean radius 6,371 km, Earth-sized | `core/include/eden/planet.h` (`kPlanetRadius`) |
| Hullfall | 24° S, 114° E, a coastal major city on the west coast of **Vesper** | `layout.cpp` anchor `Hullfall` |
| Regions named | Orison, Tarn, Vesper | continents in `layout.cpp` |
| Anchors named | Drowned Archive, Saltglass Terraces, Nacre Redbelt, Lumen Relay | `layout.cpp` anchors |
| Biome families | at least 8, including blue-green lowlands, a warm red growth belt, highlands, polar land/ice, volcanic ground, coastal wetlands | `core/include/eden/biome.h` (10 land families) |

## Seeded here (assumptions)

* **Seed.** World seed `0x00EDE7A7E5A11`, atlas resolution 6 × 512² cells (~19.5 km per cell).
  Content keys mix in the seed and `kGeneratorVersion`, so changing either rebuilds every cache.
* **Continents.** Eight landmasses with hand-placed outlines warped by noise: Orison, Morrow,
  Vesper, Tarn, Kesh, Aster, Sunder (Major/Minor) and the Lantern Great Isle across the antimeridian.
  The polar caps are land under ice. About 30.6 % of the surface is land (`eden_cook` prints the
  measured value).
* **Hullfall's setting.** Vesper's west coast runs at about 113.8° E near 24° S, so Hullfall is a
  real coastal city with ocean to the west. A 16 km crater, "Hullfall Crash Sector", lies 1° to the
  south-east. Nothing in the generator treats Hullfall differently; it is one anchor among many.
* **Anchor placement.**
  * Drowned Archive: 7.6° N, 21.6° E, a submerged site on the Orison shelf (marine anchor).
  * Saltglass Terraces: 22° N, 128° W, a terraced endorheic salt basin in Tarn.
  * Nacre Redbelt: 12° S, 132° E, the warm red growth belt on Vesper's north-east coast.
  * Lumen Relay: 42° N, 18° E, a highland station on the Lumen Heights plateau in Orison.
  * Other named cities (Aubade, Calder, Seravel, Morrowgate, Tarnhold, Keshvar, Vesperine,
    Redbelt Landing, Glasshaven, Aster Reach, Emberhold, Lantern Crown Port) give each continent
    a capital. Most settlements (≥ 1000) are generated, not authored.
* **Biome families (10 land + 4 marine).** Cyanveld (blue-green lowlands), Redbelt (warm red
  growth belt), Highlands, Polar Ice, Volcanic, Wetlands (coastal), Saltglass flats, Ochre
  Steppe, Umbral Weald (dark forest), Frostmoss (tundra); Shelf Sea, Deep Ocean, Reef
  Shallows, Sea Ice. Colours are original, not Earth palettes.
* **Climate.** Temperature by latitude and elevation lapse rate; moisture from blended zonal
  wind belts, continentality and rain shadow behind ridges. It is a plausible procedural climate
  model, not a simulation.
* **Hydrology.** Priority-flood drainage: every river ends in the ocean or in one of three
  labelled endorheic sinks (Saltglass, Ashpan, Red Pan). Small closed depressions are filled
  with sediment, apart from two designed lakes and a few deep natural ones.
* **Names.** Made from syllables by `core/src/names.cpp`, seeded by stable IDs.

## Not assumed

* Nothing is copied from Earth geography, real cities, GTA or any other game.
* There is no player character, mission or story content.
