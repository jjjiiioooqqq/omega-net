// Eden planetary coordinate model (Anteva portable core).
//
// Conventions (authoritative for every consumer: globe, sampler, tiles, physics, hazards):
//  * Reference body: sphere of radius kPlanetRadius = 6,371,000 m centred on the planet origin.
//  * Planet-centred, planet-fixed Cartesian frame ("PCPF", like ECEF), double precision, metres:
//      +X through (lat 0, lon 0), +Y through (lat 0, lon +90 E), +Z through the north pole.
//  * Latitude in [-90, 90] degrees (north positive). Longitude in [-180, 180) degrees (east positive);
//    every API wraps longitudes, so the antimeridian is continuous.
//  * Elevation: metres above the reference sphere along the radial up vector. Sea level = 0 m.
//    Negative elevation below sea level is seafloor (ocean) or a dry depression.
//  * Up = normalised position. Gravity = -kGravity * up (spherical, constant magnitude).
//  * Local frames are East-North-Up (ENU), right handed. At the poles longitude is ambiguous; the ENU
//    frame is still well defined for the longitude supplied, and round trips must be compared in PCPF.
//  * Unreal boundary: 1 uu = 1 cm, left-handed Z-up with X = East, Y = South, Z = Up (UE georeferencing
//    ENU convention). Conversion happens only in toUnrealUnits()/fromUnrealUnits().
#pragma once
#include <cmath>
#include <cstdint>

namespace eden {

constexpr double kPi = 3.14159265358979323846;
constexpr double kDegToRad = kPi / 180.0;
constexpr double kRadToDeg = 180.0 / kPi;
constexpr double kPlanetRadius = 6371000.0;
constexpr double kGravity = 9.80665;
constexpr double kMetersToUnrealUnits = 100.0;
constexpr double kSeaLevel = 0.0;

struct DVec3 {
    double x = 0, y = 0, z = 0;
    DVec3() = default;
    constexpr DVec3(double X, double Y, double Z) : x(X), y(Y), z(Z) {}
    DVec3 operator+(const DVec3& o) const { return {x + o.x, y + o.y, z + o.z}; }
    DVec3 operator-(const DVec3& o) const { return {x - o.x, y - o.y, z - o.z}; }
    DVec3 operator*(double s) const { return {x * s, y * s, z * s}; }
    DVec3 operator/(double s) const { return {x / s, y / s, z / s}; }
    DVec3 operator-() const { return {-x, -y, -z}; }
    DVec3& operator+=(const DVec3& o) { x += o.x; y += o.y; z += o.z; return *this; }
    DVec3& operator-=(const DVec3& o) { x -= o.x; y -= o.y; z -= o.z; return *this; }
    DVec3& operator*=(double s) { x *= s; y *= s; z *= s; return *this; }
    double operator[](int i) const { return i == 0 ? x : (i == 1 ? y : z); }
};

inline DVec3 operator*(double s, const DVec3& v) { return v * s; }
inline double dot(const DVec3& a, const DVec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline DVec3 cross(const DVec3& a, const DVec3& b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
inline double length(const DVec3& v) { return std::sqrt(dot(v, v)); }
inline double length2(const DVec3& v) { return dot(v, v); }
inline DVec3 normalize(const DVec3& v) {
    double l = length(v);
    return l > 0 ? v / l : DVec3{0, 0, 1};
}
inline DVec3 lerp(const DVec3& a, const DVec3& b, double t) { return a + (b - a) * t; }

struct GeoCoord {
    double latDeg = 0;     // [-90, 90]
    double lonDeg = 0;     // [-180, 180)
    double elevation = 0;  // metres above reference sphere
};

// Wrap any longitude (degrees) to [-180, 180).
double wrapLongitude(double lonDeg);
double clampLatitude(double latDeg);
// Smallest signed difference b - a in degrees, in [-180, 180).
double longitudeDelta(double aDeg, double bDeg);

DVec3 unitFromLatLon(double latDeg, double lonDeg);
DVec3 geoToPcpf(const GeoCoord& g);
GeoCoord pcpfToGeo(const DVec3& p);
inline DVec3 upAt(const DVec3& p) { return normalize(p); }
inline DVec3 gravityAt(const DVec3& p) { return upAt(p) * -kGravity; }

// Great-circle helpers on the reference sphere (metres / degrees).
double centralAngle(const DVec3& unitA, const DVec3& unitB);  // radians, robust (atan2 form)
double greatCircleDistance(double lat1, double lon1, double lat2, double lon2);
double initialBearingDeg(double lat1, double lon1, double lat2, double lon2);
GeoCoord destinationPoint(double latDeg, double lonDeg, double bearingDeg, double distanceM);

// Local East-North-Up frame anchored at a PCPF origin.
struct EnuFrame {
    DVec3 origin;  // PCPF metres
    DVec3 east, north, up;
    double latDeg = 0, lonDeg = 0;

    DVec3 toPcpf(const DVec3& enu) const { return origin + east * enu.x + north * enu.y + up * enu.z; }
    DVec3 fromPcpf(const DVec3& p) const {
        DVec3 d = p - origin;
        return {dot(d, east), dot(d, north), dot(d, up)};
    }
    DVec3 dirToPcpf(const DVec3& enu) const { return east * enu.x + north * enu.y + up * enu.z; }
    DVec3 dirFromPcpf(const DVec3& d) const { return {dot(d, east), dot(d, north), dot(d, up)}; }
};

EnuFrame makeEnuFrame(const GeoCoord& origin);
EnuFrame makeEnuFrameAt(const DVec3& pcpfOrigin, double lonHintDeg = 0.0);

// Floating origin used by viewers and physics: keeps local float coordinates small. Rebase swaps the
// anchor and reports the PCPF delta so callers can shift persistent local state exactly once.
struct FloatingOrigin {
    EnuFrame frame;
    uint32_t generation = 0;
    // Returns true when a rebase happened (camera moved more than thresholdM from the anchor).
    bool maybeRebase(const DVec3& focusPcpf, double thresholdM);
    void rebaseTo(const DVec3& focusPcpf);
};

// Unreal boundary conversion (ENU metres <-> Unreal centimetres, X=E, Y=S, Z=U).
DVec3 toUnrealUnits(const DVec3& enuMeters);
DVec3 fromUnrealUnits(const DVec3& uu);

}  // namespace eden
