// GLSL sources for the native host (GL 3.3 core). Positions arrive camera-relative (tile centre minus
// camera, computed in double on the CPU) so nothing loses precision near the viewer.
#pragma once

namespace eden::shaders {

// Shared atmosphere (single scattering, exponential Rayleigh + Mie layers). Eden's Rayleigh
// coefficients are shifted toward teal on purpose: an alien but plausible sky.
static const char* kCommon = R"GLSL(
const float PR = 6371000.0;
const float PRA = 6371000.0 + 80000.0;
const vec3 BETA_R = vec3(6.4e-6, 12.9e-6, 25.5e-6);
const float BETA_M = 1.4e-5;
const float HR = 8000.0;
const float HM = 1300.0;
const vec3 SUN_I = vec3(1.0, 0.96, 0.90) * 20.0;
uniform vec3 uCamPos;     // PCPF camera position (float precision is enough for the sky)
uniform vec3 uSunDir;
uniform float uExposure;

vec2 raySphere(vec3 ro, vec3 rd, float r) {
    float b = dot(ro, rd);
    float c = dot(ro, ro) - r * r;
    float d = b * b - c;
    if (d < 0.0) return vec2(1e20, -1e20);
    d = sqrt(d);
    return vec2(-b - d, -b + d);
}

// optical depth from a point at height h toward the sun (approximate Chapman function)
vec2 sunOptical(float h, float mu) {
    float x = max(mu + 0.12, 0.02);
    float am = 1.0 / (x + 0.15 * pow(max(93.885 - degrees(acos(clamp(mu, -1.0, 1.0))), 0.1), -1.253));
    am = min(am, 60.0);
    return vec2(HR * exp(-h / HR), HM * exp(-h / HM)) * am;
}

float phaseR(float mu) { return 0.0596831 * (1.0 + mu * mu); }
float phaseM(float mu) {
    const float g = 0.76;
    return 0.1193662 * (1.0 - g * g) * (1.0 + mu * mu) / ((2.0 + g * g) * pow(1.0 + g * g - 2.0 * g * mu, 1.5));
}

// in-scattered light and transmittance along ro + rd * [t0, t1]
void scatter(vec3 ro, vec3 rd, float t0, float t1, int n, out vec3 inscat, out vec3 trans) {
    float dt = (t1 - t0) / float(n);
    vec3 sumR = vec3(0.0), sumM = vec3(0.0);
    float odR = 0.0, odM = 0.0;
    for (int i = 0; i < 8; ++i) {
        if (i >= n) break;
        vec3 p = ro + rd * (t0 + (float(i) + 0.5) * dt);
        float r = length(p);
        float h = max(r - PR, 0.0);
        float dR = exp(-h / HR) * dt, dM = exp(-h / HM) * dt;
        odR += dR;
        odM += dM;
        float mu = dot(p / r, uSunDir);
        // planet shadow
        float horizon = -sqrt(max(0.0, 1.0 - (PR * PR) / (r * r)));
        if (mu < horizon - 0.02) continue;
        vec2 ls = sunOptical(h, mu);
        vec3 T = exp(-(BETA_R * (odR + ls.x) + BETA_M * 1.1 * (odM + ls.y)));
        float sh = smoothstep(horizon - 0.02, horizon + 0.02, mu);
        sumR += T * dR * sh;
        sumM += T * dM * sh;
    }
    float mu = dot(rd, uSunDir);
    inscat = SUN_I * (sumR * BETA_R * phaseR(mu) + sumM * BETA_M * phaseM(mu));
    trans = exp(-(BETA_R * odR + BETA_M * 1.1 * odM));
    // Multiple-scattering fill (cheap approximation): single scattering alone leaves long, near-
    // horizontal paths dark and reddened; real skies fill them with pale, nearly isotropic light.
    vec3 pm = ro + rd * (0.5 * (t0 + t1));
    float dayM = smoothstep(-0.12, 0.30, dot(pm / max(length(pm), 1.0), uSunDir));
    inscat += vec3(0.50, 0.66, 0.78) * 1.35 * dayM * (vec3(1.0) - trans);
}

vec3 tonemap(vec3 c) {
    c *= uExposure;
    // ACES fitted (Narkowicz)
    c = clamp((c * (2.51 * c + 0.03)) / (c * (2.43 * c + 0.59) + 0.14), 0.0, 1.0);
    return pow(c, vec3(1.0 / 2.2));
}

// aerial perspective for a surface point at camera-relative position rel
vec3 aerial(vec3 col, vec3 rel) {
    float d = length(rel);
    vec3 rd = rel / max(d, 1e-3);
    vec2 ta = raySphere(uCamPos, rd, PRA);
    float t0 = max(ta.x, 0.0), t1 = min(ta.y, d);
    if (t1 <= t0) return col;
    vec3 ins, tr;
    scatter(uCamPos, rd, t0, t1, d < 20000.0 ? 3 : 6, ins, tr);
    return col * tr + ins;
}

// periodic value noise (lattice wraps every 4096 m so camera-anchored coordinates stay continuous)
float hash13(vec3 p) {
    p = fract(p * 0.1031);
    p += dot(p, p.zyx + 31.32);
    return fract((p.x + p.y) * p.z);
}
float vnoise(vec3 x) {
    vec3 i = floor(x), f = fract(x);
    f = f * f * (3.0 - 2.0 * f);
    return mix(mix(mix(hash13(i), hash13(i + vec3(1, 0, 0)), f.x), mix(hash13(i + vec3(0, 1, 0)), hash13(i + vec3(1, 1, 0)), f.x), f.y),
               mix(mix(hash13(i + vec3(0, 0, 1)), hash13(i + vec3(1, 0, 1)), f.x), mix(hash13(i + vec3(0, 1, 1)), hash13(i + vec3(1, 1, 1)), f.x), f.y),
               f.z);
}
)GLSL";

