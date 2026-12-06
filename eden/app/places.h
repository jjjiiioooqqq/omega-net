// Place search over everything named in the world: anchors and cities, regions, rivers, ridges,
// basins, generated settlements (when present).
#pragma once
#include <string>
#include <vector>

#include "eden/world.h"

namespace eden {

struct Place {
    std::string name;
    std::string kind;     // "city", "landmark", "region", "river", "range", "basin", "settlement", ...
    double lat = 0, lon = 0;
    double viewDistance = 20000;  // suggested camera distance when flying there
    int population = 0;
    int settlementId = -1;
};

class PlaceIndex {
public:
    void build(const World& w);
    std::vector<const Place*> search(const std::string& query, size_t limit = 12) const;
    const std::vector<Place>& all() const { return places_; }
    const Place* find(const std::string& exactName) const;

private:
    std::vector<Place> places_;
};

}  // namespace eden
