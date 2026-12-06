#include "eden/camera.h"

#include <algorithm>
#include <cmath>

#include "eden/noise.h"

namespace eden {

CameraPose poseLookingFrom(const DVec3& position, double headingDeg, double pitchDeg) {
    GeoCoord g = pcpfToGeo(position);
    EnuFrame f = makeEnuFrameAt(position, g.lonDeg);
    double h = headingDeg * kDegToRad, p = pitchDeg * kDegToRad;
    DVec3 fwdEnu{std::sin(h) * std::cos(p), std::cos(h) * std::cos(p), std::sin(p)};
    CameraPose c;
    c.position = position;
    c.forward = normalize(f.dirToPcpf(fwdEnu));
    // up: tilt of the local up toward -forward, orthogonalised
    DVec3 upEnu{-std::sin(h) * std::sin(p), -std::cos(h) * std::sin(p), std::cos(p)};
    c.up = normalize(f.dirToPcpf(upEnu));
    return c;
}

CameraPose poseAt(double latDeg, double lonDeg, double altitudeAboveSphere, double headingDeg, double pitchDeg) {
    DVec3 pos = unitFromLatLon(latDeg, lonDeg) * (kPlanetRadius + altitudeAboveSphere);
    return poseLookingFrom(pos, headingDeg, pitchDeg);
}

ViewCamera toViewCamera(const CameraPose& p, double fovY, double aspect, double viewportHeight) {
    ViewCamera c;
    c.position = p.position;
    c.forward = p.forward;
    c.up = p.up;
    c.fovY = fovY;
    c.aspect = aspect;
    c.viewportHeight = viewportHeight;
    return c;
}

double surfaceHeightAt(const WorldSampler& ws, const DVec3& dir) {
    SurfaceSample s = ws.sample(dir, SampleDetail::Ground);
    double h = s.elevation;
    if (s.waterDepth > 0 && std::isfinite(s.waterSurface)) h = std::max(h, s.waterSurface);
    return h;
}

double DescentPath::altitudeAt(double t) const {
    double hEnd = groundAtTarget + endAboveGround;
    double a0 = std::log(startAltitude), a1 = std::log(std::max(hEnd - groundAtTarget, 0.5));
    // exponential approach in height above the target surface
    double above = std::exp(a0 + (a1 - a0) * t);
    return groundAtTarget * smoothstep(0.0, 0.85, t) + above;
}

CameraPose DescentPath::at(double t) const {
    t = std::clamp(t, 0.0, 1.0);
    double prog = smoothstep(0.0, 0.7, t);
    double d = greatCircleDistance(from.latDeg, from.lonDeg, to.latDeg, to.lonDeg);
    double brg = initialBearingDeg(from.latDeg, from.lonDeg, to.latDeg, to.lonDeg);
    GeoCoord g = d > 1 ? destinationPoint(from.latDeg, from.lonDeg, brg, d * prog) : to;
    double alt = altitudeAt(t);
    double heading = d > 1 ? initialBearingDeg(g.latDeg, g.lonDeg, to.latDeg, to.lonDeg) : 0.0;
    if (prog > 0.999) heading = initialBearingDeg(from.latDeg, from.lonDeg, to.latDeg, to.lonDeg) + 180.0 * 0.0;
    double lh = std::log10(std::max(alt - groundAtTarget, 1.0));
    double pitch = -90.0 + (90.0 + endPitchDeg) * smoothstep(5.8, 1.2, lh);
    return poseAt(g.latDeg, g.lonDeg, alt, heading, pitch);
}

CameraPose TourPath::at(double seconds) const {
    if (stops.empty()) return poseAt(0, 0, 2e7, 0, -90);
    int n = int(stops.size());
    int i = std::clamp(int(seconds / secondsPerStop), 0, n - 1);
    double u = std::clamp(seconds / secondsPerStop - i, 0.0, 1.0);
    const TourStop& a = stops[size_t(i)];
    const TourStop& b = stops[size_t((i + 1) % n)];
    // 0..0.35 descend at a, 0.35..0.6 look around, 0.6..0.75 climb, 0.75..1 travel to b at cruise
    double lowAbs = a.ground + a.lowAltitude;
    if (u < 0.35) {
        double t = u / 0.35;
        double alt = std::exp(std::log(cruiseAltitude) + (std::log(lowAbs - a.ground) - std::log(cruiseAltitude)) * t) + a.ground * t;
        double lh = std::log10(std::max(alt - a.ground, 1.0));
        double pitch = -90.0 + 78.0 * smoothstep(5.8, 1.6, lh);
        return poseAt(a.where.latDeg, a.where.lonDeg, alt, 30.0, pitch);
    }
    if (u < 0.6) {
        double t = (u - 0.35) / 0.25;
        GeoCoord g = destinationPoint(a.where.latDeg, a.where.lonDeg, 30.0 + 120.0 * t, 300.0 * t);
        return poseAt(g.latDeg, g.lonDeg, lowAbs, 30.0 + 300.0 * t, -12.0);
    }
    GeoCoord g0 = destinationPoint(a.where.latDeg, a.where.lonDeg, 150.0, 300.0);
    if (u < 0.75) {
        double t = (u - 0.6) / 0.15;
        double alt = std::exp(std::log(lowAbs - a.ground) + (std::log(cruiseAltitude) - std::log(lowAbs - a.ground)) * t) + a.ground * (1 - t);
        double lh = std::log10(std::max(alt - a.ground, 1.0));
        double pitch = -90.0 + 78.0 * smoothstep(5.8, 1.6, lh);
        return poseAt(g0.latDeg, g0.lonDeg, alt, 330.0, pitch);
    }
    double t = smoothstep(0.75, 1.0, u);
    double d = greatCircleDistance(g0.latDeg, g0.lonDeg, b.where.latDeg, b.where.lonDeg);
    double brg = initialBearingDeg(g0.latDeg, g0.lonDeg, b.where.latDeg, b.where.lonDeg);
    GeoCoord g = destinationPoint(g0.latDeg, g0.lonDeg, brg, d * t);
    return poseAt(g.latDeg, g.lonDeg, cruiseAltitude, brg, -90.0);
}

}  // namespace eden