static const char* kTerrainVS = R"GLSL(
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aParent;
layout(location = 2) in vec3 aNormal;
layout(location = 3) in vec4 aColor;
layout(location = 4) in uvec4 aInfo;   // flags, material, biome, structure
layout(location = 5) in float aElev;
uniform mat4 uViewProj;
uniform vec3 uOffset;
uniform uint uMorphMask;
out vec3 vRel;
out vec3 vNormal;
out vec4 vColor;
out float vElev;
out float vW;
out float vRad;
flat out uint vMat;
flat out uint vStruct;
flat out uint vBiome;
void main() {
    bool morph = (aInfo.x & uMorphMask) != 0u;
    vec3 p = morph ? aParent : aPos;
    vRel = uOffset + p;
    vRad = length(vRel + uCamPos);
    vNormal = aNormal;
    vColor = aColor;
    vElev = aElev;
    vMat = aInfo.y;
    vBiome = aInfo.z;
    vStruct = aInfo.w;
    gl_Position = uViewProj * vec4(vRel, 1.0);
    vW = gl_Position.w;
}
)GLSL";

static const char* kTerrainFS = R"GLSL(
in vec3 vRel;
in vec3 vNormal;
in vec4 vColor;
in float vElev;
in float vW;
in float vRad;
flat in uint vMat;
flat in uint vStruct;
flat in uint vBiome;
uniform vec3 uCamMod;      // camera position modulo 4096 m (continuous detail noise)
uniform float uLogC;
uniform int uOverlay;      // 0 none, 1 slope, 2 biome tint, 3 elevation bands
uniform vec4 uHighlight;   // xyz = camera-relative point, w = radius (m); 0 = off
out vec4 fragColor;
void main() {
    vec3 albedo = vColor.rgb * vColor.rgb;
    float wet = vColor.a;
    float d = length(vRel);
    // Far away, a flat triangle sags below the curved surface between its vertices (up to ~2 km on a
    // coarse tile); shade the point at the interpolated vertex radius instead of the chord.
    vec3 rel = vRel;
    if (d > 20000.0) rel = mix(vRel, normalize(vRel + uCamPos) * vRad - uCamPos, smoothstep(20000.0, 100000.0, d));
    vec3 N = normalize(vNormal);
    vec3 up = normalize(rel + uCamPos);
    // close-range detail: breaks up flat vertex colour (fades out with distance)
    float fadeD = 1.0 - smoothstep(60.0, 2500.0, d);
    if (fadeD > 0.0) {
        vec3 wp = vRel + uCamMod;
        float n1 = vnoise(wp * 0.35) - 0.5;
        float n2 = vnoise(wp * 2.1) - 0.5;
        float n3 = vnoise(wp * 9.0) - 0.5;
        float k = (n1 * 0.22 + n2 * 0.14 + n3 * 0.08) * fadeD;
        if (vMat == 9u || vMat == 10u) k *= 0.35;  // asphalt/concrete: subtler
        albedo *= 1.0 + k;
        // micro normal perturbation
        vec3 g = vec3(vnoise(wp * 1.3 + 17.0), vnoise(wp * 1.3 + 41.0), vnoise(wp * 1.3 + 73.0)) - 0.5;
        N = normalize(N + (g - up * dot(g, up)) * 0.35 * fadeD);
    }
    albedo *= mix(1.0, 0.6, wet * 0.7);
    float mu = dot(up, uSunDir);
    float h = max(length(rel + uCamPos) - PR, 0.0);
    vec2 so = sunOptical(h, mu);
    vec3 Tsun = exp(-(BETA_R * so.x + BETA_M * 1.1 * so.y));
    float day = smoothstep(-0.08, 0.12, mu);
    float ndl = max(dot(N, uSunDir), 0.0);
    vec3 sky = vec3(0.30, 0.42, 0.50) * (0.55 + 0.45 * dot(N, up)) * max(day, 0.015) * 1.4;
    vec3 col = albedo * (SUN_I * 0.16 * Tsun * ndl * day + sky);
    if (uOverlay == 1) {
        float slope = 1.0 - dot(N, up);
        col = mix(col, vec3(1.0, 0.2, 0.1) * 0.6, smoothstep(0.1, 0.4, slope) * 0.6);
    } else if (uOverlay == 3) {
        float band = fract(vElev / 250.0);
        col *= 0.75 + 0.5 * smoothstep(0.0, 0.03, band) * smoothstep(0.06, 0.03, band) + 0.25;
    }
    if (uHighlight.w > 0.0) {
        float r = length(vRel - uHighlight.xyz);
        float ring = smoothstep(uHighlight.w * 1.02, uHighlight.w, r) * smoothstep(uHighlight.w * 0.9, uHighlight.w * 0.98, r);
        col = mix(col, vec3(1.6, 1.2, 0.2), ring);
    }
    col = aerial(col, rel);
    fragColor = vec4(tonemap(col), 1.0);
#if LOG_DEPTH
    gl_FragDepth = log2(max(1e-6, 1.0 + vW)) * uLogC * 0.5;
#endif
}
)GLSL";

