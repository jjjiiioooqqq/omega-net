#include "eden/cubesphere.h"

#include <algorithm>
#include <cmath>

namespace eden {

namespace {
const FaceBasis kFaces[6] = {
    {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}},    // +X
    {{-1, 0, 0}, {0, -1, 0}, {0, 0, 1}},  // -X
    {{0, 1, 0}, {-1, 0, 0}, {0, 0, 1}},   // +Y
    {{0, -1, 0}, {1, 0, 0}, {0, 0, 1}},   // -Y
    {{0, 0, 1}, {0, 1, 0}, {-1, 0, 0}},   // +Z
    {{0, 0, -1}, {0, 1, 0}, {1, 0, 0}},   // -Z
};
constexpr double kQuarterPi = kPi * 0.25;
}  // namespace

const FaceBasis& faceBasis(int face) { return kFaces[face]; }

// tan(s*pi/4) with exact +-1 at the face edges so that edge and corner vertices are bitwise identical
// whichever face computes them.
static inline double warpTan(double s) {
    if (s == 1.0) return 1.0;
    if (s == -1.0) return -1.0;
    if (s == 0.0) return 0.0;
    double r = std::tan(std::fabs(s) * kQuarterPi);
    return s < 0 ? -r : r;
}

DVec3 faceToDirUnnormalized(int face, double s, double t) {
    const FaceBasis& f = kFaces[face];
    double u = warpTan(s);
    double v = warpTan(t);
    return f.n + f.a * u + f.b * v;
}

FaceCoord dirToFace(const DVec3& d) {
    double ax = std::fabs(d.x), ay = std::fabs(d.y), az = std::fabs(d.z);
    int face;
    if (ax >= ay && ax >= az)
        face = d.x >= 0 ? 0 : 1;
    else if (ay >= az)
        face = d.y >= 0 ? 2 : 3;
    else
        face = d.z >= 0 ? 4 : 5;
    FaceCoord fc;
    fc.face = face;
    projectToFace(face, d, fc.s, fc.t);
    fc.s = std::clamp(fc.s, -1.0, 1.0);
    fc.t = std::clamp(fc.t, -1.0, 1.0);
    return fc;
}

bool projectToFace(int face, const DVec3& d, double& s, double& t) {
    const FaceBasis& f = kFaces[face];
    double dn = dot(d, f.n);
    if (dn <= 1e-9 * length(d)) {
        s = t = 0;
        return false;
    }
    s = std::atan(dot(d, f.a) / dn) / kQuarterPi;
    t = std::atan(dot(d, f.b) / dn) / kQuarterPi;
    return true;
}

bool TileKey::isAncestorOf(const TileKey& o) const {
    if (o.face != face || o.level <= level) return false;
    int dl = o.level - level;
    return (o.x >> dl) == x && (o.y >> dl) == y;
}

TileKey tileAtFace(int face, double s, double t, int level) {
    TileKey k;
    k.face = uint8_t(face);
    k.level = uint8_t(level);
    uint32_t n = 1u << level;
    double fx = (s + 1.0) * 0.5 * n, fy = (t + 1.0) * 0.5 * n;
    int64_t ix = int64_t(std::floor(fx)), iy = int64_t(std::floor(fy));
    k.x = uint32_t(std::clamp<int64_t>(ix, 0, n - 1));
    k.y = uint32_t(std::clamp<int64_t>(iy, 0, n - 1));
    return k;
}

TileKey tileAt(const DVec3& dir, int level) {
    FaceCoord fc = dirToFace(dir);
    return tileAtFace(fc.face, fc.s, fc.t, level);
}

DVec3 tileEdgeProbe(const TileKey& k, int edge) {
    double sz = k.size();
    double eps = sz * 1e-3;
    double s = k.sCenter(), t = k.tCenter();
    switch (edge) {
        case 0: s = k.s0() - eps; break;
        case 1: s = k.s0() + sz + eps; break;
        case 2: t = k.t0() - eps; break;
        default: t = k.t0() + sz + eps; break;
    }
    return faceToDir(k.face, s, t);
}

DVec3 tileCornerProbe(const TileKey& k, int corner) {
    double sz = k.size();
    double eps = sz * 1e-3;
    double s = (corner & 1) ? k.s0() + sz + eps : k.s0() - eps;
    double t = (corner & 2) ? k.t0() + sz + eps : k.t0() - eps;
    return faceToDir(k.face, s, t);
}

TileKey tileNeighbor(const TileKey& k, int edge) { return tileAt(tileEdgeProbe(k, edge), k.level); }
TileKey tileCornerNeighbor(const TileKey& k, int corner) { return tileAt(tileCornerProbe(k, corner), k.level); }

int64_t CellGrid::cellAt(const DVec3& dir) const {
    FaceCoord fc = dirToFace(dir);
    int i = std::clamp(int(std::floor((fc.s + 1.0) * 0.5 * n)), 0, n - 1);
    int j = std::clamp(int(std::floor((fc.t + 1.0) * 0.5 * n)), 0, n - 1);
    return index(fc.face, i, j);
}

int64_t CellGrid::neighbor(int face, int i, int j, int di, int dj) const {
    int ni = i + di, nj = j + dj;
    if (ni >= 0 && ni < n && nj >= 0 && nj < n) return index(face, ni, nj);
    double s = -1.0 + (ni + 0.5) * 2.0 / n;
    double t = -1.0 + (nj + 0.5) * 2.0 / n;
    return cellAt(faceToDir(face, s, t));
}

int CellGrid::neighbors8(int64_t idx, int64_t out[8]) const {
    int f, i, j;
    decode(idx, f, i, j);
    int c = 0;
    for (int dj = -1; dj <= 1; ++dj)
        for (int di = -1; di <= 1; ++di) {
            if (!di && !dj) continue;
            int64_t nb = neighbor(f, i, j, di, dj);
            if (nb == idx) continue;
            bool dup = false;
            for (int q = 0; q < c; ++q) dup |= (out[q] == nb);
            if (!dup) out[c++] = nb;
        }
    return c;
}

}  // namespace eden
