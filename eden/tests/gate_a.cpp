// Gate A: native globe. Coordinates, the single world query, tile borders, streaming stability,
// continuous descents and bounded memory.
#include <algorithm>
#include <cstdarg>
#include <mutex>
#include <atomic>
#include <cstring>
#include <filesystem>
#include <numeric>
#include <set>
#include <thread>
#include <unordered_map>
#include <unordered_set>

#include "eden/camera.h"
#include "eden/content.h"
#include "eden/cubesphere.h"
#include "eden/noise.h"
#include "eden/parallel.h"
#include "eden/streaming.h"
#include "eden/tile.h"
#include "verify.h"

using namespace eden;
using namespace eden::verify;

namespace {

#if defined(__MINGW32__)
// MinGW builds use the C99 stdio (__USE_MINGW_ANSI_STDIO), so check formats as GNU printf
std::string fmt(const char* f, ...) __attribute__((format(gnu_printf, 1, 2)));
#else
std::string fmt(const char* f, ...) __attribute__((format(printf, 1, 2)));
#endif
std::string fmt(const char* f, ...) {
    char b[512];
    va_list ap;
    va_start(ap, f);
    std::vsnprintf(b, sizeof b, f, ap);
    va_end(ap);
    return b;
}

struct Band {
    const char* name;
    int level;           // tile level whose band limit is used
    bool overview;       // use SampleDetail::Overview
};
const Band kBands[5] = {{"orbit", 3, true}, {"high", 7, false}, {"regional", 11, false}, {"low", 15, false}, {"ground", 19, false}};

SampleOptions bandOptions(const Band& b) {
    if (b.overview) return SampleOptions::forDetail(SampleDetail::Overview);
    SampleOptions o;
    o.minWavelength = tileMinWavelength(b.level);
    o.structures = b.level >= 13;
    o.classify = true;
    o.slopeStep = 0;
    return o;
}

// Validity of a single query result.
void checkSample(Ctx& ctx, const SurfaceSample& s, const SampleOptions& o, const std::string& where) {
    bool fin = std::isfinite(s.elevation) && std::isfinite(s.waterDepth) && std::isfinite(s.latDeg) && std::isfinite(s.lonDeg);
    ctx.check(fin, "finite values at " + where);
    ctx.check(s.elevation > -12500 && s.elevation < 11000, fmt("elevation %.1f in range at %s", s.elevation, where.c_str()));
    ctx.check(s.waterDepth >= 0, "water depth >= 0 at " + where);
    if (s.waterDepth > 0) {
        ctx.check(std::isfinite(s.waterSurface) && std::fabs(s.waterSurface - s.waterDepth - s.elevation) < 1e-6,
                  "wet sample: surface = bed + depth at " + where);
        ctx.check(s.water != WaterKind::None, "wet sample has a water kind at " + where);
    } else {
        ctx.check(s.water == WaterKind::None || s.water == WaterKind::SaltPan, "dry sample has no water kind at " + where);
    }
    ctx.check(int(s.biome) < int(Biome::Count), "biome enum valid at " + where);
    ctx.check(int(s.material) < int(Material::Count), "material enum valid at " + where);
    ctx.check(s.latDeg >= -90 && s.latDeg <= 90 && s.lonDeg >= -180 && s.lonDeg < 180, "lat/lon in range at " + where);
    ctx.check(std::fabs(length(s.dir) - 1.0) < 1e-12, "unit direction at " + where);
    ctx.check(s.detailWavelength == o.minWavelength, "band limit recorded at " + where);
    ctx.check(s.region >= 0 && s.region < 32, "region id valid at " + where);
}

// The tile vertex nearest to dir equals a direct query of that vertex direction (same code path).
bool tileAgrees(const WorldSampler& ws, const DVec3& dir, int level, double* outDiff, TileKey* outKey) {
    TileKey k = tileAt(dir, level);
    auto m = generateTile(ws, k);
    FaceCoord fc;
    double s, t;
    projectToFace(k.face, dir, s, t);
    int i = std::clamp(int(std::lround((s - k.s0()) / k.size() * kTileSegs)), 0, kTileSegs);
    int j = std::clamp(int(std::lround((t - k.t0()) / k.size() * kTileSegs)), 0, kTileSegs);
    SampleOptions o;
    o.minWavelength = tileMinWavelength(level);
    o.structures = level >= 13;
    o.classify = false;
    SurfaceSample d = ws.sampleTerrain(tileVertexDir(k, i, j), o);
    float tv = m->elevation[size_t(j * kTileGrid + i)];
    if (outDiff) *outDiff = std::fabs(double(tv) - d.elevation);
    if (outKey) *outKey = k;
    return tv == float(d.elevation);
}

DVec3 randomOnFace(Rng& r, int face) { return faceToDir(face, r.uniform(-1, 1), r.uniform(-1, 1)); }

}  // namespace

