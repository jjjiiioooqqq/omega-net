#include "camera_controller.h"

#include <SDL.h>

#include <algorithm>
#include <cmath>

#include "eden/noise.h"

namespace eden {

namespace {
constexpr double kMinDistance = 3.0;
constexpr double kMaxDistance = 4.2 * kPlanetRadius;
constexpr double kClearance = 1.8;  // metres above the visible surface

double wrapHeading(double h) {
    h = std::fmod(h, 360.0);
    return h < 0 ? h + 360.0 : h;
}
DVec3 slerpDir(const DVec3& a, const DVec3& b, double t) {
    double c = std::clamp(dot(a, b), -1.0, 1.0);
    double th = std::acos(c);
    if (th < 1e-12) return a;
    double s = std::sin(th);
    return normalize(a * (std::sin((1 - t) * th) / s) + b * (std::sin(t * th) / s));
}
}  // namespace

OrbitState CameraController::homeState() {
    OrbitState s;
    s.target = unitFromLatLon(-12.0, 112.0);
    s.distance = 1.55e7;
    s.heading = 0;
    s.pitch = -90;
    return s;
}

void CameraController::setState(const OrbitState& s) {
    s_ = s;
    s_.target = normalize(s_.target);
    refreshTargetHeight();
    clampState();
}

GeoCoord CameraController::targetGeo() const { return pcpfToGeo(s_.target * kPlanetRadius); }

void CameraController::refreshTargetHeight() {
    // height detail follows the view distance (coarse when far away)
    SampleOptions o;
    o.minWavelength = std::clamp(s_.distance * 0.02, 1.0, 60000.0);
    o.structures = s_.distance < 3000.0;
    o.classify = false;
    SurfaceSample q = ws_.sampleTerrain(s_.target, o);
    double h = q.elevation;
    if (q.waterDepth > 0 && std::isfinite(q.waterSurface)) h = std::max(h, q.waterSurface);
    s_.targetHeight = std::max(h, s_.distance > 2.0e5 ? 0.0 : h);
}

double CameraController::cameraAltitude() const { return length(pose().position) - kPlanetRadius; }

CameraPose CameraController::pose() const {
    if (mode_ == Mode::Fly) return poseLookingFrom(flyPos_, s_.heading, s_.pitch);
    DVec3 T = s_.target * (kPlanetRadius + s_.targetHeight);
    GeoCoord g = pcpfToGeo(T);
    EnuFrame f = makeEnuFrameAt(T, g.lonDeg);
    double h = s_.heading * kDegToRad, p = s_.pitch * kDegToRad;
    DVec3 fwdEnu{std::sin(h) * std::cos(p), std::cos(h) * std::cos(p), std::sin(p)};
    DVec3 upEnu{-std::sin(h) * std::sin(p), -std::cos(h) * std::sin(p), std::cos(p)};
    CameraPose c;
    c.forward = normalize(f.dirToPcpf(fwdEnu));
    c.up = normalize(f.dirToPcpf(upEnu));
    c.position = T - c.forward * s_.distance;
    return c;
}

void CameraController::setMode(Mode m) {
    if (m == mode_) return;
    if (m == Mode::Fly) {
        CameraPose p = pose();
        flyPos_ = p.position;
        // heading/pitch keep their meaning in the camera's own local frame
        GeoCoord g = pcpfToGeo(p.position);
        EnuFrame f = makeEnuFrameAt(p.position, g.lonDeg);
        DVec3 d = f.dirFromPcpf(p.forward);
        s_.heading = wrapHeading(std::atan2(d.x, d.y) * kRadToDeg);
        s_.pitch = std::clamp(std::asin(std::clamp(d.z, -1.0, 1.0)) * kRadToDeg, -89.0, 60.0);
    } else {
        // orbit around the ground point ahead of the camera
        CameraPose p = pose();
        double alt = std::max(altAboveSurface_, 2.0);
        double pitch = std::min(s_.pitch, -8.0);
        double dist = std::min(alt / std::sin(-pitch * kDegToRad), 20000.0);
        DVec3 ground = p.position + p.forward * dist;
        s_.target = normalize(ground);
        s_.distance = dist;
        s_.pitch = pitch;
        refreshTargetHeight();
    }
    mode_ = m;
    clampState();
}

double CameraController::metersPerPixel(double viewportH, double fovY) const {
    double d = mode_ == Mode::Fly ? std::max(altAboveSurface_, 2.0) : s_.distance;
    return d * 2.0 * std::tan(fovY * 0.5) / std::max(viewportH, 1.0);
}

void CameraController::moveTarget(double eastM, double northM) {
    double dist = std::sqrt(eastM * eastM + northM * northM);
    if (dist < 1e-6) return;
    double brg = std::atan2(eastM, northM) * kRadToDeg;
    if (mode_ == Mode::Fly) {
        GeoCoord g = pcpfToGeo(flyPos_);
        GeoCoord n = destinationPoint(g.latDeg, g.lonDeg, brg, dist);
        flyPos_ = unitFromLatLon(n.latDeg, n.lonDeg) * (kPlanetRadius + g.elevation);
        return;
    }
    GeoCoord g = targetGeo();
    dist = std::min(dist, kPlanetRadius * 1.2);
    GeoCoord n = destinationPoint(g.latDeg, g.lonDeg, brg, dist);
    // keep the heading continuous over the pole-ish moves
    double brgAfter = initialBearingDeg(n.latDeg, n.lonDeg, g.latDeg, g.lonDeg) + 180.0;
    s_.heading = wrapHeading(s_.heading + (brgAfter - brg));
    s_.target = unitFromLatLon(n.latDeg, n.lonDeg);
}

void CameraController::drag(double dx, double dy, double viewportH, double fovY) {
    flight_.active = false;
    double mpp = metersPerPixel(viewportH, fovY);
    if (mode_ == Mode::Orbit) {
        // the ground under the cursor follows the cursor
        double h = s_.heading * kDegToRad;
        double rightE = std::cos(h), rightN = -std::sin(h);
        double fwdE = std::sin(h), fwdN = std::cos(h);
        // tilted views stretch the ground along the view direction
        double stretch = 1.0 / std::max(std::sin(-s_.pitch * kDegToRad), 0.25);
        double e = -dx * mpp * rightE + dy * mpp * stretch * fwdE;
        double n = -dx * mpp * rightN + dy * mpp * stretch * fwdN;
        moveTarget(e, n);
        refreshTargetHeight();
    } else {
        look(dx, dy);
    }
    clampState();
}

void CameraController::look(double dx, double dy) {
    flight_.active = false;
    s_.heading = wrapHeading(s_.heading + dx * 0.25);
    s_.pitch -= dy * 0.25;
    clampState();
}

void CameraController::zoom(double steps, bool towardPick, const DVec3& pickPcpf) {
    flight_.active = false;
    double factor = std::pow(0.82, steps);
    if (mode_ == Mode::Fly) {
        GeoCoord g = pcpfToGeo(flyPos_);
        double alt = std::max(altAboveSurface_, 1.0) * factor;
        double ground = g.elevation - altAboveSurface_;
        flyPos_ = normalize(flyPos_) * (kPlanetRadius + ground + std::max(alt, kClearance));
        clampState();
        return;
    }
    double nd = std::clamp(s_.distance * factor, kMinDistance, kMaxDistance);
    if (towardPick && steps > 0) {
        DVec3 pd = normalize(pickPcpf);
        double t = 1.0 - nd / s_.distance;
        s_.target = slerpDir(s_.target, pd, std::clamp(t, 0.0, 1.0));
    }
    s_.distance = nd;
    refreshTargetHeight();
    clampState();
}

void CameraController::keys(double dt, const uint8_t* ks, bool fast) {
    double speedBase = mode_ == Mode::Fly ? std::max(altAboveSurface_ * 1.2, 6.0) : s_.distance * 0.6;
    double v = speedBase * dt * (fast ? 4.0 : 1.0);
    double h = s_.heading * kDegToRad;
    double fwdE = std::sin(h), fwdN = std::cos(h), rightE = std::cos(h), rightN = -std::sin(h);
    double e = 0, n = 0;
    if (ks[SDL_SCANCODE_W] || ks[SDL_SCANCODE_UP]) { e += fwdE * v; n += fwdN * v; }
    if (ks[SDL_SCANCODE_S] || ks[SDL_SCANCODE_DOWN]) { e -= fwdE * v; n -= fwdN * v; }
    if (ks[SDL_SCANCODE_D] || ks[SDL_SCANCODE_RIGHT]) { e += rightE * v; n += rightN * v; }
    if (ks[SDL_SCANCODE_A] || ks[SDL_SCANCODE_LEFT]) { e -= rightE * v; n -= rightN * v; }
    if (e != 0 || n != 0) {
        flight_.active = false;
        moveTarget(e, n);
        if (mode_ == Mode::Orbit) refreshTargetHeight();
    }
    double rot = 70.0 * dt * (fast ? 2.0 : 1.0);
    if (ks[SDL_SCANCODE_Q]) { s_.heading = wrapHeading(s_.heading - rot); flight_.active = false; }
    if (ks[SDL_SCANCODE_E]) { s_.heading = wrapHeading(s_.heading + rot); flight_.active = false; }
    if (ks[SDL_SCANCODE_R]) { s_.pitch += rot * 0.6; flight_.active = false; }
    if (ks[SDL_SCANCODE_F]) { s_.pitch -= rot * 0.6; flight_.active = false; }
    double z = 0;
    if (ks[SDL_SCANCODE_PAGEUP] || ks[SDL_SCANCODE_EQUALS] || ks[SDL_SCANCODE_KP_PLUS]) z += 3.0 * dt;
    if (ks[SDL_SCANCODE_PAGEDOWN] || ks[SDL_SCANCODE_MINUS] || ks[SDL_SCANCODE_KP_MINUS]) z -= 3.0 * dt;
    if (mode_ == Mode::Fly) {
        if (ks[SDL_SCANCODE_SPACE]) z -= 2.0 * dt;
        if (ks[SDL_SCANCODE_C]) z += 2.0 * dt;
    }
    if (z != 0) zoom(z * (fast ? 3 : 1), false, {});
    clampState();
}

void CameraController::flyTo(double latDeg, double lonDeg, double distance, double heading, double pitch, double seconds) {
    if (mode_ == Mode::Fly) setMode(Mode::Orbit);
    flight_.active = true;
    flight_.t = 0;
    flight_.duration = std::max(seconds, 0.05);
    flight_.from = s_;
    flight_.to = s_;
    flight_.to.target = unitFromLatLon(latDeg, lonDeg);
    flight_.to.distance = std::clamp(distance, kMinDistance, kMaxDistance);
    flight_.to.heading = wrapHeading(heading);
    flight_.to.pitch = pitch;
    double ang = std::acos(std::clamp(dot(flight_.from.target, flight_.to.target), -1.0, 1.0)) * kPlanetRadius;
    double peak = std::max(flight_.from.distance, flight_.to.distance);
    flight_.arcBoost = std::log(std::max(1.0, std::min(ang * 0.9, 1.4e7) / std::max(peak, 1.0)));
}

void CameraController::lookAt(double latDeg, double lonDeg, double distance, double heading, double pitch) {
    if (mode_ == Mode::Fly) mode_ = Mode::Orbit;
    flight_.active = false;
    s_.target = unitFromLatLon(latDeg, lonDeg);
    s_.distance = std::clamp(distance, kMinDistance, kMaxDistance);
    s_.heading = wrapHeading(heading);
    s_.pitch = pitch;
    refreshTargetHeight();
    clampState();
}

void CameraController::clampState() {
    if (mode_ == Mode::Orbit) {
        // allow near-horizontal views close to the ground, keep top-down at orbit
        double maxPitch = s_.distance < 5.0e4 ? -2.0 : (s_.distance < 2.0e6 ? -10.0 : -35.0);
        s_.pitch = std::clamp(s_.pitch, -90.0, maxPitch);
        s_.distance = std::clamp(s_.distance, kMinDistance, kMaxDistance);
    } else {
        s_.pitch = std::clamp(s_.pitch, -89.0, 70.0);
    }
    // terrain clearance under the camera
    CameraPose p = pose();
    DVec3 dir = normalize(p.position);
    double alt = length(p.position) - kPlanetRadius;
    SampleOptions o;
    o.minWavelength = std::clamp((alt - s_.targetHeight) * 0.02, 1.0, 60000.0);
    o.structures = alt - s_.targetHeight < 3000.0;
    o.classify = false;
    SurfaceSample q = ws_.sampleTerrain(dir, o);
    double surf = q.elevation;
    if (q.waterDepth > 0 && std::isfinite(q.waterSurface)) surf = std::max(surf, q.waterSurface);
    altAboveSurface_ = alt - surf;
    if (altAboveSurface_ < kClearance) {
        double need = kClearance - altAboveSurface_;
        if (mode_ == Mode::Fly) {
            flyPos_ = dir * (length(flyPos_) + need);
        } else {
            // raise the camera by pulling back along the view direction and steepening
            double up = dot(-p.forward, dir);
            if (up > 0.05) s_.distance += need / up;
            else s_.pitch = std::max(-90.0, s_.pitch - 3.0);
        }
        altAboveSurface_ = kClearance;
    }
}

void CameraController::update(double dt) {
    if (flight_.active) {
        flight_.t += dt / flight_.duration;
        double t = std::min(flight_.t, 1.0);
        double s = t * t * (3 - 2 * t);
        s_.target = slerpDir(flight_.from.target, flight_.to.target, s);
        double l0 = std::log(flight_.from.distance), l1 = std::log(flight_.to.distance);
        s_.distance = std::exp(l0 + (l1 - l0) * s + flight_.arcBoost * 4.0 * s * (1 - s));
        double dh = std::fmod(flight_.to.heading - flight_.from.heading + 540.0, 360.0) - 180.0;
        s_.heading = wrapHeading(flight_.from.heading + dh * s);
        s_.pitch = flight_.from.pitch + (flight_.to.pitch - flight_.from.pitch) * s;
        refreshTargetHeight();
        if (t >= 1.0) flight_.active = false;
    } else {
        heightRefreshTimer_ += dt;
        if (heightRefreshTimer_ > 0.25 && mode_ == Mode::Orbit) {
            heightRefreshTimer_ = 0;
            refreshTargetHeight();
        }
    }
    clampState();
}

}  // namespace eden