static const char* kWaterVS = R"GLSL(
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aParent;
layout(location = 2) in float aDepth;
layout(location = 3) in uvec2 aInfo;   // flags, kind
uniform mat4 uViewProj;
uniform vec3 uOffset;
uniform uint uMorphMask;
out vec3 vRel;
out float vDepth;
out float vW;
out float vRad;
flat out uint vKind;
void main() {
    bool morph = (aInfo.x & uMorphMask) != 0u;
    vec3 p = morph ? aParent : aPos;
    vRel = uOffset + p;
    vRad = length(vRel + uCamPos);
    vDepth = aDepth;
    vKind = aInfo.y;
    gl_Position = uViewProj * vec4(vRel, 1.0);
    vW = gl_Position.w;
}
)GLSL";

static const char* kWaterFS = R"GLSL(
in vec3 vRel;
in float vDepth;
in float vW;
in float vRad;
flat in uint vKind;
uniform vec3 uCamMod;
uniform vec3 uEast;
uniform vec3 uNorth;
uniform float uTime;
uniform float uLogC;
out vec4 fragColor;
void main() {
    if (vDepth <= 0.0) discard;
    float d = length(vRel);
    vec3 rel = vRel;
    if (d > 20000.0) rel = mix(vRel, normalize(vRel + uCamPos) * vRad - uCamPos, smoothstep(20000.0, 100000.0, d));
    vec3 v = vRel / max(d, 1e-3);
    vec3 up = normalize(rel + uCamPos);
    vec3 N = up;
    float fade = 1.0 - smoothstep(400.0, 9000.0, d);
    if (fade > 0.0 && vKind != 4u) {
        vec3 wp = vRel + uCamMod;
        vec2 uv = vec2(dot(wp, uEast), dot(wp, uNorth));
        vec2 g = vec2(0.0);
        const vec2 D0 = vec2(0.86, 0.51), D1 = vec2(-0.42, 0.91), D2 = vec2(0.17, -0.98), D3 = vec2(-0.93, -0.36);
        float k0 = 0.11, k1 = 0.23, k2 = 0.57, k3 = 1.31;
        g += D0 * k0 * 0.30 * cos(dot(D0, uv) * k0 - uTime * sqrt(9.8 * k0));
        g += D1 * k1 * 0.16 * cos(dot(D1, uv) * k1 - uTime * sqrt(9.8 * k1));
        g += D2 * k2 * 0.07 * cos(dot(D2, uv) * k2 - uTime * sqrt(9.8 * k2));
        g += D3 * k3 * 0.03 * cos(dot(D3, uv) * k3 - uTime * sqrt(9.8 * k3));
        float calm = vKind == 1u ? 1.0 : 0.35;  // ocean rougher than lakes and rivers
        N = normalize(up - (uEast * g.x + uNorth * g.y) * fade * calm);
    }
    vec3 deep = vec3(0.004, 0.030, 0.055), shallow = vec3(0.03, 0.22, 0.23);
    if (vKind == 3u) { deep = vec3(0.02, 0.05, 0.03); shallow = vec3(0.10, 0.16, 0.09); }  // river: turbid
    if (vKind == 2u) { deep = vec3(0.005, 0.035, 0.05); shallow = vec3(0.04, 0.20, 0.20); }
    float a = 1.0 - exp(-vDepth * 0.22);
    vec3 body = mix(shallow, deep, 1.0 - exp(-vDepth / 25.0));
    float mu = dot(up, uSunDir);
    float day = smoothstep(-0.08, 0.12, mu);
    float hgt = max(length(rel + uCamPos) - PR, 0.0);
    vec2 so = sunOptical(hgt, mu);
    vec3 Tsun = exp(-(BETA_R * so.x + BETA_M * 1.1 * so.y));
    vec3 light = SUN_I * 0.16 * Tsun * max(dot(N, uSunDir), 0.0) * day + vec3(0.30, 0.42, 0.50) * max(day, 0.015) * 1.4;
    vec3 col = body * light;
    float cosv = max(dot(N, -v), 0.0);
    float F = 0.02 + 0.98 * pow(1.0 - cosv, 5.0);
    vec3 r = reflect(v, N);
    float re = max(dot(r, up), 0.0);
    vec3 skyRef = mix(vec3(0.55, 0.70, 0.78), vec3(0.20, 0.38, 0.55), sqrt(re)) * max(day, 0.02) * 1.6;
    col = mix(col, skyRef, F);
    // seen from far away, a pixel covers many waves: the glint spreads out and dims
    float farW = smoothstep(20000.0, 2.0e6, d);
    float spec = pow(max(dot(r, uSunDir), 0.0), mix(600.0, 45.0, farW)) * mix(60.0, 1.6, farW) * day;
    col += SUN_I * 0.16 * Tsun * spec * (0.3 + 0.7 * fade);
    if (vKind == 4u) { col = vec3(0.85, 0.82, 0.78) * light * 0.9; a = 0.85; }  // salt pan brine
    float alpha = clamp(max(a, F), 0.12, 0.985);
    col = aerial(col, rel);
    fragColor = vec4(tonemap(col), alpha);
#if LOG_DEPTH
    gl_FragDepth = log2(max(1e-6, 1.0 + vW)) * uLogC * 0.5;
#endif
}
)GLSL";

