#include "eden/noise.h"

namespace eden {

namespace {
inline double fade(double t) { return t * t * t * (t * (t * 6.0 - 15.0) + 10.0); }
inline double grad(uint64_t h, double x, double y, double z) {
    switch (h % 12u) {
        case 0: return x + y;
        case 1: return -x + y;
        case 2: return x - y;
        case 3: return -x - y;
        case 4: return x + z;
        case 5: return -x + z;
        case 6: return x - z;
        case 7: return -x - z;
        case 8: return y + z;
        case 9: return -y + z;
        case 10: return y - z;
        default: return -y - z;
    }
}
}  // namespace

double gradientNoise3(double x, double y, double z, uint64_t seed) {
    double fx = std::floor(x), fy = std::floor(y), fz = std::floor(z);
    int64_t ix = int64_t(fx), iy = int64_t(fy), iz = int64_t(fz);
    double dx = x - fx, dy = y - fy, dz = z - fz;
    double u = fade(dx), v = fade(dy), w = fade(dz);
    double n000 = grad(hash3i(ix, iy, iz, seed), dx, dy, dz);
    double n100 = grad(hash3i(ix + 1, iy, iz, seed), dx - 1, dy, dz);
    double n010 = grad(hash3i(ix, iy + 1, iz, seed), dx, dy - 1, dz);
    double n110 = grad(hash3i(ix + 1, iy + 1, iz, seed), dx - 1, dy - 1, dz);
    double n001 = grad(hash3i(ix, iy, iz + 1, seed), dx, dy, dz - 1);
    double n101 = grad(hash3i(ix + 1, iy, iz + 1, seed), dx - 1, dy, dz - 1);
    double n011 = grad(hash3i(ix, iy + 1, iz + 1, seed), dx, dy - 1, dz - 1);
    double n111 = grad(hash3i(ix + 1, iy + 1, iz + 1, seed), dx - 1, dy - 1, dz - 1);
    double x00 = lerpd(n000, n100, u), x10 = lerpd(n010, n110, u);
    double x01 = lerpd(n001, n101, u), x11 = lerpd(n011, n111, u);
    double y0 = lerpd(x00, x10, v), y1 = lerpd(x01, x11, v);
    return lerpd(y0, y1, w) * 0.97;  // keeps |n| <~ 1
}

double valueNoise3(double x, double y, double z, uint64_t seed) {
    double fx = std::floor(x), fy = std::floor(y), fz = std::floor(z);
    int64_t ix = int64_t(fx), iy = int64_t(fy), iz = int64_t(fz);
    double u = fade(x - fx), v = fade(y - fy), w = fade(z - fz);
    auto c = [&](int a, int b, int d) { return hashToSigned(hash3i(ix + a, iy + b, iz + d, seed)); };
    double x00 = lerpd(c(0, 0, 0), c(1, 0, 0), u), x10 = lerpd(c(0, 1, 0), c(1, 1, 0), u);
    double x01 = lerpd(c(0, 0, 1), c(1, 0, 1), u), x11 = lerpd(c(0, 1, 1), c(1, 1, 1), u);
    return lerpd(lerpd(x00, x10, v), lerpd(x01, x11, v), w);
}

double fbmSphere(const DVec3& d, const FbmParams& p, uint64_t seed) {
    double sum = 0, amp = 1, norm = 0, wl = p.baseWavelength;
    for (int o = 0; o < p.octaves; ++o) {
        double f = kPlanetRadius / wl;
        sum += amp * gradientNoise3(d.x * f, d.y * f, d.z * f, seed + uint64_t(o) * 0x632BE59BD9B4E019ULL);
        norm += amp;
        amp *= p.gain;
        wl /= p.lacunarity;
    }
    return sum / norm;
}

double ridgedSphere(const DVec3& d, const FbmParams& p, uint64_t seed) {
    double sum = 0, amp = 1, norm = 0, wl = p.baseWavelength, weight = 1;
    for (int o = 0; o < p.octaves; ++o) {
        double f = kPlanetRadius / wl;
        double n = 1.0 - std::fabs(gradientNoise3(d.x * f, d.y * f, d.z * f, seed + uint64_t(o) * 0x8CB92BA72F3D8DD7ULL));
        n *= n;
        n *= weight;
        weight = clamp01(n * 1.6);
        sum += amp * n;
        norm += amp;
        amp *= p.gain;
        wl /= p.lacunarity;
    }
    return sum / norm;
}

}  // namespace eden
