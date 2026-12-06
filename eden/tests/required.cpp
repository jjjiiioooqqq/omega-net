#include "verify_world.h"

namespace eden::verify {

const std::vector<std::string>& requiredChecks() {
    static const std::vector<std::string> ids = {
        // Gate A: native globe
        "A.coords.frames",
        "A.sampler.coordinates",
        "A.sampler.coverage",
        "A.sampler.shoreline_bounded",
        "A.tiles.border_match",
        "A.tiles.shuffled_stability",
        "A.streaming.descents",
        "A.streaming.long_run_memory",
    };
    return ids;
}

}  // namespace eden::verify
