// Minimal read-only view of the settlement layer for UI code (place search, labels, inspector),
// so the viewer does not depend on the layer's internals.
#pragma once
#include <string>

namespace eden {

class Settlements;

struct SettlementInfo {
    std::string name;
    std::string kindName;  // "city", "town", "village", "port", ...
    double lat = 0, lon = 0;
    int population = 0;
    double radiusM = 0;
    int region = 0;
};

int settlementCount(const Settlements& s);
SettlementInfo settlementInfo(const Settlements& s, int index);

}  // namespace eden
