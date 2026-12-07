#include "eden/trace.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "eden/noise.h"

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_NO_HDR
#define STBI_NO_LINEAR
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#endif
#include "stb_image.h"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

namespace eden {

const char* traceClassName(int c) {
    static const char* n[] = {"ocean", "bluegreen", "crimson", "marsh", "desert", "volcanic", "highland", "frost"};
    return (c >= 0 && c < kTraceClassCount) ? n[c] : "?";
}

namespace {

// Sea-level climate targets per traced class (bluegreen forest, crimson canopy, tidal marsh,
// silicate desert, volcanic belt, mineral highlands, frostland). They steer the bake's climate
// toward the map's biome families; the classifier still decides per sample.
const float kClassTemp[kTraceClassCount] = {0, 15.0f, 29.0f, 20.0f, 25.0f, 18.0f, 17.0f, -13.0f};
const float kClassMoist[kTraceClassCount] = {0, 0.62f, 0.68f, 0.90f, 0.20f, 0.42f, 0.48f, 0.55f};

bool readFile(const std::string& path, std::vector<uint8_t>& bytes) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    std::fseek(f, 0, SEEK_END);
    long n = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    bytes.resize(n > 0 ? size_t(n) : 0);
    bool ok = n > 0 && std::fread(bytes.data(), 1, bytes.size(), f) == bytes.size();
    std::fclose(f);
    return ok;
}

uint64_t fnv(const std::vector<uint8_t>& v) {
    uint64_t x = 0xCBF29CE484222325ULL;
    for (uint8_t b : v) x = (x ^ b) * 0x100000001B3ULL;
    return x;
}

const char* kTraceFiles[4] = {"landness.png", "class.png", "relief.png", "region.png"};

bool loadGray(const std::string& path, int& w, int& h, std::vector<uint8_t>& out, uint64_t& fileHash, std::string* err) {
    std::vector<uint8_t> bytes;
    if (!readFile(path, bytes)) {
        if (err) *err = "cannot read trace raster " + path;
        return false;
    }
    fileHash = fnv(bytes);
    int c = 0;
    unsigned char* p = stbi_load_from_memory(bytes.data(), int(bytes.size()), &w, &h, &c, 1);
    if (!p) {
        if (err) *err = "cannot read trace raster " + path + " (" + (stbi_failure_reason() ? stbi_failure_reason() : "?") + ")";
        return false;
    }
    out.assign(p, p + size_t(w) * size_t(h));
    stbi_image_free(p);
    return true;
}

// Separable box filter with longitude wrap and clamped rows.
void boxFilter(std::vector<float>& a, int w, int h, int r) {
    std::vector<float> tmp(a.size());
    const float inv = 1.0f / float(2 * r + 1);
    for (int y = 0; y < h; ++y) {
        const float* row = &a[size_t(y) * w];
        float s = 0;
        for (int k = -r; k <= r; ++k) s += row[((k % w) + w) % w];
        for (int x = 0; x < w; ++x) {
            tmp[size_t(y) * w + x] = s * inv;
            s += row[(x + r + 1) % w] - row[((x - r) % w + w) % w];
        }
    }
    for (int x = 0; x < w; ++x) {
        float s = 0;
        for (int k = -r; k <= r; ++k) s += tmp[size_t(std::clamp(k, 0, h - 1)) * w + x];
        for (int y = 0; y < h; ++y) {
            a[size_t(y) * w + x] = s * inv;
            s += tmp[size_t(std::clamp(y + r + 1, 0, h - 1)) * w + x] - tmp[size_t(std::clamp(y - r, 0, h - 1)) * w + x];
        }
    }
}

}  // namespace

bool loadConceptTrace(const std::string& dir, ConceptTrace& T, std::string* err) {
    T = ConceptTrace();
    int w[4] = {0, 0, 0, 0}, h[4] = {0, 0, 0, 0};
    uint64_t fh[4] = {0, 0, 0, 0};
    std::vector<uint8_t>* dst[4] = {&T.landness, &T.cls, &T.relief, &T.region};
    for (int i = 0; i < 4; ++i)
        if (!loadGray(dir + "/" + kTraceFiles[i], w[i], h[i], *dst[i], fh[i], err)) return false;
    for (int i = 1; i < 4; ++i)
        if (w[i] != w[0] || h[i] != h[0]) {
            if (err) *err = "trace rasters in " + dir + " differ in size";
            return false;
        }
    T.w = w[0];
    T.h = h[0];
    uint64_t hs = 0x7AC3ULL;
    for (uint64_t x : fh) hs = hashCombine(hs, x);
    T.hash = hs;
    for (auto& c : T.cls)
        if (c >= kTraceClassCount) c = kTraceOcean;

    // climate priors: box-filtered class shares (radius 5 texels ~ 0.9 deg)
    const size_t n = size_t(T.w) * T.h;
    std::vector<float> share[kTraceClassCount];
    for (int k = 0; k < kTraceClassCount; ++k) {
        share[k].assign(n, 0.f);
        for (size_t i = 0; i < n; ++i) share[k][i] = T.cls[i] == k ? 1.f : 0.f;
        boxFilter(share[k], T.w, T.h, 5);
    }
    T.landWeight.assign(n, 0.f);
    T.priorTemp.assign(n, 0.f);
    T.priorMoist.assign(n, 0.f);
    T.priorVolc.assign(n, 0.f);
    for (size_t i = 0; i < n; ++i) {
        float lw = 0, t = 0, m = 0;
        for (int k = 1; k < kTraceClassCount; ++k) {
            lw += share[k][i];
            t += share[k][i] * kClassTemp[k];
            m += share[k][i] * kClassMoist[k];
        }
        // premultiplied by the land share, so bilinear sampling never mixes in ocean texels
        T.landWeight[i] = std::min(1.f, lw);
        T.priorTemp[i] = t;
        T.priorMoist[i] = m;
        T.priorVolc[i] = std::min(1.f, 1.35f * share[kTraceVolcanic][i]);
    }
    return true;
}