// ----------------------------------------------------------------------------------------------
EDEN_TEST("A.coords.frames", "A", "numeric", "PCPF/geodetic/ENU frames, floating origin, Unreal boundary units") {
    Rng r(ctx.env.runSeed ^ 0xC00Dull);
    double maxLatErr = 0, maxLonErr = 0, maxElevErr = 0, maxEnuErr = 0, maxOrtho = 0, maxDestErr = 0;
    for (int n = 0; n < 2000; ++n) {
        GeoCoord g;
        g.latDeg = n < 4 ? (n < 2 ? 90.0 : -90.0) : std::asin(r.uniform(-1, 1)) * kRadToDeg;
        g.lonDeg = n % 7 == 0 ? -180.0 : r.uniform(-180, 180);
        g.elevation = r.uniform(-11000, 9000);
        GeoCoord b = pcpfToGeo(geoToPcpf(g));
        maxLatErr = std::max(maxLatErr, std::fabs(b.latDeg - g.latDeg));
        if (std::fabs(g.latDeg) < 89.999) maxLonErr = std::max(maxLonErr, std::fabs(longitudeDelta(g.lonDeg, b.lonDeg)));
        maxElevErr = std::max(maxElevErr, std::fabs(b.elevation - g.elevation));
        if (std::fabs(g.latDeg) < 89.9) {
            EnuFrame f = makeEnuFrame(g);
            maxOrtho = std::max({maxOrtho, std::fabs(length(f.east) - 1), std::fabs(length(f.north) - 1), std::fabs(length(f.up) - 1),
                                 std::fabs(dot(f.east, f.north)), std::fabs(dot(f.east, f.up)), std::fabs(dot(f.north, f.up)),
                                 length(cross(f.east, f.north) - f.up)});
            DVec3 local{r.uniform(-10000, 10000), r.uniform(-10000, 10000), r.uniform(-500, 500)};
            maxEnuErr = std::max(maxEnuErr, length(f.fromPcpf(f.toPcpf(local)) - local));
            double brg = r.uniform(0, 360), dist = r.uniform(1, 5.0e6);
            GeoCoord d = destinationPoint(g.latDeg, g.lonDeg, brg, dist);
            maxDestErr = std::max(maxDestErr, std::fabs(greatCircleDistance(g.latDeg, g.lonDeg, d.latDeg, d.lonDeg) - dist) / dist);
        }
    }
    ctx.metric("maxLatErrDeg", maxLatErr);
    ctx.metric("maxLonErrDeg", maxLonErr);
    ctx.metric("maxElevErrM", maxElevErr);
    ctx.metric("maxEnuRoundTripM", maxEnuErr);
    ctx.metric("maxFrameOrthoErr", maxOrtho);
    ctx.metric("maxDestinationRelErr", maxDestErr);
    ctx.check(maxLatErr < 1e-9 && maxLonErr < 1e-9, "geodetic round trip < 1e-9 deg");
    ctx.check(maxElevErr < 1e-6, "elevation round trip < 1 micrometre");
    ctx.check(maxOrtho < 1e-12, "ENU frames orthonormal and right-handed");
    ctx.check(maxEnuErr < 1e-6, "ENU round trip < 1 micrometre at 10 km");
    ctx.check(maxDestErr < 1e-9, "destination/distance consistent");
    // longitude wrapping
    ctx.check(wrapLongitude(180.0) == -180.0 && wrapLongitude(-180.0) == -180.0 && std::fabs(wrapLongitude(540.25) - (-179.75)) < 1e-12,
              "longitude wraps to [-180, 180)");
    ctx.check(std::fabs(longitudeDelta(179.5, -179.5) - 1.0) < 1e-12 && std::fabs(longitudeDelta(-179.5, 179.5) + 1.0) < 1e-12,
              "longitude delta across the antimeridian");
    // floating origin: local float coordinates stay precise far from the PCPF origin
    FloatingOrigin fo;
    fo.rebaseTo(geoToPcpf({-24.0, 114.0, 10.0}));
    DVec3 p = geoToPcpf({-24.001, 114.002, 35.0});
    DVec3 local = fo.frame.fromPcpf(p);
    float lf[3] = {float(local.x), float(local.y), float(local.z)};
    DVec3 back = fo.frame.toPcpf({lf[0], lf[1], lf[2]});
    ctx.metric("floatingOriginFloatErrM", length(back - p));
    ctx.check(length(back - p) < 1e-3, "float local coordinates within 1 mm near the floating origin");
    bool reb = fo.maybeRebase(geoToPcpf({-23.0, 114.0, 0.0}), 5000.0);
    ctx.check(reb && fo.generation >= 1, "floating origin rebases after moving beyond the threshold");
    // Unreal boundary: 1 uu = 1 cm, X = east, Y = south, Z = up
    DVec3 uu = toUnrealUnits({1.0, 2.0, 3.0});
    ctx.check(uu.x == 100.0 && uu.y == -200.0 && uu.z == 300.0, "toUnrealUnits maps ENU metres to X=E, Y=S, Z=U centimetres");
    DVec3 rt = fromUnrealUnits(uu);
    ctx.check(rt.x == 1.0 && rt.y == 2.0 && rt.z == 3.0, "fromUnrealUnits inverts toUnrealUnits");
}

// ----------------------------------------------------------------------------------------------
EDEN_TEST("A.sampler.coordinates", "A", "numeric",
          "120 random coordinates (6 faces x 5 altitude bands) plus poles, cube edges, corners and the antimeridian") {
    const WorldSampler& ws = *ctx.env.sampler;
    Rng r(ctx.env.runSeed ^ 0xA11CE5ull);
    int n = 0, agree = 0, wet = 0, land = 0;
    double maxAgreeDiff = 0;
    std::string firstPoints;
    for (int f = 0; f < 6; ++f)
        for (int b = 0; b < 5; ++b)
            for (int q = 0; q < 4; ++q) {
                DVec3 d = randomOnFace(r, f);
                SampleOptions o = bandOptions(kBands[b]);
                SurfaceSample s = ws.sample(d, o);
                std::string where = fmt("face %d band %s (%.5f, %.5f)", f, kBands[b].name, s.latDeg, s.lonDeg);
                if (n < 6) firstPoints += fmt("%s%.4f,%.4f", n ? "; " : "", s.latDeg, s.lonDeg);
                checkSample(ctx, s, o, where);
                SurfaceSample s2 = ws.sample(d, o);
                ctx.check(std::memcmp(&s.elevation, &s2.elevation, sizeof(double)) == 0 && s.biome == s2.biome &&
                              s.structureId == s2.structureId,
                          "repeat query bitwise identical at " + where);
                FaceCoord fc = dirToFace(d);
                ctx.check(fc.face == f || std::fabs(std::fabs(fc.s) - 1) < 1e-12 || std::fabs(std::fabs(fc.t) - 1) < 1e-12,
                          "point belongs to its face at " + where);
                ctx.check(centralAngle(faceToDir(fc.face, fc.s, fc.t), d) < 1e-12, "face round trip at " + where);
                double diff;
                bool ok = tileAgrees(ws, d, kBands[b].level, &diff, nullptr);
                maxAgreeDiff = std::max(maxAgreeDiff, diff);
                agree += ok;
                ctx.check(ok, fmt("tile vertex equals direct query at %s (diff %.3g m)", where.c_str(), diff));
                wet += s.waterDepth > 0;
                land += s.elevation > 0 && s.water != WaterKind::Ocean;
                ++n;
            }
    ctx.metric("randomCoordinates", n);
    ctx.metric("tileAgreement", agree);
    ctx.metric("maxTileVsQueryDiffM", maxAgreeDiff);
    ctx.metric("wetSamples", wet);
    ctx.metric("landSamples", land);
    ctx.metricStr("firstCoordinates", firstPoints);
    ctx.check(n == 120, "exactly 120 random coordinates sampled");

    // special points
    std::vector<std::pair<std::string, DVec3>> special;
    special.push_back({"north pole", {0, 0, 1}});
    special.push_back({"south pole", {0, 0, -1}});
    for (int f = 0; f < 6; ++f)
        for (int e = 0; e < 4; ++e) {
            double u = r.uniform(-1, 1);
            double s = e == 0 ? -1.0 : e == 1 ? 1.0 : u, t = e == 2 ? -1.0 : e == 3 ? 1.0 : u;
            special.push_back({fmt("cube edge f%d e%d", f, e), faceToDir(f, s, t)});
        }
    for (int c = 0; c < 8; ++c) special.push_back({fmt("cube corner %d", c), faceToDir(c < 4 ? 0 : 1, (c & 1) ? 1.0 : -1.0, (c & 2) ? 1.0 : -1.0)});
    for (int a = 0; a < 6; ++a) {
        double lat = std::asin(r.uniform(-0.95, 0.95)) * kRadToDeg;
        special.push_back({fmt("antimeridian lat %.3f", lat), unitFromLatLon(lat, 180.0)});
    }
    int sp = 0;
    for (auto& [name, d] : special) {
        for (int b = 0; b < 5; ++b) {
            SampleOptions o = bandOptions(kBands[b]);
            SurfaceSample s = ws.sample(d, o);
            checkSample(ctx, s, o, name + " " + kBands[b].name);
            double diff;
            bool ok = tileAgrees(ws, d, kBands[b].level, &diff, nullptr);
            ctx.check(ok, fmt("tile vertex equals direct query at %s band %s (diff %.3g)", name.c_str(), kBands[b].name, diff));
            ++sp;
        }
    }
    // antimeridian continuity: +180 and -180 are the same meridian
    double maxAm = 0;
    for (int a = 0; a < 12; ++a) {
        double lat = std::asin(r.uniform(-0.97, 0.97)) * kRadToDeg;
        SurfaceSample e = ws.sampleGeo(lat, 180.0), w = ws.sampleGeo(lat, -180.0);
        maxAm = std::max(maxAm, std::fabs(e.elevation - w.elevation));
        SurfaceSample e2 = ws.sampleGeo(lat, 179.99999), w2 = ws.sampleGeo(lat, -179.99999);
        ctx.check(std::fabs(e2.elevation - w2.elevation) < 25.0, fmt("continuous across the antimeridian at lat %.3f (%.2f m)", lat,
                                                                      std::fabs(e2.elevation - w2.elevation)));
    }
    ctx.metric("antimeridianMaxDiffM", maxAm);
    ctx.check(maxAm < 1e-3, "lon +180 and -180 give the same surface");
    // pole continuity: points 1 m from the pole in four directions
    for (int pole = 0; pole < 2; ++pole) {
        double lat = pole ? -89.99999 : 89.99999;
        double h0 = ws.sampleGeo(lat, 0).elevation;
        for (int q = 1; q < 4; ++q)
            ctx.check(std::fabs(ws.sampleGeo(lat, q * 90.0).elevation - h0) < 5.0, fmt("continuous around pole %d", pole));
    }
    ctx.metric("specialPointSamples", sp);
}

