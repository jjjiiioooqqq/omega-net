// Terrain/water tile content generated from the WorldSampler (one implicit quadtree per cube face).
//
// Every tile has kTileGrid x kTileGrid vertices plus skirts. Vertex positions are stored as float
// offsets from a double-precision tile centre (relative-to-centre rendering). Each vertex also carries
// its "parent" position (the surface of the next coarser level at that point) so that edges adjacent to
// a coarser neighbour can be snapped onto the coarser surface (crack-free stitching under 2:1 balance);
// skirts cover any residual gaps.
#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "eden/cubesphere.h"
#include "eden/sampler.h"

namespace eden {

constexpr int kTileGrid = 33;                     // vertices per tile edge
constexpr int kTileSegs = kTileGrid - 1;          // 32
constexpr int kTileGridVerts = kTileGrid * kTileGrid;
constexpr int kTileSkirtVerts = 4 * kTileGrid;
constexpr int kTileVerts = kTileGridVerts + kTileSkirtVerts;
constexpr int kMaxTileLevel = 19;                 // ~0.6 m vertex spacing at the face centre

// Edge flag bits on vertices / neighbour masks: 0=-s(W) 1=+s(E) 2=-t(S) 3=+t(N); corners 4..7:
// 4=(-s,-t) 5=(+s,-t) 6=(-s,+t) 7=(+s,+t)
enum TileEdgeBits : uint8_t { kEdgeW = 1, kEdgeE = 2, kEdgeS = 4, kEdgeN = 8, kCornerSW = 16, kCornerSE = 32, kCornerNW = 64, kCornerNE = 128 };

#pragma pack(push, 1)
struct TerrainVertex {
    float pos[3];        // relative to tile centre (m)
    float parent[3];     // coarser-level surface at this vertex (m, relative)
    float normal[3];
    uint8_t color[4];    // linear albedo * 255, a = wetness
    uint8_t flags;       // edge/corner bits (skirts: 0)
    uint8_t material;
    uint8_t biome;
    uint8_t structure;   // StructureKind
    float elevation;     // m (for overlays)
};
struct WaterVertex {
    float pos[3];        // water surface position (relative)
    float parent[3];
    float depth;         // signed: >0 wet depth, <0 dry (shoreline interpolates through 0)
    uint8_t flags;
    uint8_t kind;        // WaterKind
    uint8_t pad[2];
};
#pragma pack(pop)

struct TileMesh {
    TileKey key;
    DVec3 center;            // PCPF origin of relative positions
    DVec3 boundCenter;       // bounding sphere (PCPF)
    double boundRadius = 0;
    double minElevation = 0, maxElevation = 0;
    double maxSurface = 0;   // highest visible surface (terrain or water), metres
    double geometricError = 0;
    bool hasWater = false, hasLand = false;
    uint64_t contentHash = 0;
    std::vector<TerrainVertex> terrain;  // kTileVerts
    std::vector<WaterVertex> water;      // kTileVerts or empty
    std::vector<float> elevation;        // kTileGridVerts (exact generated heights, for tests/picking)
    double genMillis = 0;
    bool fromDiskCache = false;
    size_t byteSize() const {
        return sizeof(TileMesh) + terrain.size() * sizeof(TerrainVertex) + water.size() * sizeof(WaterVertex) +
               elevation.size() * sizeof(float);
    }
};

struct TileGenOptions {
    bool structures = true;   // structure grading from the settlement layer (fine levels only)
};

double tileVertexSpacing(int level);         // metres between vertices at the face centre
double tileMinWavelength(int level);         // band limit passed to the sampler
double tileGeometricError(int level);        // metres, used by screen-space error
// Face coordinates of grid vertex (i, j) of a tile (exact dyadic values).
inline double tileVertexS(const TileKey& k, int i) { return k.s0() + k.size() * double(i) / kTileSegs; }
inline double tileVertexT(const TileKey& k, int j) { return k.t0() + k.size() * double(j) / kTileSegs; }
DVec3 tileVertexDir(const TileKey& k, int i, int j);

std::shared_ptr<TileMesh> generateTile(const WorldSampler& ws, const TileKey& key, const TileGenOptions& opt = {});

// Shared index buffer (grid + skirts), 16-bit.
const std::vector<uint16_t>& tileIndices();

// Binary disk cache (versioned, keyed by seed + generator version + tile key).
bool saveTileMesh(const TileMesh& m, const std::string& path, uint64_t contentKey);
std::shared_ptr<TileMesh> loadTileMesh(const std::string& path, const TileKey& key, uint64_t contentKey);

uint64_t hashTileHeights(const TileMesh& m);

}  // namespace eden
