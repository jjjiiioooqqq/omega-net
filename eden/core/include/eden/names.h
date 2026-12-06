// Deterministic fictional place names (original syllable synthesis, seed + key -> name).
#pragma once
#include <cstdint>
#include <string>

namespace eden {

std::string placeName(uint64_t seed, uint64_t key);       // settlement-style name
std::string riverName(uint64_t seed, uint64_t key);       // "<Name> River" / "The <Name>"
std::string districtName(uint64_t seed, uint64_t key);    // district / quarter name
std::string streetName(uint64_t seed, uint64_t key);

}  // namespace eden
