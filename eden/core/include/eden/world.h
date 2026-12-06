// World: the loaded atlas, the settlement layer and the world samplers, shared by the viewer, the
// verifier and the tools so that all of them query exactly the same world.
#pragma once
#include <memory>
#include <string>

#include "eden/atlas.h"
#include "eden/sampler.h"

namespace eden {

class Settlements;

struct World {
    World();
    ~World();
    AtlasParams params;
    Atlas atlas;
    std::unique_ptr<Settlements> settlements;
    std::unique_ptr<WorldSampler> sampler;         // terrain + structures (the product query)
    std::unique_ptr<WorldSampler> terrainSampler;  // natural terrain only (settlement layout input)
    std::string log;
    bool atlasWasBaked = false;
    // Loads the cooked atlas from contentDir (bakes it if absent and writes it back when possible),
    // then builds the settlement layer when withSettlements is true.
    bool load(const std::string& contentDir, bool withSettlements, std::string* err);
    const Settlements* settlementsPtr() const { return settlements.get(); }
    // Content key covering everything a generated tile depends on.
    uint64_t tileContentKey() const;
};

}  // namespace eden
