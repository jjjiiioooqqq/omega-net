// Cube-sphere parameterisation, implicit six-face quadtree tile keys and atlas cell addressing.
//
// Face f has an outward normal n, a "s" axis a and a "t" axis b with a x b = n (right handed).
// Face coordinates (s, t) lie in [-1, 1]; the tangent warp u = tan(s*pi/4) evens out cell areas.
//   direction = normalize(n + tan(s*pi/4) * a + tan(t*pi/4) * b)
// Points on a shared face edge produce bitwise-identical directions from both faces, so tile borders
// that lie on cube edges match exactly. A direction belongs to exactly one face (max |component|,
// ties broken in the fixed order +X,-X,+Y,-Y,+Z,-Z).
#pragma once
#include <array>
#include <cstdint>
#include <functional>

#include "eden/planet.h"

namespace eden {

struct FaceBasis {
    DVec3 n, a, b;
};
const FaceBasis& faceBasis(int face);

struct FaceCoord {
    int face = 0;
    double s = 0, t = 0;  // [-1, 1]
};

DVec3 faceToDirUnnormalized(int face, double s, double t);
inline DVec3 faceToDir(int face, double s, double t) { return normalize(faceToDirUnnormalized(face, s, t)); }
FaceCoord dirToFace(const DVec3& dir);
// Project onto a specific face plane (extended beyond the face). Returns false when the direction is
// more than ~89 degrees from the face normal (projection undefined).
bool projectToFace(int face, const DVec3& dir, double& s, double& t);

// ---------------------------------------------------------------- tile keys
struct TileKey {
    uint8_t face = 0;
    uint8_t level = 0;
    uint32_t x = 0, y = 0;  // 0 .. 2^level - 1

    static constexpr int kMaxLevel = 26;

    uint64_t packed() const {
        return (uint64_t(face) << 61) | (uint64_t(level) << 56) | (uint64_t(x) << 28) | uint64_t(y);
    }
    static TileKey unpack(uint64_t p) {
        TileKey k;
        k.face = uint8_t(p >> 61);
        k.level = uint8_t((p >> 56) & 31u);
        k.x = uint32_t((p >> 28) & 0x0FFFFFFFu);
        k.y = uint32_t(p & 0x0FFFFFFFu);
        return k;
    }
    bool operator==(const TileKey& o) const { return packed() == o.packed(); }
    bool operator!=(const TileKey& o) const { return packed() != o.packed(); }
    bool operator<(const TileKey& o) const { return packed() < o.packed(); }

    double size() const { return 2.0 / double(1u << level); }  // in face coordinates
    double s0() const { return -1.0 + x * size(); }
    double t0() const { return -1.0 + y * size(); }
    double sCenter() const { return s0() + 0.5 * size(); }
    double tCenter() const { return t0() + 0.5 * size(); }
    DVec3 centerDir() const { return faceToDir(face, sCenter(), tCenter()); }
    TileKey parent() const {
        TileKey p = *this;
        if (level == 0) return p;
        p.level = uint8_t(level - 1);
        p.x = x >> 1;
        p.y = y >> 1;
        return p;
    }
    // child index: bit0 = +s half, bit1 = +t half
    TileKey child(int i) const {
        TileKey c;
        c.face = face;
        c.level = uint8_t(level + 1);
        c.x = (x << 1) | uint32_t(i & 1);
        c.y = (y << 1) | uint32_t((i >> 1) & 1);
        return c;
    }
    bool isAncestorOf(const TileKey& o) const;
    // Approximate edge length on the reference sphere (metres) at the face centre.
    double approxEdgeMeters() const { return (kPi * 0.5 * kPlanetRadius) / double(1u << level); }
};

struct TileKeyHash {
    size_t operator()(const TileKey& k) const {
        uint64_t h = k.packed();
        h ^= h >> 33;
        h *= 0xff51afd7ed558ccdULL;
        h ^= h >> 33;
        return size_t(h);
    }
};

TileKey tileAt(const DVec3& dir, int level);
TileKey tileAtFace(int face, double s, double t, int level);
// Same-level neighbour across an edge: 0 = -s (west), 1 = +s (east), 2 = -t (south), 3 = +t (north).
TileKey tileNeighbor(const TileKey& k, int edge);
// Same-level tile across a corner: 0 = (-s,-t), 1 = (+s,-t), 2 = (-s,+t), 3 = (+s,+t). At the eight cube
// corners only three tiles meet; the result is then one of the edge neighbours.
TileKey tileCornerNeighbor(const TileKey& k, int corner);
// Representative point just outside an edge/corner (direction), used for leaf location.
DVec3 tileEdgeProbe(const TileKey& k, int edge);
DVec3 tileCornerProbe(const TileKey& k, int corner);

// ---------------------------------------------------------------- atlas cells
struct CellGrid {
    int n = 512;  // cells per face edge
    int64_t count() const { return int64_t(6) * n * n; }
    int64_t index(int face, int i, int j) const { return (int64_t(face) * n + j) * n + i; }
    void decode(int64_t idx, int& face, int& i, int& j) const {
        face = int(idx / (int64_t(n) * n));
        int64_t r = idx - int64_t(face) * n * n;
        j = int(r / n);
        i = int(r - int64_t(j) * n);
    }
    double cellS(int i) const { return -1.0 + (i + 0.5) * 2.0 / n; }
    DVec3 cellDir(int face, int i, int j) const { return faceToDir(face, cellS(i), cellS(j)); }
    DVec3 cellDir(int64_t idx) const {
        int f, i, j;
        decode(idx, f, i, j);
        return cellDir(f, i, j);
    }
    int64_t cellAt(const DVec3& dir) const;
    // Neighbour of (face,i,j) offset by (di,dj) in {-1,0,1}^2, crossing face edges through the sphere.
    int64_t neighbor(int face, int i, int j, int di, int dj) const;
    // Fills up to 8 unique neighbours, returns count.
    int neighbors8(int64_t idx, int64_t out[8]) const;
};

}  // namespace eden
