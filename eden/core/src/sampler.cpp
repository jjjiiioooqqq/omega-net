#include "eden/sampler.h"

#include <algorithm>
#include <cmath>

#include "eden/noise.h"
#include "eden/structures.h"

namespace eden {

namespace {
constexpr double kShoreBandKm = 3.5;   // shoreline stays within this distance of the atlas coast
constexpr double kShoreReachKm = 60.0; // bounds are evaluated only this close to the coast
inline double softMinK(double a, double b, double k) {
    double m = std::min(a, b);
    return m - k * std::log1p(std::exp(-std::fabs(a - b) / k));
}
inline double softMaxK(double a, double b, double k) {
    double m = std::max(a, b);
    return m + k * std::log1p(std::exp(-std::fabs(a - b) / k));
}
}  // namespace


const char* waterKindName(WaterKind w) {
    switch (w) {
        case WaterKind::Ocean: return "ocean";
        case WaterKind::Lake: return "lake";
        case WaterKind::River: return "river";
        case WaterKind::SaltPan: return "salt pan";
        default: return "none";
    }
}
const char* structureKindName(StructureKind s) {
    switch (s) {
        case StructureKind::Road: return "road";
        case StructureKind::Street: return "street";
        case StructureKind::Bridge: return "bridge";
        case StructureKind::Building: return "building";
        case StructureKind::Pier: return "pier";
        case StructureKind::Plaza: return "plaza";
        case StructureKind::Ferry: return "ferry";
        default: return "none";
    }
}

SampleOptions SampleOptions::forDetail(SampleDetail d) {
    SampleOptions o;
    switch (d) {
        case SampleDetail::Overview:
            o.minWavelength = 60000.0;
            o.structures = false;
            o.slopeStep = 0;
            break;
        case SampleDetail::Regional:
            o.minWavelength = 2000.0;
            o.structures = false;
            o.slopeStep = 800.0;
            break;
        case SampleDetail::Ground:
            o.minWavelength = 1.0;
            o.structures = true;
            o.slopeStep = 3.0;
            break;
    }
    return o;
}

WorldSampler::WorldSampler(const Atlas& atlas, const SettlementIndex* s) : atlas_(atlas), settlements_(s) {
    uint64_t S = atlas.params.seed;
    sDetail_ = hashCombine(S, hashString("detail"));
    sRidge_ = hashCombine(S, hashString("detail.ridge"));
    sShore_ = hashCombine(S, hashString("shore"));
    sMeander_ = hashCombine(S, hashString("meander"));
    sJitter_ = hashCombine(S, hashString("jitter"));
    sTerr_ = hashCombine(S, hashString("terrace"));
    const EdenLayout& L = edenLayout();
    for (int64_t c = 0; c < atlas.grid.count(); ++c) {
        if (!(atlas.flags[size_t(c)] & kFlagSink)) continue;
        int16_t b = atlas.basin[size_t(c)];
        SinkInfo si;
        si.dir = atlas.grid.cellDir(c);
        si.floorM = atlas.sample(si.dir).elevation();
        si.panLevel = si.floorM + 2.0;
        si.radiusRad = (b >= 0 ? L.basins[size_t(b)].radiusKm : 150.0) * 1000.0 / kPlanetRadius;
        si.terraced = b >= 0 && L.basins[size_t(b)].terraced;
        sinks_.push_back(si);
    }
    for (auto& cr : L.craters)
        craters_.push_back({unitFromLatLon(cr.center.lat, cr.center.lon), cr.radiusKm * 1000.0, cr.rimM, cr.floorDepthM});
}

double WorldSampler::detail(const DVec3& d, const FieldSample& f, double minWl) const {
    const double Ea = f.elevation();
    const double rough = f.v[CubeField::Roughness];
    double A;
    if (Ea > 0)
        A = 22.0 + 60.0 * rough + 620.0 * rough * rough;
    else
        A = 6.0 + 170.0 * rough * smoothstep(-150.0, -1800.0, Ea);
    A *= std::clamp(std::fabs(Ea) / 45.0, 0.07, 1.0);
    const double l0 = 24000.0;
    const double ratio = 0.574349;  // 0.5^0.8 (Hurst-like falloff per octave)
    const double px = d.x * kPlanetRadius, py = d.y * kPlanetRadius, pz = d.z * kPlanetRadius;
    const double ridgeMix = smoothstep(0.3, 0.8, rough);
    double sum = 0, wl = l0, amp = A;
    for (int o = 0; o < 22; ++o) {
        if (wl < 0.5 * minWl) break;
        double fade = std::clamp((wl - 0.5 * minWl) / (0.5 * minWl), 0.0, 1.0);
        double inv = 1.0 / wl;
        double n = gradientNoise3(px * inv, py * inv, pz * inv, sDetail_ + uint64_t(o) * 0x9E3779B97F4A7C15ULL);
        if (o < 6 && ridgeMix > 0) {
            double r = 1.0 - std::fabs(n);
            r = r * r * 2.0 - 0.75;
            n = n + (r - n) * ridgeMix;
        }
        sum += amp * n * fade;
        wl *= 0.5;
        amp *= ratio;
    }
    return sum;
}

WorldSampler::Natural WorldSampler::natural(const DVec3& d, double minWl, bool wantRiver) const {
    Natural N;
    N.field = atlas_.sample(d);
    const FieldSample& f = N.field;
    const double Ea = f.elevation();
    double E = Ea + detail(d, f, minWl);
    const double px = d.x * kPlanetRadius, py = d.y * kPlanetRadius, pz = d.z * kPlanetRadius;
    // fractal shoreline: bounded shift of the atlas coastline (a few km), never relocates continents
    if (std::fabs(Ea) < 60.0 && minWl < 24000.0) {
        double ws = std::exp(-(Ea / 15.0) * (Ea / 15.0));
        double sum = 0, wl = 24000.0, amp = 4.0;
        for (int o = 0; o < 6 && wl >= std::max(minWl, 700.0); ++o) {
            double inv = 1.0 / wl;
            sum += amp * gradientNoise3(px * inv, py * inv, pz * inv, sShore_ + uint64_t(o));
            wl *= 0.5;
            amp *= 0.62;
        }
        E += ws * sum;
    }
    // Keep the shoreline within a bounded band of the atlas coastline. The cubic B-spline elevation
    // field smooths across coast cells, so on its own its zero contour can drift up to one atlas cell
    // (~19 km) from the cooked land mask. Smooth one-sided bounds tied to the (noise-shifted) coast
    // distance pin the coast to +/- kShoreBandKm while the fractal detail stays free inside the band.
    {
        const double cd = f.v[CubeField::CoastDist];
        if (cd > -kShoreReachKm && cd < kShoreReachKm) {
            double shift = 0;
            {
                double wl = 24000.0, amp = 1.4;
                for (int o = 0; o < 4; ++o) {
                    double fade = std::clamp((wl - 0.5 * minWl) / (0.5 * minWl), 0.0, 1.0);
                    if (fade <= 0) break;
                    double inv = 1.0 / wl;
                    shift += amp * fade * gradientNoise3(px * inv, py * inv, pz * inv, sShore_ + 101u + uint64_t(o));
                    wl *= 0.5;
                    amp *= 0.55;
                }
            }
            double y = cd + shift;  // km inland (negative = offshore)
            const double B = kShoreBandKm;
            // offshore upper bound: 0 at -B, falling 1.6 m/km beyond, rising steeply toward the coast
            double x = -y;
            double ub = x >= B ? -1.6 * (x - B) : 3000.0 * ((B - x) / B) * ((B - x) / B);
            if (ub < 2600.0) E = softMinK(E, ub, 3.0);
            // inland lower bound: 0 at +B, rising 0.8 m/km to 25 km, then released (no effect inland)
            double lb;
            if (y <= B) lb = -3000.0 * ((B - y) / B) * ((B - y) / B);
            else if (y <= 25.0) lb = 0.8 * (y - B);
            else lb = 0.8 * (25.0 - B) - 60.0 * (y - 25.0);
            if (lb > -2600.0) E = softMaxK(E, lb, 3.0);
        }
    }
    // authored craters (any scale)
    for (auto& c : craters_) {
        double dm = centralAngle(d, c.dir) * kPlanetRadius;
        if (dm > 1.8 * c.radiusM) continue;
        double rr = (dm - c.radiusM) / (0.2 * c.radiusM);
        E += c.rimM * std::exp(-rr * rr) - c.floorM * smoothstep(0.95 * c.radiusM, 0.35 * c.radiusM, dm);
    }
    // stepped pluvial terraces in terraced endorheic basins
    if (f.v[CubeField::Endorheic] > 0.01) {
        for (auto& s : sinks_) {
            if (!s.terraced) continue;
            double a = centralAngle(d, s.dir);
            if (a > s.radiusRad) continue;
            const double step = 24.0;
            double h = E - s.floorM;
            if (h > 0 && h < step * 9) {
                double q = h / step;
                double fq = q - std::floor(q);
                double terr = s.floorM + step * (std::floor(q) + smoothstep(0.72, 1.0, fq));
                double w = smoothstep(s.radiusRad, 0.6 * s.radiusRad, a);
                E = E + (terr - E) * w;
            }
        }
    }
    N.riverSurface = std::numeric_limits<double>::quiet_NaN();
    N.riverDist = 1e9;
    N.riverWidth = 0;
    if (wantRiver && minWl < 6000.0 && !atlas_.riverArcs.empty()) {
        // meander warp (position-stable)
        DVec3 p{px, py, pz};
        double m1 = 1.0 / 900.0, m2 = 1.0 / 210.0;
        DVec3 wv{gradientNoise3(px * m1, py * m1, pz * m1, sMeander_) * 60.0 + gradientNoise3(px * m2, py * m2, pz * m2, sMeander_ + 5) * 14.0,
                 gradientNoise3(px * m1, py * m1, pz * m1, sMeander_ + 1) * 60.0 + gradientNoise3(px * m2, py * m2, pz * m2, sMeander_ + 6) * 14.0,
                 gradientNoise3(px * m1, py * m1, pz * m1, sMeander_ + 2) * 60.0 + gradientNoise3(px * m2, py * m2, pz * m2, sMeander_ + 7) * 14.0};
        DVec3 q = p + wv;
        int64_t cell = atlas_.cellAt(d);
        int face, ci, cj;
        atlas_.grid.decode(cell, face, ci, cj);
        uint32_t seen[48];
        int nseen = 0;
        double bestScore = 1e18;
        for (int dj = -1; dj <= 1; ++dj)
            for (int di = -1; di <= 1; ++di) {
                int64_t nc = atlas_.grid.neighbor(face, ci, cj, di, dj);
                for (uint32_t k = atlas_.riverCellStart[size_t(nc)]; k < atlas_.riverCellStart[size_t(nc) + 1]; ++k) {
                    uint32_t ai = atlas_.riverCellArcs[k];
                    bool dup = false;
                    for (int s = 0; s < nseen; ++s) dup |= seen[s] == ai;
                    if (dup || nseen >= 48) continue;
                    seen[nseen++] = ai;
                    const RiverArc& arc = atlas_.riverArcs[ai];
                    // closest point on the 6-segment chord polyline
                    double bestD2 = 1e30, bt = 0;
                    int bseg = 0;
                    for (int s = 0; s < 6; ++s) {
                        DVec3 a = arc.pts[s].dir * kPlanetRadius, b = arc.pts[s + 1].dir * kPlanetRadius;
                        DVec3 ab = b - a;
                        double L2 = dot(ab, ab);
                        double t = L2 > 0 ? std::clamp(dot(q - a, ab) / L2, 0.0, 1.0) : 0.0;
                        DVec3 c = a + ab * t;
                        double d2 = length2(q - c);
                        if (d2 < bestD2) {
                            bestD2 = d2;
                            bt = t;
                            bseg = s;
                        }
                    }
                    const RiverPoint &r0 = arc.pts[bseg], &r1 = arc.pts[bseg + 1];
                    double dist = std::sqrt(bestD2);
                    double w = r0.widthM + (r1.widthM - r0.widthM) * bt;
                    double depth = r0.depthM + (r1.depthM - r0.depthM) * bt;
                    double bed = r0.bedM + (r1.bedM - r0.bedM) * bt;
                    double w2 = 0.5 * w;
                    double surface = std::max(bed + depth, kSeaLevel + 0.05);
                    double vs = 0.012 + 0.10 * f.v[CubeField::Roughness];
                    double prof;
                    if (dist < w2)
                        prof = bed + (depth + 0.4) * (dist / w2) * (dist / w2);
                    else
                        prof = surface + 0.4 + (dist - w2) * vs;
                    if (prof < E) E = prof;
                    double score = dist / std::max(w2, 1.0);
                    if (score < bestScore) {
                        bestScore = score;
                        N.riverDist = dist;
                        N.riverWidth = w;
                        if (dist < w2) N.riverSurface = surface;
                    }
                }
            }
        if (std::isfinite(N.riverSurface) && !(E < N.riverSurface)) N.riverSurface = std::numeric_limits<double>::quiet_NaN();
    }
    N.elevation = E;
    return N;
}

double WorldSampler::naturalElevation(const DVec3& dir, double minWl) const { return natural(dir, minWl, true).elevation; }

SurfaceSample WorldSampler::sampleTerrain(const DVec3& dirIn, const SampleOptions& opt) const {
    SurfaceSample s;
    DVec3 d = normalize(dirIn);
    s.dir = d;
    Natural N = natural(d, opt.minWavelength, true);
    const FieldSample& f = N.field;
    double E = N.elevation;
    s.atlasElevation = f.elevation();
    s.detailWavelength = opt.minWavelength;
    s.coastDistKm = f.v[CubeField::CoastDist];
    s.roughness = f.v[CubeField::Roughness];
    s.volcanic = f.v[CubeField::Volcanic];
    s.endorheic = f.v[CubeField::Endorheic];
    s.moisture = std::clamp(f.v[CubeField::Moisture], 0.0, 1.0);
    s.riverDistM = N.riverDist;
    int64_t cell = atlas_.cellAt(d);
    s.region = atlas_.region[size_t(cell)];
    if (s.region == 0 && E > 0) {
        // coastal fringe outside atlas land cells: inherit nearest land neighbour's region
        int face, i, j;
        atlas_.grid.decode(cell, face, i, j);
        for (int dj = -1; dj <= 1 && s.region == 0; ++dj)
            for (int di = -1; di <= 1 && s.region == 0; ++di)
                s.region = atlas_.region[size_t(atlas_.grid.neighbor(face, i, j, di, dj))];
    }
    // structures (grading + ids)
    if (settlements_) {
        s.settlementId = settlements_->membership(d);
        if (opt.structures && s.settlementId >= 0 && opt.minWavelength < 60.0) {
            StructureHit hit;
            if (settlements_->query(d, E, opt.minWavelength, hit)) {
                s.structureId = hit.structureId;
                s.structure = hit.kind;
                if (!hit.aboveGround) E = E + (hit.surfaceElevation - E) * hit.blend;
                s.material = hit.material;
            }
        }
    }
    s.elevation = E;
    // water classification
    double ws = std::numeric_limits<double>::quiet_NaN();
    WaterKind wk = WaterKind::None;
    if (std::isfinite(N.riverSurface) && E < N.riverSurface) {
        ws = N.riverSurface;
        wk = WaterKind::River;
    }
    {
        // lakes: own cell or any neighbour flagged lake
        int face, i, j;
        atlas_.grid.decode(cell, face, i, j);
        double best = std::numeric_limits<double>::quiet_NaN();
        bool landish = (atlas_.flags[size_t(cell)] & kFlagLand) != 0;
        if (landish) {
            for (int dj = -1; dj <= 1; ++dj)
                for (int di = -1; di <= 1; ++di) {
                    int64_t nc = (di || dj) ? atlas_.grid.neighbor(face, i, j, di, dj) : cell;
                    float L = atlas_.lakeLevel[size_t(nc)];
                    if (std::isfinite(L) && (!std::isfinite(best) || L > best)) best = L;
                }
        }
        if (std::isfinite(best) && E < best && (!std::isfinite(ws) || best > ws)) {
            ws = best;
            wk = WaterKind::Lake;
        }
    }
    if (s.endorheic > 0.01) {
        for (auto& sk : sinks_) {
            if (centralAngle(d, sk.dir) < 0.25 * sk.radiusRad && E < sk.panLevel && (!std::isfinite(ws) || sk.panLevel > ws)) {
                ws = sk.panLevel;
                wk = WaterKind::SaltPan;
            }
        }
    }
    if (E < kSeaLevel && (s.coastDistKm < kShoreBandKm + 3.0 || s.atlasElevation < 0) && s.endorheic < 0.5) {
        if (!std::isfinite(ws) || ws < kSeaLevel) {
            ws = kSeaLevel;
            wk = WaterKind::Ocean;
        }
    }
    if (std::isfinite(ws) && ws > E) {
        s.waterSurface = ws;
        s.waterDepth = ws - E;
        s.water = wk;
    } else {
        s.waterSurface = std::numeric_limits<double>::quiet_NaN();
        s.waterDepth = 0;
        s.water = WaterKind::None;
    }
    double latAbs;
    {
        GeoCoord g = pcpfToGeo(d * kPlanetRadius);
        s.latDeg = g.latDeg;
        s.lonDeg = g.lonDeg;
        latAbs = std::fabs(g.latDeg);
    }
    (void)latAbs;
    s.temperature = f.v[CubeField::Temperature] - 6.5 * std::max(0.0, E) / 1000.0;
    if (N.riverWidth > 0 && N.riverDist < 3.0 * N.riverWidth + 200.0) s.moisture = std::min(1.0, s.moisture + 0.25);
    return s;
}

void WorldSampler::classify(SurfaceSample& s, double slope) const {
    s.slope = slope;
    const double px = s.dir.x * kPlanetRadius, py = s.dir.y * kPlanetRadius, pz = s.dir.z * kPlanetRadius;
    // band-limited boundary jitter: no sub-sample frequencies (avoids speckle at coarse detail)
    double jit = 0;
    {
        double wl = 26000.0, amp = 0.55, norm = 0;
        for (int o = 0; o < 7; ++o) {
            if (wl < 2.0 * s.detailWavelength) break;
            jit += amp * valueNoise3(px / wl, py / wl, pz / wl, sJitter_ + uint64_t(o));
            norm += amp;
            wl *= 0.4;
            amp *= 0.6;
        }
        if (norm > 0) jit /= norm;
    }
    bool under = (s.water == WaterKind::Ocean && s.waterDepth > 0) || (s.water == WaterKind::Lake && s.waterDepth > 1.5);
    ClimateInputs ci{s.elevation, s.temperature, s.moisture, s.volcanic, s.coastDistKm, slope, s.latDeg,
                     s.endorheic, jit, under, s.waterDepth};
    s.biome = classifyBiome(ci);
    if (s.structure == StructureKind::None) {
        Material m = Material::Soil;
        if (under) {
            if (s.biome == Biome::ReefShallows) m = Material::Nacre;
            else if (s.waterDepth < 60.0) m = Material::Sand;
            else m = Material::Seabed;
        } else if (s.water == WaterKind::River || s.water == WaterKind::Lake) {
            m = Material::Mud;
        } else if (s.water == WaterKind::SaltPan) {
            m = Material::Salt;
        } else {
            switch (s.biome) {
                case Biome::PolarIce: m = slope > 0.9 ? Material::Rock : (s.temperature < -14 ? Material::Ice : Material::Snow); break;
                case Biome::Highlands: m = s.temperature < -1.5 + 1.5 * jit ? Material::Snow : (slope > 0.5 ? Material::Rock : Material::Soil); break;
                case Biome::Volcanic: m = Material::Basalt; break;
                case Biome::Saltglass: m = s.endorheic > 0.3 ? Material::Salt : Material::Sand; break;
                case Biome::Wetlands: m = Material::Mud; break;
                default: m = slope > 0.72 ? Material::Rock : Material::Soil; break;
            }
            if (s.coastDistKm < 8.0 && s.elevation < 3.0 && slope < 0.22 && s.biome != Biome::PolarIce) m = Material::Sand;
            if (s.riverDistM < 25.0 + 0.0) m = Material::Mud;
        }
        s.material = m;
    }
    double wet = 0;
    if (under || s.water != WaterKind::None) wet = 1.0;
    else {
        if (s.coastDistKm < 4.0 && s.elevation < 2.0) wet = std::max(wet, 1.0 - std::max(0.0, s.elevation) / 2.0);
        if (s.riverDistM < 40.0) wet = std::max(wet, 0.8);
        if (s.biome == Biome::Wetlands) wet = std::max(wet, 0.6);
        wet = std::max(wet, 0.25 * smoothstep(0.6, 1.0, s.moisture) * (1.0 - smoothstep(0.1, 0.4, slope)));
    }
    s.wetness = wet;
    const BiomeInfo& bi = biomeInfo(s.biome);
    double veg = bi.vegDensity * std::clamp(s.moisture * 1.5, 0.0, 1.0) * (1.0 - smoothstep(0.35, 0.85, slope));
    if (s.water != WaterKind::None || s.structure != StructureKind::None || s.material == Material::Sand ||
        s.material == Material::Snow || s.material == Material::Ice || s.material == Material::Salt)
        veg = 0;
    if (s.temperature < 0) veg *= 0.2;
    s.vegetation = veg;
}

SurfaceSample WorldSampler::sample(const DVec3& dirIn, const SampleOptions& opt) const {
    SurfaceSample s = sampleTerrain(dirIn, opt);
    if (!opt.classify) return s;
    double slope = 0;
    if (opt.slopeStep > 0) {
        EnuFrame fr = makeEnuFrameAt(s.dir * kPlanetRadius, s.lonDeg);
        double h = opt.slopeStep;
        SampleOptions o2 = opt;
        o2.classify = false;
        DVec3 de = normalize(s.dir * kPlanetRadius + fr.east * h);
        DVec3 dn = normalize(s.dir * kPlanetRadius + fr.north * h);
        double ee = sampleTerrain(de, o2).elevation, en = sampleTerrain(dn, o2).elevation;
        double gx = (ee - s.elevation) / h, gy = (en - s.elevation) / h;
        slope = std::sqrt(gx * gx + gy * gy);
    }
    classify(s, slope);
    return s;
}

SurfaceSample WorldSampler::sampleGeo(double lat, double lon, SampleDetail d) const {
    return sample(unitFromLatLon(lat, lon), d);
}

void surfaceColor(const SurfaceSample& s, float rgb[3]) {
    const BiomeInfo& bi = biomeInfo(s.biome);
    float mc[3];
    materialColor(s.material, mc);
    double vegW = std::clamp(s.vegetation / 6.0, 0.0, 1.0);
    double matW;
    switch (s.material) {
        case Material::Rock: case Material::Snow: case Material::Ice: case Material::Basalt: case Material::Salt:
        case Material::Sand: case Material::Asphalt: case Material::Concrete: case Material::Nacre:
            matW = 0.85;
            break;
        case Material::Mud: matW = 0.55; break;
        case Material::Seabed: matW = 0.6; break;
        default: matW = 0.30 * (1.0 - vegW); break;
    }
    for (int k = 0; k < 3; ++k) {
        double c = bi.color[k] * (1 - matW) + mc[k] * matW;
        c *= 1.0 - 0.38 * s.wetness * (s.waterDepth > 0 ? 0.0 : 1.0);
        rgb[k] = float(c);
    }
}

void mapColor(const SurfaceSample& s, float rgb[3]) {
    surfaceColor(s, rgb);
    if (s.waterDepth <= 0) return;
    double d = s.waterDepth;
    double t = clamp01(std::log10(1.0 + d) / 3.8);
    float water[3];
    if (s.water == WaterKind::River || s.water == WaterKind::Lake) {
        water[0] = 0.07f; water[1] = 0.27f; water[2] = 0.42f;
    } else if (s.water == WaterKind::SaltPan) {
        water[0] = 0.62f; water[1] = 0.70f; water[2] = 0.72f;
    } else {
        water[0] = float(0.09 * (1 - t) + 0.015 * t);
        water[1] = float(0.40 * (1 - t) + 0.045 * t);
        water[2] = float(0.47 * (1 - t) + 0.15 * t);
    }
    if (s.biome == Biome::SeaIce) { water[0] = 0.78f; water[1] = 0.84f; water[2] = 0.90f; }
    double a = clamp01(0.55 + 0.45 * t);
    for (int k = 0; k < 3; ++k) rgb[k] = float(rgb[k] * (1 - a) + water[k] * a);
}

}  // namespace eden
