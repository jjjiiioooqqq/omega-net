// WorldSampler: the one spatial query for Eden.
//
// Elevation, water depth, material, biome, settlement membership and structure IDs come from this
// single function. Globe tiles, map picking, collider generation, bathymetry and hazard grids all call
// it; nothing else invents terrain. The result is a pure function of (direction, options, seed,
// generator version), so tiles agree regardless of traversal order, threading or subdivision.
#pragma once
#include <cstdint>
#include <limits>

#include "eden/atlas.h"
#include "eden/biome.h"
#include "eden/planet.h"

namespace eden {

// Bump when the sampler's rules change (terrain detail, shoreline, water, classification). Part of
// every tile content key, so stale disk caches are never reused.
constexpr uint32_t kSamplerVersion = 2;

class SettlementIndex;  // optional structure layer (roads, pads, buildings, bridges)

enum class WaterKind : uint8_t { None = 0, Ocean, Lake, River, SaltPan };
enum class StructureKind : uint8_t { None = 0, Road, Street, Bridge, Building, Pier, Plaza, Ferry };
const char* waterKindName(WaterKind w);
const char* structureKindName(StructureKind s);

enum class SampleDetail { Overview, Regional, Ground };

struct SampleOptions {
    double minWavelength = 1.0;  // band limit of procedural relief (m); tiles use ~2.5x vertex spacing
    bool structures = true;      // query settlement structures (road grade, pads, IDs)
    bool classify = true;        // biome / material
    double slopeStep = 0;        // >0: estimate slope by finite differences with this step (m)
    static SampleOptions forDetail(SampleDetail d);
};

struct SurfaceSample {
    DVec3 dir;
    double latDeg = 0, lonDeg = 0;
    double elevation = 0;      // terrain or seafloor (m)
    double waterSurface = std::numeric_limits<double>::quiet_NaN();
    double waterDepth = 0;     // >= 0
    WaterKind water = WaterKind::None;
    Biome biome = Biome::DeepOcean;
    Material material = Material::Seabed;
    double temperature = 0, moisture = 0, slope = 0, wetness = 0;
    double coastDistKm = 0, roughness = 0, volcanic = 0, endorheic = 0;
    double riverDistM = 1e9;   // distance to the nearest catalogued channel centreline
    int region = 0;
    int32_t settlementId = -1;
    uint64_t structureId = 0;
    StructureKind structure = StructureKind::None;
    double vegetation = 0;     // plants per 100 m^2
    double atlasElevation = 0; // coarse atlas elevation (for diagnostics/tests)
    double detailWavelength = 1; // band limit the sample was evaluated with
    bool isWet() const { return waterDepth > 0; }
};

class WorldSampler {
public:
    explicit WorldSampler(const Atlas& atlas, const SettlementIndex* settlements = nullptr);
    void setSettlements(const SettlementIndex* s) { settlements_ = s; }
    const Atlas& atlas() const { return atlas_; }
    const SettlementIndex* settlements() const { return settlements_; }
    uint64_t seed() const { return atlas_.params.seed; }

    SurfaceSample sample(const DVec3& dir, const SampleOptions& opt) const;
    SurfaceSample sample(const DVec3& dir, SampleDetail d) const { return sample(dir, SampleOptions::forDetail(d)); }
    SurfaceSample sampleGeo(double latDeg, double lonDeg, SampleDetail d = SampleDetail::Ground) const;

    // Terrain + water only (no classification); used by tile generation, then classify() per vertex
    // with a grid-derived slope.
    SurfaceSample sampleTerrain(const DVec3& dir, const SampleOptions& opt) const;
    void classify(SurfaceSample& s, double slope) const;

    // Natural terrain without structures (used by settlement layout to avoid circularity).
    double naturalElevation(const DVec3& dir, double minWavelength) const;

    static double minWavelengthForSpacing(double vertexSpacingM) {
        double w = 2.5 * vertexSpacingM;
        return w < 0.5 ? 0.5 : w;
    }

private:
    struct Natural {
        double elevation;
        FieldSample field;
        double riverSurface;  // NaN if not in a channel
        double riverDist;
        double riverWidth;
    };
    Natural natural(const DVec3& dir, double minWavelength, bool wantRiver) const;
    double detail(const DVec3& dir, const FieldSample& f, double minWavelength) const;

    const Atlas& atlas_;
    const SettlementIndex* settlements_ = nullptr;
    uint64_t sDetail_, sRidge_, sShore_, sMeander_, sJitter_, sTerr_;
    struct SinkInfo {
        DVec3 dir;
        double panLevel;
        double radiusRad;
        double floorM;
        bool terraced;
    };
    std::vector<SinkInfo> sinks_;
    struct CraterInfo {
        DVec3 dir;
        double radiusM, rimM, floorM;
    };
    std::vector<CraterInfo> craters_;
};

// Ground colour for maps, overview and tile vertices (linear RGB).
void surfaceColor(const SurfaceSample& s, float rgb[3]);
// Map/overview colour: ground colour with water tinted by depth (linear RGB).
void mapColor(const SurfaceSample& s, float rgb[3]);

}  // namespace eden
