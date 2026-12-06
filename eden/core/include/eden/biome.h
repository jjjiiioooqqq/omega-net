// Eden biome families and surface materials.
#pragma once
#include <cstdint>

namespace eden {

enum class Biome : uint8_t {
    // land families (10)
    Cyanveld = 0,      // blue-green lowlands
    Redbelt,           // warm red growth belt
    Highlands,         // alpine highlands / bare peaks
    PolarIce,          // polar land ice and snowfields
    Volcanic,          // basalt fields, ash, vents
    Wetlands,          // coastal wetlands / mire fringe
    Saltglass,         // crystalline salt desert and pans
    OchreSteppe,       // dry amber steppe
    UmbralWeald,       // cool violet fungal forest
    Frostmoss,         // cold pale tundra
    // marine
    ShelfSea,
    DeepOcean,
    ReefShallows,      // warm nacre reef shallows
    SeaIce,
    Count
};
constexpr int kLandBiomeCount = 10;
inline bool isLandBiome(Biome b) { return uint8_t(b) < kLandBiomeCount; }

enum class Material : uint8_t {
    Soil = 0,
    Rock,
    Sand,
    Snow,
    Ice,
    Mud,
    Basalt,
    Salt,
    Nacre,
    Asphalt,
    Concrete,
    Seabed,
    Count
};

struct BiomeInfo {
    const char* name;
    const char* family;
    float color[3];      // linear-ish albedo for ground cover
    float vegDensity;    // plants per 100 m^2 at optimum
    uint8_t vegKind;     // index into plant archetypes
};
const BiomeInfo& biomeInfo(Biome b);
const char* materialName(Material m);
void materialColor(Material m, float out[3]);

struct ClimateInputs {
    double elevation;     // m
    double temperature;   // deg C at elevation
    double moisture;      // 0..1
    double volcanic;      // 0..1
    double coastDistKm;   // signed (+ land)
    double slope;         // rise/run
    double latitude;      // deg
    double endorheic;     // 0..1 closed-basin membership
    double jitter;        // [-1,1] position-stable noise for irregular boundaries
    bool underwater;      // ocean / lake bed
    double waterDepth;    // m (when underwater)
};
Biome classifyBiome(const ClimateInputs& c);

}  // namespace eden
