#include "eden/atlas.h"
#include "eden/trace.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <queue>
#include <sstream>

#include "eden/names.h"
#include "eden/noise.h"
#include "eden/parallel.h"

namespace eden {

// ------------------------------------------------------------------ geometry helpers
static double angleToSegment(const DVec3& p, const DVec3& a, const DVec3& b, double* tOut) {
    DVec3 n = cross(a, b);
    double nl = length(n);
    if (nl < 1e-14) {
        if (tOut) *tOut = 0;
        return centralAngle(p, a);
    }
    n = n / nl;
    double s = dot(p, n);
    DVec3 q = p - n * s;
    double ql = length(q);
    if (ql > 1e-14) {
        q = q / ql;
        if (dot(cross(a, q), n) >= 0 && dot(cross(q, b), n) >= 0) {
            if (tOut) {
                double ab = centralAngle(a, b);
                *tOut = ab > 0 ? centralAngle(a, q) / ab : 0;
            }
            return std::asin(std::min(1.0, std::fabs(s)));
        }
    }
    double da = centralAngle(p, a), db = centralAngle(p, b);
    if (tOut) *tOut = da < db ? 0.0 : 1.0;
    return std::min(da, db);
}

double angleToPolyline(const DVec3& p, const std::vector<DVec3>& pts, int* segIndex, double* segT) {
    double best = 1e9;
    for (size_t i = 0; i + 1 < pts.size(); ++i) {
        double t;
        double a = angleToSegment(p, pts[i], pts[i + 1], &t);
        if (a < best) {
            best = a;
            if (segIndex) *segIndex = int(i);
            if (segT) *segT = t;
        }
    }
    if (pts.size() == 1) best = centralAngle(p, pts[0]);
    return best;
}

namespace {

constexpr double kKmPerRad = kPlanetRadius / 1000.0;

struct SPolyline {
    std::vector<DVec3> pts;
    DVec3 cap;
    double capAngle = 0;
};

SPolyline makePolyline(const std::vector<LatLon>& ll) {
    SPolyline s;
    DVec3 sum{0, 0, 0};
    for (auto& p : ll) {
        s.pts.push_back(unitFromLatLon(p.lat, p.lon));
        sum += s.pts.back();
    }
    s.cap = normalize(sum);
    for (auto& p : s.pts) s.capAngle = std::max(s.capAngle, centralAngle(s.cap, p));
    return s;
}

struct NeighborTable {
    std::vector<std::array<int32_t, 8>> nb;
    std::vector<std::array<float, 8>> wKm;
    std::vector<uint8_t> count;
};

NeighborTable buildNeighbors(const CellGrid& g) {
    NeighborTable t;
    int64_t n = g.count();
    t.nb.resize(static_cast<size_t>(n));
    t.wKm.resize(static_cast<size_t>(n));
    t.count.resize(static_cast<size_t>(n));
    parallelFor(0, n, [&](int64_t c) {
        int64_t out[8];
        int k = g.neighbors8(c, out);
        DVec3 dc = g.cellDir(c);
        t.count[size_t(c)] = uint8_t(k);
        for (int q = 0; q < 8; ++q) {
            if (q < k) {
                t.nb[size_t(c)][q] = int32_t(out[q]);
                t.wKm[size_t(c)][q] = float(length(g.cellDir(out[q]) - dc) * kKmPerRad);
            } else {
                t.nb[size_t(c)][q] = -1;
                t.wKm[size_t(c)][q] = 0;
            }
        }
    });
    return t;
}

// Distance (km) from every cell where inside[c]==want to the nearest cell where inside != want,
// measured to the boundary between the two (half a step before the first opposite cell).
void boundaryDistance(const CellGrid& g, const NeighborTable& nt, const std::vector<uint8_t>& mask, uint8_t want,
                      std::vector<float>& out) {
    int64_t n = g.count();
    using QE = std::pair<float, int32_t>;
    std::priority_queue<QE, std::vector<QE>, std::greater<QE>> pq;
    std::vector<float> d(size_t(n), std::numeric_limits<float>::infinity());
    for (int64_t c = 0; c < n; ++c) {
        if (mask[size_t(c)] != want) continue;
        float best = std::numeric_limits<float>::infinity();
        for (int k = 0; k < nt.count[size_t(c)]; ++k) {
            int32_t o = nt.nb[size_t(c)][k];
            if (mask[size_t(o)] != want) best = std::min(best, 0.5f * nt.wKm[size_t(c)][k]);
        }
        if (std::isfinite(best)) {
            d[size_t(c)] = best;
            pq.push({best, int32_t(c)});
        }
    }
    while (!pq.empty()) {
        auto [dist, c] = pq.top();
        pq.pop();
        if (dist > d[size_t(c)]) continue;
        for (int k = 0; k < nt.count[size_t(c)]; ++k) {
            int32_t o = nt.nb[size_t(c)][k];
            if (mask[size_t(o)] != want) continue;
            float nd = dist + nt.wKm[size_t(c)][k];
            if (nd < d[size_t(o)]) {
                d[size_t(o)] = nd;
                pq.push({nd, o});
            }
        }
    }
    for (int64_t c = 0; c < n; ++c)
        if (mask[size_t(c)] == want) out[size_t(c)] = std::isfinite(d[size_t(c)]) ? d[size_t(c)] : 20000.0f;
}

struct FloodResult {
    std::vector<float> filled;
    std::vector<int32_t> receiver;
    std::vector<int32_t> order;  // cells in closing order (downstream first)
};

FloodResult priorityFlood(const CellGrid& g, const NeighborTable& nt, const std::vector<float>& elev,
                          const std::vector<uint8_t>& land, const std::vector<int32_t>& sinks) {
    int64_t n = g.count();
    FloodResult r;
    r.filled = elev;
    r.receiver.assign(size_t(n), -1);
    r.order.reserve(static_cast<size_t>(n));
    std::vector<uint8_t> closed(size_t(n), 0);
    using QE = std::pair<float, int32_t>;
    std::priority_queue<QE, std::vector<QE>, std::greater<QE>> pq;
    for (int64_t c = 0; c < n; ++c) {
        if (land[size_t(c)]) continue;
        closed[size_t(c)] = 1;
        bool touches = false;
        for (int k = 0; k < nt.count[size_t(c)]; ++k) touches |= land[size_t(nt.nb[size_t(c)][k])] != 0;
        if (touches) pq.push({elev[size_t(c)], int32_t(c)});
    }
    for (int32_t s : sinks) {
        if (closed[size_t(s)]) continue;
        closed[size_t(s)] = 1;
        pq.push({elev[size_t(s)], s});
    }
    while (!pq.empty()) {
        auto [h, c] = pq.top();
        pq.pop();
        r.order.push_back(c);
        for (int k = 0; k < nt.count[size_t(c)]; ++k) {
            int32_t o = nt.nb[size_t(c)][k];
            if (closed[size_t(o)]) continue;
            closed[size_t(o)] = 1;
            r.filled[size_t(o)] = std::max(elev[size_t(o)], r.filled[size_t(c)] + 1e-3f);
            r.receiver[size_t(o)] = c;
            pq.push({r.filled[size_t(o)], o});
        }
    }
    return r;
}

double moistureBelt(double latAbs) {
    static const double lat[] = {0, 12, 25, 35, 50, 65, 80, 90};
    static const double m[] = {0.86, 0.76, 0.38, 0.46, 0.70, 0.58, 0.38, 0.30};
    for (int i = 0; i < 7; ++i)
        if (latAbs <= lat[i + 1]) {
            double t = (latAbs - lat[i]) / (lat[i + 1] - lat[i]);
            return m[i] + (m[i + 1] - m[i]) * t;
        }
    return 0.3;
}

inline double bsplineW(int k, double f) {
    double f2 = f * f, f3 = f2 * f;
    switch (k) {
        case 0: return (1 - f) * (1 - f) * (1 - f) / 6.0;
        case 1: return (3 * f3 - 6 * f2 + 4) / 6.0;
        case 2: return (-3 * f3 + 3 * f2 + 3 * f + 1) / 6.0;
        default: return f3 / 6.0;
    }
}

void sampleFaceField(const CubeField& F, int face, double s, double t, double* out) {
    double x = (s + 1.0) * 0.5 * F.n - 0.5, y = (t + 1.0) * 0.5 * F.n - 0.5;
    int ix = int(std::floor(x)), iy = int(std::floor(y));
    double fx = x - ix, fy = y - iy;
    int lo = -F.g + 1, hi = F.n + F.g - 3;
    if (ix < lo) { ix = lo; fx = 0; }
    if (ix > hi) { ix = hi; fx = 1; }
    if (iy < lo) { iy = lo; fy = 0; }
    if (iy > hi) { iy = hi; fy = 1; }
    double wx[4], wy[4];
    for (int k = 0; k < 4; ++k) {
        wx[k] = bsplineW(k, fx);
        wy[k] = bsplineW(k, fy);
    }
    for (int c = 0; c < CubeField::Count; ++c) out[c] = 0;
    for (int b = 0; b < 4; ++b) {
        for (int a = 0; a < 4; ++a) {
            const float* tx = F.texel(face, ix - 1 + a, iy - 1 + b);
            double w = wx[a] * wy[b];
            for (int c = 0; c < CubeField::Count; ++c) out[c] += w * tx[c];
        }
    }
}

// Bilinear sample of unpadded per-cell arrays at an arbitrary face location (clamped to the face).
void bilinearCells(const CellGrid& g, const std::vector<const std::vector<float>*>& arrays, int face, double s,
                   double t, double* out) {
    int n = g.n;
    double x = std::clamp((s + 1.0) * 0.5 * n - 0.5, 0.0, n - 1.0);
    double y = std::clamp((t + 1.0) * 0.5 * n - 0.5, 0.0, n - 1.0);
    int ix = std::min(int(x), n - 2), iy = std::min(int(y), n - 2);
    double fx = x - ix, fy = y - iy;
    for (size_t c = 0; c < arrays.size(); ++c) {
        const auto& A = *arrays[c];
        double v00 = A[size_t(g.index(face, ix, iy))], v10 = A[size_t(g.index(face, ix + 1, iy))];
        double v01 = A[size_t(g.index(face, ix, iy + 1))], v11 = A[size_t(g.index(face, ix + 1, iy + 1))];
        out[c] = (v00 * (1 - fx) + v10 * fx) * (1 - fy) + (v01 * (1 - fx) + v11 * fx) * fy;
    }
}

}  // namespace

uint64_t Atlas::contentKey() const {
    uint64_t h = hashCombine(params.seed, uint64_t(kGeneratorVersion));
    h = hashCombine(h, traceHash);
    return hashCombine(h, uint64_t(params.resolution));
}

double Atlas::cellAreaKm2(int64_t c) const {
    int f, i, j;
    grid.decode(c, f, i, j);
    double h = 1.0 / grid.n;
    double s0 = -1.0 + 2.0 * i * h, t0 = -1.0 + 2.0 * j * h, s1 = s0 + 2 * h, t1 = t0 + 2 * h;
    DVec3 a = faceToDir(f, s0, t0), b = faceToDir(f, s1, t0), cc = faceToDir(f, s1, t1), d = faceToDir(f, s0, t1);
    double area = 0.5 * (length(cross(b - a, cc - a)) + length(cross(cc - a, d - a)));
    return area * kKmPerRad * kKmPerRad;
}

FieldSample Atlas::sample(const DVec3& dir) const {
    FieldSample fs;
    FaceCoord fc = dirToFace(dir);
    double m = std::max(std::fabs(fc.s), std::fabs(fc.t));
    double band = 2.5 * 2.0 / field.n;
    if (m < 1.0 - band) {
        sampleFaceField(field, fc.face, fc.s, fc.t, fs.v);
        return fs;
    }
    double acc[CubeField::Count] = {0};
    double wsum = 0;
    for (int f = 0; f < 6; ++f) {
        if (dot(dir, faceBasis(f).n) < 0.25 * length(dir)) continue;
        double s, t;
        if (!projectToFace(f, dir, s, t)) continue;
        double mf = std::max(std::fabs(s), std::fabs(t));
        if (mf > 1.0 + band) continue;
        double w = smoothstep(1.0 + band, 1.0 - band, mf);
        if (w <= 0) continue;
        double tmp[CubeField::Count];
        sampleFaceField(field, f, s, t, tmp);
        for (int c = 0; c < CubeField::Count; ++c) acc[c] += w * tmp[c];
        wsum += w;
    }
    for (int c = 0; c < CubeField::Count; ++c) fs.v[c] = acc[c] / wsum;
    return fs;
}

double Atlas::sampleElevation(const DVec3& dir) const { return sample(dir).elevation(); }

// ------------------------------------------------------------------ bake
bool bakeAtlas(const AtlasParams& P, Atlas& A, BakeReport* report) {
    auto t0 = std::chrono::steady_clock::now();
    std::ostringstream log;
    const EdenLayout& L = edenLayout();
    A = Atlas();
    A.params = P;
    A.grid.n = P.resolution;
    const CellGrid& g = A.grid;
    const int64_t N = g.count();
    const uint64_t S = P.seed;
    auto seedFor = [&](const char* s) { return hashCombine(S, hashString(s)); };

    std::vector<DVec3> dirs(static_cast<size_t>(N));
    parallelFor(0, N, [&](int64_t c) { dirs[size_t(c)] = g.cellDir(c); });
    NeighborTable nt = buildNeighbors(g);

    // ---- concept-atlas trace (land, region, relief and climate priors)
    ConceptTrace T;
    {
        std::string terr;
        if (!loadConceptTrace(P.traceDir, T, &terr)) {
            if (report) report->log = "atlas bake failed: " + terr;
            return false;
        }
    }
    A.traceHash = T.hash;
    log << "trace " << P.traceDir << " (" << T.w << "x" << T.h << ", hash " << std::hex << T.hash << std::dec << "); ";

    // ---- authored features
    std::vector<SPolyline> ridges, oridges, trenches;
    for (auto& r : L.ridges) ridges.push_back(makePolyline(r.path));
    for (auto& r : L.oceanRidges) oridges.push_back(makePolyline(r.path));
    for (auto& r : L.trenches) trenches.push_back(makePolyline(r.path));
    std::vector<DVec3> coastalAnchors;
    for (auto& a : L.anchors)
        if (a.coastal) coastalAnchors.push_back(unitFromLatLon(a.pos.lat, a.pos.lon));

    // ---- 1. land mask from the traced concept atlas, with a small domain warp so that coastlines
    //         are natural at the atlas cell size; region from the nearest traced land texel.
    std::vector<uint8_t> polyLand(size_t(N), 0);
    std::vector<uint8_t> region(size_t(N), 0);
    std::vector<float> pRelief(size_t(N), 0.f), pLandW(size_t(N), 0.f), pTemp(size_t(N), 0.f), pMoist(size_t(N), 0.f),
        pVolc(size_t(N), 0.f);
    const uint64_t sw1 = seedFor("warp.lo"), sw2 = seedFor("warp.mid");
    parallelFor(0, N, [&](int64_t c) {
        const DVec3& d = dirs[size_t(c)];
        FbmParams mid{900e3, 3, 2.0, 0.5}, hi{240e3, 3, 2.0, 0.55};
        const uint64_t sw3 = sw2 ^ 0x5DEECE66DULL;
        DVec3 w{fbmSphere(d, mid, sw1) * 0.0030 + fbmSphere(d, hi, sw3) * 0.0016,
                fbmSphere(d, mid, sw1 + 11) * 0.0030 + fbmSphere(d, hi, sw3 + 11) * 0.0016,
                fbmSphere(d, mid, sw1 + 23) * 0.0030 + fbmSphere(d, hi, sw3 + 23) * 0.0016};
        double fade = 1.0;
        for (auto& a : coastalAnchors) fade = std::min(fade, smoothstep(40.0, 260.0, centralAngle(d, a) * kKmPerRad));
        DVec3 dw = normalize(d + w * fade);
        GeoCoord gc = pcpfToGeo(dw * kPlanetRadius);
        bool isLand = T.landnessAt(gc.latDeg, gc.lonDeg) > 0.5;
        int reg = isLand ? T.regionNear(gc.latDeg, gc.lonDeg, 6) : 0;
        if (isLand && !reg) reg = int(RegionId::SunderIsles);
        polyLand[size_t(c)] = isLand ? 1 : 0;
        region[size_t(c)] = uint8_t(reg);
        pRelief[size_t(c)] = float(T.reliefAt(gc.latDeg, gc.lonDeg));
        double lw, pt, pm, pv;
        T.priors(gc.latDeg, gc.lonDeg, lw, pt, pm, pv);
        pLandW[size_t(c)] = float(lw);
        pTemp[size_t(c)] = float(pt);
        pMoist[size_t(c)] = float(pm);
        pVolc[size_t(c)] = float(pv);
    });

    // ---- 2. signed distance to authored coast
    std::vector<float> d1(size_t(N), 0.f);
    {
        std::vector<float> dl(size_t(N), 0.f), dw(size_t(N), 0.f);
        boundaryDistance(g, nt, polyLand, 1, dl);
        boundaryDistance(g, nt, polyLand, 0, dw);
        for (int64_t c = 0; c < N; ++c) d1[size_t(c)] = polyLand[size_t(c)] ? dl[size_t(c)] : -dw[size_t(c)];
    }

    // ---- 3. elevation
    std::vector<float> elev(static_cast<size_t>(N)), volc(size_t(N), 0.f), rough(size_t(N), 0.f), endo(size_t(N), 0.f);
    const uint64_t sCoast = seedFor("coast"), sHills = seedFor("hills"), sRidgeN = seedFor("ridgenoise"),
                   sMinor = seedFor("minor"), sShelf = seedFor("shelf"), sAbyss = seedFor("abyss"),
                   sPlat = seedFor("plateau");
    parallelFor(0, N, [&](int64_t c) {
        const DVec3& d = dirs[size_t(c)];
        double z;
        double ridgeInf = 0, v = 0;
        if (polyLand[size_t(c)]) {
            double dk = std::max(0.0, double(d1[size_t(c)]));
            double cn = 0.5 + 0.5 * fbmSphere(d, {1300e3, 3, 2.0, 0.5}, sCoast);
            z = 3.0 + (20.0 + 130.0 * cn) * (1.0 - std::exp(-dk / 75.0)) + 0.10 * dk;
            // traced relief: the map's mountain and highland belts become ridged ranges
            double mtn = smoothstep(0.10, 0.80, double(pRelief[size_t(c)]));
            if (mtn > 0) {
                double rn = ridgedSphere(d, {380e3, 5, 2.0, 0.5}, sRidgeN + 7);
                z += 3500.0 * std::pow(mtn, 1.3) * (0.40 + 0.60 * rn) * smoothstep(0.0, 30.0, dk);
                ridgeInf = std::max(ridgeInf, mtn);
            }
            // broad hills and secondary ranges everywhere on land
            z += fbmSphere(d, {950e3, 6, 2.0, 0.52}, sHills) * (35.0 + 0.30 * z) * smoothstep(0.0, 60.0, dk);
            double minor = ridgedSphere(d, {1500e3, 5, 2.0, 0.5}, sMinor);
            double minorAmp = smoothstep(0.42, 0.85, minor) * smoothstep(40.0, 260.0, dk);
            z += 600.0 * minorAmp * (1.0 - 0.6 * mtn);
            ridgeInf = std::max(ridgeInf, minorAmp * 0.6);
            v = std::max(v, double(pVolc[size_t(c)]));
            for (size_t i = 0; i < ridges.size(); ++i) {
                const RidgeDef& R = L.ridges[i];
                double capKm = (centralAngle(d, ridges[i].cap) - ridges[i].capAngle) * kKmPerRad;
                if (capKm > 3.5 * R.widthKm) continue;
                double a = angleToPolyline(d, ridges[i].pts) * kKmPerRad;
                double prof = std::exp(-(a / R.widthKm) * (a / R.widthKm));
                if (prof < 1e-4) continue;
                double rn = ridgedSphere(d, {340e3, 5, 2.0, 0.5}, sRidgeN + i);
                z += R.heightM * prof * (0.50 + 0.50 * rn);
                ridgeInf = std::max(ridgeInf, prof);
                if (R.volcanic) v = std::max(v, 0.95 * std::exp(-(a / (0.65 * R.widthKm)) * (a / (0.65 * R.widthKm))));
            }
            for (auto& pl : L.plateaus) {
                double a = centralAngle(d, unitFromLatLon(pl.center.lat, pl.center.lon)) * kKmPerRad;
                if (a > 1.3 * pl.radiusKm) continue;
                double prof = smoothstep(pl.radiusKm, 0.62 * pl.radiusKm, a);
                z += pl.heightM * prof * (0.86 + 0.14 * fbmSphere(d, {500e3, 3, 2.0, 0.5}, sPlat));
                ridgeInf = std::max(ridgeInf, 0.35 * prof);
            }
            double basinIn = 0;
            for (size_t bi = 0; bi < L.basins.size(); ++bi) {
                auto& b = L.basins[bi];
                double a = centralAngle(d, unitFromLatLon(b.center.lat, b.center.lon)) * kKmPerRad;
                if (a > 1.7 * b.radiusKm) continue;
                double in = smoothstep(b.radiusKm, 0.55 * b.radiusKm, a);
                basinIn = std::max(basinIn, in);
                double floorZ = b.floorM + 25.0 * (a / b.radiusKm);
                z = z * (1 - in) + floorZ * in;
                double rr = (a - b.radiusKm) / (0.22 * b.radiusKm);
                z += b.rimM * std::exp(-rr * rr);
                if (b.endorheic) endo[size_t(c)] = float(std::max(double(endo[size_t(c)]), smoothstep(0.8 * b.radiusKm, 0.3 * b.radiusKm, a)));
            }
            ridgeInf *= 1.0 - 0.85 * basinIn;  // basin floors are flat (pans, terraces), not rough
            z = std::max(z, 2.0);
        } else {
            double dk = std::max(0.0, -double(d1[size_t(c)]));
            double shelfW = 45.0 + 115.0 * (0.5 + 0.5 * fbmSphere(d, {2600e3, 3, 2.0, 0.5}, sShelf));
            if (dk < shelfW)
                z = -3.0 - 142.0 * std::pow(dk / shelfW, 1.25);
            else {
                double x = dk - shelfW;
                z = -145.0 - 3500.0 * (1.0 - std::exp(-x / 75.0)) - 700.0 * (1.0 - std::exp(-x / 900.0));
            }
            z += 380.0 * fbmSphere(d, {700e3, 5, 2.0, 0.5}, sAbyss) * smoothstep(80.0, 500.0, dk);
            for (size_t i = 0; i < oridges.size(); ++i) {
                const RidgeDef& R = L.oceanRidges[i];
                double capKm = (centralAngle(d, oridges[i].cap) - oridges[i].capAngle) * kKmPerRad;
                if (capKm > 3.5 * R.widthKm) continue;
                double a = angleToPolyline(d, oridges[i].pts) * kKmPerRad;
                double prof = std::exp(-(a / R.widthKm) * (a / R.widthKm));
                z += R.heightM * prof * smoothstep(250.0, 650.0, dk) *
                     (0.72 + 0.28 * ridgedSphere(d, {300e3, 4, 2.0, 0.5}, sRidgeN + 100 + i));
            }
            for (size_t i = 0; i < trenches.size(); ++i) {
                const TrenchDef& T = L.trenches[i];
                double capKm = (centralAngle(d, trenches[i].cap) - trenches[i].capAngle) * kKmPerRad;
                if (capKm > 3.5 * T.widthKm) continue;
                double a = angleToPolyline(d, trenches[i].pts) * kKmPerRad;
                z += T.depthM * std::exp(-(a / T.widthKm) * (a / T.widthKm));
            }
            z = std::min(z, -2.0);
            ridgeInf = 0.25;
        }
        for (auto& h : L.hotspots) {
            double a = centralAngle(d, unitFromLatLon(h.center.lat, h.center.lon)) * kKmPerRad;
            if (a < h.radiusKm) {
                double prof = std::pow(1.0 - a / h.radiusKm, 1.7);
                if (h.peakM > z) z = z + (h.peakM - z) * prof;
                ridgeInf = std::max(ridgeInf, 0.8 * prof);
            }
            if (a < 1.8 * h.radiusKm) v = std::max(v, smoothstep(1.8 * h.radiusKm, 0.45 * h.radiusKm, a));
        }
        elev[size_t(c)] = float(z);
        volc[size_t(c)] = float(v);
        rough[size_t(c)] = float(std::clamp(0.12 + 0.88 * ridgeInf + 0.5 * smoothstep(400.0, 2600.0, z), 0.0, 1.0));
    });

    // ---- 4. final land mask (hotspot islands rise above the sea)
    std::vector<uint8_t> land(static_cast<size_t>(N));
    for (int64_t c = 0; c < N; ++c) {
        land[size_t(c)] = (polyLand[size_t(c)] || elev[size_t(c)] > 0.0f) ? 1 : 0;
        if (!polyLand[size_t(c)] && land[size_t(c)]) {
            // nearest hotspot region
            double best = 1e9;
            int reg = 0;
            for (auto& h : L.hotspots) {
                double a = centralAngle(dirs[size_t(c)], unitFromLatLon(h.center.lat, h.center.lon));
                if (a < best) {
                    best = a;
                    reg = int(h.region);
                }
            }
            region[size_t(c)] = uint8_t(reg);
        }
        if (!land[size_t(c)]) region[size_t(c)] = 0;
    }
    std::vector<float> coast(size_t(N), 0.f);
    {
        std::vector<float> dl(size_t(N), 0.f), dw(size_t(N), 0.f);
        boundaryDistance(g, nt, land, 1, dl);
        boundaryDistance(g, nt, land, 0, dw);
        for (int64_t c = 0; c < N; ++c) coast[size_t(c)] = land[size_t(c)] ? dl[size_t(c)] : -dw[size_t(c)];
    }

    // ---- 5. climate
    std::vector<float> temp(static_cast<size_t>(N)), moist(static_cast<size_t>(N));
    const uint64_t sTemp = seedFor("temperature"), sMoist = seedFor("moisture");
    parallelFor(0, N, [&](int64_t c) {
        const DVec3& d = dirs[size_t(c)];
        double latDeg = std::asin(std::clamp(d.z, -1.0, 1.0)) * kRadToDeg;
        double latAbs = std::fabs(latDeg);
        // Eden's southern hemisphere is milder than its north (warm austral circulation): the
        // traced map puts deserts and forests at 55-80 S.
        double Tl = latDeg >= 0 ? 27.0 - 45.0 * std::pow(latAbs / 90.0, 1.6) : 27.0 - 30.0 * std::pow(latAbs / 90.0, 2.2);
        Tl += 2.5 * fbmSphere(d, {1800e3, 3, 2.0, 0.5}, sTemp);
        double lw = pLandW[size_t(c)];
        double wT = land[size_t(c)] ? 0.85 * lw : 0.45 * lw;
        temp[size_t(c)] = float(Tl * (1.0 - wT) + double(pTemp[size_t(c)]) * wT);
        double m = moistureBelt(latAbs);
        double ck = std::max(0.0, double(coast[size_t(c)]));
        m *= 0.55 + 0.45 * std::exp(-ck / 1400.0);
        if (land[size_t(c)]) {
            DVec3 east = normalize(DVec3{-d.y, d.x, 0.0});
            if (length(DVec3{-d.y, d.x, 0.0}) < 1e-9) east = {0, 1, 0};
            // zonal wind sign blended smoothly between belts: +1 trades/polar easterlies, -1 westerlies
            double wsign = 1.0 - 2.0 * smoothstep(24.0, 36.0, latAbs) + 2.0 * smoothstep(58.0, 70.0, latAbs);
            DVec3 upwind = east * (wsign >= 0 ? 1.0 : -1.0);
            double strength = std::fabs(wsign);
            double here = std::max(0.0, double(elev[size_t(c)]));
            double maxUp = 0;
            for (int k = 1; k <= 24; ++k) {
                DVec3 q = normalize(d + upwind * (k * 50.0 / kKmPerRad));
                double fall = 1.0 - 0.025 * k;  // distant barriers matter less
                maxUp = std::max(maxUp, double(elev[size_t(g.cellAt(q))]) * fall);
            }
            double shadow = smoothstep(400.0, 2800.0, maxUp - here) * strength;
            m *= 1.0 - 0.55 * shadow;
            m += 0.08 * smoothstep(800.0, 2500.0, here) * (1 - shadow);  // windward/orographic gain
        }
        m += 0.13 * fbmSphere(d, {1100e3, 4, 2.0, 0.5}, sMoist);
        if (land[size_t(c)]) {
            double wM = 0.80 * lw;
            m = m * (1.0 - wM) + double(pMoist[size_t(c)]) * wM;
        }
        moist[size_t(c)] = float(std::clamp(m, 0.02, 1.0));
    });

    // ---- 6. hydrology: priority flood with labelled endorheic sinks, incision, second pass
    std::vector<int32_t> sinks;
    std::vector<int16_t> sinkBasin;
    for (size_t bi = 0; bi < L.basins.size(); ++bi) {
        auto& b = L.basins[bi];
        if (!b.endorheic) continue;
        DVec3 cd = unitFromLatLon(b.center.lat, b.center.lon);
        int32_t best = -1;
        float bz = 1e9f;
        for (int64_t c = 0; c < N; ++c) {
            if (!land[size_t(c)]) continue;
            double a = centralAngle(dirs[size_t(c)], cd) * kKmPerRad;
            if (a < 0.5 * b.radiusKm && elev[size_t(c)] < bz) {
                bz = elev[size_t(c)];
                best = int32_t(c);
            }
        }
        if (best >= 0) {
            sinks.push_back(best);
            sinkBasin.push_back(int16_t(bi));
        }
    }
    std::vector<float> area(static_cast<size_t>(N));
    parallelFor(0, N, [&](int64_t c) { area[size_t(c)] = float(A.cellAreaKm2(c)); });
    auto accumulate = [&](const FloodResult& fr) {
        std::vector<float> acc(size_t(N), 0.f);
        for (int64_t c = 0; c < N; ++c)
            if (land[size_t(c)]) acc[size_t(c)] = moist[size_t(c)] * area[size_t(c)];
        for (auto it = fr.order.rbegin(); it != fr.order.rend(); ++it) {
            int32_t c = *it;
            int32_t r = fr.receiver[size_t(c)];
            if (r >= 0) acc[size_t(r)] += acc[size_t(c)];
        }
        return acc;
    };
    FloodResult f1 = priorityFlood(g, nt, elev, land, sinks);
    std::vector<float> acc1 = accumulate(f1);
    for (int64_t c = 0; c < N; ++c) {
        if (!land[size_t(c)]) continue;
        bool isSink = false;
        for (int32_t s : sinks) isSink |= (s == c);
        if (isSink) continue;
        double inc = (6.0 + 70.0 * rough[size_t(c)]) * std::log(1.0 + acc1[size_t(c)] / 3000.0);
        inc = std::min(inc, 0.45 * std::max(0.0, double(elev[size_t(c)]) - 4.0));
        elev[size_t(c)] = float(std::max(2.0, double(elev[size_t(c)]) - inc));
    }
    FloodResult fr = priorityFlood(g, nt, elev, land, sinks);
    std::vector<float> acc = accumulate(fr);

    // ---- 6b. shallow closed depressions become sediment-filled plains; deep or designed basins stay lakes
    {
        std::vector<int32_t> comp(static_cast<size_t>(N), -1);
        std::vector<int32_t> stack, members;
        std::vector<DVec3> lakeCenters;
        std::vector<double> lakeRadii;
        for (auto& b : L.basins)
            if (b.lake) {
                lakeCenters.push_back(unitFromLatLon(b.center.lat, b.center.lon));
                lakeRadii.push_back(b.radiusKm);
            }
        int keptLakes = 0, filledDepressions = 0;
        struct Dep { std::vector<int32_t> cells; float depth; bool designed; };
        std::vector<Dep> deps;
        for (int64_t c0 = 0; c0 < N; ++c0) {
            if (!land[size_t(c0)] || comp[size_t(c0)] >= 0 || fr.filled[size_t(c0)] - elev[size_t(c0)] <= 0.5f) continue;
            members.clear();
            stack.assign(1, int32_t(c0));
            comp[size_t(c0)] = int32_t(c0);
            float maxDepth = 0;
            bool designed = false;
            while (!stack.empty()) {
                int32_t c = stack.back();
                stack.pop_back();
                members.push_back(c);
                maxDepth = std::max(maxDepth, fr.filled[size_t(c)] - elev[size_t(c)]);
                for (size_t q = 0; q < lakeCenters.size(); ++q)
                    designed |= centralAngle(dirs[size_t(c)], lakeCenters[q]) * kKmPerRad < 0.6 * lakeRadii[q];
                for (int k = 0; k < nt.count[size_t(c)]; ++k) {
                    int32_t o = nt.nb[size_t(c)][k];
                    if (!land[size_t(o)] || comp[size_t(o)] >= 0 || fr.filled[size_t(o)] - elev[size_t(o)] <= 0.5f) continue;
                    comp[size_t(o)] = int32_t(c0);
                    stack.push_back(o);
                }
            }
            deps.push_back({members, maxDepth, designed});
        }
        // natural lakes: deep, medium-sized basins only, at most 36 of them (deepest first); the rest
        // are sediment-filled plains. Designed lake basins are always kept.
        std::vector<int> order(deps.size());
        for (size_t i = 0; i < deps.size(); ++i) order[i] = int(i);
        std::sort(order.begin(), order.end(), [&](int a, int b) {
            return deps[size_t(a)].depth != deps[size_t(b)].depth ? deps[size_t(a)].depth > deps[size_t(b)].depth : a < b;
        });
        int natural = 0;
        for (int idx : order) {
            Dep& dp = deps[size_t(idx)];
            bool keep = dp.designed;
            if (!keep && dp.depth >= 150.0f && dp.cells.size() >= 4 && dp.cells.size() <= 140 && natural < 36) {
                keep = true;
                ++natural;
            }
            if (keep) {
                ++keptLakes;
            } else {
                ++filledDepressions;
                for (int32_t c : dp.cells) elev[size_t(c)] = fr.filled[size_t(c)];
            }
        }
        log << "depressions: kept lakes=" << keptLakes << " sediment-filled=" << filledDepressions << "; ";
    }

    // ---- 7. classify lakes, rivers, endorheic membership
    A.elevation = elev;
    A.filled = fr.filled;
    A.temperature = temp;
    A.moisture = moist;
    A.volcanic = volc;
    A.coastDist = coast;
    A.roughness = rough;
    A.endorheic = endo;
    A.accumulation = acc;
    A.receiver = fr.receiver;
    A.region = region;
    A.flags.assign(size_t(N), 0);
    A.lakeLevel.assign(size_t(N), std::numeric_limits<float>::quiet_NaN());
    A.basin.assign(size_t(N), -1);
    std::vector<int32_t> term(size_t(N), -1);
    for (int32_t c : fr.order) {
        int32_t r = fr.receiver[size_t(c)];
        term[size_t(c)] = r < 0 ? c : term[size_t(r)];
    }
    int lakes = 0, rivers = 0;
    const float riverThreshold = 9000.0f;
    for (int64_t c = 0; c < N; ++c) {
        uint8_t fl = 0;
        if (land[size_t(c)]) {
            fl |= kFlagLand;
            for (int k = 0; k < nt.count[size_t(c)]; ++k)
                if (!land[size_t(nt.nb[size_t(c)][k])]) fl |= kFlagCoast;
            if (fr.filled[size_t(c)] - elev[size_t(c)] > 1.5f) {
                fl |= kFlagLake;
                A.lakeLevel[size_t(c)] = fr.filled[size_t(c)];
                ++lakes;
            }
            if (acc[size_t(c)] > riverThreshold) {
                fl |= kFlagRiver;
                ++rivers;
            }
            int32_t t = term[size_t(c)];
            for (size_t si = 0; si < sinks.size(); ++si)
                if (t == sinks[si]) {
                    fl |= kFlagEndorheic;
                    A.basin[size_t(c)] = sinkBasin[si];
                }
        }
        A.flags[size_t(c)] = fl;
    }
    for (int32_t s : sinks) A.flags[size_t(s)] |= kFlagSink | kFlagEndorheic;

    int64_t landCount = 0;
    for (auto v : land) landCount += v;
    A.landFraction = double(landCount) / double(N);
    finalizeAtlas(A);

    double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    log << "atlas bake: n=" << P.resolution << " cells=" << N << " land=" << A.landFraction * 100.0 << "% lakes=" << lakes
        << " riverCells=" << rivers << " sinks=" << sinks.size() << " majorRivers=" << A.majorRivers.size() << " in " << secs
        << " s";
    if (report) {
        report->seconds = secs;
        report->landFraction = A.landFraction;
        report->lakeCells = lakes;
        report->riverCells = rivers;
        report->sinks = int(sinks.size());
        report->log = log.str();
    }
    return true;
}

// ------------------------------------------------------------------ derived data
void finalizeAtlas(Atlas& A) {
    const CellGrid& g = A.grid;
    const int64_t N = g.count();
    const EdenLayout& L = edenLayout();
    // padded multi-channel field
    CubeField& F = A.field;
    F.n = g.n;
    F.g = 5;
    F.pitch = F.n + 2 * F.g;
    F.data.assign(size_t(6) * F.pitch * F.pitch * CubeField::Count, 0.f);
    std::vector<const std::vector<float>*> arrays = {&A.elevation, &A.temperature, &A.moisture, &A.volcanic,
                                                     &A.coastDist, &A.roughness,   &A.endorheic};
    parallelFor(0, int64_t(6) * F.pitch * F.pitch, [&](int64_t q) {
        int face = int(q / (int64_t(F.pitch) * F.pitch));
        int64_t r = q - int64_t(face) * F.pitch * F.pitch;
        int j = int(r / F.pitch) - F.g, i = int(r % F.pitch) - F.g;
        float* tx = F.texel(face, i, j);
        if (i >= 0 && i < F.n && j >= 0 && j < F.n) {
            size_t c = size_t(g.index(face, i, j));
            for (int k = 0; k < CubeField::Count; ++k) tx[k] = (*arrays[size_t(k)])[c];
            return;
        }
        double s = -1.0 + (i + 0.5) * 2.0 / F.n, t = -1.0 + (j + 0.5) * 2.0 / F.n;
        DVec3 d = faceToDir(face, s, t);
        FaceCoord fc = dirToFace(d);
        double out[CubeField::Count];
        bilinearCells(g, arrays, fc.face, fc.s, fc.t, out);
        for (int k = 0; k < CubeField::Count; ++k) tx[k] = float(out[k]);
    });

    // river arcs
    A.riverArcs.clear();
    std::vector<int32_t> mainUp(size_t(N), -1);
    for (int64_t c = 0; c < N; ++c) {
        if (!(A.flags[size_t(c)] & kFlagRiver)) continue;
        int32_t r = A.receiver[size_t(c)];
        if (r < 0) continue;
        int32_t cur = mainUp[size_t(r)];
        if (cur < 0 || A.accumulation[size_t(c)] > A.accumulation[size_t(cur)] ||
            (A.accumulation[size_t(c)] == A.accumulation[size_t(cur)] && c < cur))
            mainUp[size_t(r)] = int32_t(c);
    }
    auto widthOf = [](double q) { return float(std::clamp(6.0 + 0.45 * std::sqrt(q), 6.0, 2400.0)); };
    auto depthOf = [](double q) { return float(1.0 + 0.9 * std::pow(q, 0.2)); };
    auto bedAt = [&](int64_t c) -> float {
        if (!(A.flags[size_t(c)] & kFlagLand)) return std::min(-2.0f, A.elevation[size_t(c)] * 0.0f - 6.0f);
        double q = A.accumulation[size_t(c)];
        return A.filled[size_t(c)] - depthOf(q) - 0.5f;
    };
    for (int64_t c = 0; c < N; ++c) {
        if (!(A.flags[size_t(c)] & kFlagRiver)) continue;
        int32_t r = A.receiver[size_t(c)];
        if (r < 0) continue;
        RiverArc arc;
        arc.upCell = int32_t(c);
        arc.downCell = r;
        arc.discharge = A.accumulation[size_t(c)];
        DVec3 p1 = g.cellDir(c), p2 = g.cellDir(r);
        int32_t u = mainUp[size_t(c)];
        DVec3 p0 = u >= 0 ? g.cellDir(u) : p1 * 2.0 - p2;
        int32_t rr = A.receiver[size_t(r)];
        DVec3 p3 = (rr >= 0 && (A.flags[size_t(r)] & kFlagLand)) ? g.cellDir(rr) : p2 * 2.0 - p1;
        double q1 = A.accumulation[size_t(c)];
        double q2 = (A.flags[size_t(r)] & kFlagLand) ? std::max(double(A.accumulation[size_t(r)]), q1) : q1;
        float b1 = bedAt(c), b2 = bedAt(r);
        if (!(A.flags[size_t(r)] & kFlagLand)) b2 = std::min(b1, -depthOf(q1) - 3.0f);
        if (A.flags[size_t(r)] & kFlagSink) b2 = std::min(b1, A.elevation[size_t(r)] - 1.0f);
        b2 = std::min(b2, b1);
        for (int k = 0; k < 7; ++k) {
            double t = k / 6.0, t2 = t * t, t3 = t2 * t;
            DVec3 p = (p1 * 2.0 + (p2 - p0) * t + (p0 * 2.0 - p1 * 5.0 + p2 * 4.0 - p3) * t2 +
                       (p1 * 3.0 - p0 - p2 * 3.0 + p3) * t3) * 0.5;
            arc.pts[k].dir = normalize(p);
            double q = q1 + (q2 - q1) * t;
            arc.pts[k].widthM = widthOf(q);
            arc.pts[k].depthM = depthOf(q);
            arc.pts[k].bedM = float(b1 + (b2 - b1) * t);
        }
        A.riverArcs.push_back(arc);
    }
    // CSR index: each arc registered in the cells of both endpoints
    std::vector<uint32_t> counts(size_t(N) + 1, 0);
    for (auto& a : A.riverArcs) {
        counts[size_t(a.upCell)]++;
        counts[size_t(a.downCell)]++;
    }
    A.riverCellStart.assign(size_t(N) + 1, 0);
    for (int64_t c = 0; c < N; ++c) A.riverCellStart[size_t(c) + 1] = A.riverCellStart[size_t(c)] + counts[size_t(c)];
    A.riverCellArcs.assign(A.riverCellStart[size_t(N)], 0);
    std::vector<uint32_t> fill(A.riverCellStart.begin(), A.riverCellStart.end() - 1);
    for (uint32_t i = 0; i < A.riverArcs.size(); ++i) {
        A.riverCellArcs[fill[size_t(A.riverArcs[i].upCell)]++] = i;
        A.riverCellArcs[fill[size_t(A.riverArcs[i].downCell)]++] = i;
    }

    // river catalogue: largest mouths (to ocean or labelled sink)
    A.majorRivers.clear();
    std::vector<std::pair<float, int32_t>> mouths;
    for (int64_t c = 0; c < N; ++c) {
        if (!(A.flags[size_t(c)] & kFlagRiver)) continue;
        int32_t r = A.receiver[size_t(c)];
        if (r < 0) continue;
        bool terminal = !(A.flags[size_t(r)] & kFlagLand) || (A.flags[size_t(r)] & kFlagSink);
        if (terminal) mouths.push_back({A.accumulation[size_t(c)], int32_t(c)});
    }
    std::sort(mouths.begin(), mouths.end(), [](auto& a, auto& b) { return a.first != b.first ? a.first > b.first : a.second < b.second; });
    std::vector<std::vector<int32_t>> donors;  // built lazily per traced river
    std::vector<int32_t> arcOfCell(size_t(N), -1);
    for (uint32_t i = 0; i < A.riverArcs.size(); ++i) arcOfCell[size_t(A.riverArcs[i].upCell)] = int32_t(i);
    int want = std::min<int>(48, int(mouths.size()));
    for (int m = 0; m < want; ++m) {
        RiverInfo ri;
        int32_t mouth = mouths[size_t(m)].second;
        ri.mouthCell = mouth;
        ri.terminusCell = A.receiver[size_t(mouth)];
        ri.discharge = mouths[size_t(m)].first;
        ri.endorheic = (A.flags[size_t(ri.terminusCell)] & kFlagSink) != 0;
        std::vector<int64_t> up;
        int32_t cur = mouth;
        while (cur >= 0) {
            up.push_back(cur);
            cur = mainUp[size_t(cur)];
        }
        std::reverse(up.begin(), up.end());
        ri.sourceCell = up.front();
        ri.path = up;
        ri.path.push_back(ri.terminusCell);
        for (size_t k = 0; k + 1 < ri.path.size(); ++k)
            ri.lengthKm += centralAngle(g.cellDir(ri.path[k]), g.cellDir(ri.path[k + 1])) * kKmPerRad;
        ri.name = riverName(A.params.seed, uint64_t(mouth));
        if (ri.endorheic) {
            int16_t b = A.basin[size_t(ri.terminusCell)];
            ri.terminusName = b >= 0 ? L.basins[size_t(b)].name + " (endorheic)" : "endorheic sink";
        } else {
            ri.terminusName = "ocean";
        }
        for (int64_t c : up)
            if (arcOfCell[size_t(c)] >= 0) A.riverArcs[size_t(arcOfCell[size_t(c)])].riverId = int32_t(A.majorRivers.size());
        A.majorRivers.push_back(std::move(ri));
    }
    int64_t landCount = 0;
    for (int64_t c = 0; c < N; ++c) landCount += (A.flags[size_t(c)] & kFlagLand) ? 1 : 0;
    A.landFraction = double(landCount) / double(N);
}

// ------------------------------------------------------------------ IO
namespace {
struct AtlasHeader {
    char magic[8];
    uint32_t formatVersion;
    uint32_t generatorVersion;
    uint64_t seed;
    int32_t resolution;
    uint64_t traceHash;
    uint32_t reserved[5];
};
template <class T>
bool writeVec(FILE* f, const std::vector<T>& v) {
    uint64_t n = v.size();
    if (fwrite(&n, sizeof n, 1, f) != 1) return false;
    return n == 0 || fwrite(v.data(), sizeof(T), size_t(n), f) == size_t(n);
}
template <class T>
bool readVec(FILE* f, std::vector<T>& v, uint64_t expect) {
    uint64_t n = 0;
    if (fread(&n, sizeof n, 1, f) != 1 || n != expect) return false;
    v.resize(static_cast<size_t>(n));
    return n == 0 || fread(v.data(), sizeof(T), size_t(n), f) == size_t(n);
}
}  // namespace

bool saveAtlas(const Atlas& A, const std::string& path) {
    FILE* f = fopen(path.c_str(), "wb");
    if (!f) return false;
    AtlasHeader h{};
    memcpy(h.magic, "EDENATLS", 8);
    h.formatVersion = kAtlasFormatVersion;
    h.generatorVersion = kGeneratorVersion;
    h.seed = A.params.seed;
    h.resolution = A.params.resolution;
    h.traceHash = A.traceHash;
    bool ok = fwrite(&h, sizeof h, 1, f) == 1;
    ok = ok && writeVec(f, A.elevation) && writeVec(f, A.filled) && writeVec(f, A.temperature) && writeVec(f, A.moisture) &&
         writeVec(f, A.volcanic) && writeVec(f, A.coastDist) && writeVec(f, A.roughness) && writeVec(f, A.endorheic) &&
         writeVec(f, A.accumulation) && writeVec(f, A.lakeLevel) && writeVec(f, A.receiver) && writeVec(f, A.flags) &&
         writeVec(f, A.region) && writeVec(f, A.basin);
    fclose(f);
    return ok;
}

bool loadAtlas(const std::string& path, const AtlasParams& P, Atlas& A, std::string* err) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) {
        if (err) *err = "cannot open " + path;
        return false;
    }
    AtlasHeader h{};
    bool ok = fread(&h, sizeof h, 1, f) == 1 && memcmp(h.magic, "EDENATLS", 8) == 0 && h.formatVersion == kAtlasFormatVersion &&
              h.generatorVersion == kGeneratorVersion && h.seed == P.seed && h.resolution == P.resolution;
    if (!ok) {
        fclose(f);
        if (err) *err = "atlas header mismatch (version/seed/resolution) in " + path;
        return false;
    }
    if (!P.traceDir.empty()) {
        bool have = false;
        uint64_t th = hashTraceFiles(P.traceDir, &have);
        if (have && th != h.traceHash) {
            fclose(f);
            if (err) *err = "atlas was baked from a different concept trace than " + P.traceDir;
            return false;
        }
    }
    A = Atlas();
    A.params = P;
    A.grid.n = P.resolution;
    A.traceHash = h.traceHash;
    uint64_t N = uint64_t(A.grid.count());
    ok = readVec(f, A.elevation, N) && readVec(f, A.filled, N) && readVec(f, A.temperature, N) && readVec(f, A.moisture, N) &&
         readVec(f, A.volcanic, N) && readVec(f, A.coastDist, N) && readVec(f, A.roughness, N) && readVec(f, A.endorheic, N) &&
         readVec(f, A.accumulation, N) && readVec(f, A.lakeLevel, N) && readVec(f, A.receiver, N) && readVec(f, A.flags, N) &&
         readVec(f, A.region, N) && readVec(f, A.basin, N);
    fclose(f);
    if (!ok) {
        if (err) *err = "truncated atlas " + path;
        return false;
    }
    finalizeAtlas(A);
    return true;
}

bool loadOrBakeAtlas(const std::string& path, const AtlasParams& P, Atlas& A, bool writeIfBaked, std::string* log) {
    std::string err;
    if (!path.empty() && loadAtlas(path, P, A, &err)) {
        if (log) *log = "loaded cooked atlas " + path;
        return true;
    }
    BakeReport rep;
    if (!bakeAtlas(P, A, &rep)) return false;
    if (log) *log = (err.empty() ? std::string() : err + "; ") + rep.log;
    if (writeIfBaked && !path.empty()) saveAtlas(A, path);
    return true;
}

}  // namespace eden
