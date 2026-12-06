// Content keys and paths. Every derived product is keyed by (seed, generator version, layer, id), so a
// cache entry can never be reused across seeds or generator revisions.
#pragma once
#include <cstdint>
#include <cstdio>
#include <string>

#include "eden/atlas.h"
#include "eden/cubesphere.h"
#include "eden/noise.h"
#include "eden/sampler.h"

namespace eden {

enum class ContentLayer : uint32_t { TerrainTile = 1, WaterTile = 2, ObjectTile = 3, Settlement = 4, Collider = 5 };

inline uint64_t contentKey(uint64_t seed, ContentLayer layer, uint64_t id) {
    uint64_t h = hashCombine(seed, uint64_t(kGeneratorVersion) * 1000003ULL + kSamplerVersion);
    h = hashCombine(h, uint64_t(layer));
    return hashCombine(h, id);
}
inline uint64_t tileContentKey(uint64_t seed, ContentLayer layer, const TileKey& k) {
    return contentKey(seed, layer, k.packed());
}

inline std::string hex64(uint64_t v) {
    char b[24];
    std::snprintf(b, sizeof b, "%016llx", (unsigned long long)v);
    return b;
}

inline std::string atlasPath(const std::string& dir, const AtlasParams& p) {
    char b[160];
    std::snprintf(b, sizeof b, "/eden_atlas_g%u_s%016llx_r%d.bin", kGeneratorVersion, (unsigned long long)p.seed, p.resolution);
    return dir + b;
}

// Disk cache directory for generated tiles: <root>/g<gen>_s<seed>/
inline std::string tileCacheDir(const std::string& root, uint64_t seed) {
    char b[96];
    std::snprintf(b, sizeof b, "/g%u_s%016llx", kGeneratorVersion, (unsigned long long)seed);
    return root + b;
}

}  // namespace eden
