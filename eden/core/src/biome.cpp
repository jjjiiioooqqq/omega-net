#include "eden/biome.h"

#include <cmath>

namespace eden {

namespace {
const BiomeInfo kBiomes[int(Biome::Count)] = {
    {"Cyanveld", "Blue-green lowlands", {0.06f, 0.36f, 0.38f}, 6.0f, 0},
    {"Redbelt", "Warm red growth belt", {0.55f, 0.11f, 0.09f}, 8.0f, 1},
    {"Greyspire Highlands", "Highlands", {0.34f, 0.37f, 0.32f}, 0.8f, 2},
    {"Rime Ice", "Polar land / ice", {0.88f, 0.92f, 0.97f}, 0.0f, 0},
    {"Cinderfield", "Volcanic terrain", {0.10f, 0.08f, 0.08f}, 0.6f, 3},
    {"Mirefringe", "Coastal wetlands", {0.14f, 0.30f, 0.19f}, 5.0f, 4},
    {"Saltglass", "Salt desert / pans", {0.84f, 0.82f, 0.76f}, 0.1f, 5},
    {"Silicate Desert", "Dry silicate desert", {0.66f, 0.50f, 0.30f}, 1.2f, 6},
    {"Umbral Weald", "Violet fungal forest", {0.30f, 0.13f, 0.42f}, 7.0f, 7},
    {"Frostmoss", "Cold tundra", {0.52f, 0.60f, 0.55f}, 0.8f, 8},
    {"Shelf Sea", "Continental shelf", {0.30f, 0.38f, 0.33f}, 0.0f, 0},
    {"Deep Ocean", "Abyssal ocean", {0.14f, 0.16f, 0.20f}, 0.0f, 0},
    {"Nacre Reef", "Warm reef shallows", {0.66f, 0.56f, 0.62f}, 0.0f, 0},
    {"Sea Ice", "Polar sea ice", {0.80f, 0.86f, 0.92f}, 0.0f, 0},
};
const char* kMaterialNames[int(Material::Count)] = {"soil", "rock", "sand",   "snow",    "ice",     "mud",
                                                    "basalt", "salt", "nacre", "asphalt", "concrete", "seabed"};
const float kMaterialColors[int(Material::Count)][3] = {
    {0.30f, 0.24f, 0.17f}, {0.38f, 0.36f, 0.33f}, {0.76f, 0.69f, 0.52f}, {0.93f, 0.95f, 0.98f},
    {0.78f, 0.86f, 0.93f}, {0.22f, 0.19f, 0.15f}, {0.09f, 0.08f, 0.08f}, {0.88f, 0.86f, 0.80f},
    {0.80f, 0.72f, 0.76f}, {0.11f, 0.11f, 0.12f}, {0.55f, 0.54f, 0.52f}, {0.33f, 0.31f, 0.27f}};
}  // namespace

const BiomeInfo& biomeInfo(Biome b) { return kBiomes[int(b) < int(Biome::Count) ? int(b) : 0]; }
const char* materialName(Material m) { return kMaterialNames[int(m)]; }
void materialColor(Material m, float out[3]) {
    out[0] = kMaterialColors[int(m)][0];
    out[1] = kMaterialColors[int(m)][1];
    out[2] = kMaterialColors[int(m)][2];
}

Biome classifyBiome(const ClimateInputs& c) {
    double j = c.jitter;
    if (c.underwater) {
        if (c.temperature < -5.5 + 1.5 * j && std::fabs(c.latitude) > 62) return Biome::SeaIce;
        if (c.waterDepth < 35.0 + 15.0 * j && c.temperature > 22.0 + 2.0 * j && c.coastDistKm > -120) return Biome::ReefShallows;
        if (c.waterDepth < 220.0 + 60.0 * j) return Biome::ShelfSea;
        return Biome::DeepOcean;
    }
    double t = c.temperature + 2.5 * j;
    double m = c.moisture + 0.06 * j;
    if (t < -7.0 || (std::fabs(c.latitude) > 66 && t < -2.0)) return Biome::PolarIce;
    if (c.volcanic > 0.55 + 0.12 * j) return Biome::Volcanic;
    if (c.endorheic > 0.6 + 0.1 * j && m < 0.42) return Biome::Saltglass;
    if (c.elevation > 2600.0 + 300.0 * j || (c.elevation > 1700.0 + 250.0 * j && c.slope > 0.35)) return Biome::Highlands;
    if (t < 1.5) return Biome::Frostmoss;
    if (c.elevation < 18.0 + 8.0 * j && c.coastDistKm < 45.0 && m > 0.50 && t > 4.0) return Biome::Wetlands;
    if (m < 0.17) return Biome::Saltglass;
    if (m < 0.34) return Biome::OchreSteppe;
    if (t > 19.5 && m > 0.45) return Biome::Redbelt;
    if (t < 11.0 && m > 0.58) return Biome::UmbralWeald;
    if (c.elevation > 1500.0 + 200.0 * j) return Biome::Highlands;
    return Biome::Cyanveld;
}

}  // namespace eden