// ----------------------------------------------------------------------------------------------
EDEN_TEST("A.sampler.coverage", "A", "numeric", "Global terrain, coast and ocean coverage from the same query") {
    const WorldSampler& ws = *ctx.env.sampler;
    const int N = ctx.env.quick ? 12000 : 40000;
    std::vector<SurfaceSample> S(N);
    double golden = kPi * (3.0 - std::sqrt(5.0));
    double off = Rng(ctx.env.runSeed).uniform(0, 2 * kPi);
    parallelFor(0, N, [&](int64_t i) {
        double z = 1.0 - 2.0 * (i + 0.5) / N, rr = std::sqrt(1 - z * z), th = golden * i + off;
        S[size_t(i)] = ws.sample(DVec3{rr * std::cos(th), rr * std::sin(th), z}, SampleDetail::Regional);
    });
    int land = 0, ocean = 0, deep = 0, coast = 0, mountain = 0, high = 0, lake = 0, river = 0, ice = 0, saltpan = 0;
    std::vector<int> biome(int(Biome::Count), 0);
    double minE = 1e9, maxE = -1e9;
    for (auto& s : S) {
        bool isOcean = s.water == WaterKind::Ocean;
        if (isOcean) ocean++;
        else land++;
        if (isOcean && s.waterDepth > 4000) deep++;
        if (std::fabs(s.coastDistKm) < 15) coast++;
        if (s.elevation > 2500) mountain++;
        if (s.elevation > 4500) high++;
        if (s.water == WaterKind::Lake) lake++;
        if (s.water == WaterKind::River) river++;
        if (s.water == WaterKind::SaltPan) saltpan++;
        if (s.biome == Biome::PolarIce || s.biome == Biome::SeaIce) ice++;
        biome[int(s.biome)]++;
        minE = std::min(minE, s.elevation);
        maxE = std::max(maxE, s.elevation);
    }
    double lf = double(land) / N;
    ctx.metric("samples", N);
    ctx.metric("landFraction", lf);
    ctx.metric("deepOceanFraction", double(deep) / N);
    ctx.metric("coastBandFraction", double(coast) / N);
    ctx.metric("mountainFraction", double(mountain) / N);
    ctx.metric("minElevationM", minE);
    ctx.metric("maxElevationM", maxE);
    ctx.metric("lakeSamples", lake);
    ctx.metric("riverSamples", river);
    ctx.metric("saltPanSamples", saltpan);
    ctx.metric("iceSamples", ice);
    std::string bj = "{";
    int landBiomes = 0;
    for (int b = 0; b < int(Biome::Count); ++b) {
        bj += fmt("%s\"%s\": %d", b ? ", " : "", biomeInfo(Biome(b)).name, biome[b]);
        if (b < kLandBiomeCount && biome[b] >= N / 2000) landBiomes++;
    }
    ctx.metricRaw("biomeCounts", bj + "}");
    ctx.metric("landBiomeFamiliesPresent", landBiomes);
    // The owner's concept atlas (traced into content/trace, generator v8) is land-heavy: about 45 %
    // of the surface is land, so the bound allows up to 55 % instead of an Earth-like 45 %.
    ctx.check(lf > 0.2 && lf < 0.55, fmt("land fraction %.3f within 0.20..0.55", lf));
    ctx.check(deep > N / 50, "deep ocean (> 4 km) present");
    ctx.check(coast > N / 200, "coastal band present");
    ctx.check(mountain > N / 400 && high > 0, "mountain ranges present (> 2.5 km, > 4.5 km)");
    ctx.check(maxE > 5000 && minE < -6000, "relief spans trenches to high peaks");
    ctx.check(ice > N / 200, "polar ice present");
    ctx.check(lake > 0, "lakes present");
    ctx.check(landBiomes >= 8, fmt("%d land biome families with >= 0.05%% share (need >= 8)", landBiomes));
    for (Biome b : {Biome::Cyanveld, Biome::Redbelt, Biome::Highlands, Biome::PolarIce, Biome::Volcanic, Biome::Wetlands})
        ctx.check(biome[int(b)] > 0, std::string("required biome family present: ") + biomeInfo(b).name);
}