static const char* kSkyVS = R"GLSL(
out vec2 vNdc;
void main() {
    vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2) * 2.0 - 1.0;
    vNdc = p;
    gl_Position = vec4(p, 0.0, 1.0);
}
)GLSL";

static const char* kSkyFS = R"GLSL(
in vec2 vNdc;
uniform vec3 uFwd;
uniform vec3 uRight;
uniform vec3 uUp;
uniform vec2 uTan;
out vec4 fragColor;
void main() {
    vec3 rd = normalize(uFwd + uRight * vNdc.x * uTan.x + uUp * vNdc.y * uTan.y);
    vec3 col = vec3(0.0);
    // stars
    vec3 c = floor(rd * 700.0);
    float hs = hash13(c);
    if (hs > 0.9975) col += vec3(0.6 + 0.4 * hash13(c + 7.0), 0.7, 0.8 + 0.2 * hash13(c + 3.0)) * (hs - 0.9975) * 400.0 * 0.02;
    // sun disc
    float sd = dot(rd, uSunDir);
    col += SUN_I * smoothstep(0.99995, 0.999985, sd) * 4.0;
    vec2 ta = raySphere(uCamPos, rd, PRA);
    if (ta.y > 0.0 && ta.x < ta.y) {
        float t0 = max(ta.x, 0.0), t1 = ta.y;
        vec2 tp = raySphere(uCamPos, rd, PR);
        if (tp.x > 0.0 && tp.x < t1) t1 = tp.x;
        vec3 ins, tr;
        scatter(uCamPos, rd, t0, t1, 8, ins, tr);
        col = col * tr + ins;
    }
    fragColor = vec4(tonemap(col), 1.0);
}
)GLSL";

