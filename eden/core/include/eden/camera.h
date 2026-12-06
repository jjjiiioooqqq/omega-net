// Camera poses on the globe and scripted paths (descents, multi-location tours). Used by the
// verifier, by the viewer's benchmark/trace mode and by the capture scripts, so all of them move
// the camera with the same maths.
#pragma once
#include <vector>

#include "eden/planet.h"
#include "eden/sampler.h"
#include "eden/streaming.h"

namespace eden {

struct CameraPose {
    DVec3 position;  // PCPF metres
    DVec3 forward;   // unit
    DVec3 up;        // unit, orthogonal to forward
};

// heading: degrees clockwise from north; pitch: degrees above the local horizontal (negative = down).
CameraPose poseAt(double latDeg, double lonDeg, double altitudeAboveSphere, double headingDeg, double pitchDeg);
CameraPose poseLookingFrom(const DVec3& position, double headingDeg, double pitchDeg);
ViewCamera toViewCamera(const CameraPose& p, double fovY, double aspect, double viewportHeight);
// Height of the visible surface (terrain, deck or water surface) at dir, full detail with structures.
double surfaceHeightAt(const WorldSampler& ws, const DVec3& dir);

// Orbit-to-ground descent along a great circle: altitude falls exponentially, horizontal progress is
// mostly done at high altitude, and the view pitches from nadir to near-horizontal.
struct DescentPath {
    GeoCoord from, to;          // lat/lon (elevation ignored)
    double startAltitude = 1.8e7;
    double endAboveGround = 2.0;
    double groundAtTarget = 0;  // surface height at the target (set by the caller)
    double endPitchDeg = -8.0;
    CameraPose at(double t) const;  // t in [0, 1]
    double altitudeAt(double t) const;
};

// Multi-location tour: descend to each stop, look around, climb back out, travel to the next.
struct TourStop {
    GeoCoord where;
    double ground = 0;
    double lowAltitude = 40.0;
};
struct TourPath {
    std::vector<TourStop> stops;
    double cruiseAltitude = 2.5e6;
    double secondsPerStop = 20.0;
    CameraPose at(double seconds) const;
    double duration() const { return secondsPerStop * double(stops.size()); }
};

}  // namespace eden