// ----------------------------------------------------------------------------------------------
EDEN_TEST("A.sampler.shoreline_bounded", "A", "numeric", "Procedural shoreline stays within a bounded distance of the atlas coast") {
    const WorldSampler& ws = *ctx.env.sampler;
    const Atlas& a = *ctx.env.atlas;
    Rng r(ctx.env.runSeed ^ 0x5110AEull);
    const double band = 7.0;  // km: shore band (3.5 km) + maximum coast shift noise (~2.8 km)
    int inland = 0, offshore = 0, badIn = 0, badOff = 0, transects = 0;
    double maxShift = 0;
    std::vector<double> offsets;
    int target = ctx.env.quick ? 1500 : 5000;
    int tries = 0;
    while ((inland < target || offshore < target) && tries < target * 40) {
        ++tries;
        DVec3 d = normalize(DVec3{r.normal(), r.normal(), r.normal()});
        FieldSample f = a.sample(d);
        double cd = f.v[CubeField::CoastDist];
        if (cd > band && inland < target) {
            SurfaceSample s = ws.sample(d, SampleDetail::Ground);
            inland++;
            if (s.water == WaterKind::Ocean) badIn++;
        } else if (cd < -band && offshore < target) {
            SurfaceSample s = ws.sample(d, SampleDetail::Ground);
            offshore++;
            if (s.water != WaterKind::Ocean) badOff++;
        }
    }
    // transects across the coast: find the procedural shoreline along each and measure its offset
    for (int k = 0; k < (ctx.env.quick ? 60 : 200); ++k) {
        DVec3 d = normalize(DVec3{r.normal(), r.normal(), r.normal()});
        int64_t c = a.cellAt(d);
        if (!(a.flags[size_t(c)] & kFlagCoast)) {
            --k;
            if (++tries > 4000000) break;
            continue;
        }
        // walk along the coast-distance gradient
        double h = 2e-4;
        FieldSample f0 = a.sample(d);
        DVec3 east = normalize(cross(DVec3{0, 0, 1}, d));
        DVec3 north = cross(d, east);
        double gx = a.sample(normalize(d + east * h)).v[CubeField::CoastDist] - f0.v[CubeField::CoastDist];
        double gy = a.sample(normalize(d + north * h)).v[CubeField::CoastDist] - f0.v[CubeField::CoastDist];
        DVec3 g = normalize(east * gx + north * gy);
        double prevLand = -1, crossing = 1e9;
        for (int st = -60; st <= 60; ++st) {
            double km = st * 0.5;
            DVec3 p = normalize(d + g * (km * 1000.0 / kPlanetRadius));
            SurfaceSample s = ws.sample(p, SampleDetail::Regional);
            double isLand = s.water == WaterKind::Ocean ? 0 : 1;
            if (prevLand >= 0 && isLand != prevLand) {
                double cdHere = a.sample(p).v[CubeField::CoastDist];
                crossing = std::min(crossing, std::fabs(cdHere));
            }
            prevLand = isLand;
        }
        if (crossing < 1e8) {
            maxShift = std::max(maxShift, crossing);
            offsets.push_back(crossing);
            transects++;
        }
    }
    ctx.metric("inlandSamples", inland);
    ctx.metric("offshoreSamples", offshore);
    ctx.metric("inlandOceanViolations", badIn);
    ctx.metric("offshoreLandViolations", badOff);
    ctx.metric("transects", transects);
    ctx.metric("maxShorelineOffsetKm", maxShift);
    std::sort(offsets.begin(), offsets.end());
    double p50 = offsets.empty() ? 0 : offsets[offsets.size() / 2];
    double p95 = offsets.empty() ? 0 : offsets[std::min(offsets.size() - 1, size_t(0.95 * offsets.size()))];
    ctx.metric("shorelineOffsetP50Km", p50);
    ctx.metric("shorelineOffsetP95Km", p95);
    ctx.check(p95 < 5.0, fmt("95%% of shoreline crossings within 5 km of the atlas coast (p95 %.2f km)", p95));
    ctx.check(inland >= target && offshore >= target, "enough samples on both sides of the coast");
    ctx.check(badIn == 0, fmt("no ocean more than %.0f km inland of the atlas coast (%d violations)", band, badIn));
    ctx.check(badOff == 0, fmt("no land more than %.0f km offshore of the atlas coast (%d violations)", band, badOff));
    ctx.check(transects > 20 && maxShift < band, fmt("shoreline offset from the atlas coast <= %.0f km (max %.2f km)", band, maxShift));
}

// ----------------------------------------------------------------------------------------------
namespace {

struct EdgeVert {
    DVec3 dir;
    int idx;
};
std::vector<EdgeVert> edgeVerts(const TileKey& k) {
    std::vector<EdgeVert> v;
    for (int j = 0; j < kTileGrid; ++j)
        for (int i = 0; i < kTileGrid; ++i)
            if (i == 0 || j == 0 || i == kTileSegs || j == kTileSegs) v.push_back({tileVertexDir(k, i, j), j * kTileGrid + i});
    return v;
}
DVec3 vpos(const TileMesh& m, int idx, bool parent) {
    const float* p = parent ? m.terrain[size_t(idx)].parent : m.terrain[size_t(idx)].pos;
    return m.center + DVec3{p[0], p[1], p[2]};
}

}  // namespace

EDEN_TEST("A.tiles.border_match", "A", "numeric",
          "Tile borders match at equal levels (bitwise heights) and morph onto coarser neighbours, across cube edges and corners") {
    const WorldSampler& ws = *ctx.env.sampler;
    Rng r(ctx.env.runSeed ^ 0xB0BDE5ull);
    std::vector<TileKey> keys;
    int nRandom = ctx.env.quick ? 24 : 60;
    for (int q = 0; q < nRandom; ++q) {
        int lvl = q < 6 ? q : r.range(1, kMaxTileLevel);
        keys.push_back(tileAt(normalize(DVec3{r.normal(), r.normal(), r.normal()}), lvl));
    }
    // tiles on cube edges and corners
    for (int q = 0; q < 12; ++q) {
        int f = q % 6, lvl = r.range(2, kMaxTileLevel);
        uint32_t n = 1u << lvl;
        TileKey k;
        k.face = uint8_t(f);
        k.level = uint8_t(lvl);
        k.x = (q & 1) ? n - 1 : 0;
        k.y = (q & 2) ? n - 1 : uint32_t(r.next() % n);
        keys.push_back(k);
        k.y = (q & 4) ? n - 1 : 0;  // corner tile
        keys.push_back(k);
    }
    std::atomic<int> sameChecked{0}, sameMismatch{0}, unmatched{0}, morphChecked{0}, morphBad{0};
    std::mutex mu;
    double maxPosGap = 0, maxMorphGap = 0;
    std::vector<std::string> msgs;
    parallelFor(0, int64_t(keys.size()), [&](int64_t qi) {
        const TileKey k = keys[size_t(qi)];
        auto T = generateTile(ws, k);
        auto ev = edgeVerts(k);
        double localMaxGap = 0, localMorph = 0;
        for (int e = 0; e < 4; ++e) {
            TileKey nk = tileNeighbor(k, e);
            if (nk == k) continue;
            auto N = generateTile(ws, nk);
            auto nev = edgeVerts(nk);
            for (auto& v : ev) {
                // only vertices on edge e of T
                int i = v.idx % kTileGrid, j = v.idx / kTileGrid;
                bool onEdge = (e == 0 && i == 0) || (e == 1 && i == kTileSegs) || (e == 2 && j == 0) || (e == 3 && j == kTileSegs);
                if (!onEdge) continue;
                const EdgeVert* match = nullptr;
                for (auto& w : nev)
                    if (w.dir.x == v.dir.x && w.dir.y == v.dir.y && w.dir.z == v.dir.z) {
                        match = &w;
                        break;
                    }
                if (!match) {
                    unmatched++;
                    continue;
                }
                sameChecked++;
                if (T->elevation[size_t(v.idx)] != N->elevation[size_t(match->idx)]) sameMismatch++;
                double gap = length(vpos(*T, v.idx, false) - vpos(*N, match->idx, false));
                localMaxGap = std::max(localMaxGap, gap / std::max(1.0, k.approxEdgeMeters()));
            }
        }
        // coarser neighbour on each edge: morphed (parent) positions lie on the coarse tile's edge
        if (k.level >= 1) {
            for (int e = 0; e < 4; ++e) {
                TileKey ck = tileAt(tileEdgeProbe(k, e), k.level - 1);
                if (ck == k.parent()) continue;
                auto C = generateTile(ws, ck);
                // coarse edge polyline: all of its edge vertices
                auto cev = edgeVerts(ck);
                for (auto& v : ev) {
                    int i = v.idx % kTileGrid, j = v.idx / kTileGrid;
                    bool onEdge = (e == 0 && i == 0) || (e == 1 && i == kTileSegs) || (e == 2 && j == 0) || (e == 3 && j == kTileSegs);
                    if (!onEdge) continue;
                    DVec3 p = vpos(*T, v.idx, true);
                    // nearest coarse segment
                    double best = 1e30;
                    for (size_t a = 0; a < cev.size(); ++a) {
                        DVec3 A = vpos(*C, cev[a].idx, false);
                        int ai = cev[a].idx % kTileGrid, aj = cev[a].idx / kTileGrid;
                        for (int dd = 0; dd < 2; ++dd) {
                            int bi = ai + (dd == 0), bj = aj + (dd == 1);
                            if (bi > kTileSegs || bj > kTileSegs) continue;
                            bool bOnEdge = bi == 0 || bj == 0 || bi == kTileSegs || bj == kTileSegs;
                            if (!bOnEdge) continue;
                            DVec3 B = vpos(*C, bj * kTileGrid + bi, false);
                            DVec3 ab = B - A;
                            double t = std::clamp(dot(p - A, ab) / std::max(dot(ab, ab), 1e-30), 0.0, 1.0);
                            best = std::min(best, length(A + ab * t - p));
                        }
                    }
                    morphChecked++;
                    double tol = 2e-6 * ck.approxEdgeMeters() + 2e-3;
                    if (best > tol) morphBad++;
                    localMorph = std::max(localMorph, best);
                }
            }
        }
        std::lock_guard<std::mutex> lk(mu);
        maxPosGap = std::max(maxPosGap, localMaxGap);
        maxMorphGap = std::max(maxMorphGap, localMorph);
    });
    ctx.metric("tilesChecked", double(keys.size()));
    ctx.metric("sameLevelVertexPairs", sameChecked.load());
    ctx.metric("sameLevelHeightMismatches", sameMismatch.load());
    ctx.metric("unmatchedEdgeDirections", unmatched.load());
    ctx.metric("maxSameLevelGapRelEdge", maxPosGap);
    ctx.metric("coarserNeighbourVertices", morphChecked.load());
    ctx.metric("coarserNeighbourGaps", morphBad.load());
    ctx.metric("maxMorphGapM", maxMorphGap);
    ctx.check(unmatched.load() == 0, "every edge vertex direction is bitwise identical in the neighbour tile (incl. cube edges)");
    ctx.check(sameChecked.load() > 1000 && sameMismatch.load() == 0, "equal-level border heights bitwise identical");
    ctx.check(maxPosGap < 1e-6, "equal-level border positions agree within float precision");
    ctx.check(morphChecked.load() > 500 && morphBad.load() == 0, "morphed borders lie on the coarser neighbour's edge");
}

