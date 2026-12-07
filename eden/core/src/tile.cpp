#include "eden/tile.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "eden/noise.h"

namespace eden {

double tileVertexSpacing(int level) { return (kPi * 0.5 * kPlanetRadius) / double(1u << level) / kTileSegs; }
double tileMinWavelength(int level) { return WorldSampler::minWavelengthForSpacing(tileVertexSpacing(level)); }
double tileGeometricError(int level) {
    double sp = tileVertexSpacing(level);
    double th = sp / kPlanetRadius;
    double sag = kPlanetRadius * th * th / 8.0;
    // Colour and normals are stored per vertex, so coarse (planet-scale) tiles must also be refined
    // until one vertex spacing covers only a few pixels (texel term). The term fades out below ~10 km
    // spacing, where the height error dominates, so regional and ground selection is unchanged.
    double f = std::min(1.0, sp / 10000.0);
    double texel = 0.35 * sp * f * f;
    return std::min(0.12 * sp, 4000.0) + sag + texel;
}

DVec3 tileVertexDir(const TileKey& k, int i, int j) { return faceToDir(k.face, tileVertexS(k, i), tileVertexT(k, j)); }

const std::vector<uint16_t>& tileIndices() {
    static const std::vector<uint16_t> idx = [] {
        std::vector<uint16_t> v;
        v.reserve(kTileSegs * kTileSegs * 6 + 4 * kTileSegs * 6);
        for (int j = 0; j < kTileSegs; ++j)
            for (int i = 0; i < kTileSegs; ++i) {
                uint16_t a = uint16_t(j * kTileGrid + i), b = uint16_t(a + 1), c = uint16_t(a + kTileGrid + 1),
                         d = uint16_t(a + kTileGrid);
                v.insert(v.end(), {a, b, c, a, c, d});
            }
        auto edgeIdx = [](int edge, int k) -> uint16_t {
            switch (edge) {
                case 0: return uint16_t(k * kTileGrid + 0);
                case 1: return uint16_t(k * kTileGrid + kTileSegs);
                case 2: return uint16_t(0 * kTileGrid + k);
                default: return uint16_t(kTileSegs * kTileGrid + k);
            }
        };
        for (int e = 0; e < 4; ++e)
            for (int k = 0; k < kTileSegs; ++k) {
                uint16_t A = edgeIdx(e, k), B = edgeIdx(e, k + 1);
                uint16_t D = uint16_t(kTileGridVerts + e * kTileGrid + k), C = uint16_t(D + 1);
                if (e == 0 || e == 3)
                    v.insert(v.end(), {A, B, C, A, C, D});
                else
                    v.insert(v.end(), {A, C, B, A, D, C});
            }
        return v;
    }();
    return idx;
}

static inline void storeF3(float* dst, const DVec3& v) {
    dst[0] = float(v.x);
    dst[1] = float(v.y);
    dst[2] = float(v.z);
}

std::shared_ptr<TileMesh> generateTile(const WorldSampler& ws, const TileKey& key, const TileGenOptions& gopt) {
    auto t0 = std::chrono::steady_clock::now();
    auto m = std::make_shared<TileMesh>();
    m->key = key;
    const int L = key.level;
    SampleOptions opt;
    opt.minWavelength = tileMinWavelength(L);
    opt.structures = gopt.structures && L >= 13;
    opt.classify = false;
    opt.slopeStep = 0;
    SampleOptions optP = opt;
    optP.minWavelength = tileMinWavelength(std::max(L - 1, 0));
    optP.structures = gopt.structures && (L - 1) >= 13;

    constexpr int G = kTileGrid + 2;  // with a one-vertex border ring
    std::vector<SurfaceSample> S(G * G);
    std::vector<DVec3> P(G * G), D(G * G), Din(G * G);
    for (int jj = 0; jj < G; ++jj)
        for (int ii = 0; ii < G; ++ii) {
            DVec3 d = tileVertexDir(key, ii - 1, jj - 1);
            Din[jj * G + ii] = d;
            SurfaceSample s = ws.sampleTerrain(d, opt);
            D[jj * G + ii] = s.dir;
            P[jj * G + ii] = s.dir * (kPlanetRadius + s.elevation);
            S[jj * G + ii] = s;
        }
    DVec3 cdir = key.centerDir();
    // centre the float offsets on the tile's own elevation range so that small tiles on high
    // ground keep sub-millimetre precision
    {
        double lo = 1e30, hi = -1e30;
        for (int j = 1; j <= kTileGrid; ++j)
            for (int i = 1; i <= kTileGrid; ++i) {
                lo = std::min(lo, S[j * G + i].elevation);
                hi = std::max(hi, S[j * G + i].elevation);
            }
        m->center = cdir * (kPlanetRadius + 0.5 * (lo + hi));
    }
    m->geometricError = tileGeometricError(L);
    m->terrain.resize(kTileVerts);
    m->elevation.resize(kTileGridVerts);
    double minE = 1e30, maxE = -1e30;
    bool anyWet = false, anyDry = false;
    std::vector<DVec3> parentPos(kTileGridVerts), waterPos(kTileGridVerts), waterParent(kTileGridVerts);
    std::vector<float> waterDepth(kTileGridVerts);
    std::vector<uint8_t> waterKind(kTileGridVerts);
    for (int j = 0; j < kTileGrid; ++j)
        for (int i = 0; i < kTileGrid; ++i) {
            int g = (j + 1) * G + (i + 1);
            int v = j * kTileGrid + i;
            SurfaceSample& s = S[g];
            DVec3 dx = P[g + 1] - P[g - 1], dy = P[g + G] - P[g - G];
            DVec3 n = normalize(cross(dx, dy));
            if (dot(n, D[g]) < 0) n = -n;
            double cu = std::clamp(dot(n, D[g]), 1e-3, 1.0);
            double slope = std::sqrt(std::max(0.0, 1.0 - cu * cu)) / cu;
            ws.classify(s, slope);
            float rgb[3];
            surfaceColor(s, rgb);
            TerrainVertex& tv = m->terrain[v];
            storeF3(tv.pos, P[g] - m->center);
            storeF3(tv.normal, n);
            for (int k = 0; k < 3; ++k) tv.color[k] = uint8_t(std::lround(std::sqrt(std::clamp(double(rgb[k]), 0.0, 1.0)) * 255.0));
            tv.color[3] = uint8_t(std::lround(std::clamp(s.wetness, 0.0, 1.0) * 255.0));
            uint8_t fl = 0;
            bool w = i == 0, e = i == kTileSegs, so = j == 0, no = j == kTileSegs;
            if (w && so) fl = kCornerSW;
            else if (e && so) fl = kCornerSE;
            else if (w && no) fl = kCornerNW;
            else if (e && no) fl = kCornerNE;
            else fl = uint8_t((w ? kEdgeW : 0) | (e ? kEdgeE : 0) | (so ? kEdgeS : 0) | (no ? kEdgeN : 0));
            tv.flags = fl;
            tv.material = uint8_t(s.material);
            tv.biome = uint8_t(s.biome);
            tv.structure = uint8_t(s.structure);
            tv.elevation = float(s.elevation);
            m->elevation[v] = float(s.elevation);
            minE = std::min(minE, s.elevation);
            maxE = std::max(maxE, s.elevation);
            if (s.waterDepth > 0) {
                anyWet = true;
                waterPos[v] = D[g] * (kPlanetRadius + s.waterSurface);
                waterDepth[v] = float(s.waterDepth);
                waterKind[v] = uint8_t(s.water);
            } else {
                anyDry = true;
                double best = -1e30;
                uint8_t kind = 0;
                for (int dj = -1; dj <= 1; ++dj)
                    for (int di = -1; di <= 1; ++di) {
                        const SurfaceSample& o = S[g + dj * G + di];
                        if (o.waterDepth > 0 && o.waterSurface > best) {
                            best = o.waterSurface;
                            kind = uint8_t(o.water);
                        }
                    }
                if (best > -1e29) {
                    waterPos[v] = D[g] * (kPlanetRadius + best);
                    waterDepth[v] = float(std::max(-50.0, best - s.elevation));
                    waterKind[v] = kind;
                } else {
                    waterPos[v] = P[g];
                    waterDepth[v] = -50.0f;
                    waterKind[v] = 0;
                }
            }
            parentPos[v] = P[g];
            waterParent[v] = waterPos[v];
        }
    // parent (coarser level) surface along the edges: even vertices re-evaluated at the parent band
    // limit, odd vertices on the coarse chord.
    if (L > 0) {
        auto isEdge = [](int i, int j) { return i == 0 || j == 0 || i == kTileSegs || j == kTileSegs; };
        for (int j = 0; j < kTileGrid; ++j)
            for (int i = 0; i < kTileGrid; ++i) {
                if (!isEdge(i, j) || (i & 1) || (j & 1)) continue;
                int g = (j + 1) * G + (i + 1);
                // same input direction as the coarser neighbour's own vertex -> bitwise-equal result
                SurfaceSample sp = ws.sampleTerrain(Din[g], optP);
                parentPos[j * kTileGrid + i] = sp.dir * (kPlanetRadius + sp.elevation);
            }
        for (int j = 0; j < kTileGrid; ++j)
            for (int i = 0; i < kTileGrid; ++i) {
                if (!isEdge(i, j) || !((i & 1) || (j & 1))) continue;
                int v = j * kTileGrid + i;
                int a, b;
                if (i & 1) {
                    a = v - 1;
                    b = v + 1;
                } else {
                    a = v - kTileGrid;
                    b = v + kTileGrid;
                }
                parentPos[v] = (parentPos[a] + parentPos[b]) * 0.5;
                waterParent[v] = (waterPos[a] + waterPos[b]) * 0.5;
            }
    }
    for (int v = 0; v < kTileGridVerts; ++v) storeF3(m->terrain[v].parent, parentPos[v] - m->center);
    // skirts
    double skirt = std::clamp(2.0 * m->geometricError, 3.0, 4000.0);
    auto edgeVert = [](int edge, int k) {
        switch (edge) {
            case 0: return k * kTileGrid;
            case 1: return k * kTileGrid + kTileSegs;
            case 2: return k;
            default: return kTileSegs * kTileGrid + k;
        }
    };
    for (int e = 0; e < 4; ++e)
        for (int k = 0; k < kTileGrid; ++k) {
            int src = edgeVert(e, k);
            int dst = kTileGridVerts + e * kTileGrid + k;
            TerrainVertex tv = m->terrain[src];
            DVec3 up = normalize(DVec3{tv.pos[0], tv.pos[1], tv.pos[2]} + m->center);
            DVec3 p = DVec3{tv.pos[0], tv.pos[1], tv.pos[2]} - up * skirt;
            DVec3 pp = DVec3{tv.parent[0], tv.parent[1], tv.parent[2]} - up * skirt;
            storeF3(tv.pos, p);
            storeF3(tv.parent, pp);
            tv.flags = m->terrain[src].flags;  // skirts follow their edge's morph
            m->terrain[dst] = tv;
        }
    m->hasLand = anyDry || minE > 0;
    m->hasWater = anyWet;
    if (m->hasWater) {
        m->water.resize(kTileVerts);
        for (int v = 0; v < kTileGridVerts; ++v) {
            WaterVertex& wv = m->water[v];
            storeF3(wv.pos, waterPos[v] - m->center);
            storeF3(wv.parent, waterParent[v] - m->center);
            wv.depth = waterDepth[v];
            wv.flags = m->terrain[v].flags;
            wv.kind = waterKind[v];
            wv.pad[0] = wv.pad[1] = 0;
        }
        double ws2 = std::clamp(0.5 * m->geometricError, 1.0, 400.0);
        for (int e = 0; e < 4; ++e)
            for (int k = 0; k < kTileGrid; ++k) {
                int src = edgeVert(e, k);
                WaterVertex wv = m->water[src];
                DVec3 up = normalize(DVec3{wv.pos[0], wv.pos[1], wv.pos[2]} + m->center);
                storeF3(wv.pos, DVec3{wv.pos[0], wv.pos[1], wv.pos[2]} - up * ws2);
                storeF3(wv.parent, DVec3{wv.parent[0], wv.parent[1], wv.parent[2]} - up * ws2);
                m->water[kTileGridVerts + e * kTileGrid + k] = wv;
            }
    }
    // bounds
    DVec3 lo{1e30, 1e30, 1e30}, hi{-1e30, -1e30, -1e30};
    auto grow = [&](const float* p) {
        lo.x = std::min(lo.x, double(p[0])); lo.y = std::min(lo.y, double(p[1])); lo.z = std::min(lo.z, double(p[2]));
        hi.x = std::max(hi.x, double(p[0])); hi.y = std::max(hi.y, double(p[1])); hi.z = std::max(hi.z, double(p[2]));
    };
    for (auto& tv : m->terrain) grow(tv.pos);
    for (auto& wv : m->water) grow(wv.pos);
    DVec3 bc = (lo + hi) * 0.5;
    double r = 0;
    for (auto& tv : m->terrain) r = std::max(r, length(DVec3{tv.pos[0], tv.pos[1], tv.pos[2]} - bc));
    for (auto& wv : m->water) r = std::max(r, length(DVec3{wv.pos[0], wv.pos[1], wv.pos[2]} - bc));
    m->boundCenter = m->center + bc;
    m->boundRadius = r;
    m->minElevation = minE;
    m->maxElevation = maxE;
    m->maxSurface = maxE;
    if (m->hasWater)
        for (int v = 0; v < kTileGridVerts; ++v)
            if (waterDepth[v] > 0) m->maxSurface = std::max(m->maxSurface, length(waterPos[v]) - kPlanetRadius);
    m->contentHash = hashTileHeights(*m);
    m->genMillis = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    return m;
}

uint64_t hashTileHeights(const TileMesh& m) {
    uint64_t h = 1469598103934665603ULL;
    const unsigned char* p = reinterpret_cast<const unsigned char*>(m.elevation.data());
    size_t n = m.elevation.size() * sizeof(float);
    for (size_t i = 0; i < n; ++i) {
        h ^= p[i];
        h *= 1099511628211ULL;
    }
    return mix64(h ^ m.key.packed());
}

// ------------------------------------------------------------------ disk cache
namespace {
struct TileFileHeader {
    char magic[8];
    uint32_t version;
    uint32_t vertCount;
    uint64_t contentKey;
    uint64_t tileKey;
    uint32_t waterCount;
    uint32_t elevCount;
    double center[3], boundCenter[3];
    double boundRadius, minE, maxE, geomErr, maxSurface;
    uint64_t contentHash;
    uint8_t hasWater, hasLand, pad[6];
};
constexpr uint32_t kTileFileVersion = 3;
}  // namespace

bool saveTileMesh(const TileMesh& m, const std::string& path, uint64_t contentKey) {
    std::string tmp = path + ".tmp";
    FILE* f = fopen(tmp.c_str(), "wb");
    if (!f) return false;
    TileFileHeader h{};
    memcpy(h.magic, "EDENTILE", 8);
    h.version = kTileFileVersion;
    h.vertCount = uint32_t(m.terrain.size());
    h.contentKey = contentKey;
    h.tileKey = m.key.packed();
    h.waterCount = uint32_t(m.water.size());
    h.elevCount = uint32_t(m.elevation.size());
    h.center[0] = m.center.x; h.center[1] = m.center.y; h.center[2] = m.center.z;
    h.boundCenter[0] = m.boundCenter.x; h.boundCenter[1] = m.boundCenter.y; h.boundCenter[2] = m.boundCenter.z;
    h.boundRadius = m.boundRadius;
    h.minE = m.minElevation;
    h.maxE = m.maxElevation;
    h.geomErr = m.geometricError;
    h.maxSurface = m.maxSurface;
    h.contentHash = m.contentHash;
    h.hasWater = m.hasWater;
    h.hasLand = m.hasLand;
    bool ok = fwrite(&h, sizeof h, 1, f) == 1;
    ok = ok && fwrite(m.terrain.data(), sizeof(TerrainVertex), m.terrain.size(), f) == m.terrain.size();
    if (!m.water.empty()) ok = ok && fwrite(m.water.data(), sizeof(WaterVertex), m.water.size(), f) == m.water.size();
    ok = ok && fwrite(m.elevation.data(), sizeof(float), m.elevation.size(), f) == m.elevation.size();
    fclose(f);
    if (!ok) {
        remove(tmp.c_str());
        return false;
    }
    remove(path.c_str());
    return rename(tmp.c_str(), path.c_str()) == 0;
}

std::shared_ptr<TileMesh> loadTileMesh(const std::string& path, const TileKey& key, uint64_t contentKey) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return nullptr;
    TileFileHeader h{};
    auto m = std::make_shared<TileMesh>();
    bool ok = fread(&h, sizeof h, 1, f) == 1 && memcmp(h.magic, "EDENTILE", 8) == 0 && h.version == kTileFileVersion &&
              h.contentKey == contentKey && h.tileKey == key.packed() && h.vertCount == uint32_t(kTileVerts) &&
              (h.waterCount == 0 || h.waterCount == uint32_t(kTileVerts)) && h.elevCount == uint32_t(kTileGridVerts);
    if (ok) {
        m->key = key;
        m->center = {h.center[0], h.center[1], h.center[2]};
        m->boundCenter = {h.boundCenter[0], h.boundCenter[1], h.boundCenter[2]};
        m->boundRadius = h.boundRadius;
        m->minElevation = h.minE;
        m->maxElevation = h.maxE;
        m->geometricError = h.geomErr;
        m->maxSurface = h.maxSurface;
        m->contentHash = h.contentHash;
        m->hasWater = h.hasWater;
        m->hasLand = h.hasLand;
        m->terrain.resize(h.vertCount);
        m->water.resize(h.waterCount);
        m->elevation.resize(h.elevCount);
        ok = fread(m->terrain.data(), sizeof(TerrainVertex), h.vertCount, f) == h.vertCount;
        if (h.waterCount) ok = ok && fread(m->water.data(), sizeof(WaterVertex), h.waterCount, f) == h.waterCount;
        ok = ok && fread(m->elevation.data(), sizeof(float), h.elevCount, f) == h.elevCount;
        ok = ok && hashTileHeights(*m) == h.contentHash;
    }
    fclose(f);
    if (!ok) return nullptr;
    m->fromDiskCache = true;
    return m;
}

}  // namespace eden
