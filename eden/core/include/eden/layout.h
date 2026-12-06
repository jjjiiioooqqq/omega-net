// Authored macro geography for Eden (original fictional layout, Anteva Studios).
//
// No Eden-World-Map.png / Eden-Hullfall-Sector.html reference was available in the workspace, so this
// is a seeded original atlas built around the fixed anchors from the brief (see
// docs/ATLAS_ASSUMPTIONS.md). Everything downstream (terrain, rivers, cities, hazards) is generated
// from these structured coordinates, never from illustration pixels.
#pragma once
#include <string>
#include <vector>

namespace eden {

struct LatLon {
    double lat = 0, lon = 0;
};

enum class RegionId : int {
    Ocean = 0,
    Orison = 1,
    Morrow = 2,
    Vesper = 3,
    Tarn = 4,
    Kesh = 5,
    Aster = 6,
    Rimeshield = 7,
    Hoarcap = 8,
    LanternArchipelago = 9,
    SunderIsles = 10,
    EmberChain = 11,
    Count = 12
};
const char* regionName(int region);

struct ContinentDef {
    std::string name;
    RegionId region;
    std::vector<LatLon> outline;  // planar (lon, lat) polygon; longitudes may be unwrapped past +-180
};

struct RidgeDef {
    std::string name;
    std::vector<LatLon> path;
    double heightM;   // crest height above local base
    double widthKm;   // gaussian half-width
    bool volcanic;    // volcanic arc (feeds volcanic biome field)
};

struct PlateauDef {
    std::string name;
    LatLon center;
    double radiusKm;
    double heightM;
};

struct BasinDef {
    std::string name;
    LatLon center;
    double radiusKm;
    double floorM;     // absolute floor elevation
    double rimM;       // rim height above surroundings
    bool endorheic;    // explicitly labelled closed basin (rivers may terminate here)
    bool terraced;     // stepped pluvial shorelines
    bool lake = false; // designed exorheic lake basin (kept as open water)
};

struct HotspotDef {
    std::string name;
    LatLon center;
    double radiusKm;
    double peakM;      // absolute summit elevation
    RegionId region;   // region assigned to land it raises
};

struct TrenchDef {
    std::string name;
    std::vector<LatLon> path;
    double depthM;     // extra depth at axis (negative)
    double widthKm;
};

struct CraterDef {
    std::string name;
    LatLon center;
    double radiusKm;
    double rimM;
    double floorDepthM;
};

enum class AnchorKind { MajorCity, City, Landmark, Region, SubmergedSite, BasinSite };

struct AnchorDef {
    std::string name;
    LatLon pos;
    AnchorKind kind;
    RegionId region;
    std::string note;
    bool coastal = false;      // authored to sit near the shoreline (warp suppressed around it)
    int population = 0;        // for city anchors
};

struct EdenLayout {
    std::vector<ContinentDef> continents;
    std::vector<RidgeDef> ridges;
    std::vector<PlateauDef> plateaus;
    std::vector<BasinDef> basins;
    std::vector<HotspotDef> hotspots;
    std::vector<RidgeDef> oceanRidges;  // mid-ocean ridges (heightM = rise above abyssal floor)
    std::vector<TrenchDef> trenches;
    std::vector<CraterDef> craters;
    std::vector<AnchorDef> anchors;
    // South polar continent: land where lat < southCapLat(lon). North polar island: lat > northCapLat(lon).
    double southCapLat(double lonDeg) const;
    double northCapLat(double lonDeg) const;
};

const EdenLayout& edenLayout();

}  // namespace eden
