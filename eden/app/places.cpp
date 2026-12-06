#include "places.h"

#include <algorithm>
#include <cctype>

#include "eden/layout.h"
#include "eden/settlements_api.h"

namespace eden {

static std::string lower(std::string s) {
    for (auto& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

void PlaceIndex::build(const World& w) {
    places_.clear();
    const EdenLayout& L = edenLayout();
    for (auto& a : L.anchors) {
        Place p;
        p.name = a.name;
        switch (a.kind) {
            case AnchorKind::MajorCity: p.kind = "major city"; p.viewDistance = 9000; break;
            case AnchorKind::City: p.kind = "city"; p.viewDistance = 6000; break;
            case AnchorKind::Landmark: p.kind = "landmark"; p.viewDistance = 3000; break;
            case AnchorKind::Region: p.kind = "region"; p.viewDistance = 9.0e5; break;
            case AnchorKind::SubmergedSite: p.kind = "submerged site"; p.viewDistance = 4000; break;
            case AnchorKind::BasinSite: p.kind = "basin"; p.viewDistance = 40000; break;
        }
        p.lat = a.pos.lat;
        p.lon = a.pos.lon;
        p.population = a.population;
        places_.push_back(p);
    }
    for (auto& c : L.continents) {
        double sl = 0, so = 0;
        for (auto& v : c.outline) {
            sl += v.lat;
            so += v.lon;
        }
        Place p;
        p.name = c.name;
        p.kind = "region";
        p.lat = sl / std::max<size_t>(1, c.outline.size());
        p.lon = so / std::max<size_t>(1, c.outline.size());
        if (p.lon > 180) p.lon -= 360;
        p.viewDistance = 4.0e6;
        places_.push_back(p);
    }
    for (auto& r : L.ridges) {
        if (r.path.empty()) continue;
        const LatLon& m = r.path[r.path.size() / 2];
        places_.push_back({r.name, r.volcanic ? "volcanic range" : "range", m.lat, m.lon, 2.5e5});
    }
    for (auto& b : L.basins) places_.push_back({b.name, b.lake ? "lake" : "basin", b.center.lat, b.center.lon, b.radiusKm * 2500.0});
    for (auto& h : L.hotspots) places_.push_back({h.name, "volcano", h.center.lat, h.center.lon, 6.0e4});
    for (auto& c : L.craters) places_.push_back({c.name, "crater", c.center.lat, c.center.lon, c.radiusKm * 4000.0});
    for (auto& r : w.atlas.majorRivers) {
        if (r.path.empty()) continue;
        DVec3 d = w.atlas.grid.cellDir(r.path[r.path.size() / 2]);
        GeoCoord g = pcpfToGeo(d * kPlanetRadius);
        places_.push_back({r.name + " (river)", "river", g.latDeg, g.lonDeg, 1.5e5});
        DVec3 m = w.atlas.grid.cellDir(r.mouthCell >= 0 ? r.mouthCell : r.path.back());
        GeoCoord gm = pcpfToGeo(m * kPlanetRadius);
        places_.push_back({r.name + " mouth", "river mouth", gm.latDeg, gm.lonDeg, 3.0e4});
    }
    if (const Settlements* s = w.settlementsPtr()) {
        for (int i = 0; i < settlementCount(*s); ++i) {
            SettlementInfo si = settlementInfo(*s, i);
            Place p;
            p.name = si.name;
            p.kind = si.kindName;
            p.lat = si.lat;
            p.lon = si.lon;
            p.population = si.population;
            p.settlementId = i;
            p.viewDistance = std::clamp(si.radiusM * 3.0, 1500.0, 20000.0);
            places_.push_back(p);
        }
    }
}

std::vector<const Place*> PlaceIndex::search(const std::string& query, size_t limit) const {
    std::string q = lower(query);
    std::vector<std::pair<double, const Place*>> hits;
    if (q.empty()) return {};
    for (auto& p : places_) {
        std::string n = lower(p.name);
        size_t at = n.find(q);
        if (at == std::string::npos) continue;
        double score = (at == 0 ? 0.0 : 10.0) + double(n.size()) * 0.05 - std::log10(1.0 + p.population) * 0.3;
        if (p.kind == "major city") score -= 3;
        hits.push_back({score, &p});
    }
    std::sort(hits.begin(), hits.end(), [](auto& a, auto& b) { return a.first < b.first; });
    std::vector<const Place*> out;
    for (size_t i = 0; i < hits.size() && i < limit; ++i) out.push_back(hits[i].second);
    return out;
}

const Place* PlaceIndex::find(const std::string& exactName) const {
    std::string q = lower(exactName);
    for (auto& p : places_)
        if (lower(p.name) == q) return &p;
    return nullptr;
}

}  // namespace eden