// ----------------------------------------------------------------------------------------------
EDEN_TEST("A.tiles.shuffled_stability", "A", "numeric",
          "Heights are identical after shuffled, multi-threaded load / evict / disk-cache / revisit cycles") {
    const WorldSampler& ws = *ctx.env.sampler;
    Rng r(ctx.env.runSeed ^ 0x5AFF1Eull);
    std::vector<TileKey> keys;
    int n = ctx.env.quick ? 40 : 96;
    for (int q = 0; q < n; ++q) {
        int lvl = q < 8 ? q : r.range(6, kMaxTileLevel);
        keys.push_back(tileAt(normalize(DVec3{r.normal(), r.normal(), r.normal()}), lvl));
    }
    keys.push_back(tileAt({0, 0, 1}, 12));
    keys.push_back(tileAt(faceToDir(0, 1.0, 1.0), 14));
    // reference: sequential, natural order
    std::vector<std::shared_ptr<TileMesh>> ref(keys.size());
    for (size_t i = 0; i < keys.size(); ++i) ref[i] = generateTile(ws, keys[i]);
    auto same = [](const TileMesh& a, const TileMesh& b) {
        return a.terrain.size() == b.terrain.size() && a.water.size() == b.water.size() &&
               std::memcmp(a.terrain.data(), b.terrain.data(), a.terrain.size() * sizeof(TerrainVertex)) == 0 &&
               (a.water.empty() || std::memcmp(a.water.data(), b.water.data(), a.water.size() * sizeof(WaterVertex)) == 0) &&
               a.contentHash == b.contentHash;
    };
    int mismatch = 0, cycles = 0;
    for (int cycle = 0; cycle < 3; ++cycle) {
        std::vector<size_t> order(keys.size());
        std::iota(order.begin(), order.end(), 0);
        for (size_t i = order.size(); i > 1; --i) std::swap(order[i - 1], order[size_t(r.next() % i)]);
        std::vector<std::shared_ptr<TileMesh>> got(keys.size());
        parallelFor(0, int64_t(order.size()), [&](int64_t q) { got[order[size_t(q)]] = generateTile(ws, keys[order[size_t(q)]]); }, 3 + cycle, 1);
        for (size_t i = 0; i < keys.size(); ++i) mismatch += !same(*ref[i], *got[i]);
        cycles++;
    }
    ctx.check(mismatch == 0, fmt("shuffled multi-threaded regeneration identical (%d mismatches)", mismatch));
    // through the streamer with its disk cache: load, evict everything, revisit in another order
    std::string dir = ctx.env.cacheDir + "/stability-" + hex64(ctx.env.runSeed);
    std::filesystem::remove_all(dir);
    HeadlessGpuBackend gpu;
    StreamingConfig cfg;
    cfg.diskCacheDir = dir;
    cfg.workers = 2;
    int diskMismatch = 0, revisitMismatch = 0;
    {
        TileStreamer st(ws, gpu, cfg, 0xC0FFEEull ^ ctx.env.runSeed);
        for (size_t i = 0; i < keys.size(); ++i) {
            auto m = st.fetchNow(keys[i]);
            diskMismatch += !same(*ref[i], *m);
        }
        st.dropAll(false);
        std::vector<size_t> order(keys.size());
        std::iota(order.begin(), order.end(), 0);
        std::reverse(order.begin(), order.end());
        for (size_t i : order) {
            auto m = st.fetchNow(keys[i]);
            revisitMismatch += !same(*ref[i], *m);
            ctx.check(m->fromDiskCache, "revisited tile comes back from the disk cache");
        }
        ctx.metric("diskHits", double(st.stats().diskHits));
    }
    // a different content key must not reuse the cache
    {
        TileStreamer st(ws, gpu, cfg, 0xBADC0DEull);
        auto m = st.fetchNow(keys[0]);
        ctx.check(!m->fromDiskCache, "a different content key (seed/version) does not reuse cached tiles");
    }
    std::filesystem::remove_all(dir);
    ctx.metric("tiles", double(keys.size()));
    ctx.metric("shuffleCycles", cycles);
    ctx.metric("diskRoundTripMismatches", diskMismatch);
    ctx.metric("revisitMismatches", revisitMismatch);
    ctx.check(diskMismatch == 0, "disk-cache write/read identical");
    ctx.check(revisitMismatch == 0, "evict + revisit identical");
}

