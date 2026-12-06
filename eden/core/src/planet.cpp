#include "eden/planet.h"

#include <algorithm>

namespace eden {

double wrapLongitude(double lonDeg) {
    if (!std::isfinite(lonDeg)) return 0.0;
    double l = std::fmod(lonDeg + 180.0, 360.0);
    if (l < 0) l += 360.0;
    double r = l - 180.0;
    if (r >= 180.0) r -= 360.0;
    return r;
}

double clampLatitude(double latDeg) { return std::clamp(latDeg, -90.0, 90.0); }

double longitudeDelta(double aDeg, double bDeg) { return wrapLongitude(bDeg - aDeg); }

DVec3 unitFromLatLon(double latDeg, double lonDeg) {
    double lat = clampLatitude(latDeg) * kDegToRad;
    double lon = wrapLongitude(lonDeg) * kDegToRad;
    double cl = std::cos(lat);
    return {cl * std::cos(lon), cl * std::sin(lon), std::sin(lat)};
}

DVec3 geoToPcpf(const GeoCoord& g) { return unitFromLatLon(g.latDeg, g.lonDeg) * (kPlanetRadius + g.elevation); }

GeoCoord pcpfToGeo(const DVec3& p) {
    GeoCoord g;
    double r = length(p);
    if (r <= 0) return g;
    double horiz = std::sqrt(p.x * p.x + p.y * p.y);
    g.latDeg = std::atan2(p.z, horiz) * kRadToDeg;
    g.lonDeg = (horiz > 0) ? wrapLongitude(std::atan2(p.y, p.x) * kRadToDeg) : 0.0;
    g.elevation = r - kPlanetRadius;
    return g;
}

double centralAngle(const DVec3& a, const DVec3& b) { return std::atan2(length(cross(a, b)), dot(a, b)); }

double greatCircleDistance(double lat1, double lon1, double lat2, double lon2) {
    return centralAngle(unitFromLatLon(lat1, lon1), unitFromLatLon(lat2, lon2)) * kPlanetRadius;
}

double initialBearingDeg(double lat1, double lon1, double lat2, double lon2) {
    double p1 = lat1 * kDegToRad, p2 = lat2 * kDegToRad;
    double dl = longitudeDelta(lon1, lon2) * kDegToRad;
    double y = std::sin(dl) * std::cos(p2);
    double x = std::cos(p1) * std::sin(p2) - std::sin(p1) * std::cos(p2) * std::cos(dl);
    double b = std::atan2(y, x) * kRadToDeg;
    return std::fmod(b + 360.0, 360.0);
}

GeoCoord destinationPoint(double latDeg, double lonDeg, double bearingDeg, double distanceM) {
    double d = distanceM / kPlanetRadius;
    double p1 = latDeg * kDegToRad, l1 = lonDeg * kDegToRad, th = bearingDeg * kDegToRad;
    double sp2 = std::sin(p1) * std::cos(d) + std::cos(p1) * std::sin(d) * std::cos(th);
    sp2 = std::clamp(sp2, -1.0, 1.0);
    double p2 = std::asin(sp2);
    double l2 = l1 + std::atan2(std::sin(th) * std::sin(d) * std::cos(p1), std::cos(d) - std::sin(p1) * sp2);
    return {p2 * kRadToDeg, wrapLongitude(l2 * kRadToDeg), 0.0};
}

EnuFrame makeEnuFrame(const GeoCoord& o) {
    EnuFrame f;
    f.latDeg = clampLatitude(o.latDeg);
    f.lonDeg = wrapLongitude(o.lonDeg);
    double lat = f.latDeg * kDegToRad, lon = f.lonDeg * kDegToRad;
    double sl = std::sin(lat), cl = std::cos(lat), so = std::sin(lon), co = std::cos(lon);
    f.east = {-so, co, 0};
    f.north = {-sl * co, -sl * so, cl};
    f.up = {cl * co, cl * so, sl};
    f.origin = geoToPcpf(o);
    return f;
}

EnuFrame makeEnuFrameAt(const DVec3& p, double lonHintDeg) {
    GeoCoord g = pcpfToGeo(p);
    double horiz = std::sqrt(p.x * p.x + p.y * p.y);
    if (horiz < 1e-6 * kPlanetRadius) g.lonDeg = lonHintDeg;  // pole: longitude ambiguous, use hint
    EnuFrame f = makeEnuFrame(g);
    f.origin = p;  // keep the exact PCPF anchor (no lat/lon round trip error)
    return f;
}

bool FloatingOrigin::maybeRebase(const DVec3& focus, double thresholdM) {
    if (generation != 0 && length(focus - frame.origin) < thresholdM) return false;
    rebaseTo(focus);
    return true;
}

void FloatingOrigin::rebaseTo(const DVec3& focus) {
    frame = makeEnuFrameAt(focus, frame.lonDeg);
    ++generation;
}

DVec3 toUnrealUnits(const DVec3& enu) {
    return {enu.x * kMetersToUnrealUnits, -enu.y * kMetersToUnrealUnits, enu.z * kMetersToUnrealUnits};
}
DVec3 fromUnrealUnits(const DVec3& uu) {
    return {uu.x / kMetersToUnrealUnits, -uu.y / kMetersToUnrealUnits, uu.z / kMetersToUnrealUnits};
}

}  // namespace eden
