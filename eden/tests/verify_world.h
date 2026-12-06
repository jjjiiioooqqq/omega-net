#pragma once
#include <string>
#include <vector>

#include "eden/world.h"

namespace eden::verify {
using eden::World;
// Every check a gate requires. A required check that does not run is reported as MISSING.
const std::vector<std::string>& requiredChecks();
}  // namespace eden::verify
