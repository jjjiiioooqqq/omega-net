// eden_cook: bakes the versioned coarse atlas into content/ and writes an overview image.
//   eden_cook [--out content] [--trace content/trace] [--seed N] [--res 512] [--overview overview.png] [--force]
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "eden/atlas.h"
#include "eden/biome.h"
#include "eden/content.h"
#include "eden/noise.h"
#include "eden/parallel.h"
#include "eden/sampler.h"

#define STB_IMAGE_WRITE_IMPLEMENTATION
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#endif
#include "stb_image_write.h"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

using namespace eden;

static void writeOverview(const WorldSampler& ws, const std::string& path, int W, int H) {
    std::vector<unsigned char> img(size_t(W) * H * 3);
    parallelFor(0, int64_t(W) * H, [&](int64_t q) {
        int x = int(q % W), y = int(q / W);
        double lon = -180.0 + (x + 0.5) * 360.0 / W;
        double lat = 90.0 - (y + 0.5) * 180.0 / H;
        DVec3 d = unitFromLatLon(lat, lon);
        SurfaceSample s = ws.sample(d, SampleDetail::Overview);
        float c[3];
        mapColor(s, c);
        // hillshade from a finite difference east/north
        double e = 0.25;
        double hE = ws.sample(unitFromLatLon(lat, lon + e), SampleDetail::Overview).elevation;
        double hN = ws.sample(unitFromLatLon(std::min(89.9, lat + e), lon), SampleDetail::Overview).elevation;
        double dx = (hE - std::max(s.elevation, -50.0)) / (e * 111000.0 * std::max(0.05, std::cos(lat * kDegToRad)));
        double dy = (hN - std::max(s.elevation, -50.0)) / (e * 111000.0);
        double shade = s.elevation > 0 ? std::clamp(1.0 - 18.0 * (dx * 0.7 + dy * 0.7), 0.55, 1.35) : 1.0;
        for (int k = 0; k < 3; ++k) {
            double v = std::pow(std::clamp(c[k] * shade, 0.0, 1.0), 1.0 / 2.2);
            img[size_t(q) * 3 + k] = (unsigned char)std::lround(v * 255.0);
        }
    });
    stbi_write_png(path.c_str(), W, H, 3, img.data(), W * 3);
}

int main(int argc, char** argv) {
    std::string out = "content", overview;
    AtlasParams p;
    bool force = false;
    std::string probe;  // "lat,lon;lat,lon;..." -> print the world query at each point
    int ow = 2048;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--out" && i + 1 < argc) out = argv[++i];
        else if (a == "--seed" && i + 1 < argc) p.seed = std::strtoull(argv[++i], nullptr, 0);
        else if (a == "--res" && i + 1 < argc) p.resolution = std::atoi(argv[++i]);
        else if (a == "--overview" && i + 1 < argc) overview = argv[++i];
        else if (a == "--overview-width" && i + 1 < argc) ow = std::atoi(argv[++i]);
        else if (a == "--force") force = true;
        else if (a == "--trace" && i + 1 < argc) p.traceDir = argv[++i];
        else if (a == "--probe" && i + 1 < argc) probe = argv[++i];
    }
    if (p.traceDir == AtlasParams().traceDir) p.traceDir = out + "/trace";
    std::string path = atlasPath(out, p);
    Atlas atlas;
    std::string log;
    if (force) {
        BakeReport rep;
        if (!bakeAtlas(p, atlas, &rep)) {
            std::fprintf(stderr, "%s\n", rep.log.c_str());
            return 1;
        }
        saveAtlas(atlas, path);
        log = rep.log + " -> " + path;
    } else {
        loadOrBakeAtlas(path, p, atlas, true, &log);
    }
    std::printf("%s\n", log.c_str());
    std::printf("land fraction %.1f%%, rivers catalogued %zu, river arcs %zu\n", atlas.landFraction * 100.0,
                atlas.majorRivers.size(), atlas.riverArcs.size());
    for (size_t i = 0; i < atlas.majorRivers.size() && i < 12; ++i) {
        const RiverInfo& r = atlas.majorRivers[i];
        std::printf("  %-22s %7.0f km  discharge %9.0f  -> %s\n", r.name.c_str(), r.lengthKm, r.discharge,
                    r.terminusName.c_str());
    }
    if (!probe.empty()) {
        WorldSampler ws(atlas);
        size_t pos = 0;
        while (pos < probe.size()) {
            size_t e = probe.find(';', pos);
            std::string item = probe.substr(pos, e == std::string::npos ? std::string::npos : e - pos);
            pos = e == std::string::npos ? probe.size() : e + 1;
            double la = 0, lo = 0;
            if (std::sscanf(item.c_str(), "%lf,%lf", &la, &lo) != 2) continue;
            SurfaceSample s = ws.sampleGeo(la, lo, SampleDetail::Ground);
            std::printf("probe %8.3f %9.3f  elev %8.1f m (atlas %7.1f)  water %-6s depth %7.1f m  biome %-18s region %-12s coast %7.1f km"
                        "  T %5.1f C  moist %.2f  endo %.2f  volc %.2f\n",
                        la, lo, s.elevation, s.atlasElevation, waterKindName(s.water), s.waterDepth, biomeInfo(s.biome).name,
                        regionName(s.region), s.coastDistKm, s.temperature, s.moisture, s.endorheic, s.volcanic);
        }
    }
    if (!overview.empty()) {
        WorldSampler ws(atlas);
        writeOverview(ws, overview, ow, ow / 2);
        std::printf("overview -> %s\n", overview.c_str());
    }
    return 0;
}