namespace {
inline void texelCoords(const ConceptTrace& T, double latDeg, double lonDeg, double& x, double& y) {
    double lon = std::fmod(lonDeg + 180.0, 360.0);
    if (lon < 0) lon += 360.0;
    x = lon / 360.0 * T.w - 0.5;
    y = (90.0 - latDeg) / 180.0 * T.h - 0.5;
}
template <class V>
double bilinearT(const ConceptTrace& T, const V& a, double latDeg, double lonDeg, double scale) {
    double x, y;
    texelCoords(T, latDeg, lonDeg, x, y);
    int x0 = int(std::floor(x)), y0 = int(std::floor(y));
    double fx = x - x0, fy = y - y0;
    int x0w = ((x0 % T.w) + T.w) % T.w, x1w = (x0w + 1) % T.w;
    int y0c = std::clamp(y0, 0, T.h - 1), y1c = std::clamp(y0 + 1, 0, T.h - 1);
    auto at = [&](int xx, int yy) { return double(a[size_t(yy) * T.w + xx]); };
    return scale * ((at(x0w, y0c) * (1 - fx) + at(x1w, y0c) * fx) * (1 - fy) + (at(x0w, y1c) * (1 - fx) + at(x1w, y1c) * fx) * fy);
}
}  // namespace

double ConceptTrace::landnessAt(double latDeg, double lonDeg) const { return bilinearT(*this, landness, latDeg, lonDeg, 1.0 / 255.0); }
double ConceptTrace::reliefAt(double latDeg, double lonDeg) const { return bilinearT(*this, relief, latDeg, lonDeg, 1.0 / 255.0); }

int ConceptTrace::classAt(double latDeg, double lonDeg) const {
    double x, y;
    texelCoords(*this, latDeg, lonDeg, x, y);
    int xi = ((int(std::floor(x + 0.5)) % w) + w) % w, yi = std::clamp(int(std::floor(y + 0.5)), 0, h - 1);
    return cls[size_t(yi) * w + xi];
}

int ConceptTrace::regionNear(double latDeg, double lonDeg, int radius) const {
    double x, y;
    texelCoords(*this, latDeg, lonDeg, x, y);
    int xc = int(std::floor(x + 0.5)), yc = int(std::floor(y + 0.5));
    int best = 0;
    double bd = 1e18;
    for (int dy = -radius; dy <= radius; ++dy)
        for (int dx = -radius; dx <= radius; ++dx) {
            int yy = yc + dy;
            if (yy < 0 || yy >= h) continue;
            int xx = (((xc + dx) % w) + w) % w;
            int r = region[size_t(yy) * w + xx];
            if (!r) continue;
            double d = double(dx) * dx + double(dy) * dy;
            if (d < bd) {
                bd = d;
                best = r;
            }
        }
    return best;
}

void ConceptTrace::priors(double latDeg, double lonDeg, double& landW, double& temp, double& moist, double& volc) const {
    landW = bilinearT(*this, landWeight, latDeg, lonDeg, 1.0);
    double inv = landW > 1e-4 ? 1.0 / landW : 0.0;
    temp = bilinearT(*this, priorTemp, latDeg, lonDeg, 1.0) * inv;
    moist = bilinearT(*this, priorMoist, latDeg, lonDeg, 1.0) * inv;
    volc = bilinearT(*this, priorVolc, latDeg, lonDeg, 1.0);
}

uint64_t hashTraceFiles(const std::string& dir, bool* ok) {
    uint64_t hs = 0x7AC3ULL;
    for (const char* f : kTraceFiles) {
        std::vector<uint8_t> bytes;
        if (!readFile(dir + "/" + f, bytes)) {
            if (ok) *ok = false;
            return 0;
        }
        hs = hashCombine(hs, fnv(bytes));
    }
    if (ok) *ok = true;
    return hs;
}

}  // namespace eden
