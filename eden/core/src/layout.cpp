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

double EdenLayout::southCapLat(double lon) const {
    double l = lon * kDegToRad;
    return -67.0 + 3.4 * std::sin(2.0 * l + 0.4) + 2.0 * std::sin(5.0 * l + 1.3) + 1.2 * std::sin(9.0 * l + 2.1) +
           0.7 * std::sin(17.0 * l + 0.3);
}
double EdenLayout::northCapLat(double lon) const {
    double l = lon * kDegToRad;
    return 80.5 + 2.4 * std::sin(3.0 * l + 0.7) + 1.3 * std::sin(7.0 * l + 2.0) + 0.6 * std::sin(13.0 * l + 1.1);
}

static EdenLayout buildLayout() {
    EdenLayout L;
    using R = RegionId;
    // ---------------------------------------------------------------- continents (lat, lon)
    // Orison: broad northern continent; Seravel peninsula to the south, Gulf of Aubade cutting in from
    // the west, an eastern arm enclosing the Inner Gulf.
    L.continents.push_back({"Orison", R::Orison,
        {{66, -30}, {70, -24}, {72, -12}, {71.5, -2}, {73, 8}, {72, 20}, {73.5, 32}, {71, 44}, {69, 55}, {65, 64},
         {60, 70}, {54, 72}, {48, 69}, {43, 66}, {38, 64}, {33, 62}, {28, 60}, {25, 57}, {27, 52}, {31, 50},
         {34, 47}, {37, 43}, {36, 38}, {32, 35}, {27, 33}, {22, 31}, {17, 28}, {12, 25.5}, {8.5, 23}, {8, 20},
         {10, 17.5}, {14, 16.5}, {19, 15}, {23, 12}, {26, 8}, {28.5, 3}, {31, -1}, {33.5, -4}, {37, -6},
         {39, -10}, {41, -14}, {43.5, -16}, {44, -11}, {42.5, -6}, {44.5, -3}, {47, -6}, {48.5, -12}, {50, -19},
         {52, -25}, {56, -30}, {60, -32}, {63, -32}}});
    // Morrow: north-eastern landmass with the Thorn peninsula and the deep Morrow Gulf.
    L.continents.push_back({"Morrow", R::Morrow,
        {{60, 86}, {64, 92}, {66.5, 102}, {67, 113}, {65.5, 124}, {63, 134}, {61, 143}, {58, 150}, {55.5, 157},
         {54, 165}, {51, 167}, {48.5, 163}, {49.5, 157}, {47, 152}, {43, 150}, {39, 148.5}, {35, 146.5}, {31, 143},
         {27.5, 139}, {23.5, 134.5}, {20, 129.5}, {18.5, 125}, {22, 123}, {26.5, 122.5}, {30.5, 121}, {33.3, 118.8},
         {32.8, 116.5}, {29.5, 115.5}, {25.5, 114}, {21.5, 111.5}, {20.5, 107}, {23, 103}, {26.5, 99.5}, {30, 96},
         {33.5, 92.5}, {37.5, 89.5}, {42, 87.5}, {46.5, 86}, {51, 85}, {55.5, 84.5}}});
    // Vesper: southern-eastern continent; Hullfall on the west coast at 24 S 114 E, Nacre Horn to the north,
    // Gulf of Greyspine on the east.
    L.continents.push_back({"Vesper", R::Vesper,
        {{-10, 113.5}, {-8, 117}, {-5.5, 120}, {-4, 124.5}, {-6, 127}, {-7.5, 131}, {-7, 136}, {-8.5, 141},
         {-10.5, 146}, {-13.5, 150}, {-16, 154}, {-19.5, 157}, {-23.5, 158.5}, {-27, 156.5}, {-29.5, 153.5},
         {-28, 150.5}, {-30, 149}, {-32.5, 151.5}, {-35, 153}, {-38.5, 150.5}, {-42, 146.5}, {-44.5, 142},
         {-46.5, 137}, {-46, 131.5}, {-43.5, 129}, {-44.5, 125}, {-43, 120.5}, {-40, 116.5}, {-36, 113}, {-32, 112},
         {-29, 112.6}, {-26.5, 113.4}, {-25.2, 113.75}, {-24, 113.82}, {-22.6, 113.7}, {-20.5, 112.6},
         {-17.5, 111.2}, {-14, 111.5}, {-12, 112.3}}});
    // Tarn: western continent; Tarnspire cordillera on the west coast, Hollow Bay in the north, the Ember
    // peninsula and Gulf of Embers in the south.
    L.continents.push_back({"Tarn", R::Tarn,
        {{52, -158}, {55, -152}, {57, -143}, {56, -134}, {53, -128}, {50, -126}, {48.5, -122}, {50, -117}, {53, -116},
         {55, -112}, {53, -105}, {49, -100}, {45, -97}, {41, -94}, {36, -92.5}, {31, -93.5}, {27, -96}, {24, -94},
         {20, -95.5}, {16, -99}, {12, -101}, {8, -100}, {4, -103}, {0, -105}, {-4, -107}, {-9, -109.5}, {-13, -111},
         {-15.5, -113}, {-14, -116}, {-10, -117.5}, {-6, -119}, {-2.5, -121.5}, {-3.5, -126}, {-2, -131}, {1, -135},
         {5, -138}, {9, -142}, {13, -146}, {17, -150}, {21, -154}, {26, -157.5}, {31, -160}, {36, -162},
         {41, -163.5}, {46, -162}, {49, -160}}});
    // Kesh: equatorial-southern continent with the Keshvar Bight and a long southern tail.
    L.continents.push_back({"Kesh", R::Kesh,
        {{9, -64}, {10, -55}, {8.5, -47}, {6, -41}, {3, -35}, {-1, -31}, {-6, -28.5}, {-11, -27.5}, {-15, -29.5},
         {-17, -33}, {-20, -36}, {-23, -34}, {-27, -32.5}, {-31, -34}, {-35, -37}, {-39, -40}, {-43, -44},
         {-46.5, -48}, {-48.5, -53}, {-47, -57}, {-44, -59}, {-41, -63}, {-37, -67}, {-33, -70.5}, {-28, -73},
         {-23, -75.5}, {-18, -77.5}, {-13, -78}, {-8, -76}, {-4, -73}, {0, -70}, {4, -68}}});
    // Aster: mid-sized southern landmass in the western ocean, with the Spur peninsula.
    L.continents.push_back({"Aster", R::Aster,
        {{-14, 48}, {-13, 55}, {-16, 61}, {-19, 66}, {-24, 70}, {-27, 66.5}, {-30, 68}, {-29, 71.5}, {-34, 69},
         {-37.5, 64}, {-38, 57}, {-35.5, 51}, {-31.5, 47.5}, {-31.5, 41.5}, {-30.5, 38.5}, {-28.5, 40}, {-27, 44.5},
         {-22, 44}, {-17.5, 45}}});
    // Sunder Isles between Orison and Morrow.
    L.continents.push_back({"Sunder Major", R::SunderIsles,
        {{41, 74}, {42.2, 75.6}, {41.8, 77.8}, {40.2, 79.6}, {38.6, 79.2}, {37.2, 77.8}, {36.4, 75.8}, {37.6, 74.8}, {39.4, 74.6}}});
    L.continents.push_back({"Sunder Minor", R::SunderIsles,
        {{47.2, 79}, {48.6, 80.4}, {48.4, 82}, {46.9, 83.2}, {45.4, 82.4}, {45.2, 80.6}}});
    // Lantern Archipelago straddles the antimeridian (longitudes unwrapped past 180).
    L.continents.push_back({"Lantern Great Isle", R::LanternArchipelago,
        {{3.2, 178.2}, {3.9, 179.4}, {3.6, 180.8}, {2.6, 181.7}, {1.2, 182.0}, {-0.4, 181.2}, {-0.6, 180.1},
         {-0.2, 178.9}, {0.6, 177.9}, {1.8, 177.5}}});

    // ---------------------------------------------------------------- mountain ranges
    L.ridges.push_back({"Spinewall", {{68, 50}, {61, 55}, {53, 57.5}, {45, 52}, {37, 45}}, 4200, 150, false});
    L.ridges.push_back({"Lumen Crest", {{45.5, 9}, {43.2, 15.5}, {40.5, 23}}, 2400, 85, false});
    L.ridges.push_back({"Calder Fells", {{63, -24}, {55, -20}, {50, -14}}, 2100, 110, false});
    L.ridges.push_back({"Seravel Ridge", {{26, 20}, {19, 21.5}, {12, 21}}, 1600, 70, false});
    L.ridges.push_back({"Thornback Range", {{60, 100}, {54, 117}, {48, 131}, {42, 140}}, 5200, 175, false});
    L.ridges.push_back({"Morrow Fire Coast", {{41, 151}, {33, 145}, {25, 136}}, 2600, 60, true});
    L.ridges.push_back({"Greyspine", {{-14, 150}, {-24, 152.5}, {-34, 148}, {-41, 140}}, 3000, 135, false});
    L.ridges.push_back({"Tarnspire Cordillera",
        {{52, -152}, {42, -158.5}, {32, -156}, {22, -149}, {12, -142}, {2, -135}, {-7, -125}}, 5800, 165, true});
    L.ridges.push_back({"Hollow Hills", {{48, -112}, {40, -106}, {32, -102}}, 1500, 150, false});
    L.ridges.push_back({"Keshmont Massif", {{2, -60}, {-10, -58}, {-22, -55}, {-33, -58}}, 3800, 145, false});
    L.ridges.push_back({"Aster Spine", {{-17, 52}, {-25, 58}, {-33, 62}}, 2800, 110, false});
    L.ridges.push_back({"Hoarspine", {{-74, -40}, {-78, 20}, {-75, 80}}, 2200, 220, false});

    L.plateaus.push_back({"Lumen Heights", {42.5, 17}, 480, 1350});
    L.plateaus.push_back({"Vesper Tablelands", {-31, 136}, 650, 520});
    L.plateaus.push_back({"Tarn High Steppe", {38, -122}, 700, 900});
    L.plateaus.push_back({"Kesh Uplands", {-20, -50}, 600, 600});
    L.plateaus.push_back({"Rimeshield Dome", {-90, 0}, 2200, 2400});
    L.plateaus.push_back({"Hoarcap Dome", {90, 0}, 900, 1200});

    L.basins.push_back({"Saltglass Basin", {22, -128}, 360, 140, 700, true, true, false});
    L.basins.push_back({"Ashpan Basin", {-28, -50}, 240, 260, 650, true, false, false});
    L.basins.push_back({"Red Pan", {-30.5, 134}, 260, 110, 420, true, false, false});
    L.basins.push_back({"Calder Mere", {56, -2}, 180, 170, 380, false, false, true});
    L.basins.push_back({"Morrow Deep Lake", {50, 120}, 140, 420, 500, false, false, true});

    L.hotspots.push_back({"Ember Prime", {-29.5, 95.5}, 85, 1900, R::EmberChain});
    L.hotspots.push_back({"Ember Second", {-32.4, 92.2}, 65, 1150, R::EmberChain});
    L.hotspots.push_back({"Ember Tail", {-35.1, 89.4}, 55, 650, R::EmberChain});
    L.hotspots.push_back({"Lantern West", {-4, 168}, 95, 950, R::LanternArchipelago});
    L.hotspots.push_back({"Lantern Reach", {-1.5, 173}, 110, 1200, R::LanternArchipelago});
    L.hotspots.push_back({"Lantern Crown", {1.5, 179.6}, 150, 1600, R::LanternArchipelago});
    L.hotspots.push_back({"Lantern Dawn", {3.5, -176.5}, 120, 1100, R::LanternArchipelago});
    L.hotspots.push_back({"Lantern Ember", {5.8, -171.8}, 85, 750, R::LanternArchipelago});
    L.hotspots.push_back({"Lantern Far", {8, -167}, 75, 520, R::LanternArchipelago});
    L.hotspots.push_back({"Cinder Reach", {30, -150}, 70, 4300, R::Tarn});
    L.hotspots.push_back({"Ashcrown", {18, -146}, 60, 3700, R::Tarn});
    L.hotspots.push_back({"Morrow Kiln", {36, 147}, 50, 3300, R::Morrow});
    L.hotspots.push_back({"Hearthmount", {64, 10}, 60, 2500, R::Orison});
    L.hotspots.push_back({"Ashveil", {-38, 146}, 55, 2400, R::Vesper});
    L.hotspots.push_back({"Sunder Cone", {38.6, 76.6}, 60, 1300, R::SunderIsles});
    L.hotspots.push_back({"Aster Kiln", {-36, 60}, 50, 2100, R::Aster});

    // ---------------------------------------------------------------- ocean floor
    L.oceanRidges.push_back({"Medial Rise", {{52, -72}, {38, -63}, {24, -56}, {14, -46}, {2, -40}, {-12, -18}}, 2300, 160, false});
    L.oceanRidges.push_back({"Austral Rise",
        {{-55, -180}, {-57, -140}, {-54, -100}, {-58, -60}, {-55, -20}, {-57, 20}, {-54, 60}, {-57, 100}, {-55, 140}, {-55, 180}},
        2100, 170, false});
    L.oceanRidges.push_back({"Antimeridian Rise", {{46, -178}, {26, -176}, {8, 176}, {-14, -178}, {-36, 172}}, 2200, 160, false});
    L.oceanRidges.push_back({"Western Rise", {{-2, 76}, {-14, 82}, {-30, 84}, {-48, 78}}, 2000, 150, false});
    L.trenches.push_back({"Tarn Trench", {{48, -164}, {36, -166}, {24, -161}, {12, -151}, {1, -141}}, -4300, 55});
    L.trenches.push_back({"Morrow Trench", {{52, 167}, {41, 158}, {31, 151}}, -3800, 50});
    L.trenches.push_back({"Vesper Trench", {{-5, 132}, {-6.5, 144}, {-10, 155}}, -3200, 45});

    L.craters.push_back({"Hullfall Crash Sector", {-24.55, 115.05}, 16, 260, 120});

    // ---------------------------------------------------------------- anchors / named places
    L.anchors.push_back({"Hullfall", {-24.0, 114.0}, AnchorKind::MajorCity, R::Vesper,
                         "Fixed anchor from the Hullfall sector brief (24 S, 114 E). Coastal city beside the crash sector.", true, 1400000});
    L.anchors.push_back({"Drowned Archive", {7.6, 21.6}, AnchorKind::SubmergedSite, R::Orison,
                         "Submerged ruin field on the shelf off the Seravel peninsula.", true, 0});
    L.anchors.push_back({"Saltglass Terraces", {22.0, -128.0}, AnchorKind::BasinSite, R::Tarn,
                         "Stepped salt shorelines in the endorheic Saltglass Basin.", false, 0});
    L.anchors.push_back({"Nacre Redbelt", {-12.0, 132.0}, AnchorKind::Region, R::Vesper,
                         "Core of Vesper's warm red growth belt.", false, 0});
    L.anchors.push_back({"Lumen Relay", {42.0, 18.0}, AnchorKind::Landmark, R::Orison,
                         "Relay spire on the Lumen Heights plateau.", false, 0});
    L.anchors.push_back({"Aubade", {44.9, -4.2}, AnchorKind::MajorCity, R::Orison, "Orison capital at the head of the Gulf of Aubade.", true, 2100000});
    L.anchors.push_back({"Calder", {56.2, -5.6}, AnchorKind::City, R::Orison, "Lake city on Calder Mere.", false, 420000});
    L.anchors.push_back({"Seravel", {12.6, 17.4}, AnchorKind::City, R::Orison, "Port on the Seravel peninsula.", true, 610000});
    L.anchors.push_back({"Morrowgate", {33.6, 117.8}, AnchorKind::MajorCity, R::Morrow, "Delta metropolis at the head of the Morrow Gulf.", true, 1800000});
    L.anchors.push_back({"Tarnhold", {36.0, -110.0}, AnchorKind::MajorCity, R::Tarn, "Tarn plains capital.", false, 1500000});
    L.anchors.push_back({"Keshvar", {-18.0, -40.0}, AnchorKind::MajorCity, R::Kesh, "Kesh highland capital.", false, 1200000});
    L.anchors.push_back({"Vesperine", {-32.8, 151.35}, AnchorKind::City, R::Vesper, "Eastern Vesper harbour city.", true, 780000});
    L.anchors.push_back({"Redbelt Landing", {-9.6, 128.0}, AnchorKind::City, R::Vesper, "River port in the Nacre Redbelt.", false, 260000});
    L.anchors.push_back({"Glasshaven", {20.6, -126.4}, AnchorKind::City, R::Tarn, "Salt-works town on the Saltglass terraces.", false, 90000});
    L.anchors.push_back({"Aster Reach", {-31.0, 46.9}, AnchorKind::City, R::Aster, "Harbour city at the root of the Spur.", true, 340000});
    L.anchors.push_back({"Emberhold", {-29.5, 95.1}, AnchorKind::City, R::EmberChain, "Volcanic island harbour.", true, 70000});
    L.anchors.push_back({"Lantern Crown Port", {1.4, 179.2}, AnchorKind::City, R::LanternArchipelago, "Port on the antimeridian isle.", true, 120000});
    return L;
}

const EdenLayout& edenLayout() {
    static const EdenLayout L = buildLayout();
    return L;
}

}  // namespace eden