// ----------------------------------------------------------------------------------------------
namespace {

// Regions are indexed by RegionId; pick a random land point inside a region (unfixed coordinates).
bool randomLandPointIn(const WorldSampler& ws, Rng& r, int region, GeoCoord& out, int tries = 200000) {
    const Atlas& a = ws.atlas();
    for (int t = 0; t < tries; ++t) {
        DVec3 d = normalize(DVec3{r.normal(), r.normal(), r.normal()});
        int64_t c = a.cellAt(d);
        if (!(a.flags[size_t(c)] & kFlagLand) || a.region[size_t(c)] != region) continue;
        if (a.coastDist[size_t(c)] < 30.0) continue;
        SurfaceSample s = ws.sample(d, SampleDetail::Ground);
        if (s.waterDepth > 0) continue;
        out = pcpfToGeo(d * kPlanetRadius);
        return true;
    }
    return false;
}

struct FrameCheck {
    int holes = 0, rays = 0, overlaps = 0, emptyFrames = 0;
};

// Cast rays through the viewport; every ray that hits the sea-level sphere must land in a drawn tile.
void checkCoverage(TileStreamer& st, const WorldSampler& ws, const ViewCamera& cam, FrameCheck& fc) {
    const auto& dl = st.drawList();
    if (dl.empty()) {
        fc.emptyFrames++;
        return;
    }
    std::unordered_set<uint64_t> drawn;
    for (auto& d : dl) drawn.insert(d.key.packed());
    for (auto& d : dl) {
        TileKey p = d.key;
        while (p.level > 0) {
            p = p.parent();
            if (drawn.count(p.packed())) {
                fc.overlaps++;
                break;
            }
        }
    }
    DVec3 f = normalize(cam.forward), rgt = normalize(cross(f, cam.up)), u = cross(rgt, f);
    double ty = std::tan(cam.fovY * 0.5), tx = ty * cam.aspect;
    for (int y = 0; y < 12; ++y)
        for (int x = 0; x < 20; ++x) {
            double sx = (x + 0.5) / 20 * 2 - 1, sy = (y + 0.5) / 12 * 2 - 1;
            DVec3 dir = normalize(f + rgt * (sx * tx) + u * (sy * ty));
            // first intersection with the visible surface: start from the sea-level sphere, then
            // re-intersect with the sphere through the sampled surface height (fixed point)
            auto sphereHit = [&](double radius, double& tOut) {
                double b = dot(cam.position, dir), c = dot(cam.position, cam.position) - radius * radius;
                double disc = b * b - c;
                if (disc < 0) return false;
                tOut = -b - std::sqrt(disc);
                return tOut >= 0;
            };
            double t;
            if (!sphereHit(kPlanetRadius, t)) continue;
            // Visible surface along the ray, sampled with the band limit the drawn tiles have at that
            // distance (a smoother surface would put close-range hits in tiles whose real geometry is
            // out of view).
            auto surfaceAt = [&](const DVec3& d, double tt) {
                SampleOptions so;
                so.minWavelength = std::clamp(tt * 0.0015, 1.0, 2000.0);
                so.structures = false;
                so.classify = false;
                SurfaceSample s = ws.sampleTerrain(d, so);
                return s.waterDepth > 0 && std::isfinite(s.waterSurface) ? std::max(s.elevation, s.waterSurface) : s.elevation;
            };
            auto gapAt = [&](double tt, DVec3& d) {  // ray height above the surface at distance tt
                DVec3 p = cam.position + dir * tt;
                double r = length(p);
                d = p / r;
                return (r - kPlanetRadius) - surfaceAt(d, tt);
            };
            // cheap fixed-point iteration first (exact on gentle terrain) ...
            DVec3 hit = normalize(cam.position + dir * t);
            bool lost = false;
            for (int it = 0; it < 6; ++it) {
                double h = surfaceAt(hit, t);
                if (!sphereHit(kPlanetRadius + h, t)) {
                    lost = true;
                    break;
                }
                hit = normalize(cam.position + dir * t);
            }
            DVec3 hd;
            if (lost || std::fabs(gapAt(t, hd)) > 0.5 + 0.002 * t) {
                // ... and a conservative march with bisection where it did not converge (rough terrain
                // near the camera): steps never exceed the gap divided by a slope bound.
                double t0 = 0.25;
                DVec3 d0;
                double g0 = gapAt(t0, d0);
                if (g0 <= 0) continue;  // camera at or below the surface here
                bool found = false;
                for (int i = 0; i < 600 && t0 < 4.0e6; ++i) {
                    double t1 = t0 + std::max(0.25, g0 / 2.6);
                    DVec3 d1;
                    double g1 = gapAt(t1, d1);
                    if (g1 <= 0) {
                        for (int b = 0; b < 24; ++b) {
                            double tm = 0.5 * (t0 + t1);
                            DVec3 dm;
                            if (gapAt(tm, dm) > 0) t0 = tm;
                            else t1 = tm;
                        }
                        t = t1;
                        hit = normalize(cam.position + dir * t);
                        found = true;
                        break;
                    }
                    t0 = t1;
                    g0 = g1;
                }
                if (!found) continue;  // grazing ray that leaves without hitting the surface
            }
            fc.rays++;
            bool covered = false;
            for (int lv = 0; lv <= kMaxTileLevel && !covered; ++lv) covered = drawn.count(tileAt(hit, lv).packed()) != 0;
            if (!covered) {
                fc.holes++;
                if (fc.holes <= 3 && std::getenv("EDEN_DEBUG_HOLES")) {
                    GeoCoord g = pcpfToGeo(hit * kPlanetRadius);
                    GeoCoord c = pcpfToGeo(cam.position);
                    std::fprintf(stderr, "HOLE ray(%d,%d) hit (%.5f,%.5f) cam (%.5f,%.5f,%.0f)\n", x, y, g.latDeg, g.lonDeg, c.latDeg,
                                 c.lonDeg, c.elevation);
                    for (int lv = 0; lv <= 19; ++lv) std::fprintf(stderr, "   %s\n", st.debugTile(tileAt(hit, lv), cam).c_str());
                    TileKey k19 = tileAt(hit, kMaxTileLevel);
                    for (int lv = kMaxTileLevel; lv >= 0; --lv) {
                        TileKey kk = tileAt(hit, lv);
                        auto m = st.resident(kk);
                        if (!m) continue;
                        DVec3 hp = cam.position + dir * t;
                        DVec3 rc = m->boundCenter - cam.position;
                        DVec3 f2 = normalize(cam.forward), r2 = normalize(cross(f2, cam.up)), u2 = cross(r2, f2);
                        std::fprintf(stderr, "   L%d mesh: hit-to-boundCenter %.2f m vs radius %.2f m; t %.2f m; elev range %.1f..%.1f; "
                                     "bound centre in cam frame (r %.2f, u %.2f, f %.2f)\n",
                                     lv, length(hp - m->boundCenter), m->boundRadius, t, m->minElevation, m->maxElevation,
                                     dot(rc, r2), dot(rc, u2), dot(rc, f2));
                        break;
                    }
                    (void)k19;
                }
            }
        }
}

void paceFrame(std::chrono::steady_clock::time_point& next) {
    next += std::chrono::microseconds(16667);
    auto now = std::chrono::steady_clock::now();
    if (next > now) std::this_thread::sleep_until(next);
    else next = now;
}

}  // namespace

