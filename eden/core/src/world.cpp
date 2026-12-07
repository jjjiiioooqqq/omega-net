#include "eden/world.h"

#include <chrono>
#include <filesystem>

#include "eden/content.h"
#include "eden/noise.h"
#include "eden/settlements_api.h"

namespace eden {

#ifndef EDEN_HAS_SETTLEMENTS
// Placeholder until the settlement layer is linked in (Gate B).
class Settlements {};
int settlementCount(const Settlements&) { return 0; }
SettlementInfo settlementInfo(const Settlements&, int) { return {}; }
#endif

World::World() = default;
World::~World() = default;

bool World::load(const std::string& contentDir, bool withSettlements, std::string* err) {
    auto t0 = std::chrono::steady_clock::now();
    params.traceDir = contentDir + "/trace";
    std::string path = atlasPath(contentDir, params);
    bool existed = std::filesystem::exists(path);
    std::string l;
    if (!loadOrBakeAtlas(path, params, atlas, true, &l)) {
        if (err) *err = "atlas load/bake failed: " + l;
        return false;
    }
    atlasWasBaked = !existed;
    log = l;
    terrainSampler = std::make_unique<WorldSampler>(atlas);
    sampler = std::make_unique<WorldSampler>(atlas);
    double sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    char buf[160];
    std::snprintf(buf, sizeof buf, "\nworld ready in %.2f s (land %.1f%%, rivers %zu)", sec, atlas.landFraction * 100.0,
                  atlas.majorRivers.size());
    log += buf;
    (void)withSettlements;
    return true;
}

uint64_t World::tileContentKey() const {
    uint64_t h = hashCombine(atlas.contentKey(), uint64_t(kGeneratorVersion) * 1000003ULL + kSamplerVersion);
    return hashCombine(h, 0x7111E5ULL);
}

}  // namespace eden
