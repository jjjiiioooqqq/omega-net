// Globe camera: orbit around a surface target (drag to pan, wheel to zoom toward the cursor,
// right-drag to turn/tilt), a low-altitude fly mode, animated flights and terrain clearance.
#pragma once
#include "eden/camera.h"
#include "eden/sampler.h"

namespace eden {

struct OrbitState {
    DVec3 target{1, 0, 0};  // unit direction of the target point
    double targetHeight = 0;  // surface height at the target (m)
    double distance = 2.0e7;  // camera distance from the target point (m)
    double heading = 0;       // degrees clockwise from north
    double pitch = -90;       // degrees (negative looks down)
};

class CameraController {
public:
    enum class Mode { Orbit, Fly };
    explicit CameraController(const WorldSampler& ws) : ws_(ws) {}

    void setState(const OrbitState& s);
    const OrbitState& state() const { return s_; }
    Mode mode() const { return mode_; }
    void setMode(Mode m);
    CameraPose pose() const;
    double altitudeAboveSurface() const { return altAboveSurface_; }
    double cameraAltitude() const;  // above the reference sphere

    // input (viewport height in pixels, vertical FOV in radians)
    void drag(double dx, double dy, double viewportH, double fovY);
    void look(double dx, double dy);
    void zoom(double steps, bool towardPick, const DVec3& pickPcpf);
    void keys(double dt, const uint8_t* keyState, bool fast);
    void update(double dt);

    void flyTo(double latDeg, double lonDeg, double distance, double heading, double pitch, double seconds = 3.0);
    void lookAt(double latDeg, double lonDeg, double distance, double heading = 0, double pitch = -90);
    bool flying() const { return flight_.active; }
    void cancelFlight() { flight_.active = false; }
    GeoCoord targetGeo() const;
    static OrbitState homeState();

private:
    double metersPerPixel(double viewportH, double fovY) const;
    void moveTarget(double eastM, double northM);
    void clampState();
    void refreshTargetHeight();

    const WorldSampler& ws_;
    OrbitState s_;
    Mode mode_ = Mode::Orbit;
    double altAboveSurface_ = 0;
    // fly mode: camera position is primary
    DVec3 flyPos_;
    struct Flight {
        bool active = false;
        double t = 0, duration = 3;
        OrbitState from, to;
        double arcBoost = 0;
    } flight_;
    double heightRefreshTimer_ = 0;
};

}  // namespace eden