// lines / points / markers in camera-relative coordinates, unlit
static const char* kLineVS = R"GLSL(
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec4 aColor;
uniform mat4 uViewProj;
uniform vec3 uOffset;
out vec4 vColor;
out float vW;
void main() {
    vColor = aColor;
    gl_Position = uViewProj * vec4(uOffset + aPos, 1.0);
    vW = gl_Position.w;
    gl_PointSize = 6.0;
}
)GLSL";

static const char* kLineFS = R"GLSL(
in vec4 vColor;
in float vW;
uniform float uLogC;
out vec4 fragColor;
void main() {
    fragColor = vColor;
#if LOG_DEPTH
    gl_FragDepth = log2(max(1e-6, 1.0 + vW)) * uLogC * 0.5;
#endif
}
)GLSL";

// lit instanced meshes (buildings, props, debris): per-instance transform in camera-relative space
static const char* kMeshVS = R"GLSL(
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNormal;
layout(location = 2) in vec4 iCol0;   // instance basis column 0 (xyz) + colour r
layout(location = 3) in vec4 iCol1;   // basis column 1 + colour g
layout(location = 4) in vec4 iCol2;   // basis column 2 + colour b
layout(location = 5) in vec4 iPos;    // camera-relative translation + flags
uniform mat4 uViewProj;
out vec3 vRel;
out vec3 vN;
out vec3 vCol;
out float vW;
void main() {
    mat3 B = mat3(iCol0.xyz, iCol1.xyz, iCol2.xyz);
    vRel = iPos.xyz + B * aPos;
    vN = normalize(B * aNormal);
    vCol = vec3(iCol0.w, iCol1.w, iCol2.w);
    gl_Position = uViewProj * vec4(vRel, 1.0);
    vW = gl_Position.w;
}
)GLSL";

static const char* kMeshFS = R"GLSL(
in vec3 vRel;
in vec3 vN;
in vec3 vCol;
in float vW;
uniform float uLogC;
out vec4 fragColor;
void main() {
    vec3 up = normalize(vRel + uCamPos);
    vec3 N = normalize(vN);
    float mu = dot(up, uSunDir);
    float day = smoothstep(-0.08, 0.12, mu);
    float h = max(length(vRel + uCamPos) - PR, 0.0);
    vec2 so = sunOptical(h, mu);
    vec3 Tsun = exp(-(BETA_R * so.x + BETA_M * 1.1 * so.y));
    vec3 albedo = vCol * vCol;
    vec3 sky = vec3(0.30, 0.42, 0.50) * (0.55 + 0.45 * dot(N, up)) * max(day, 0.015) * 1.4;
    vec3 col = albedo * (SUN_I * 0.16 * Tsun * max(dot(N, uSunDir), 0.0) * day + sky);
    col = aerial(col, vRel);
    fragColor = vec4(tonemap(col), 1.0);
#if LOG_DEPTH
    gl_FragDepth = log2(max(1e-6, 1.0 + vW)) * uLogC * 0.5;
#endif
}
)GLSL";

}  // namespace eden::shaders
