#include "eden/layout.h"

#include <cmath>

#include "eden/planet.h"

namespace eden {

const char* regionName(int r) {
    static const char* names[] = {"Ocean",      "Orison",  "Morrow",              "Vesper",       "Tarn",       "Kesh",
                                  "Aster",      "Rimeshield", "Hoarcap",          "Lantern Archipelago", "Sunder Isles", "Ember Chain"};
    if (r < 0 || r >= int(RegionId::Count)) return "Unknown";
    return names[r];
}

// The traced concept atlas has no polar caps: north of 57.6 N and south of 84 S is open ocean
// (and sea ice where it is cold enough).
double EdenLayout::southCapLat(double) const { return -91.0; }
double EdenLayout::northCapLat(double) const { return 91.0; }

// Macro geography (land, coastlines, regions, relief belts, biome families) comes from the traced
// concept atlas (content/trace, tools/trace_concept_atlas.py). This layout adds what the map does
// not draw explicitly: named anchors, endorheic basins in the deserts, the map's volcanoes, the
// ocean floor (mid-ocean rises and trenches) and the Hullfall crash scar.
static EdenLayout buildLayout() {
    EdenLayout L;
    using R = RegionId;

    // ---------------------------------------------------------------- closed basins (deserts)
    // Saltglass Basin: the pale salt flat in Tarn's south-western desert (stepped pluvial shores).
    L.basins.push_back({"Saltglass Basin", {-66.6, -92.0}, 480, 120, 600, true, true, false});
    // Ochre Pan: the silicate desert in southern Vesper.
    L.basins.push_back({"Ochre Pan", {-68.2, 92.1}, 360, 180, 450, true, false, false});

    // ---------------------------------------------------------------- volcanoes drawn on the map
    L.hotspots.push_back({"Riftfire", {27.03, 99.94}, 70, 3600, R::Kesh});
    L.hotspots.push_back({"Smokecrown", {-54.24, 120.56}, 60, 3100, R::Vesper});
    L.hotspots.push_back({"Ashmount", {-70.09, -131.77}, 55, 3400, R::Tarn});
    L.hotspots.push_back({"Cinderhorn", {-74.52, -125.79}, 50, 2900, R::Tarn});

    // ---------------------------------------------------------------- ocean floor
    L.oceanRidges.push_back({"Medial Rise", {{52, -72}, {38, -63}, {24, -56}, {14, -46}, {2, -40}, {-12, -18}}, 2300, 160, false});
    L.oceanRidges.push_back({"Austral Rise",
        {{-40, -170}, {-46, -140}, {-50, -110}, {-48, -80}, {-44, -50}, {-50, -20}, {-48, 10}, {-42, 40}}, 2100, 170, false});
    L.oceanRidges.push_back({"Antimeridian Rise", {{46, -178}, {26, -176}, {8, 176}, {-14, -178}, {-36, 172}}, 2200, 160, false});
    L.oceanRidges.push_back({"Western Rise", {{-2, 76}, {-14, 82}, {-30, 84}, {-48, 78}}, 2000, 150, false});
    L.trenches.push_back({"Tarn Trench", {{48, -164}, {36, -166}, {24, -161}, {12, -151}, {1, -141}}, -4300, 55});
    L.trenches.push_back({"Morrow Trench", {{52, 167}, {41, 158}, {31, 151}}, -3800, 50});
    L.trenches.push_back({"Vesper Trench", {{-5, 132}, {-6.5, 144}, {-10, 155}}, -3200, 45});

    // The MONOLITH came down on the Hullfall headland: a scar beside the wreck's shallows.
    L.craters.push_back({"Hullfall Crash Scar", {-23.90, 114.02}, 6, 90, 40});

    // ---------------------------------------------------------------- anchors / named places
    // Positions are the measured leader-line dots of the concept atlas (docs/CONCEPT_TRACE_NOTES.md).
    L.anchors.push_back({"Hullfall", {-24.0, 114.0}, AnchorKind::MajorCity, R::Vesper,
                         "Fixed anchor (24 S, 114 E). Coastal city on the inlet where the MONOLITH wreck lies in the shallows.",
                         true, 1400000});
    L.anchors.push_back({"Stormglass", {-5.973, -97.758}, AnchorKind::MajorCity, R::Aster,
                         "Ring city on the bay of the Stormglass continent.", true, 1100000});
    L.anchors.push_back({"Riftport", {5.726, 105.914}, AnchorKind::MajorCity, R::Kesh,
                         "Rift-valley capital of Kesh, below the Riftfire volcano.", false, 1600000});
    L.anchors.push_back({"Redglass Harbor", {-56.563, -79.359}, AnchorKind::MajorCity, R::Tarn,
                         "Great harbour city of Tarn on its eastern bay.", true, 2000000});
    L.anchors.push_back({"Wavegate", {-55.316, 59.742}, AnchorKind::MajorCity, R::Vesper,
                         "Strait city between Orison's eastern arm and southern Vesper.", true, 1300000});
    L.anchors.push_back({"Undertide", {-72.076, -24.164}, AnchorKind::City, R::Orison,
                         "Lagoon city in Orison's far south.", true, 650000});
    L.anchors.push_back({"Drowned Archive", {-15.517, 16.5}, AnchorKind::SubmergedSite, R::Morrow,
                         "Ring-city ruins half drowned in Morrow island's lagoon.", true, 0});
    L.anchors.push_back({"Saltglass Terraces", {-66.887, -97.289}, AnchorKind::BasinSite, R::Tarn,
                         "Stepped salt shorelines on the western rim of the Saltglass Basin.", false, 0});
    L.anchors.push_back({"Nacre Redbelt", {9.327, 61.617}, AnchorKind::Region, R::Kesh,
                         "Heart of the crimson canopy belt in western Kesh.", false, 0});
    L.anchors.push_back({"Lumen Relay", {-42.038, -7.523}, AnchorKind::Landmark, R::Orison,
                         "Relay spire on Orison's snow massif.", false, 0});
    return L;
}

const EdenLayout& edenLayout() {
    static const EdenLayout L = buildLayout();
    return L;
}

}  // namespace eden