EDEN_TEST("A.streaming.descents", "A", "numeric",
          "Three continuous orbit-to-ground descents across regions (one from a cold cache), no holes, settles at ground detail") {
    const WorldSampler& ws = *ctx.env.sampler;
    Rng r(ctx.env.runSeed ^ 0xDE5CE47ull);
    // three different regions, random points inside each (unfixed coordinates)
    const int regions[] = {int(RegionId::Vesper), int(RegionId::Orison), int(RegionId::Tarn), int(RegionId::Kesh), int(RegionId::Morrow)};
    std::vector<int> pick = {0, 1, 2, 3, 4};
    for (size_t i = pick.size(); i > 1; --i) std::swap(pick[i - 1], pick[size_t(r.next() % i)]);
    std::string cache = ctx.env.cacheDir + "/descents-" + hex64(ctx.env.runSeed);
    std::filesystem::remove_all(cache);
    HeadlessGpuBackend gpu;
    StreamingConfig cfg;
    cfg.diskCacheDir = cache;
    StreamingStats last;
    std::string summary = "[";
    int ok = 0;
    for (int dsc = 0; dsc < 3; ++dsc) {
        int region = regions[pick[size_t(dsc)]];
        GeoCoord target;
        if (!ctx.check(randomLandPointIn(ws, r, region, target), fmt("found a land target in region %d", region))) continue;
        GeoCoord from = destinationPoint(target.latDeg, target.lonDeg, r.uniform(0, 360), r.uniform(1.5e6, 3.5e6));
        DescentPath path;
        path.from = from;
        path.to = target;
        path.groundAtTarget = surfaceHeightAt(ws, unitFromLatLon(target.latDeg, target.lonDeg));
        bool cold = dsc == 0;
        if (cold) std::filesystem::remove_all(cache);  // disk cold for the first descent
        bool cacheEmptyAtStart = !std::filesystem::exists(cache);
        TileStreamer st(ws, gpu, cfg, 0xD15C0ull ^ ctx.env.runSeed);  // fresh streamer each descent: RAM cold
        auto t0 = std::chrono::steady_clock::now();
        st.preloadRoots();
        int frames = ctx.env.quick ? 420 : 900;  // 7 s / 15 s at 60 Hz
        FrameCheck fc;
        auto next = std::chrono::steady_clock::now();
        int maxLevelSeen = 0;
        for (int f = 0; f <= frames; ++f) {
            double t = double(f) / frames;
            ViewCamera cam = toViewCamera(path.at(t), 60 * kDegToRad, 16.0 / 9.0, 1080);
            st.update(cam);
            if (f % 5 == 0) checkCoverage(st, ws, cam, fc);
            maxLevelSeen = std::max(maxLevelSeen, st.stats().maxLevelDrawn);
            paceFrame(next);
        }
        // hold the final ground view until the streamer settles
        ViewCamera fin = toViewCamera(path.at(1.0), 60 * kDegToRad, 16.0 / 9.0, 1080);
        auto tHold = std::chrono::steady_clock::now();
        int holdFrames = 0;
        do {
            st.update(fin);
            if (holdFrames % 10 == 0) checkCoverage(st, ws, fin, fc);
            ++holdFrames;
            paceFrame(next);
        } while ((holdFrames < 10 || !st.stats().settled) && secondsSince(tHold) < 90.0);
        double settle = secondsSince(tHold);
        for (int f = 0; f < 3; ++f) st.update(fin);
        checkCoverage(st, ws, fin, fc);
        const StreamingStats& s = st.stats();
        GeoCoord tg = target;
        double total = secondsSince(t0);
        ctx.note(fmt("descent %d (%s cache) region %d -> (%.4f, %.4f): %d frames, settle %.2f s, max level %d, drawn %d, "
                     "latency p50 %.0f ms p95 %.0f ms, generated %llu, disk hits %llu, holes %d/%d rays, CPU %s, GPU %s",
                     dsc, cold ? "cold" : "warm-disk", region, tg.latDeg, tg.lonDeg, frames, settle, s.maxLevelDrawn, s.drawn,
                     s.latency.p50, s.latency.p95, (unsigned long long)s.generated, (unsigned long long)s.diskHits, fc.holes,
                     fc.rays, fmtBytes(double(s.peakCpuBytes)).c_str(), fmtBytes(double(s.peakGpuBytes)).c_str()));
        summary += fmt("%s{\"region\": %d, \"lat\": %.5f, \"lon\": %.5f, \"cold\": %s, \"frames\": %d, \"settleSeconds\": %.3f, "
                       "\"totalSeconds\": %.3f, \"maxLevel\": %d, \"drawn\": %d, \"latencyP50ms\": %.1f, \"latencyP95ms\": %.1f, "
                       "\"latencyMaxMs\": %.1f, \"generated\": %llu, \"diskHits\": %llu, \"holes\": %d, \"rays\": %d, "
                       "\"overlaps\": %d, \"peakCpuBytes\": %zu, \"peakGpuBytes\": %zu, \"genMsMean\": %.2f}",
                       dsc ? ", " : "", region, tg.latDeg, tg.lonDeg, cold ? "true" : "false", frames, settle, total,
                       s.maxLevelDrawn, s.drawn, s.latency.p50, s.latency.p95, s.latency.max,
                       (unsigned long long)s.generated, (unsigned long long)s.diskHits, fc.holes, fc.rays, fc.overlaps,
                       s.peakCpuBytes, s.peakGpuBytes, s.genMsMean);
        bool good = true;
        good &= ctx.check(fc.emptyFrames == 0, fmt("descent %d: no empty frames", dsc));
        good &= ctx.check(fc.overlaps == 0, fmt("descent %d: no overlapping tiles", dsc));
        good &= ctx.check(fc.rays > 1000 && fc.holes == 0, fmt("descent %d: no holes (%d of %d rays uncovered)", dsc, fc.holes, fc.rays));
        good &= ctx.check(s.settled, fmt("descent %d: settled at the final view (%.1f s)", dsc, settle));
        good &= ctx.check(s.maxLevelDrawn >= 17, fmt("descent %d: ground-level tiles drawn (max level %d)", dsc, s.maxLevelDrawn));
        if (!cold) good &= ctx.check(s.diskHits > 0, fmt("descent %d: warm descent reuses the disk cache", dsc));
        else good &= ctx.check(cacheEmptyAtStart && s.generated > 0, "cold descent started from an empty disk cache and generated its tiles");
        ok += good;
        last = s;
    }
    std::filesystem::remove_all(cache);
    ctx.metricRaw("descents", summary + "]");
    ctx.check(ok == 3, "three descents completed");
}

