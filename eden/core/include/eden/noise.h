// Deterministic, position-stable hashing and noise. Every value is a pure function of position and
// seed (no tables built at runtime, no traversal-order dependence), so tiles generated in any order,
// at any subdivision, on any thread produce identical results.
#pragma once
#include <cmath>
#include <cstdint>

#include "eden/planet.h"

namespace eden {

inline uint64_t mix64(uint64_t z) {
    z += 0x9e3779b97f4a7c15ULL;
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
    return z ^ (z >> 31);
}
inline uint64_t hashCombine(uint64_t a, uint64_t b) { return mix64(a ^ (b + 0x9e3779b97f4a7c15ULL + (a << 6) + (a >> 2))); }
inline uint64_t hash3i(int64_t x, int64_t y, int64_t z, uint64_t seed) {
    uint64_t h = mix64(seed ^ 0x51ed270b0a1e2d3bULL);
    h = mix64(h ^ uint64_t(x));
    h = mix64(h ^ uint64_t(y) * 0x9e3779b97f4a7c15ULL);
    h = mix64(h ^ uint64_t(z) * 0xc2b2ae3d27d4eb4fULL);
    return h;
}
inline uint64_t hashString(const char* s) {
    uint64_t h = 1469598103934665603ULL;
    while (*s) { h ^= uint8_t(*s++); h *= 1099511628211ULL; }
    return mix64(h);
}
inline double hashToUnit(uint64_t h) { return double(h >> 11) * (1.0 / 9007199254740992.0); }  // [0,1)
inline double hashToSigned(uint64_t h) { return hashToUnit(h) * 2.0 - 1.0; }

// Small deterministic RNG (splitmix64 stream) for generation that iterates in a fixed order.
struct Rng {
    uint64_t state;
    explicit Rng(uint64_t seed) : state(mix64(seed ^ 0x2545F4914F6CDD1DULL)) {}
    uint64_t next() { state += 0x9e3779b97f4a7c15ULL; return mix64(state); }
    double uniform() { return hashToUnit(next()); }
    double uniform(double a, double b) { return a + (b - a) * uniform(); }
    int range(int lo, int hiInclusive) { return lo + int(next() % uint64_t(hiInclusive - lo + 1)); }
    double normal() {
        double u1 = std::fmax(uniform(), 1e-300), u2 = uniform();
        return std::sqrt(-2.0 * std::log(u1)) * std::cos(2.0 * kPi * u2);
    }
};

// Improved-Perlin style gradient noise, output roughly in [-1, 1].
double gradientNoise3(double x, double y, double z, uint64_t seed);
// Value noise in [-1, 1] (cheaper, used for masks).
double valueNoise3(double x, double y, double z, uint64_t seed);

// Fractal sums over a unit direction scaled to the reference sphere (wavelength in metres).
struct FbmParams {
    double baseWavelength = 1.0e6;
    int octaves = 6;
    double lacunarity = 2.0;
    double gain = 0.5;
};
double fbmSphere(const DVec3& unitDir, const FbmParams& p, uint64_t seed);
double ridgedSphere(const DVec3& unitDir, const FbmParams& p, uint64_t seed);  // [0, ~1]

inline double smoothstep(double e0, double e1, double x) {
    double t = (x - e0) / (e1 - e0);
    t = t < 0 ? 0 : (t > 1 ? 1 : t);
    return t * t * (3 - 2 * t);
}
inline double clamp01(double x) { return x < 0 ? 0 : (x > 1 ? 1 : x); }
inline double lerpd(double a, double b, double t) { return a + (b - a) * t; }

}  // namespace eden
