// Versioned coarse atlas on a cube sphere: the single macro-geography source for Eden.
//
// Baked (cooked) once from the authored layout + seed; every finer product (terrain tiles, rivers,
// settlements, hazard grids) conditions on it. The cooked file is shipped with the application;
// derived data (padded interpolation field, river polylines, river catalogue) is rebuilt
// deterministically at load.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "eden/cubesphere.h"
#include "eden/layout.h"

namespace eden {

constexpr uint32_t kAtlasFormatVersion = 3;
constexpr uint32_t kGeneratorVersion = 8;  // bump when generation rules change; part of every content key

struct AtlasParams {
    uint64_t seed = 0x00EDE7A7E5A11ULL;
    int resolution = 512;  // cells per cube-face edge (~19.5 km cells)
    // Concept-atlas trace rasters (land, biome family, relief, region priors). Not part of the
    // seed: the files' hash is stored in the cooked atlas and folded into every content key.
    std::string traceDir = "content/trace";
};

enum AtlasFlag : uint8_t {
    kFlagLand = 1,
    kFlagLake = 2,
    kFlagRiver = 4,
    kFlagSink = 8,        // terminal cell of an explicitly labelled endorheic basin
    kFlagEndorheic = 16,  // drains to an endorheic sink
    kFlagCoast = 32,      // land cell touching ocean
};

// Multi-channel cube field with ghost cells for smooth, seam-free sampling across face edges.
struct CubeField {
    enum Channel { Elevation = 0, Temperature, Moisture, Volcanic, CoastDist, Roughness, Endorheic, Count };
    int n = 0, g = 0, pitch = 0;
    std::vector<float> data;  // [face][j+g][i+g][channel]
    const float* texel(int face, int i, int j) const {
        return &data[((size_t(face) * pitch + size_t(j + g)) * pitch + size_t(i + g)) * Count];
    }
    float* texel(int face, int i, int j) {
        return &data[((size_t(face) * pitch + size_t(j + g)) * pitch + size_t(i + g)) * Count];
    }
};

struct FieldSample {
    double v[CubeField::Count];
    double elevation() const { return v[CubeField::Elevation]; }
};

struct RiverPoint {
    DVec3 dir;      // unit direction
    float widthM;
    float depthM;
    float bedM;     // channel bed elevation
};

struct RiverArc {
    int32_t upCell = -1;    // atlas cell at the upstream end
    int32_t downCell = -1;  // receiver cell (ocean / sink / river)
    int32_t riverId = -1;   // index into Atlas::majorRivers when part of a catalogued river, else -1
    float discharge = 0;    // precipitation-weighted upstream area (km^2)
    RiverPoint pts[7];
};

struct RiverInfo {
    std::string name;
    int64_t sourceCell = -1, mouthCell = -1, terminusCell = -1;
    std::vector<int64_t> path;  // atlas cells source -> terminus (terminus = ocean or sink cell)
    double lengthKm = 0;
    double discharge = 0;
    bool endorheic = false;
    std::string terminusName;   // ocean or basin name
};

struct Atlas {
    AtlasParams params;
    CellGrid grid;
    // per-cell arrays (cooked)
    std::vector<float> elevation;   // incised atlas elevation (m)
    std::vector<float> filled;      // priority-flood surface (m)
    std::vector<float> temperature; // sea-level annual mean (C)
    std::vector<float> moisture;    // 0..1
    std::vector<float> volcanic;    // 0..1
    std::vector<float> coastDist;   // signed km to the coastline (+ land)
    std::vector<float> roughness;   // 0..1 detail amplitude factor
    std::vector<float> endorheic;   // 0..1 closed-basin floor membership
    std::vector<float> accumulation;
    std::vector<float> lakeLevel;   // NaN where no lake
    std::vector<int32_t> receiver;  // downstream cell; -1 for ocean and sinks
    std::vector<uint8_t> flags;
    std::vector<uint8_t> region;
    std::vector<int16_t> basin;     // endorheic basin index (layout.basins) or -1
    // derived at load
    CubeField field;
    std::vector<RiverArc> riverArcs;
    std::vector<uint32_t> riverCellStart;  // CSR: arcs touching each cell
    std::vector<uint32_t> riverCellArcs;
    std::vector<RiverInfo> majorRivers;
    double landFraction = 0;
    uint64_t traceHash = 0;  // hash of the concept-trace rasters the atlas was baked from

    uint64_t contentKey() const;
    FieldSample sample(const DVec3& dir) const;
    double sampleElevation(const DVec3& dir) const;
    int64_t cellAt(const DVec3& dir) const { return grid.cellAt(dir); }
    bool isLandCell(int64_t c) const { return flags[size_t(c)] & kFlagLand; }
    double cellAreaKm2(int64_t c) const;
};

struct BakeReport {
    double seconds = 0;
    double landFraction = 0;
    int lakeCells = 0, riverCells = 0, sinks = 0;
    std::string log;
};

bool bakeAtlas(const AtlasParams& p, Atlas& out, BakeReport* report = nullptr);
void finalizeAtlas(Atlas& a);  // padded field, river polylines, river catalogue
bool saveAtlas(const Atlas& a, const std::string& path);
bool loadAtlas(const std::string& path, const AtlasParams& expected, Atlas& out, std::string* err);
bool loadOrBakeAtlas(const std::string& path, const AtlasParams& p, Atlas& out, bool writeIfBaked,
                     std::string* log);

// Distance helpers (radians / metres) shared with the sampler.
double angleToPolyline(const DVec3& p, const std::vector<DVec3>& pts, int* segIndex = nullptr, double* segT = nullptr);

}  // namespace eden