// ----------------------------------------------------------------------------------------------
EDEN_TEST("A.streaming.long_run_memory", "A", "numeric",
          "Long multi-location run keeps resident memory bounded and revisited tiles identical") {
    const WorldSampler& ws = *ctx.env.sampler;
    Rng r(ctx.env.runSeed ^ 0x10C6ull);
    HeadlessGpuBackend gpu;
    StreamingConfig cfg;
    cfg.cpuBudgetBytes = size_t(160) << 20;
    cfg.gpuBudgetBytes = size_t(112) << 20;
    std::string cache = ctx.env.cacheDir + "/longrun-" + hex64(ctx.env.runSeed);
    std::filesystem::remove_all(cache);
    cfg.diskCacheDir = cache;
    cfg.diskBudgetBytes = size_t(1536) << 20;
    TileStreamer st(ws, gpu, cfg, 0x10C6ull ^ ctx.env.runSeed);
    st.preloadRoots();
    TourPath tour;
    tour.secondsPerStop = ctx.env.quick ? 9.0 : 14.0;
    int stops = ctx.env.quick ? 5 : 8;
    const int regionsAll[] = {int(RegionId::Vesper), int(RegionId::Orison), int(RegionId::Tarn), int(RegionId::Kesh),
                              int(RegionId::Morrow), int(RegionId::Aster)};
    for (int i = 0; i < stops; ++i) {
        GeoCoord g;
        if (!randomLandPointIn(ws, r, regionsAll[i % 6], g)) continue;
        TourStop s;
        s.where = g;
        s.ground = surfaceHeightAt(ws, unitFromLatLon(g.latDeg, g.lonDeg));
        tour.stops.push_back(s);
    }
    double dur = tour.duration();
    int frames = int(dur * 60.0);
    std::vector<double> rss, cpu, gpuB, tsec;
    auto next = std::chrono::steady_clock::now();
    auto t0 = next;
    size_t overBudgetFrames = 0;
    // reference view at the first stop (revisited at the end)
    auto refView = toViewCamera(tour.at(tour.secondsPerStop * 0.36), 60 * kDegToRad, 16.0 / 9.0, 1080);
    std::unordered_map<uint64_t, uint64_t> refHashes;
    for (int f = 0; f < frames; ++f) {
        double sec = f / 60.0;
        ViewCamera cam = toViewCamera(tour.at(sec), 60 * kDegToRad, 16.0 / 9.0, 1080);
        st.update(cam);
        if (f == int(tour.secondsPerStop * 0.36 * 60)) {
            // hold the reference view until it settles, record what is drawn, then continue
            auto tRef = std::chrono::steady_clock::now();
            int held = 0;
            do {
                st.update(refView);
                paceFrame(next);
            } while ((++held < 10 || !st.stats().settled) && secondsSince(tRef) < 60.0);
            for (int k = 0; k < 3; ++k) st.update(refView);
            for (auto& d : st.drawList()) refHashes[d.key.packed()] = d.mesh->contentHash;
        }
        if (st.stats().cpuBytes > cfg.cpuBudgetBytes + (size_t(48) << 20)) overBudgetFrames++;
        if (f % 30 == 0) {
            rss.push_back(double(processRssBytes()));
            cpu.push_back(double(st.stats().cpuBytes));
            gpuB.push_back(double(st.stats().gpuBytes));
            tsec.push_back(secondsSince(t0));
        }
        paceFrame(next);
    }
    // revisit the reference view, settle, compare content hashes of tiles drawn both times
    auto tHold = std::chrono::steady_clock::now();
    int held = 0;
    do {
        st.update(refView);
        paceFrame(next);
    } while ((++held < 10 || !st.stats().settled) && secondsSince(tHold) < 60.0);
    for (int k = 0; k < 3; ++k) st.update(refView);
    int compared = 0, differ = 0;
    for (auto& d : st.drawList()) {
        auto it = refHashes.find(d.key.packed());
        if (it == refHashes.end()) continue;
        compared++;
        differ += it->second != d.mesh->contentHash;
    }
    const StreamingStats& s = st.stats();
    size_t third = rss.size() / 3;
    double firstPeak = 0, lastPeak = 0;
    for (size_t i = 0; i < rss.size(); ++i) {
        if (i < third * 2) firstPeak = std::max(firstPeak, rss[i]);
        else lastPeak = std::max(lastPeak, rss[i]);
    }
    ctx.metric("frames", frames);
    ctx.metric("stops", double(tour.stops.size()));
    ctx.metric("seconds", secondsSince(t0));
    ctx.metric("cpuBudgetBytes", double(cfg.cpuBudgetBytes));
    ctx.metric("gpuBudgetBytes", double(cfg.gpuBudgetBytes));
    ctx.metric("peakCpuBytes", double(s.peakCpuBytes));
    ctx.metric("peakGpuBytes", double(s.peakGpuBytes));
    ctx.metric("evictedCpu", double(s.evictedCpu));
    ctx.metric("evictedGpu", double(s.evictedGpu));
    ctx.metric("generated", double(s.generated));
    ctx.metric("diskHits", double(s.diskHits));
    ctx.metric("entries", s.entries);
    ctx.metric("rssPeakFirstTwoThirds", firstPeak);
    ctx.metric("rssPeakLastThird", lastPeak);
    ctx.metric("latencyP50ms", s.latency.p50);
    ctx.metric("latencyP95ms", s.latency.p95);
    ctx.metric("latencyMaxMs", s.latency.max);
    ctx.metric("revisitCompared", compared);
    ctx.metric("revisitDiffer", differ);
    ctx.metricRaw("rssSeries", jsonArray(rss));
    ctx.metricRaw("cpuBytesSeries", jsonArray(cpu));
    ctx.metricRaw("gpuBytesSeries", jsonArray(gpuB));
    ctx.metricRaw("timeSeries", jsonArray(tsec));
    ctx.check(tour.stops.size() >= 5, "tour visits at least five locations");
    ctx.check(s.evictedCpu > 0, "eviction exercised (CPU budget reached)");
    ctx.check(overBudgetFrames == 0, fmt("CPU-resident tiles stay within budget + 48 MiB (%zu frames over)", overBudgetFrames));
    ctx.check(s.peakGpuBytes <= cfg.gpuBudgetBytes + (size_t(48) << 20), "GPU-resident tiles stay within budget + 48 MiB");
    ctx.check(lastPeak <= firstPeak * 1.10 + double(size_t(32) << 20),
              fmt("process RSS bounded: last third peak %s vs earlier peak %s", fmtBytes(lastPeak).c_str(), fmtBytes(firstPeak).c_str()));
    ctx.metric("referenceTiles", double(refHashes.size()));
    ctx.check(refHashes.size() > 20 && compared * 2 >= int(refHashes.size()) && differ == 0,
              fmt("revisited view: %d of %zu reference tiles drawn again, %d differ", compared, refHashes.size(), differ));
    std::filesystem::remove_all(cache);
}
