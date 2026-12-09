#!/usr/bin/env python3
"""Omega-class carrier: procedural Blender build of the reference concept ship.

Everything is generated from code, so the ship can be rebuilt, tweaked and
re-exported at will:

* a split "jaw" bow with a lit, recessed mouth,
* three glowing glass reactor cores held in heavy ring frames and struts,
* an armoured spine and keel, a boxy rear hull and a five-engine drum cluster,
* hanging radiator grilles, superstructure, antennas and greebles,
* weathered off-white plating with red stripes, hazard markings and windows.

The script also synthesises its own tileable PBR textures (so the look survives
the trip to Unreal), stages the reference shot (planet, stars, escort fighters,
lights) and exports game-ready FBX/GLB files plus a scene manifest that
``../unreal/import_omega_ship.py`` consumes.

Run it one of three ways::

    blender -b -P build_omega_ship.py -- --render --export
    python build_omega_ship.py --render --export      # after `pip install bpy`
    # or open it in Blender's Text Editor and press "Run Script" (build only)

Design units: the ship is ~95 units from bow tip to engine bells; ``--scale``
(default 4.0) converts that to metres on export, i.e. a ~380 m ship.
Axes: bow points +X, Z is up, port side is +Y (Unreal's +X forward).
"""

from __future__ import annotations

import argparse
import json
import math
import os
import random
import shutil
import sys
import time
import zlib

import bpy  # must precede bmesh/mathutils when running as the pip `bpy` module
import bmesh
import numpy as np
from mathutils import Matrix, Vector


# ----------------------------------------------------------------------------- paths & CLI

def _script_dir():
    try:
        path = os.path.dirname(os.path.abspath(__file__))
        if os.path.isdir(path):
            return path
    except NameError:
        pass
    return os.getcwd()


SCRIPT_DIR = _script_dir()
DEFAULT_OUT = os.path.normpath(os.path.join(SCRIPT_DIR, "..", "output"))


def parse_args():
    if "--" in sys.argv:
        argv = sys.argv[sys.argv.index("--") + 1:]
    elif bpy.app.background and sys.argv and sys.argv[0].endswith(".py"):
        argv = sys.argv[1:]          # `python build_omega_ship.py ...` with the bpy module
    else:
        argv = []                    # Blender UI "Run Script": build the scene only
    ap = argparse.ArgumentParser(description="Build the Omega-class carrier in Blender.")
    ap.add_argument("--out", default=DEFAULT_OUT, help="output folder (textures, renders, exports)")
    ap.add_argument("--render", action="store_true", help="render the hero shot")
    ap.add_argument("--preview", action="store_true", help="fast, low-resolution render settings")
    ap.add_argument("--views", action="store_true", help="also render review views from other angles")
    ap.add_argument("--export", action="store_true", help="export FBX + GLB + manifest for Unreal")
    ap.add_argument("--save-blend", action="store_true", help="save a self-contained .blend")
    ap.add_argument("--samples", type=int, default=None, help="Cycles samples override")
    ap.add_argument("--res", default=None, help="render resolution, e.g. 1920x1080")
    ap.add_argument("--scale", type=float, default=4.0, help="metres per design unit on export")
    ap.add_argument("--tex-size", type=int, default=2048, help="hull texture resolution")
    ap.add_argument("--seed", type=int, default=7, help="detail seed (plating, greebles, windows)")
    ap.add_argument("--no-env", action="store_true", help="skip planet, stars and fighters")
    ap.add_argument("--engines-on", action="store_true", help="light the engine bells")
    return ap.parse_args(argv)


# ----------------------------------------------------------------------------- small helpers

def clamp(v, a, b):
    return a if v < a else b if v > b else v


def lerp(a, b, t):
    return a + (b - a) * t


def smooth01(t):
    t = clamp(t, 0.0, 1.0)
    return t * t * (3.0 - 2.0 * t)


def seed_of(*parts):
    """Deterministic seed from any repr-able values (str hashing is salted per process)."""
    return zlib.crc32(repr(parts).encode()) & 0x7FFFFFFF


def rnd(*parts):
    return random.Random(seed_of(*parts)).random()


def interp_keys(keys, x):
    """Piecewise-linear interpolation of a list of (x, {param: value}) key stations."""
    if x <= keys[0][0]:
        return dict(keys[0][1])
    if x >= keys[-1][0]:
        return dict(keys[-1][1])
    for (x0, p0), (x1, p1) in zip(keys, keys[1:]):
        if x0 <= x <= x1:
            t = 0.0 if x1 == x0 else (x - x0) / (x1 - x0)
            return {k: p0[k] + (p1[k] - p0[k]) * t for k in p0}
    return dict(keys[-1][1])


def interp1(pairs, x):
    return interp_keys([(a, {"v": b}) for a, b in pairs], x)["v"]


def stations(key_xs, step, seed, jitter=0.22):
    """Key stations plus jittered intermediate stations roughly `step` apart."""
    xs = {round(x, 4) for x in key_xs}
    r = random.Random(seed)
    for a, b in zip(key_xs, key_xs[1:]):
        n = max(1, int(round((b - a) / step)))
        for i in range(1, n):
            xs.add(round(a + (b - a) * (i + r.uniform(-jitter, jitter)) / n, 4))
    return sorted(xs)


def frame_from(x_axis, up=(0.0, 0.0, 1.0)):
    """Right-handed rotation whose local X follows x_axis."""
    x = Vector(x_axis).normalized()
    upv = Vector(up)
    if abs(x.dot(upv.normalized())) > 0.97:
        upv = Vector((0.0, 1.0, 0.0)) if abs(x.y) < 0.9 else Vector((1.0, 0.0, 0.0))
    y = upv.cross(x).normalized()
    z = x.cross(y)
    return Matrix((x, y, z)).transposed()


def sock(sockets, identifier):
    for s in sockets:
        if s.identifier == identifier:
            return s
    raise KeyError(identifier)


# ----------------------------------------------------------------------------- textures

def _freqs(n):
    f = np.fft.fftfreq(n).astype(np.float32)
    return f[:, None], f[None, :]


def fbm(n, beta, rng, sx=1.0, sy=1.0):
    """Tileable fractal noise (white noise shaped to 1/f^beta), zero mean, unit std."""
    fy, fx = _freqs(n)
    f = np.sqrt((fx * sx) ** 2 + (fy * sy) ** 2)
    f[0, 0] = 1.0
    spec = np.fft.fft2(rng.standard_normal((n, n))) / f ** beta
    spec[0, 0] = 0.0
    out = np.real(np.fft.ifft2(spec))
    return ((out - out.mean()) / (out.std() + 1e-8)).astype(np.float32)


def blur(a, sigma):
    """Wrap-around Gaussian blur, so blurred maps stay tileable."""
    if sigma <= 0:
        return a
    fy, fx = _freqs(a.shape[0])
    g = np.exp(-2.0 * (math.pi * sigma) ** 2 * (fx ** 2 + fy ** 2))
    return np.real(np.fft.ifft2(np.fft.fft2(a) * g)).astype(np.float32)


def synth_hull_textures(n=2048, seed=11):
    """Tileable weathered armour-plate set: base colour (grey), ORM and OpenGL normal map.

    Rows of the returned arrays run bottom-to-top (Blender's pixel order).
    The base colour is near-neutral so materials tint it (white, red, grey, metal).
    """
    rng = np.random.default_rng(seed)
    q = max(8, n // 64)
    rects = []

    def split(x0, y0, x1, y1, depth):
        w, h = x1 - x0, y1 - y0
        can_x, can_y = w >= 4 * q, h >= 4 * q
        if depth <= 0 or not (can_x or can_y) or (depth <= 5 and rng.random() < 0.2):
            rects.append((x0, y0, x1, y1))
            return
        if can_x and (not can_y or w > 1.25 * h or (h <= 1.25 * w and rng.random() < 0.5)):
            s = x0 + q * int(rng.integers(2, w // q - 1))
            split(x0, y0, s, y1, depth - 1)
            split(s, y0, x1, y1, depth - 1)
        else:
            s = y0 + q * int(rng.integers(2, h // q - 1))
            split(x0, y0, x1, s, depth - 1)
            split(x0, s, x1, y1, depth - 1)

    split(0, 0, n, n, 9)

    height = np.zeros((n, n), np.float32)
    var = np.zeros((n, n), np.float32)
    seam = np.zeros((n, n), np.float32)
    bumps = np.zeros((n, n), np.float32)
    sw = max(2, n // 700)
    for (x0, y0, x1, y1) in rects:
        w, h = x1 - x0, y1 - y0
        height[y0:y1, x0:x1] += rng.normal(0.0, 0.08)
        var[y0:y1, x0:x1] += rng.normal(0.0, 0.065) - (0.12 if rng.random() < 0.08 else 0.0)
        seam[y0:y0 + sw, x0:x1] = 1.0
        seam[y0:y1, x0:x0 + sw] = 1.0
        roll = rng.random()
        if min(w, h) >= 6 * q and roll < 0.25:                      # inset access hatch
            m = int(q * rng.uniform(0.5, 1.1))
            a0, b0, a1, b1 = x0 + m, y0 + m, x1 - m, y1 - m
            t = max(1, sw - 1)
            for sl in ((slice(b0, b0 + t), slice(a0, a1)), (slice(b1 - t, b1), slice(a0, a1)),
                       (slice(b0, b1), slice(a0, a0 + t)), (slice(b0, b1), slice(a1 - t, a1))):
                seam[sl] = np.maximum(seam[sl], 0.85)
            height[b0:b1, a0:a1] -= 0.06
            for cx, cy in ((a0 + t + 4, b0 + t + 4), (a1 - t - 7, b0 + t + 4),
                           (a0 + t + 4, b1 - t - 7), (a1 - t - 7, b1 - t - 7)):
                bumps[cy:cy + 3, cx:cx + 3] = 1.0
        elif min(w, h) >= 3 * q and roll < 0.40:                    # vent slots
            count = int(rng.integers(4, 10))
            if w >= h:
                span = int(w * 0.6)
                start = x0 + (w - span) // 2
                ya, yb = y0 + h // 4, y1 - h // 4
                for i in range(count):
                    xx = start + int(i * span / count)
                    seam[ya:yb, xx:xx + sw] = np.maximum(seam[ya:yb, xx:xx + sw], 0.9)
            else:
                span = int(h * 0.6)
                start = y0 + (h - span) // 2
                xa, xb = x0 + w // 4, x1 - w // 4
                for i in range(count):
                    yy = start + int(i * span / count)
                    seam[yy:yy + sw, xa:xb] = np.maximum(seam[yy:yy + sw, xa:xb], 0.9)
        if rng.random() < 0.35:                                     # rivet row
            step = max(6, int(q * 0.7))
            for xx in range(x0 + step, x1 - step // 2, step):
                bumps[y0 + sw + 3:y0 + sw + 6, xx:xx + 3] = 1.0

    seam = np.clip(seam, 0.0, 1.0)
    height = height - blur(seam, 0.8) + 0.45 * blur(bumps, 0.7)

    big = fbm(n, 2.1, rng)
    mid = fbm(n, 1.5, rng)
    fine = fbm(n, 0.8, rng)
    streak = fbm(n, 1.7, rng, sx=1.0, sy=7.0)          # elongated along V (world-vertical on walls)
    seam_soft = blur(seam, n / 400.0)
    grime = (np.clip((big + 0.1) / 1.6, 0.0, 1.0) * 0.06
             + np.clip((streak - 0.1) / 1.6, 0.0, 1.0) * 0.30
             + np.clip((mid + 0.2) / 1.8, 0.0, 1.0) * 0.10
             + np.clip((fine - 0.6) / 1.5, 0.0, 1.0) * 0.18
             + np.clip(seam_soft * 1.6, 0.0, 1.0) * np.clip(0.55 + 0.45 * mid, 0.0, 1.0) * 0.45
             + np.clip(mid - 1.1, 0.0, 1.0) * 0.12)
    grime = np.clip(grime, 0.0, 0.9)
    chips = np.clip((fbm(n, 0.4, rng) - 2.2) * 2.0, 0.0, 1.0) * np.clip(seam_soft * 3.0, 0.0, 1.0)
    albedo = 0.86 * (1.0 + var) * (1.0 - grime) + 0.018 * fine
    albedo = albedo * (1.0 - 0.55 * blur(seam, 0.6)) + chips * 0.12
    albedo = np.clip(albedo, 0.03, 1.0)

    rough = np.clip(0.48 + 0.30 * grime + 0.18 * seam_soft + 0.04 * fine - chips * 0.2, 0.15, 1.0)
    ao = np.clip(1.0 - 0.65 * blur(seam, 1.2) - 0.1 * np.clip(-height, 0.0, 1.0), 0.0, 1.0)

    hx = (np.roll(height, -1, 1) - np.roll(height, 1, 1)) * 0.5
    hy = (np.roll(height, -1, 0) - np.roll(height, 1, 0)) * 0.5
    k = 3.0 * (n / 2048.0)
    nx, ny, nz = -hx * k, -hy * k, np.ones_like(height)
    ln = np.sqrt(nx * nx + ny * ny + nz * nz)
    normal = np.stack([nx / ln, ny / ln, nz / ln], -1) * 0.5 + 0.5

    base = np.repeat(albedo[..., None], 3, axis=2)
    orm = np.stack([ao, rough, np.ones_like(ao)], -1)
    return {"base": base, "orm": orm, "normal": normal}


def make_image(name, arr, non_color, folder):
    h, w = arr.shape[:2]
    old = bpy.data.images.get(name)
    if old:
        bpy.data.images.remove(old)
    img = bpy.data.images.new(name, width=w, height=h, alpha=False)
    img.colorspace_settings.name = "Non-Color" if non_color else "sRGB"
    rgba = np.ones((h, w, 4), np.float32)
    rgba[..., :3] = arr if arr.ndim == 3 else arr[..., None]
    img.pixels.foreach_set(rgba.ravel())
    saved = False
    if folder:
        try:
            os.makedirs(folder, exist_ok=True)
            img.filepath_raw = os.path.join(folder, name + ".png")
            img.file_format = "PNG"
            img.save()
            saved = True
        except Exception as exc:                       # read-only location etc.
            print(f"[omega] could not save {name}: {exc}")
    if not saved:
        img.pack()
    return img


def build_textures(folder, size, seed):
    t0 = time.time()
    maps = synth_hull_textures(size, seed)
    tex = {
        "base": make_image("T_OmegaHull_BaseColor", maps["base"], False, folder),
        "orm": make_image("T_OmegaHull_ORM", maps["orm"], True, folder),
        "normal": make_image("T_OmegaHull_Normal", maps["normal"], True, folder),
    }
    print(f"[omega] textures {size}px in {time.time() - t0:.1f}s")
    return tex


# ----------------------------------------------------------------------------- materials

MAT_SPECS = {
    # kind "pbr": tiled plate textures x tint.  metal: metallic factor.  nrm: normal strength
    "Hull_White_A": dict(kind="pbr", color=(0.43, 0.42, 0.40), metal=0.0, nrm=1.0),
    "Hull_White_B": dict(kind="pbr", color=(0.37, 0.362, 0.345), metal=0.0, nrm=1.0),
    "Hull_White_C": dict(kind="pbr", color=(0.30, 0.295, 0.28), metal=0.0, nrm=1.0),
    "Hull_Grey": dict(kind="pbr", color=(0.17, 0.17, 0.175), metal=0.1, nrm=0.9),
    "Hull_Red": dict(kind="pbr", color=(0.22, 0.065, 0.048), metal=0.0, nrm=0.9),
    "Paint_White": dict(kind="pbr", color=(0.70, 0.68, 0.64), metal=0.0, nrm=0.4),
    "Paint_Red": dict(kind="pbr", color=(0.36, 0.045, 0.03), metal=0.0, nrm=0.4),
    "Paint_Yellow": dict(kind="pbr", color=(0.80, 0.50, 0.04), metal=0.0, nrm=0.4),
    "Paint_Black": dict(kind="pbr", color=(0.02, 0.02, 0.02), metal=0.0, nrm=0.4),
    "Metal_Dark": dict(kind="pbr", color=(0.035, 0.037, 0.040), metal=0.75, nrm=0.7),
    "Metal_Mid": dict(kind="pbr", color=(0.10, 0.102, 0.108), metal=0.65, nrm=0.7),
    "Metal_Light": dict(kind="pbr", color=(0.30, 0.30, 0.31), metal=0.7, nrm=0.7),
    "Engine_Metal": dict(kind="pbr", color=(0.16, 0.16, 0.165), metal=0.6, nrm=0.8),
    "Seam": dict(kind="pbr", color=(0.02, 0.02, 0.022), metal=0.3, nrm=0.3),
    # kind "emit": emission colour x strength (strength is in Blender units, nits-ish)
    "Window_Warm": dict(kind="emit", color=(1.0, 0.68, 0.34), strength=4.5),
    "Window_Cool": dict(kind="emit", color=(0.80, 0.88, 1.0), strength=7.0),
    "Light_Cyan": dict(kind="emit", color=(0.20, 0.70, 1.0), strength=6.0, sample=True),
    "Light_Orange": dict(kind="emit", color=(1.0, 0.42, 0.10), strength=7.0),
    "Light_Red": dict(kind="emit", color=(1.0, 0.08, 0.04), strength=20.0),
    "Core_Rod": dict(kind="emit", color=(0.40, 0.74, 1.0), strength=2.6, sample=True),
    "Core_Rings": dict(kind="emit", color=(0.10, 0.40, 1.0), strength=1.2, sample=True),
    "Engine_Glow": dict(kind="emit", color=(0.55, 0.75, 1.0), strength=25.0),
    # kind "glass": transmissive shell with a faint self-glow
    "Core_Glass": dict(kind="glass", color=(0.45, 0.68, 1.0), emit=(0.10, 0.36, 1.0), strength=0.02),
}

PANEL_MATS = {"Hull_White_A", "Hull_White_B", "Hull_White_C", "Hull_Grey", "Hull_Red"}


class Materials:
    """Creates materials on demand.  Graphs stay glTF-exporter friendly
    (image texture x colour -> Principled), so the look carries into Unreal."""

    def __init__(self, tex):
        self.tex = tex
        self.cache = {}

    def get(self, name):
        if name in self.cache:
            return self.cache[name]
        spec = MAT_SPECS[name]
        mat = bpy.data.materials.get(name) or bpy.data.materials.new(name)
        mat.use_nodes = True
        nt = mat.node_tree
        nt.nodes.clear()
        out = nt.nodes.new("ShaderNodeOutputMaterial")
        out.location = (500, 0)
        bsdf = nt.nodes.new("ShaderNodeBsdfPrincipled")
        bsdf.location = (200, 0)
        nt.links.new(bsdf.outputs["BSDF"], out.inputs["Surface"])
        kind = spec["kind"]
        if kind == "pbr":
            self._pbr(nt, bsdf, spec)
        elif kind == "emit":
            bsdf.inputs["Base Color"].default_value = (0.0, 0.0, 0.0, 1.0)
            bsdf.inputs["Roughness"].default_value = 0.4
            bsdf.inputs["Emission Color"].default_value = (*spec["color"], 1.0)
            bsdf.inputs["Emission Strength"].default_value = spec["strength"]
        elif kind == "glass":
            bsdf.inputs["Base Color"].default_value = (*spec["color"], 1.0)
            bsdf.inputs["Roughness"].default_value = 0.02
            bsdf.inputs["IOR"].default_value = 1.45
            bsdf.inputs["Transmission Weight"].default_value = 1.0
            bsdf.inputs["Emission Color"].default_value = (*spec["emit"], 1.0)
            bsdf.inputs["Emission Strength"].default_value = spec["strength"]
        mat.diffuse_color = (*spec["color"], 1.0)
        try:   # tiny emitters (windows) only add noise if sampled as lights
            if kind == "emit":
                mat.cycles.emission_sampling = "AUTO" if spec.get("sample") else "NONE"
        except (AttributeError, TypeError):
            pass
        self.cache[name] = mat
        return mat

    def _pbr(self, nt, bsdf, spec):
        nodes, links = nt.nodes, nt.links
        base = nodes.new("ShaderNodeTexImage")
        base.image = self.tex["base"]
        base.location = (-700, 250)
        orm = nodes.new("ShaderNodeTexImage")
        orm.image = self.tex["orm"]
        orm.location = (-700, -50)
        nrm = nodes.new("ShaderNodeTexImage")
        nrm.image = self.tex["normal"]
        nrm.location = (-700, -350)
        mix = nodes.new("ShaderNodeMix")
        mix.data_type = "RGBA"
        mix.blend_type = "MULTIPLY"
        mix.location = (-300, 250)
        sock(mix.inputs, "Factor_Float").default_value = 1.0
        links.new(base.outputs["Color"], sock(mix.inputs, "A_Color"))
        sock(mix.inputs, "B_Color").default_value = (*spec["color"], 1.0)
        links.new(sock(mix.outputs, "Result_Color"), bsdf.inputs["Base Color"])
        sep = nodes.new("ShaderNodeSeparateColor")
        sep.location = (-300, -50)
        links.new(orm.outputs["Color"], sep.inputs["Color"])
        links.new(sep.outputs["Green"], bsdf.inputs["Roughness"])
        bsdf.inputs["Metallic"].default_value = spec.get("metal", 0.0)
        nm = nodes.new("ShaderNodeNormalMap")
        nm.location = (-300, -350)
        nm.inputs["Strength"].default_value = spec.get("nrm", 1.0)
        links.new(nrm.outputs["Color"], nm.inputs["Color"])
        links.new(nm.outputs["Normal"], bsdf.inputs["Normal"])


# ----------------------------------------------------------------------------- mesh builder

class MB:
    """Accumulates polygons (with material names) and turns them into one object."""

    def __init__(self, name):
        self.name = name
        self.V = []
        self.F = []
        self.M = []
        self.P = []

    # -- raw ------------------------------------------------------------------
    def v(self, p):
        self.V.append((float(p[0]), float(p[1]), float(p[2])))
        return len(self.V) - 1

    def face(self, ids, mat, panel=False):
        self.F.append(tuple(ids))
        self.M.append(mat)
        self.P.append(1 if panel else 0)

    def nf(self):
        return len(self.F)

    def flip(self, f0, f1):
        for i in range(f0, f1):
            self.F[i] = tuple(reversed(self.F[i]))

    def orient(self, f0, f1):
        """Flip a closed sub-mesh so its signed volume is positive (normals outward)."""
        V = self.V
        vol = 0.0
        for i in range(f0, f1):
            f = self.F[i]
            ax, ay, az = V[f[0]]
            for k in range(1, len(f) - 1):
                bx, by, bz = V[f[k]]
                cx, cy, cz = V[f[k + 1]]
                vol += ax * (by * cz - bz * cy) - ay * (bx * cz - bz * cx) + az * (bx * cy - by * cx)
        if vol < 0.0:
            self.flip(f0, f1)

    def mirror_y(self, f0, f1=None):
        """Append a Y-mirrored copy of faces [f0, f1) with corrected winding."""
        f1 = len(self.F) if f1 is None else f1
        vmap = {}
        for i in range(f0, f1):
            ids = []
            for vi in self.F[i]:
                if vi not in vmap:
                    x, y, z = self.V[vi]
                    vmap[vi] = self.v((x, -y, z))
                ids.append(vmap[vi])
            self.face(list(reversed(ids)), self.M[i], self.P[i])

    # -- primitives -----------------------------------------------------------
    def poly(self, pts, normal, mat):
        """Planar polygon wound so that it faces `normal` (Newell normal test)."""
        pts = [Vector(p) for p in pts]
        nn = Vector((0.0, 0.0, 0.0))
        for i, a in enumerate(pts):
            b = pts[(i + 1) % len(pts)]
            nn += Vector(((a.y - b.y) * (a.z + b.z), (a.z - b.z) * (a.x + b.x), (a.x - b.x) * (a.y + b.y)))
        if nn.dot(Vector(normal)) < 0.0:
            pts.reverse()
        self.face([self.v(p) for p in pts], mat)

    def rect(self, c, u, v, normal, mat):
        """Rectangle centred at c, spanned by half-extent vectors u and v."""
        c, u, v = Vector(c), Vector(u), Vector(v)
        self.poly([c - u - v, c + u - v, c + u + v, c - u + v], normal, mat)

    def box(self, c, s, mat, R=None, panel=False):
        """Box centred at c with full size s, optionally rotated by a 3x3 matrix R."""
        hx, hy, hz = s[0] / 2.0, s[1] / 2.0, s[2] / 2.0
        ids = {}
        for i in (0, 1):
            for j in (0, 1):
                for k in (0, 1):
                    p = Vector(((2 * i - 1) * hx, (2 * j - 1) * hy, (2 * k - 1) * hz))
                    if R is not None:
                        p = R @ p
                    ids[i, j, k] = self.v((c[0] + p[0], c[1] + p[1], c[2] + p[2]))
        quads = (((0, 0, 0), (0, 0, 1), (0, 1, 1), (0, 1, 0)), ((1, 0, 0), (1, 1, 0), (1, 1, 1), (1, 0, 1)),
                 ((0, 0, 0), (1, 0, 0), (1, 0, 1), (0, 0, 1)), ((0, 1, 0), (0, 1, 1), (1, 1, 1), (1, 1, 0)),
                 ((0, 0, 0), (0, 1, 0), (1, 1, 0), (1, 0, 0)), ((0, 0, 1), (1, 0, 1), (1, 1, 1), (0, 1, 1)))
        mats = mat if isinstance(mat, (list, tuple)) else [mat] * 6
        for q, m in zip(quads, mats):
            self.face([ids[t] for t in q], m, panel)

    def beam(self, p0, p1, w, h, mat, up=(0.0, 0.0, 1.0)):
        p0, p1 = Vector(p0), Vector(p1)
        d = p1 - p0
        self.box((p0 + p1) / 2.0, (d.length, w, h), mat, R=frame_from(d, up))

    def loft(self, rings, matfn, runs_fn=None, caps=(None, None)):
        """Skin closed rings (same vertex count) into a solid.

        matfn(j, a, b) -> (material, panel) for profile segment j over stations a..b.
        runs_fn(j) -> [(a, b), ...] merges station intervals into longer plates.
        """
        S, N = len(rings), len(rings[0])
        f0 = len(self.F)
        idx = [[self.v(p) for p in ring] for ring in rings]
        for j in range(N):
            j2 = (j + 1) % N
            runs = runs_fn(j) if runs_fn else [(s, s + 1) for s in range(S - 1)]
            for a, b in runs:
                ids = [idx[k][j] for k in range(a, b + 1)] + [idx[k][j2] for k in range(b, a - 1, -1)]
                mat, panel = matfn(j, a, b)
                self.face(ids, mat, panel)
        if caps[0]:
            self.face(idx[0], caps[0])
        if caps[1]:
            self.face(list(reversed(idx[-1])), caps[1])
        if caps[0] and caps[1]:
            self.orient(f0, len(self.F))
        return idx

    def lathe(self, prof, origin, axis, matfn, seg=32, closed=False, phase=0.0):
        """Revolve [(a, r), ...] around `axis` through `origin`.

        Profiles must be closed solids: either `closed=True` or both ends on the axis (r == 0).
        matfn(i, k) -> material for profile segment i, angular segment k.
        """
        o, ax = Vector(origin), Vector(axis).normalized()
        e1 = Vector((0.0, 1.0, 0.0)) if abs(ax.y) < 0.9 else Vector((1.0, 0.0, 0.0))
        e1 = (e1 - ax * e1.dot(ax)).normalized()
        e2 = ax.cross(e1)
        f0 = len(self.F)
        rings = []
        for a, r in prof:
            if r <= 1e-6:
                rings.append([self.v(o + ax * a)] * seg)
                continue
            ring = []
            for k in range(seg):
                t = phase + 2.0 * math.pi * k / seg
                ring.append(self.v(o + ax * a + (e1 * math.cos(t) + e2 * math.sin(t)) * r))
            rings.append(ring)
        n = len(prof)
        for i in range(n if closed else n - 1):
            i2 = (i + 1) % n
            for k in range(seg):
                k2 = (k + 1) % seg
                quad = []
                for vi in (rings[i][k], rings[i][k2], rings[i2][k2], rings[i2][k]):
                    if vi not in quad:
                        quad.append(vi)
                if len(quad) >= 3:
                    self.face(quad, matfn(i, k))
        self.orient(f0, len(self.F))

    def cyl(self, p0, p1, r, mat, seg=12):
        p0, p1 = Vector(p0), Vector(p1)
        d = p1 - p0
        L = d.length
        self.lathe([(0.0, 0.0), (0.0, r), (L, r), (L, 0.0)], p0, d / L, lambda i, k: mat, seg=seg)

    def ring(self, c, axis, r_in, r_out, thick, mat, seg=32):
        self.lathe([(-thick / 2, r_in), (thick / 2, r_in), (thick / 2, r_out), (-thick / 2, r_out)],
                   c, axis, lambda i, k: mat, seg=seg, closed=True)

    def cbox(self, x0, x1, y0, y1, z0, z1, ch, matfn, splits=1):
        """Fully chamfered block (lofted along X).  matfn(tag, j, a) -> (material, panel)."""
        def prof(inset):
            a0, a1, b0, b1 = y0 + inset, y1 - inset, z0 + inset, z1 - inset
            c = max(0.01, ch * 0.5) if inset else ch
            c = min(c, (a1 - a0) * 0.45, (b1 - b0) * 0.45)
            return [(a1 - c, b0), (a1, b0 + c), (a1, b1 - c), (a1 - c, b1),
                    (a0 + c, b1), (a0, b1 - c), (a0, b0 + c), (a0 + c, b0)]
        inner = [x0 + ch + (x1 - x0 - 2 * ch) * i / splits for i in range(1, splits)]
        xs = [x0, x0 + ch] + inner + [x1 - ch, x1]
        rings = [[(x, y, z) for (y, z) in prof(ch if i in (0, len(xs) - 1) else 0.0)] for i, x in enumerate(xs)]
        tags = ("cb", "s+", "ct", "t", "ct", "s-", "cb", "b")
        end = matfn("end", -1, 0)[0]
        self.loft(rings, lambda j, a, b: matfn(tags[j], j, a), None, (end, end))

    # -- object ---------------------------------------------------------------
    def build(self, coll, mats, panel=None, bevel=0.0, uv_tile=8.0, seed=0, shadow=True):
        if not self.F:
            return None
        me = bpy.data.meshes.new(self.name)
        me.from_pydata(self.V, [], self.F)
        names, index = [], {}
        for m in self.M:
            if m not in index:
                index[m] = len(names)
                names.append(m)
        for nm in names:
            me.materials.append(mats.get(nm))
        me.polygons.foreach_set("material_index", [index[m] for m in self.M])
        if panel and any(self.P):
            attr = me.attributes.new("omega_panel", "INT", "FACE")
            attr.data.foreach_set("value", self.P)
        me.validate(clean_customdata=False)
        me.update()
        obj = bpy.data.objects.new(self.name, me)
        coll.objects.link(obj)
        if panel and "omega_panel" in me.attributes:
            panelize(obj, mats, **panel)
        me.polygons.foreach_set("use_smooth", [True] * len(me.polygons))
        me.set_sharp_from_angle(angle=math.radians(32.0))
        box_uv(obj, uv_tile, seed)
        if bevel > 0.0:
            mod = obj.modifiers.new("Bevel", "BEVEL")
            mod.width = bevel
            mod.segments = 1
            mod.limit_method = "ANGLE"
            mod.angle_limit = math.radians(40.0)
            mod.use_clamp_overlap = True
            mod.harden_normals = True
        if not shadow:
            obj.visible_shadow = False
        return obj


def panelize(obj, mats, thickness=0.06, depth=0.035):
    """Inset + raise every face flagged as a plate, leaving dark seams between plates."""
    me = obj.data
    bm = bmesh.new()
    bm.from_mesh(me)
    layer = bm.faces.layers.int.get("omega_panel")
    faces = [f for f in bm.faces if f[layer] == 1]
    seam = mats.get("Seam")
    if seam.name not in [m.name for m in me.materials if m]:
        me.materials.append(seam)
    seam_idx = [m.name if m else "" for m in me.materials].index(seam.name)
    if faces:
        res = bmesh.ops.inset_individual(bm, faces=faces, thickness=thickness, depth=depth,
                                         use_even_offset=True, use_interpolate=True)
        for f in res["faces"]:
            f.material_index = seam_idx
    bm.to_mesh(me)
    bm.free()
    if "omega_panel" in me.attributes:
        me.attributes.remove(me.attributes["omega_panel"])
    me.update()


def box_uv(obj, tile, seed):
    """World-scale box-projected UVs (1 UV = `tile` units) with a per-object random offset."""
    me = obj.data
    if not me.polygons:
        return
    if not me.uv_layers:
        me.uv_layers.new(name="UVMap")
    nl, nv, npoly = len(me.loops), len(me.vertices), len(me.polygons)
    vidx = np.empty(nl, np.int32)
    me.loops.foreach_get("vertex_index", vidx)
    co = np.empty(nv * 3, np.float32)
    me.vertices.foreach_get("co", co)
    co = co.reshape(-1, 3)
    nrm = np.empty(npoly * 3, np.float32)
    me.polygons.foreach_get("normal", nrm)
    nrm = nrm.reshape(-1, 3)
    lt = np.empty(npoly, np.int32)
    me.polygons.foreach_get("loop_total", lt)
    pidx = np.repeat(np.arange(npoly), lt)
    n = np.abs(nrm[pidx])
    p = co[vidx]
    ax = np.argmax(n, axis=1)
    u = np.where(ax == 0, p[:, 1], p[:, 0])
    v = np.where(ax == 2, p[:, 1], p[:, 2])
    r = random.Random(seed)
    uv = np.stack([u, v], 1) / tile + np.array([r.random(), r.random()], np.float32)
    me.uv_layers.active.data.foreach_set("uv", uv.astype(np.float32).ravel())


# ----------------------------------------------------------------------------- layout constants

FRAMES_X = (7.0, -1.4, -9.8, -18.2)     # reactor ring frames (x centres)
CORE_Z = 0.6                            # reactor axis height
CORE_R = 4.2                            # glass radius
FRAME_R = 5.3                           # outer radius of the heavy frame rings
ENG_R = 2.9                             # engine drum radius
ENG_X = (-40.4, -50.0)                  # engine drum front / nozzle exit
ENG_POS = ((0.0, 10.6), (3.65, 4.6), (-3.65, 4.6), (3.65, -1.6), (-3.65, -1.6))   # (y, z) of the 5 engines

PLATE_TAGS = {"top", "cham_t1", "cham_t2", "side", "cham_b1", "cham_b2", "bottom"}

UPPER_KEYS = [
    (15.2, dict(zt=8.6, zb=1.6, hw=9.3)),
    (16.0, dict(zt=9.3, zb=1.1, hw=9.9)),
    (24.0, dict(zt=9.3, zb=1.05, hw=9.9)),
    (28.5, dict(zt=8.9, zb=1.05, hw=9.2)),
    (32.5, dict(zt=8.0, zb=1.15, hw=7.9)),
    (36.5, dict(zt=6.6, zb=1.3, hw=6.0)),
    (40.3, dict(zt=4.9, zb=1.5, hw=3.8)),
    (43.0, dict(zt=3.7, zb=1.7, hw=2.0)),
    (44.6, dict(zt=3.2, zb=1.85, hw=0.9)),
]
UPPER_GROOVES = [(0.80, 0.70, 0.38), (0.30, 0.46, 0.26)]
UPPER_ZT = 9.3                          # full height of the upper jaw's deck

LOWER_KEYS = [
    (15.2, dict(zt=-2.1, zb=-8.9, hw=9.3)),
    (16.0, dict(zt=-1.5, zb=-9.6, hw=9.9)),
    (22.0, dict(zt=-1.5, zb=-9.4, hw=9.9)),
    (27.8, dict(zt=-1.5, zb=-8.6, hw=9.3)),
    (31.9, dict(zt=-1.5, zb=-7.7, hw=8.2)),
    (36.0, dict(zt=-1.55, zb=-6.4, hw=6.5)),
    (40.1, dict(zt=-1.65, zb=-4.7, hw=4.0)),
    (43.0, dict(zt=-1.8, zb=-3.5, hw=2.0)),
    (44.3, dict(zt=-1.9, zb=-3.0, hw=0.9)),
]
LOWER_GROOVES = [(0.70, 0.58, 0.30), (0.22, 0.40, 0.22)]

SPINE_KEYS = [
    (-20.0, dict(zt=9.5, zb=7.2, hw=7.6)),
    (-19.2, dict(zt=10.0, zb=6.9, hw=8.2)),
    (16.2, dict(zt=10.0, zb=6.9, hw=8.2)),
]
SPINE_GROOVES = [(0.45, 0.70, 0.32)]
SPINE_ZT = 10.0

KEEL_KEYS = [
    (-20.0, dict(zt=-6.0, zb=-10.4, hw=8.4)),
    (-19.2, dict(zt=-5.6, zb=-10.9, hw=9.0)),
    (14.8, dict(zt=-5.6, zb=-10.9, hw=9.0)),
    (15.6, dict(zt=-6.0, zb=-10.3, hw=8.4)),
]
KEEL_GROOVES = [(0.50, 1.4, 0.8)]
KEEL_ZB = -10.9

REAR_KEYS = [
    (-35.0, dict(zt=10.2, zb=-10.0, hw=9.2)),
    (-34.2, dict(zt=11.0, zb=-10.8, hw=10.0)),
    (-19.8, dict(zt=11.0, zb=-10.8, hw=10.0)),
    (-19.0, dict(zt=10.2, zb=-10.0, hw=9.2)),
]
REAR_GROOVES = [(0.90, 0.66, 0.34), (0.70, 0.95, 0.48), (0.42, 0.52, 0.28), (0.14, 0.60, 0.30)]
REAR_ZT = 11.0

MOUTH_Z = (-1.6, 1.15)                  # floor / ceiling of the open mouth between the jaws
MOUTH_HW = [(14.6, 6.4), (27.0, 6.0), (33.0, 4.9), (38.0, 3.4), (41.6, 1.6)]


def d_upper(p):
    H, hw = p["zt"] - p["zb"], p["hw"]
    return dict(p, thw=hw * 0.50, bhw=hw - min(1.3, hw * 0.3), ct=H * 0.45, cb=min(0.75, H * 0.12),
                gs=clamp(H / 8.2, 0.12, 1.0), cbreak=(0.5, 0.36))


def d_lower(p):
    H, hw = p["zt"] - p["zb"], p["hw"]
    return dict(p, thw=hw * 0.68, bhw=hw * 0.40, ct=H * 0.30, cb=H * 0.36,
                gs=clamp(H / 8.1, 0.12, 1.0), cbreak=(0.5, 0.35))


def d_spine(p):
    return dict(p, thw=p["hw"] * 0.62, bhw=p["hw"] - 1.0, ct=1.15, cb=0.6, gs=1.0)


def d_keel(p):
    return dict(p, thw=p["hw"] * 0.78, bhw=p["hw"] * 0.62, ct=0.45, cb=1.1, gs=1.0)


def d_rear(p):
    return dict(p, thw=p["hw"] * 0.56, bhw=p["hw"] * 0.50, ct=2.4, cb=3.0, gs=1.0)


def white_variant(r):
    if r < 0.07:
        return "Hull_Grey"
    if r < 0.40:
        return "Hull_White_A"
    if r < 0.74:
        return "Hull_White_B"
    return "Hull_White_C"


# ----------------------------------------------------------------------------- hull profiles

def hull_profile(p, grooves, trench=None, top_split=None, bot_split=None):
    """Half cross-section (y >= 0) from top centre to bottom centre.

    Returns points, a tag per segment and groove metadata [(z centre, usable height, y of back wall)].
    Every station of a part yields the same point count, so the part can be lofted.
    """
    zt, zb, hw = p["zt"], p["zb"], p["hw"]
    H = zt - zb
    thw = min(p["thw"], hw * 0.92)
    bhw = min(p["bhw"], hw * 0.92)
    ct = min(p["ct"], H * 0.45)
    cb = min(p["cb"], H * 0.40)
    gs = p.get("gs", 1.0)
    pts, tags = [], []

    def add(y, z, tag):
        pts.append((y, z))
        tags.append(tag)

    if trench is not None:
        tw = min(trench[0], thw * 0.45)
        td = max(0.012, min(trench[1], (thw * 0.9 - tw) / 0.8, H * 0.2))
        pts.append((0.0, zt - td))
        add(tw, zt - td, "trench_floor")
        add(tw + td * 0.8, zt, "trench_wall")
    else:
        pts.append((0.0, zt))
    if top_split:
        add(thw * top_split, zt, "top_in")
    add(thw, zt, "top")
    tm, tdrop = p.get("cbreak", (0.62, 0.32))        # where the two-facet top chamfer breaks
    add(thw + (hw - thw) * tm, zt - ct * tdrop, "cham_t1")
    add(hw, zt - ct, "cham_t2")
    side_top, side_bot = zt - ct, zb + cb
    span = side_top - side_bot
    gmeta = []
    for frac, gh, gd in grooves:
        zc = side_bot + span * frac
        h = max(0.05, min(gh * gs, span * 0.8 / max(1, len(grooves))))
        d = max(0.02, min(gd * gs, hw * 0.3))
        add(hw, zc + h / 2, "side")
        add(hw - d, zc + h / 2 - d * 0.3, "groove_top")
        add(hw - d, zc - h / 2 + d * 0.3, "groove_back")
        add(hw, zc - h / 2, "groove_bot")
        gmeta.append((zc, h - 0.6 * d, hw - d))
    add(hw, side_bot, "side")
    add(bhw + (hw - bhw) * 0.45, zb + cb * 0.28, "cham_b1")
    add(bhw, zb, "cham_b2")
    if bot_split:
        add(bhw * bot_split, zb, "bottom")
        add(0.0, zb, "bottom_in")
    else:
        add(0.0, zb, "bottom")
    return pts, tags, gmeta


def hull_loft(mb, name, keys, derive, xs, grooves, matfn, trench_fn=None, top_split=None,
              bot_split=None, caps=("Metal_Dark", "Metal_Dark"), runs=(1, 3)):
    """Loft a symmetric armoured hull part through `xs`, plating it in staggered runs."""
    rings, metas, tags = [], [], None
    for x in xs:
        p = derive(interp_keys(keys, x))
        pts, tags, gmeta = hull_profile(p, grooves, trench_fn(x) if trench_fn else None, top_split, bot_split)
        full = pts + [(-y, z) for (y, z) in pts[-2:0:-1]]
        rings.append([(x, y, z) for (y, z) in full])
        metas.append((x, p, gmeta))
    K = len(tags) + 1
    N, S = len(rings[0]), len(xs)

    def seg(j):
        if j < K - 1:
            return tags[j], 1, j
        h = 2 * K - 3 - j
        return tags[h], -1, h

    cache = {}

    def runs_fn(j):
        tag, _, h = seg(j)
        if h not in cache:
            r = random.Random(seed_of(name, "runs", h))
            out, s = [], 0
            while s < S - 1:
                e = min(S - 1, s + (r.randint(*runs) if tag in PLATE_TAGS else 1))
                out.append((s, e))
                s = e
            cache[h] = out
        return cache[h]

    def mfn(j, a, b):
        tag, side, h = seg(j)
        mat = matfn(tag, side, 0.5 * (xs[a] + xs[b]), h, a)
        j2 = (j + 1) % N
        width = min(math.dist(rings[a][j], rings[a][j2]), math.dist(rings[b][j], rings[b][j2]))
        return mat, (tag in PLATE_TAGS and width > 0.35 and mat in PANEL_MATS)

    mb.loft(rings, mfn, runs_fn, caps)
    return metas


def groove_at(metas, g, x):
    for (x0, _, g0), (x1, _, g1) in zip(metas, metas[1:]):
        if x0 <= x <= x1:
            t = 0.0 if x1 == x0 else (x - x0) / (x1 - x0)
            return tuple(lerp(g0[g][i], g1[g][i], t) for i in range(3))
    g_end = metas[0][2] if x < metas[0][0] else metas[-1][2]
    return g_end[g]


def groove_windows(wb, metas, g, x0, x1, seed, pitch=0.62, w=0.34, p_on=0.78, mat="Window_Warm",
                   max_h=0.17, sides=(1, -1)):
    """Rows of lit windows on the back wall of groove g, broken into irregular runs."""
    for side in sides:
        r = random.Random(seed_of(seed, g, side))
        x = x0 + r.uniform(0.0, pitch)
        lit, left = True, r.randint(3, 10)
        while x < x1 - w:
            zc, h, yb = groove_at(metas, g, x)
            if lit and h > 0.1 and r.random() < p_on:
                hh = min(h * 0.5, max_h)
                za, zb_ = zc - hh / 2, zc + hh / 2
                ya = groove_at(metas, g, x - w / 2)[2] + 0.015
                yb2 = groove_at(metas, g, x + w / 2)[2] + 0.015
                pts = [(x - w / 2, side * ya, za), (x + w / 2, side * yb2, za),
                       (x + w / 2, side * yb2, zb_), (x - w / 2, side * ya, zb_)]
                wb.poly(pts, (0.0, side, 0.0), mat if r.random() > 0.08 else "Window_Cool")
            left -= 1
            if left <= 0:
                lit = not lit
                left = r.randint(3, 12) if lit else r.randint(1, 4)
            x += pitch


def hazard_stripes(mb, center, u, v, n, length, height, count, mat_a="Paint_Red", mat_b="Paint_White",
                   slant=0.7, offset=0.06):
    """Diagonal hazard stripes on a white backing plate (u: along, v: up, n: outward)."""
    u, v, n = Vector(u).normalized(), Vector(v).normalized(), Vector(n).normalized()
    c = Vector(center) + n * offset
    mb.rect(c, u * (length / 2), v * (height / 2), n, mat_b)
    c2 = c + n * 0.015
    sh = slant * height
    bw = length / (2.2 * count)
    usable = length - bw - sh
    for i in range(count):
        x0 = -length / 2 + (usable * i / max(1, count - 1))
        pts = [c2 + u * x0 - v * (height / 2), c2 + u * (x0 + bw) - v * (height / 2),
               c2 + u * (x0 + bw + sh) + v * (height / 2), c2 + u * (x0 + sh) + v * (height / 2)]
        mb.poly(pts, n, mat_a)


def greeble_field(mb, origin, u, v, n, U, V, count, seed, hmax=0.8, smin=0.2, smax=1.6,
                  mats=("Metal_Mid", "Metal_Dark", "Hull_White_B", "Metal_Light"), exclude=()):
    """Scatter boxes, stacked boxes and cylinders on a rectangle (u x v must equal n).

    `exclude` lists (a0, a1, b0, b1) rectangles in local u/v units kept clear.
    """
    r = random.Random(seed)
    o, u, v, n = Vector(origin), Vector(u), Vector(v), Vector(n)
    R = Matrix((u, v, n)).transposed()
    for _ in range(count):
        a, b = r.uniform(0.0, U), r.uniform(0.0, V)
        if any(a0 - 0.6 < a < a1 + 0.6 and b0 - 0.6 < b < b1 + 0.6 for a0, a1, b0, b1 in exclude):
            continue
        sx, sy = r.uniform(smin, smax), r.uniform(smin, smax * 0.7)
        h = r.uniform(0.08, hmax) * (0.35 if r.random() < 0.5 else 1.0)
        mat = mats[r.randrange(len(mats))]
        c = o + u * a + v * b
        kind = r.random()
        if kind < 0.62:
            mb.box(c + n * (h / 2), (sx, sy, h), mat, R=R)
        elif kind < 0.82:
            mb.box(c + n * (h / 2), (sx, sy, h), mat, R=R)
            mb.box(c + n * (h + h * 0.3), (sx * 0.6, sy * 0.6, h * 0.6), mats[r.randrange(len(mats))], R=R)
        elif kind < 0.92:
            rr = min(sx, sy) * 0.35
            mb.cyl(c, c + n * (h * 1.3), rr, mat, seg=10)
        else:
            rr = min(0.35, sy * 0.3)
            mb.cyl(c - u * (sx / 2) + n * rr, c + u * (sx / 2) + n * rr, rr, "Metal_Mid", seg=10)


def antenna(mb, base, height, r=0.07, mat="Metal_Light"):
    base = Vector(base)
    mb.cyl(base, base + Vector((0.0, 0.0, height)), r, mat, seg=6)
    mb.cyl(base + Vector((0.0, 0.0, height * 0.55)), base + Vector((0.0, 0.0, height * 0.58)), r * 3.0, mat, seg=6)


# ----------------------------------------------------------------------------- ship parts

def build_bow(coll, mats, seed, win):
    mb = MB("Hull_Bow")

    def mat_upper(tag, side, xm, h, a):
        if tag in ("groove_back", "trench_floor", "bottom_in"):
            return "Metal_Dark"
        if tag in ("groove_top", "groove_bot", "trench_wall"):
            return "Metal_Mid"
        r = rnd("upper", h, a, seed)
        if tag in ("cham_t1", "cham_t2") and 16.2 < xm < 18.2:
            return "Hull_Red"
        if tag == "bottom":
            return "Hull_Grey" if r < 0.5 else "Hull_White_C"
        return white_variant(r)

    def mat_lower(tag, side, xm, h, a):
        if tag == "groove_back":
            return "Metal_Dark"
        if tag in ("groove_top", "groove_bot", "top_in"):
            return "Metal_Mid"
        r = rnd("lower", h, a, seed)
        if tag in ("cham_b1", "cham_b2") and 16.0 < xm < 19.0:
            return "Hull_Red"
        if tag in ("bottom", "cham_b2"):
            return "Hull_Grey" if r < 0.35 else white_variant(r)
        return white_variant(r)

    def trench_depth(x):
        return 0.015 + 0.4 * smooth01((x - 31.6) / 7.0)

    def trench(x):
        return (0.5, trench_depth(x))

    xs = stations([k[0] for k in UPPER_KEYS], 1.45, seed_of(seed, "upper"))
    up_meta = hull_loft(mb, f"upper{seed}", UPPER_KEYS, d_upper, xs, UPPER_GROOVES, mat_upper,
                        trench_fn=trench, bot_split=0.55, caps=("Metal_Dark", "Hull_Grey"))
    xs = stations([k[0] for k in LOWER_KEYS], 1.45, seed_of(seed, "lower"))
    lo_meta = hull_loft(mb, f"lower{seed}", LOWER_KEYS, d_lower, xs, LOWER_GROOVES, mat_lower,
                        top_split=0.62, caps=("Metal_Dark", "Hull_Grey"))

    groove_windows(win, up_meta, 0, 16.4, 39.8, seed_of(seed, "uw0"), pitch=0.56, w=0.3)
    groove_windows(win, up_meta, 1, 18.0, 36.6, seed_of(seed, "uw1"), pitch=0.56, w=0.3, p_on=0.3)
    groove_windows(win, lo_meta, 0, 16.2, 39.3, seed_of(seed, "lw0"), pitch=0.56, w=0.3, p_on=0.6)

    # lights in the dorsal trench near the beak
    r = random.Random(seed_of(seed, "trench"))
    x = 34.0
    while x < 42.2:
        z = interp_keys(UPPER_KEYS, x)["zt"] - min(0.4, trench_depth(x)) + 0.012
        if r.random() < 0.8:
            win.rect((x, 0.0, z), (0.11, 0.0, 0.0), (0.0, 0.16, 0.0), (0, 0, 1), "Window_Warm")
        x += 0.5

    # dorsal ridge + bridge on top of the head
    ridge_keys = []
    for x, height, hw in ((16.2, 0.8, 3.1), (16.9, 1.5, 3.6), (21.4, 1.5, 3.5), (23.2, 1.45, 3.4),
                          (28.4, 1.2, 2.8), (33.6, 0.55, 1.5), (35.0, 0.32, 0.9)):
        zb = interp_keys(UPPER_KEYS, x)["zt"] - 0.2
        ridge_keys.append((x, dict(zt=zb + height, zb=zb, hw=hw)))

    def d_ridge(p):
        H = p["zt"] - p["zb"]
        return dict(p, thw=p["hw"] * 0.62, bhw=p["hw"] * 0.98, ct=H * 0.42, cb=0.04, gs=clamp(H / 1.5, 0.2, 1.0))

    def mat_ridge(tag, side, xm, h, a):
        if tag.startswith("groove"):
            return "Metal_Dark"
        return white_variant(rnd("ridge", h, a, seed))

    xs = stations([k[0] for k in ridge_keys], 1.3, seed_of(seed, "ridge"))
    ridge_meta = hull_loft(mb, f"ridge{seed}", ridge_keys, d_ridge, xs, [(0.5, 0.4, 0.18)], mat_ridge,
                           caps=("Hull_White_C", "Hull_White_C"))
    groove_windows(win, ridge_meta, 0, 17.1, 30.2, seed_of(seed, "rw"), pitch=0.46, w=0.26)

    def deck(tag, j, a):
        return white_variant(rnd("bridge", j, a, seed)), tag != "b"

    ztop = UPPER_ZT - 0.2 + 1.5
    mb.cbox(18.0, 23.8, -1.9, 1.9, ztop - 0.05, ztop + 0.85, 0.25, deck, splits=2)
    mb.cbox(18.9, 22.0, -1.25, 1.25, ztop + 0.85, ztop + 1.4, 0.16, deck)
    for side in (1, -1):
        x = 18.45
        while x < 23.4:
            win.rect((x, side * 1.96, ztop + 0.4), (0.13, 0, 0), (0, 0, 0.09), (0, side, 0), "Window_Warm")
            x += 0.38
    for i in range(7):
        win.rect((23.812, -1.35 + i * 0.45, ztop + 0.45), (0, 0.14, 0), (0, 0, 0.11), (1, 0, 0), "Window_Warm")
    antenna(mb, (19.7, 0.55, ztop + 1.4), 2.4)
    antenna(mb, (19.0, -0.65, ztop + 1.4), 1.6)
    mb.box((20.8, 0.0, ztop + 1.58), (0.7, 0.7, 0.36), "Metal_Mid")
    greeble_field(mb, (16.4, 3.6, UPPER_ZT), (1, 0, 0), (0, 1, 0), (0, 0, 1), 6.0, 1.1, 13,
                  seed_of(seed, "headg"), hmax=0.45, smax=0.8)
    greeble_field(mb, (16.4, -4.7, UPPER_ZT), (1, 0, 0), (0, 1, 0), (0, 0, 1), 6.0, 1.1, 13,
                  seed_of(seed, "headg2"), hmax=0.45, smax=0.8)

    # red/white hazard stripes low on the upper jaw cheeks, dark stripes low on the lower jaw
    for side in (1, -1):
        x = 28.9
        p = d_upper(interp_keys(UPPER_KEYS, x))
        z = p["zb"] + p["cb"] + 0.42
        hw0 = interp_keys(UPPER_KEYS, x - 1)["hw"]
        hw1 = interp_keys(UPPER_KEYS, x + 1)["hw"]
        d = hw0 - hw1                      # wall tapers inward toward the bow
        u = Vector((-2.0, side * d, 0.0)).normalized()
        n = Vector((d, 2.0 * side, 0.0)).normalized()
        hazard_stripes(mb, (x, side * p["hw"], z), u, (0, 0, 1), n, 3.4, 0.62, 4)
        x = 27.1
        p = d_lower(interp_keys(LOWER_KEYS, x))
        hazard_stripes(mb, (x, side * p["hw"], p["zb"] + p["cb"] + 0.4), (-1, 0, 0), (0, 0, 1), (0, side, 0),
                       2.8, 0.5, 5, mat_a="Metal_Mid", mat_b="Hull_Grey", slant=0.9)
    # rust-red hazard plate where the head meets the reactor section
    for side in (1, -1):
        p = d_upper(interp_keys(UPPER_KEYS, 17.2))
        ct = min(p["ct"], (p["zt"] - p["zb"]) * 0.45)
        tm, tdrop = p["cbreak"]
        dy, dz = (p["hw"] - p["thw"]) * (1.0 - tm), ct * (1.0 - tdrop)      # lower facet of the chamfer
        y = p["thw"] + (p["hw"] - p["thw"]) * (tm + 0.6 * (1.0 - tm))
        z = p["zt"] - ct * (tdrop + 0.6 * (1.0 - tdrop))
        a, b = Vector((dz, dy)).normalized()
        hazard_stripes(mb, (17.2, side * y, z), (-1, 0, 0), Vector((0.0, -side * b, a)),
                       Vector((0.0, side * a, b)), 2.2, 0.55, 3)

    # keel-side greebles under the lower jaw (u x v = n: x * (-y) = -z)
    greeble_field(mb, (16.4, 3.6, -9.6), (1, 0, 0), (0, -1, 0), (0, 0, -1), 13.0, 7.2, 26,
                  seed_of(seed, "jawbottom"), hmax=0.55)
    return mb.build(coll, mats, panel=dict(), bevel=0.035, seed=seed_of(seed, "bowuv"))


def build_mouth(coll, mats, seed, win):
    mb = MB("Hull_Mouth")
    z0, z1 = MOUTH_Z
    zm, zh = 0.5 * (z0 + z1), z1 - z0
    xs = stations([k[0] for k in MOUTH_HW], 2.0, seed_of(seed, "mouth"))
    rings = []
    for x in xs:
        hw = interp1(MOUTH_HW, x)
        rings.append([(x, hw, z1), (x, hw, z0), (x, -hw, z0), (x, -hw, z1)])
    mb.loft(rings, lambda j, a, b: ("Metal_Dark", False), None, ("Metal_Dark", "Metal_Dark"))

    f0 = mb.nf()
    r = random.Random(seed_of(seed, "mouthdetail"))
    x = 15.0
    while x < 40.6:                                     # wall frames
        hw = interp1(MOUTH_HW, x)
        mb.box((x, hw + 0.25, zm), (0.34, 0.5, zh - 0.02), "Metal_Mid")
        x += r.uniform(1.8, 2.6)
    # rails along the wall (lofted so they follow the taper)
    for zc, hh, d in ((z1 - 0.38, 0.18, 0.3), (z0 + 0.6, 0.15, 0.4)):
        rr = []
        for x in stations([14.8, 41.0], 2.0, 1, 0.0):
            hw = interp1(MOUTH_HW, x)
            rr.append([(x, hw + d, zc + hh / 2), (x, hw + d, zc - hh / 2), (x, hw, zc - hh / 2), (x, hw, zc + hh / 2)])
        mb.loft(rr, lambda j, a, b: ("Metal_Mid", False), None, ("Metal_Mid", "Metal_Mid"))
    # tanks, machinery and bright window clusters
    for xc in (16.5, 19.6, 24.1, 29.8, 34.5):
        hw = interp1(MOUTH_HW, xc)
        L = r.uniform(1.4, 2.8)
        mat = "Hull_Red" if xc == 19.6 else r.choice(("Metal_Mid", "Hull_Grey", "Metal_Light"))
        mb.cyl((xc - L / 2, hw + 0.45, z0 + 0.4), (xc + L / 2, hw + 0.45, z0 + 0.4), 0.36, mat, seg=14)
    for _ in range(26):
        xc = r.uniform(15.0, 39.3)
        hw = interp1(MOUTH_HW, xc)
        d = r.uniform(0.1, 0.45)
        mb.box((xc, hw + d / 2, r.uniform(z0 + 0.3, z1 - 0.3)), (r.uniform(0.3, 1.1), d, r.uniform(0.15, 0.6)),
               r.choice(("Metal_Mid", "Metal_Dark", "Metal_Light")))
    mb.mirror_y(f0)
    for side in (1, -1):
        for xc, n_w in ((17.4, 4), (20.9, 5), (25.9, 3), (30.9, 4), (35.7, 3)):
            for row, zc in enumerate((zm + 0.32, zm - 0.22)):
                if row == 1 and r.random() < 0.5:
                    continue
                for i in range(n_w):
                    xw = xc + (i - n_w / 2) * 0.42
                    ya = interp1(MOUTH_HW, xw - 0.15) + 0.02
                    yb = interp1(MOUTH_HW, xw + 0.15) + 0.02
                    win.poly([(xw - 0.15, side * ya, zc - 0.11), (xw + 0.15, side * yb, zc - 0.11),
                              (xw + 0.15, side * yb, zc + 0.11), (xw - 0.15, side * ya, zc + 0.11)],
                             (0, side, 0), "Window_Warm")

    # machinery block bridging the mouth, the keel and reactor frame A
    nx0, nx1 = FRAMES_X[0] + 0.9, 15.6          # recessed "neck" between frame A and the jaws
    mb.box((0.5 * (nx0 + nx1), 0.0, 0.65), (nx1 - nx0, 12.4, 12.5), "Metal_Dark")
    mb.box((nx0 + 0.3, 0.0, 0.65), (0.6, 13.6, 12.5), "Metal_Mid")
    mb.box((nx1 - 0.5, 0.0, 0.65), (0.8, 13.2, 12.5), "Metal_Mid")
    for side in (1, -1):
        v = Vector((0.0, 0.0, 1.0))           # u x v must point outward (+y on the port side)
        if side > 0:
            o, u = Vector((nx1 - 0.8, 6.2, -5.4)), Vector((-1.0, 0.0, 0.0))
        else:
            o, u = Vector((nx0 + 0.8, -6.2, -5.4)), Vector((1.0, 0.0, 0.0))
        greeble_field(mb, o, u, v, Vector((0.0, side, 0.0)), nx1 - nx0 - 1.6, 12.0, 46,
                      seed_of(seed, "neck", side), hmax=0.9, smax=1.4)
        for zz in (5.6, 3.1, -2.2, -4.4):
            mb.cyl((nx0, side * 7.2, zz), (nx1 + 0.2, side * 7.2, zz), 0.2, "Metal_Mid", seg=10)
        for xx in (nx0 + 1.6, 0.5 * (nx0 + nx1) + 0.6, nx1 - 1.4):
            mb.box((xx, side * 7.4, 0.65), (0.5, 0.6, 12.4), "Metal_Mid")
        mb.box((nx1 - 2.2, side * 6.6, 1.6), (1.4, 0.5, 1.0), "Hull_Red")
    return mb.build(coll, mats, bevel=0.02, seed=seed_of(seed, "mouthuv"))


def build_spine_keel(coll, mats, seed, win):
    mb = MB("Hull_SpineKeel")

    def mat_spine(tag, side, xm, h, a):
        if tag.startswith("groove"):
            return "Metal_Dark" if tag == "groove_back" else "Metal_Mid"
        if tag in ("top", "cham_t1", "cham_t2") and 8.4 < xm < 10.6:
            return "Hull_Red"
        return white_variant(rnd("spine", h, a, seed))

    def mat_keel(tag, side, xm, h, a):
        if tag.startswith("groove"):
            return "Metal_Dark" if tag == "groove_back" else "Metal_Mid"
        if tag in ("side", "cham_b1", "cham_b2") and 8.6 < xm < 12.2:
            return "Hull_Red"
        r = rnd("keel", h, a, seed)
        return "Hull_Grey" if tag == "bottom" and r < 0.5 else white_variant(r)

    xs = stations([k[0] for k in SPINE_KEYS], 2.0, seed_of(seed, "spine"))
    sp_meta = hull_loft(mb, f"spine{seed}", SPINE_KEYS, d_spine, xs, SPINE_GROOVES, mat_spine)
    xs = stations([k[0] for k in KEEL_KEYS], 2.0, seed_of(seed, "keel"))
    kl_meta = hull_loft(mb, f"keel{seed}", KEEL_KEYS, d_keel, xs, KEEL_GROOVES, mat_keel)
    groove_windows(win, sp_meta, 0, -18.2, 15.6, seed_of(seed, "spw"), pitch=0.56, w=0.3)

    # cargo hatches with yellow/black hazard chevrons in the keel machinery band
    hatches = (-9.6, -2.6, 5.6)
    f0 = mb.nf()
    zc, h, yb = groove_at(kl_meta, 0, 0.0)
    for xc in hatches:
        mb.box((xc, yb + 0.07, zc), (3.6, 0.14, h * 0.86), "Hull_Grey")
        hazard_stripes(mb, (xc, yb + 0.14, zc - h * 0.36), (-1, 0, 0), (0, 0, 1), (0, 1, 0), 3.4, 0.15, 8,
                       mat_a="Paint_Black", mat_b="Paint_Yellow", slant=0.8, offset=0.01)
        for dx in (-1.5, 1.5):
            hazard_stripes(mb, (xc + dx, yb + 0.14, zc + h * 0.28), (0, 0, 1), (-1, 0, 0), (0, 1, 0), 0.45, 0.15, 3,
                           mat_a="Paint_Black", mat_b="Paint_Yellow", slant=0.8, offset=0.01)
    r = random.Random(seed_of(seed, "keelpipes"))
    for zz in (zc + h * 0.38, zc - h * 0.42):
        mb.cyl((-18.0, yb + 0.12, zz), (15.0, yb + 0.12, zz), 0.08, "Metal_Mid", seg=8)
    for _ in range(22):
        xc = r.uniform(-18.0, 15.0)
        if any(abs(xc - hx) < 2.0 for hx in hatches):
            continue
        d = r.uniform(0.15, 0.5)
        mb.box((xc, yb + d / 2, zc + r.uniform(-0.3, 0.3)), (r.uniform(0.3, 1.0), d, r.uniform(0.3, 0.8)),
               r.choice(("Metal_Mid", "Metal_Light", "Metal_Dark")))
    mb.mirror_y(f0)
    for side in (1, -1):
        x = -18.0
        while x < 15.0:
            if not any(abs(x - hx) < 2.1 for hx in hatches) and rnd("kw", x, side) < 0.6:
                win.rect((x, side * (yb + 0.02), zc + h * 0.3), (0.11, 0, 0), (0, 0, 0.065), (0, side, 0), "Window_Warm")
            x += 0.48

    # spine-top superstructure, sensor panel, antennas and greebles
    def deck(tag, j, a):
        return white_variant(rnd("spdeck", j, a, seed)), tag != "b"

    zt = SPINE_ZT
    mb.cbox(3.0, 8.2, -2.4, 2.4, zt - 0.1, zt + 1.2, 0.28, deck, splits=2)
    mb.cbox(3.9, 6.9, -1.6, 1.6, zt + 1.2, zt + 2.0, 0.18, deck)
    for side in (1, -1):
        x = 3.4
        while x < 7.9:
            win.rect((x, side * 2.46, zt + 0.7), (0.12, 0, 0), (0, 0, 0.08), (0, side, 0), "Window_Warm")
            x += 0.38
    # raised armoured decks along the reactor section (the concept's crest above the cores)
    def deck_red(tag, j, a):
        if tag == "t" and a == 1:
            return "Hull_Red", True
        return deck(tag, j, a)

    crest = ((-18.6, -8.6, 4.4, 1.5, deck), (-8.0, 2.4, 4.8, 1.8, deck_red), (9.0, 14.6, 4.0, 1.3, deck))
    for x0, x1, hw, hh, fn in crest:
        mb.cbox(x0, x1, -hw, hw, zt - 0.1, zt + hh, 0.45, fn, splits=3)
        greeble_field(mb, (x0 + 0.5, -hw + 0.7, zt + hh), (1, 0, 0), (0, 1, 0), (0, 0, 1), x1 - x0 - 1.0,
                      2 * hw - 1.4, int((x1 - x0) * 2.2), seed_of(seed, "crestg", x0), hmax=0.6, smax=1.0)
        for side in (1, -1):                                  # a broken row of ports under the deck edge
            x = x0 + 0.6
            while x < x1 - 0.6:
                if rnd("crestw", x0, x, side) < 0.55:
                    win.rect((x, side * (hw + 0.012), zt + hh * 0.45), (0.11, 0, 0), (0, 0, 0.07), (0, side, 0),
                             "Window_Warm")
                x += 0.42
    mb.cbox(-6.5, -1.0, -2.6, 2.6, zt + 1.7, zt + 2.5, 0.25, deck)
    mb.box((-12.0, 0.0, zt + 1.6), (4.2, 3.4, 0.2), "Metal_Mid")
    antenna(mb, (13.6, 1.1, zt + 1.3), 4.2)
    antenna(mb, (13.2, -1.0, zt + 1.3), 3.1)
    antenna(mb, (-13.0, 0.8, zt + 1.5), 2.6)
    mb.lathe([(0.0, 0.0), (0.0, 1.2), (0.32, 0.92), (0.42, 0.0)], (0.8, 0.0, zt + 2.35), (0, 0, 1),
             lambda i, k: "Metal_Light", seg=20)
    mb.cyl((0.8, 0.0, zt + 1.8), (0.8, 0.0, zt + 2.4), 0.23, "Metal_Mid", seg=10)
    greeble_field(mb, (-18.8, 4.2, KEEL_ZB), (1, 0, 0), (0, -1, 0), (0, 0, -1), 33.4, 8.4, 52,
                  seed_of(seed, "keelg"), hmax=0.7)
    return mb.build(coll, mats, panel=dict(), bevel=0.035, seed=seed_of(seed, "spuv"))


def build_cores(coll, mats, seed, win):
    fr = MB("Core_Frames")
    gl = MB("Core_Glass")
    inn = MB("Core_Inner")
    R, FR = CORE_R, FRAME_R
    o = (0.0, 0.0, CORE_Z)
    ax = (1.0, 0.0, 0.0)
    oct_phase = math.pi / 8.0
    for fx in FRAMES_X:
        fr.lathe([(fx - 0.7, R - 0.2), (fx + 0.7, R - 0.2), (fx + 0.7, FR), (fx - 0.7, FR)], o, ax,
                 lambda i, k: "Metal_Mid" if (k // 6) % 3 == 0 else "Metal_Dark", seg=72, closed=True)
        fr.lathe([(fx - 0.82, R - 0.38), (fx + 0.82, R - 0.38), (fx + 0.82, R - 0.14), (fx - 0.82, R - 0.14)], o, ax,
                 lambda i, k: "Metal_Mid", seg=72, closed=True)
        # heavy octagonal collar around each ring
        fr.lathe([(fx - 0.55, FR - 0.1), (fx + 0.55, FR - 0.1), (fx + 0.55, FR + 0.75), (fx - 0.55, FR + 0.75)],
                 o, ax, lambda i, k: "Metal_Mid" if i != 2 else "Metal_Light", seg=8, closed=True, phase=oct_phase)
        fr.lathe([(fx - 0.3, FR + 0.7), (fx + 0.3, FR + 0.7), (fx + 0.3, FR + 0.95), (fx - 0.3, FR + 0.95)],
                 o, ax, lambda i, k: "Metal_Light" if i == 2 else "Metal_Mid", seg=8, closed=True, phase=oct_phase)
        for k in range(8):
            t = 2.0 * math.pi * k / 8
            radial = Vector((0.0, math.cos(t), math.sin(t)))
            tang = Vector((0.0, -math.sin(t), math.cos(t)))
            Rm = Matrix((Vector((1.0, 0.0, 0.0)), radial, tang)).transposed()
            c = Vector((fx, 0.0, CORE_Z)) + radial * (FR + 0.62)
            fr.box(c, (1.7, 0.7, 1.3), "Metal_Mid", R=Rm)
            fr.box(c + radial * 0.42, (1.0, 0.18, 0.7), "Metal_Light", R=Rm)
            fr.box(c + Vector((0.95, 0.0, 0.0)), (0.2, 0.5, 0.9), "Metal_Dark", R=Rm)
    for ci in range(3):
        x1 = FRAMES_X[ci] - 0.35
        x0 = FRAMES_X[ci + 1] + 0.35
        gl.lathe([(x0, R - 0.06), (x1, R - 0.06), (x1, R), (x0, R)], o, ax,
                 lambda i, k: "Core_Glass", seg=96, closed=True)
        nb = 12
        for k in range(nb):
            t = 2.0 * math.pi * k / nb
            radial = Vector((0.0, math.cos(t), math.sin(t)))
            tang = Vector((0.0, -math.sin(t), math.cos(t)))
            Rm = Matrix((Vector((1.0, 0.0, 0.0)), radial, tang)).transposed()
            fr.box(Vector((0.5 * (x0 + x1), 0.0, CORE_Z)) + radial * (R + 0.05), (x1 - x0, 0.07, 0.09),
                   "Metal_Dark", R=Rm)
        for xr in np.linspace(x0, x1, 6)[1:-1]:
            fr.lathe([(xr - 0.06, R - 0.01), (xr + 0.06, R - 0.01), (xr + 0.06, R + 0.1),
                      (xr - 0.06, R + 0.1)], o, ax, lambda i, k: "Metal_Dark", seg=96, closed=True)
        xr = x0 + 0.42
        while xr < x1 - 0.35:
            inn.lathe([(xr - 0.055, R * 0.78), (xr + 0.055, R * 0.78), (xr + 0.055, R * 0.88), (xr - 0.055, R * 0.88)],
                      o, ax, lambda i, k: "Core_Rings", seg=48, closed=True)
            xr += 0.42
        for k in range(8):
            t = 2.0 * math.pi * (k + 0.5) / 8
            radial = Vector((0.0, math.cos(t), math.sin(t)))
            fr.beam(Vector((x0, 0.0, CORE_Z)) + radial * (R * 0.93), Vector((x1, 0.0, CORE_Z)) + radial * (R * 0.93),
                    0.16, 0.16, "Metal_Dark", up=radial)
            fr.beam(Vector((x0 - 0.3, 0.0, CORE_Z)) + radial * (FR + 0.3), Vector((x1 + 0.3, 0.0, CORE_Z)) + radial * (FR + 0.3),
                    0.3, 0.3, "Metal_Mid", up=radial)
    inn.lathe([(FRAMES_X[-1] - 0.6, 0.0), (FRAMES_X[-1] - 0.6, 0.8), (FRAMES_X[0] + 0.6, 0.8),
               (FRAMES_X[0] + 0.6, 0.0)], o, ax, lambda i, k: "Core_Rod", seg=32)
    for fx in FRAMES_X:
        for k in range(6):
            t = 2.0 * math.pi * k / 6
            radial = Vector((0.0, math.cos(t), math.sin(t)))
            fr.beam(Vector((fx, 0.0, CORE_Z)) + radial * 0.8, Vector((fx, 0.0, CORE_Z)) + radial * (R - 0.1),
                    0.26, 0.4, "Metal_Dark", up=(1, 0, 0))

    # cage struts, longerons, catwalk and cyan service lights (port side, then mirrored)
    f0 = fr.nf()
    a = math.radians(38.0)
    rr = FR + 0.6
    for fi, fx in enumerate(FRAMES_X):
        top = Vector((fx, math.cos(a) * rr, CORE_Z + math.sin(a) * rr))
        bot = Vector((fx, math.cos(a) * rr, CORE_Z - math.sin(a) * rr))
        if fi > 0:
            fr.beam(top, (fx + 4.2, 6.7, SPINE_KEYS[1][1]["zb"] + 0.1), 0.7, 0.6, "Metal_Mid", up=(0, 1, 0))
            fr.beam(top + Vector((0.0, 0.36, 0.0)), Vector((fx + 4.2, 7.06, SPINE_KEYS[1][1]["zb"] + 0.1)), 0.2, 0.24,
                    "Metal_Light", up=(0, 1, 0))
        if fi < 3:
            fr.beam(bot, (fx - 4.2, 7.0, KEEL_KEYS[1][1]["zt"] - 0.1), 0.7, 0.6, "Metal_Mid", up=(0, 1, 0))
    fr.box((7.3, 7.75, 0.1), (15.4, 0.4, 0.26), "Metal_Mid")
    fr.box((7.3, 7.92, 0.5), (15.4, 0.06, 0.06), "Metal_Light")
    for xx in (0.6, 7.3, 14.0):
        fr.box((xx, 7.65, -0.6), (0.2, 0.25, 1.4), "Metal_Mid")
    for zz, yy in ((6.45, 6.4), (-5.25, 7.2)):
        fr.cyl((-17.8, yy, zz), (14.6, yy, zz), 0.22, "Metal_Mid", seg=10)
    for ci in range(3):
        x1, x0 = FRAMES_X[ci] - 0.9, FRAMES_X[ci + 1] + 0.9
        fr.box((0.5 * (x0 + x1), 6.0, 6.78), (x1 - x0, 0.5, 0.1), "Light_Cyan")
        fr.box((0.5 * (x0 + x1), 7.0, -5.5), (x1 - x0, 0.35, 0.1), "Light_Cyan")
    fr.mirror_y(f0)
    x = 0.2
    while x < 14.8:
        win.rect((x, 7.962, 0.1), (0.06, 0, 0), (0, 0, 0.045), (0, 1, 0), "Light_Orange")
        x += 0.6
    objs = [fr.build(coll, mats, bevel=0.03, seed=seed_of(seed, "fruv")),
            gl.build(coll, mats, seed=seed_of(seed, "gluv"), shadow=False),
            inn.build(coll, mats, seed=seed_of(seed, "inuv"), shadow=False)]
    return objs


def build_rear(coll, mats, seed, win):
    mb = MB("Hull_Rear")

    def mat_rear(tag, side, xm, h, a):
        if tag.startswith("groove"):
            return "Metal_Dark" if tag == "groove_back" else "Metal_Mid"
        if tag in ("top", "cham_t1") and -24.0 < xm < -21.8:
            return "Hull_Red"
        if tag == "cham_b1" and -30.0 < xm < -21.0:
            return "Hull_Red"
        r = rnd("rear", h, a, seed)
        return "Hull_Grey" if tag in ("bottom", "cham_b2") and r < 0.5 else white_variant(r)

    xs = stations([k[0] for k in REAR_KEYS], 1.7, seed_of(seed, "rear"))
    meta = hull_loft(mb, f"rear{seed}", REAR_KEYS, d_rear, xs, REAR_GROOVES, mat_rear)
    groove_windows(win, meta, 0, -33.9, -19.7, seed_of(seed, "rw0"), pitch=0.56, w=0.3)
    groove_windows(win, meta, 2, -33.6, -20.0, seed_of(seed, "rw2"), pitch=0.56, w=0.3, p_on=0.4)

    # stepped side armour slabs (port, mirrored to starboard)
    f0 = mb.nf()

    def slab(tag_name):
        def fn(tag, j, a):
            if tag == "end":
                return "Hull_White_C", False
            r = rnd("slab", tag_name, j, a, seed)
            return white_variant(r), tag in ("s+", "ct", "cb", "t", "b")
        return fn

    mb.cbox(-24.6, -19.8, 9.3, 10.7, -8.4, 3.4, 0.33, slab("A"), splits=2)
    mb.cbox(-29.6, -25.0, 9.3, 11.0, -9.0, 4.5, 0.33, slab("B"), splits=3)
    mb.cbox(-34.0, -30.0, 9.3, 10.6, -8.1, 6.1, 0.33, slab("C"), splits=2)
    red = lambda tag, j, a: ("Hull_Red", tag in ("s+", "t", "b"))
    mb.cbox(-29.4, -25.2, 10.85, 11.2, -8.8, -7.7, 0.11, red)
    hazard_stripes(mb, (-32.0, 10.6, 5.1), (-1, 0, 0), (0, 0, 1), (0, 1, 0), 3.6, 0.5, 7, slant=0.8)
    for xc in (-22.2, -27.3, -32.0):
        mb.box((xc, 10.2, 5.0), (2.0, 0.9, 0.62), "Metal_Mid")
    for i, (x1, yf, z0, U, V) in enumerate(((-20.4, 10.7, -7.8, 3.6, 10.6), (-25.6, 11.0, -7.2, 3.4, 11.1),
                                            (-30.6, 10.6, -7.5, 2.8, 11.8))):   # kept clear of the slab edges
        greeble_field(mb, (x1, yf, z0), (-1, 0, 0), (0, 0, 1), (0, 1, 0), U, V, 9,
                      seed_of(seed, "slabg", i), hmax=0.14, smin=0.5, smax=1.4,
                      mats=("Hull_White_B", "Hull_White_C", "Hull_Grey", "Metal_Light"))
    mb.mirror_y(f0)

    # top deck blocks, tower and antennas (centred)
    def deck(tag, j, a):
        if tag == "end":
            return "Hull_White_C", False
        r = rnd("rdeck", j, a, seed)
        if tag == "t" and a == 1:
            return "Hull_Red", True
        return white_variant(r), tag != "b"

    zt = REAR_ZT
    mb.cbox(-33.8, -25.8, -4.8, 4.8, zt - 0.2, zt + 1.15, 0.36, deck, splits=3)
    mb.cbox(-25.4, -19.6, -4.2, 4.2, zt - 0.2, zt + 0.9, 0.32, deck, splits=3)
    mb.cbox(-32.9, -28.7, -2.4, 2.4, zt + 1.1, zt + 2.7, 0.32, deck, splits=2)
    mb.cbox(-32.2, -29.4, -1.55, 1.55, zt + 2.7, zt + 4.1, 0.22, deck)
    for side in (1, -1):
        x = -31.8
        while x < -29.6:
            win.rect((x, side * 1.61, zt + 3.4), (0.11, 0, 0), (0, 0, 0.11), (0, side, 0), "Window_Warm")
            x += 0.33
    mast = Vector((-30.8, 0.0, zt + 4.1))
    mb.cyl(mast, mast + Vector((0, 0, 5.4)), 0.16, "Metal_Mid", seg=8)
    for zz, L in ((zt + 7.0, 2.4), (zt + 8.3, 1.5)):
        mb.beam((-30.8, -L / 2, zz), (-30.8, L / 2, zz), 0.09, 0.09, "Metal_Light", up=(1, 0, 0))
    antenna(mb, (-22.4, 1.2, zt + 0.9), 3.2)
    antenna(mb, (-23.0, 0.2, zt + 0.9), 2.4)
    antenna(mb, (-33.3, -3.0, zt + 1.15), 1.9)
    greeble_field(mb, (-34.2, -5.4, zt - 0.05), (1, 0, 0), (0, 1, 0), (0, 0, 1), 15.0, 1.0, 16,
                  seed_of(seed, "rtg1"), hmax=0.65, smax=1.0)
    greeble_field(mb, (-34.2, 4.4, zt - 0.05), (1, 0, 0), (0, 1, 0), (0, 0, 1), 15.0, 1.0, 16,
                  seed_of(seed, "rtg2"), hmax=0.65, smax=1.0)
    greeble_field(mb, (-34.2, 5.0, REAR_KEYS[1][1]["zb"]), (1, 0, 0), (0, -1, 0), (0, 0, -1), 15.0, 10.0, 32,
                  seed_of(seed, "rbg"), hmax=0.75)
    greeble_field(mb, (-35.05, 8.4, -9.2), (0, -1, 0), (0, 0, 1), (-1, 0, 0), 16.8, 18.6, 40,
                  seed_of(seed, "rbackg"), hmax=0.8, exclude=((3.2, 13.6, 7.6, 18.6),))
    return mb.build(coll, mats, panel=dict(), bevel=0.035, seed=seed_of(seed, "rearuv"))


def engine_profile(x0, x1, r):
    """Half profile of an engine drum (x, radius) from the intake cap to the nozzle bell."""
    L = x0 - x1
    at = lambda f: x0 - L * f
    return [(x0, 0.0), (x0, r * 0.62), (x0 - 0.22, r * 0.84), (x0 - 0.6, r),
            (at(0.17), r), (at(0.17), r + 0.15), (at(0.39), r + 0.15), (at(0.39), r),
            (at(0.50), r), (at(0.50), r + 0.11), (at(0.54), r + 0.11), (at(0.54), r),
            (at(0.66), r), (at(0.66), r + 0.11), (at(0.70), r + 0.11), (at(0.70), r),
            (at(0.83), r), (at(0.88), r - 0.2), (x1, r - 0.3),
            (x1, r - 0.66), (at(0.90), r - 0.98), (at(0.90), 0.0)]


def build_engines(coll, mats, seed, engines_on=False):
    mb = MB("Engines")
    r = ENG_R
    x0, x1 = ENG_X
    prof = engine_profile(x0, x1, r)
    glow = "Engine_Glow" if engines_on else "Metal_Dark"

    def emat(i, k):
        if i == 0:
            return "Metal_Mid"
        if i == 1:
            return "Metal_Dark"
        if i in (4, 5, 6):
            return "Hull_Red"
        if i in (8, 9, 10, 12, 13, 14):
            return "Metal_Dark"
        if i in (16, 17):
            return "Metal_Mid"
        if i in (18, 19):
            return "Metal_Dark"
        if i == 20:
            return glow
        return "Hull_White_C" if (k // 5) % 3 == 1 else "Engine_Metal"

    back = REAR_KEYS[0][0]                       # aft face of the rear hull
    for ey, ez in ENG_POS:
        mb.lathe(prof, (0.0, ey, ez), (1.0, 0.0, 0.0), emat, seg=40, phase=math.radians(4.5))
        for k in range(16):
            a = 2.0 * math.pi * k / 16
            radial = Vector((0.0, math.cos(a), math.sin(a)))
            tang = Vector((0.0, -math.sin(a), math.cos(a)))
            R = Matrix((Vector((1.0, 0.0, 0.0)), radial, tang)).transposed()
            mb.box(Vector((0.5 * (x0 + x1) - 0.4, ey, ez)) + radial * (r + 0.07), ((x0 - x1) * 0.72, 0.13, 0.2),
                   "Metal_Dark", R=R)
        # intake collar and pylon back to the hull
        mb.cyl(Vector((x0 + 0.1, ey, ez)), Vector((x0 + 1.4, ey, ez)), r * 0.5, "Metal_Mid", seg=16)
        mb.beam(Vector((back + 0.4, ey * 0.8, ez * 0.92)), Vector((x0 + 1.2, ey, ez)), 1.5, 1.5, "Metal_Dark",
                up=(0, 0, 1))
        for k in range(4):
            a = math.pi / 4 + k * math.pi / 2
            off = Vector((0.0, math.cos(a), math.sin(a))) * (r * 0.62)
            mb.beam(Vector((back + 0.3, ey, ez)) + off * 0.7, Vector((x0 - 0.5, ey, ez)) + off, 0.28, 0.28,
                    "Metal_Mid", up=(1, 0, 0))

    # central mount keel between the engine columns, saddle under the top engine
    mb.cbox(x1 + 3.4, back + 0.2, -0.6, 0.6, -4.8, 7.4, 0.2,
            lambda tag, j, a: ("Metal_Mid" if tag in ("t", "end") else "Metal_Dark", False))
    mb.box((x0 - 2.2, 0.0, 7.5), (4.6, 1.8, 0.5), "Metal_Mid")
    mb.box((x0 - 2.2, 0.0, 7.1), (3.6, 1.2, 0.4), "Metal_Dark")
    for side in (1, -1):
        mb.beam((back + 0.2, side * 0.5, 7.2), (x0 - 1.0, side * 0.5, 7.4), 0.5, 0.5, "Metal_Mid", up=(0, 0, 1))
    rr = random.Random(seed_of(seed, "enggreeb"))
    for _ in range(40):                             # machinery between hull and engines
        xx = rr.uniform(x0 + 0.4, back - 0.2)
        yy = rr.uniform(-6.0, 6.0)
        zz = rr.uniform(-4.0, 12.0)
        mb.box((xx, yy, zz), (rr.uniform(0.4, 1.4), rr.uniform(0.3, 1.2), rr.uniform(0.3, 1.0)),
               rr.choice(("Metal_Dark", "Metal_Mid", "Metal_Light")))
    for _ in range(10):
        yy, zz = rr.uniform(-5.0, 5.0), rr.uniform(-3.0, 11.0)
        mb.cyl((back + 0.1, yy, zz), (x0 + 0.6, yy + rr.uniform(-1, 1), zz + rr.uniform(-1, 1)), rr.uniform(0.12, 0.3),
               "Metal_Mid", seg=8)
    return mb.build(coll, mats, bevel=0.03, seed=seed_of(seed, "enguv"))


def build_radiators(coll, mats, seed):
    mb = MB("Radiators")

    def panel(x0, length, y_h, z_h, height, tilt_deg):
        t = math.radians(tilt_deg)
        xa = Vector((1.0, 0.0, 0.0))
        down = Vector((0.0, math.sin(t), -math.cos(t)))
        n = Vector((0.0, math.cos(t), math.sin(t)))
        R = Matrix((xa, down, n)).transposed()
        o = Vector((x0, y_h, z_h))

        def at(u, v, w):
            return o + xa * u + down * v + n * w

        mb.box(at(length / 2, height / 2, -0.05), (length, height, 0.06), "Metal_Dark", R=R)
        for v, hh in ((0.08, 0.16), (height - 0.08, 0.16)):
            mb.box(at(length / 2, v, 0.06), (length, hh, 0.2), "Metal_Mid", R=R)
        for u in (0.07, length - 0.07):
            mb.box(at(u, height / 2, 0.06), (0.14, height, 0.2), "Metal_Mid", R=R)
        mb.box(at(length / 2, height + 0.02, 0.06), (length - 0.1, 0.05, 0.12), "Light_Orange", R=R)
        k = int((length - 0.3) / 0.19)
        for i in range(k):
            u = 0.15 + (length - 0.3) * (i + 0.5) / k
            mb.box(at(u, height / 2, 0.04), (0.05, height - 0.3, 0.16), "Metal_Light", R=R)
        for u in (length * 0.25, length * 0.75):
            mb.box(at(u, -0.2, 0.0), (0.25, 0.5, 0.25), "Metal_Mid", R=R)

    for x0 in (5.3, 7.85, 10.4):                     # under the keel, aft of the jaws
        panel(x0, 2.45, 8.3, -10.0, 2.8, 12.0)
    for x0, L in ((-21.8, 2.4), (-25.8, 1.7), (-23.9, 1.7), (-29.2, 3.3), (-33.2, 3.0)):
        panel(x0, L, 9.0, -8.9, 2.5, 15.0)
    mb.mirror_y(0)
    return mb.build(coll, mats, bevel=0.0, seed=seed_of(seed, "raduv"))


def build_fighter(name, coll, mats):
    mb = MB(name)
    rings = []
    for x, hw, ht in ((-1.1, 0.28, 0.16), (-0.6, 0.34, 0.2), (0.4, 0.3, 0.18), (1.0, 0.16, 0.1), (1.45, 0.04, 0.03)):
        rings.append([(x, hw, 0.0), (x, hw * 0.5, ht), (x, -hw * 0.5, ht), (x, -hw, 0.0),
                      (x, -hw * 0.5, -ht * 0.6), (x, hw * 0.5, -ht * 0.6)])
    mb.loft(rings, lambda j, a, b: ("Paint_White" if j not in (1,) or a < 2 else "Metal_Dark", False), None,
            ("Metal_Dark", "Paint_White"))
    for side in (1, -1):
        mb.poly([(-0.9, side * 0.3, 0.0), (0.1, side * 0.3, 0.0), (-0.5, side * 1.2, -0.05), (-1.0, side * 1.25, -0.05)],
                (0, 0, 1), "Paint_White")
        mb.poly([(-0.9, side * 0.3, -0.03), (0.1, side * 0.3, -0.03), (-0.5, side * 1.2, -0.08),
                 (-1.0, side * 1.25, -0.08)], (0, 0, -1), "Metal_Mid")
        mb.cyl((-1.2, side * 0.36, 0.02), (-0.5, side * 0.36, 0.02), 0.11, "Metal_Mid", seg=10)
        mb.rect((-1.205, side * 0.36, 0.02), (0, 0.08, 0), (0, 0, 0.08), (-1, 0, 0), "Engine_Glow")
    return mb.build(coll, mats, seed=1)


# ----------------------------------------------------------------------------- scene staging

SUN_ENERGY = 5.0                       # key light on the ship (W/m^2)
SUN_COLOR = (1.0, 0.91, 0.79)
FILL_LIGHTS = {                        # shadowless helpers for the ship: (direction of travel, energy, colour)
    "Fill_Camera": ((-0.55, -0.75, -0.25), 0.18, (0.62, 0.72, 1.0)),
    "Bounce_Planet": ((0.1, 0.2, 1.0), 0.12, (0.35, 0.52, 0.95)),
}
PLANET_SUN_ENERGY = 6.0
PLANET_GLINT_ENERGY = 1.0

SHOT = dict(
    # camera fitted to the concept frame (1672x941): 12 px RMS over 17 landmarks
    cam_loc=(35.66, 80.78, 2.17),
    cam_target=(4.23, -1.47, -2.50),
    cam_roll=-3.96,                        # degrees about the view axis
    lens=35.0,
    sun_dir=(-0.32, -0.38, -0.87),         # direction the sunlight travels
    planet_sun_dir=(0.6926, 0.7091, -0.1324),   # low sun beyond the ship, right of frame: glint + warm clouds
    # horizon fitted to the concept: a distant planet (radius ~2,800 km at 4 m per unit)
    planet_center=(-15321.0, 123896.0, -688789.0),
    planet_radius=698064.0,
    fighters=(((14.49, -65.19, -25.13), (0.05, 0.12, 0.25), 1.0),
              ((-12.93, 30.79, -4.19), (0.0, -0.05, 3.3), 0.45)),
)


def camera_basis(loc, target, roll_deg=0.0):
    """forward, right, up of a camera at `loc` looking at `target`, rolled about the view axis."""
    f = (Vector(target) - Vector(loc)).normalized()
    r0 = f.cross(Vector((0.0, 0.0, 1.0))).normalized()
    u0 = r0.cross(f)
    a = math.radians(roll_deg)
    r = r0 * math.cos(a) + u0 * math.sin(a)
    u = -r0 * math.sin(a) + u0 * math.cos(a)
    return f, r, u


def look_at(obj, target):
    d = Vector(target) - obj.location
    obj.rotation_euler = d.to_track_quat("-Z", "Y").to_euler()


def setup_world(scene):
    world = bpy.data.worlds.new("OmegaSpace")
    scene.world = world
    world.use_nodes = True
    nt = world.node_tree
    N, L = nt.nodes, nt.links
    N.clear()
    out = N.new("ShaderNodeOutputWorld")
    bg = N.new("ShaderNodeBackground")
    tc = N.new("ShaderNodeTexCoord")
    vor = N.new("ShaderNodeTexVoronoi")
    vor.voronoi_dimensions = "3D"
    vor.inputs["Scale"].default_value = 380.0
    L.new(tc.outputs["Generated"], vor.inputs["Vector"])
    mr = N.new("ShaderNodeMapRange")
    mr.inputs["From Min"].default_value = 0.0
    mr.inputs["From Max"].default_value = 0.09
    mr.inputs["To Min"].default_value = 1.0
    mr.inputs["To Max"].default_value = 0.0
    L.new(vor.outputs["Distance"], mr.inputs["Value"])
    sel = N.new("ShaderNodeMath")
    sel.operation = "GREATER_THAN"
    sel.inputs[1].default_value = 0.72
    sep = N.new("ShaderNodeSeparateColor")
    L.new(vor.outputs["Color"], sep.inputs["Color"])
    L.new(sep.outputs["Red"], sel.inputs[0])
    m1 = N.new("ShaderNodeMath")
    m1.operation = "MULTIPLY"
    L.new(mr.outputs["Result"], m1.inputs[0])
    L.new(sel.outputs["Value"], m1.inputs[1])
    pw = N.new("ShaderNodeMath")
    pw.operation = "POWER"
    pw.inputs[1].default_value = 3.0
    L.new(m1.outputs["Value"], pw.inputs[0])
    m2 = N.new("ShaderNodeMath")
    m2.operation = "MULTIPLY"
    L.new(pw.outputs["Value"], m2.inputs[0])
    L.new(sep.outputs["Green"], m2.inputs[1])
    m3 = N.new("ShaderNodeMath")
    m3.operation = "MULTIPLY"
    m3.inputs[1].default_value = 6.0
    L.new(m2.outputs["Value"], m3.inputs[0])
    L.new(m3.outputs["Value"], bg.inputs["Strength"])
    bg.inputs["Color"].default_value = (0.92, 0.95, 1.0, 1.0)
    L.new(bg.outputs["Background"], out.inputs["Surface"])


def _feed(links, socket, value):
    if hasattr(value, "is_output"):
        links.new(value, socket)
    else:
        socket.default_value = value


class NodeKit:
    """Terse helpers for building shader node trees in code."""

    def __init__(self, nt):
        self.N, self.L = nt.nodes, nt.links

    def math(self, op, a, b=0.0, clamp=False):
        n = self.N.new("ShaderNodeMath")
        n.operation = op
        n.use_clamp = clamp
        _feed(self.L, n.inputs[0], a)
        _feed(self.L, n.inputs[1], b)
        return n.outputs["Value"]

    def vmath(self, op, a, b=None, scale=None):
        n = self.N.new("ShaderNodeVectorMath")
        n.operation = op
        _feed(self.L, n.inputs[0], a)
        if b is not None:
            _feed(self.L, n.inputs[1], b)
        if scale is not None:
            _feed(self.L, n.inputs["Scale"], scale)
        return n.outputs["Value"] if op in ("LENGTH", "DOT_PRODUCT", "DISTANCE") else n.outputs["Vector"]

    def maprange(self, value, a, b, c=0.0, d=1.0, smooth=False):
        n = self.N.new("ShaderNodeMapRange")
        if smooth:
            n.interpolation_type = "SMOOTHSTEP"
        _feed(self.L, n.inputs["Value"], value)
        for key, v in (("From Min", a), ("From Max", b), ("To Min", c), ("To Max", d)):
            _feed(self.L, n.inputs[key], v)
        return n.outputs["Result"]

    def noise(self, vector, scale, detail, roughness=0.5):
        n = self.N.new("ShaderNodeTexNoise")
        _feed(self.L, n.inputs["Vector"], vector)
        n.inputs["Scale"].default_value = scale
        n.inputs["Detail"].default_value = detail
        n.inputs["Roughness"].default_value = roughness
        return n.outputs["Fac"], n.outputs["Color"]

    def mix(self, fac, a, b):
        n = self.N.new("ShaderNodeMix")
        n.data_type = "RGBA"
        _feed(self.L, sock(n.inputs, "Factor_Float"), fac)
        _feed(self.L, sock(n.inputs, "A_Color"), a)
        _feed(self.L, sock(n.inputs, "B_Color"), b)
        return sock(n.outputs, "Result_Color")

    def ray_altitude(self, geo, center, radius):
        """Altitude above `radius` of the view ray's closest approach to `center`; negative where it hits the planet.

        Constant along a ray, so it does not depend on where the (faceted) sphere was hit."""
        rel = self.vmath("SUBTRACT", geo.outputs["Position"], center)
        b = self.vmath("LENGTH", self.vmath("CROSS_PRODUCT", rel, geo.outputs["Incoming"]))
        return self.math("SUBTRACT", b, radius)


ATMO_SCALE_HEIGHT = 520.0        # e-folding of the limb glow above the surface (design units)
HAZE_DEPTH = 3800.0              # how far onto the disk the horizon haze reaches (in closest-approach altitude)


def planet_material(radius):
    """Ocean world: dark water with a sun glint, cumulus fields and a little relief, lit by the planet sun."""
    m = bpy.data.materials.new("Planet_Surface")
    m.use_nodes = True
    nt = m.node_tree
    nt.nodes.clear()
    K = NodeKit(nt)
    out = K.N.new("ShaderNodeOutputMaterial")
    bsdf = K.N.new("ShaderNodeBsdfPrincipled")
    K.L.new(bsdf.outputs["BSDF"], out.inputs["Surface"])
    tc = K.N.new("ShaderNodeTexCoord")
    unit = K.vmath("SCALE", tc.outputs["Object"], scale=1.0 / radius)       # object space -> unit sphere
    _, warp = K.noise(unit, 420.0, 2.0)
    warped = K.vmath("MULTIPLY_ADD", warp, (0.0007, 0.0007, 0.0007))
    K.L.new(unit, warped.node.inputs[2])
    field, _ = K.noise(unit, 115.0, 3.0, 0.5)                               # where the cloud decks are
    cum, _ = K.noise(warped, 1750.0, 8.0, 0.62)                            # cumulus clusters
    dens = K.math("ADD", cum, K.math("MULTIPLY", K.math("SUBTRACT", field, 0.5), 0.75))
    cloud = K.maprange(dens, 0.55, 0.66, smooth=True)
    ocean_n, _ = K.noise(unit, 60.0, 4.0, 0.5)                             # slow variation in the water colour
    ocean = K.mix(ocean_n, (0.0025, 0.007, 0.021, 1.0), (0.005, 0.013, 0.034, 1.0))
    K.L.new(K.mix(cloud, ocean, (0.86, 0.85, 0.83, 1.0)), bsdf.inputs["Base Color"])
    K.L.new(K.maprange(cloud, 0.0, 1.0, 0.52, 0.95), bsdf.inputs["Roughness"])   # broad, dim glint
    bsdf.inputs["IOR"].default_value = 1.33
    K.L.new(K.maprange(cloud, 0.0, 1.0, 0.07, 0.5), bsdf.inputs["Specular IOR Level"])
    bump = K.N.new("ShaderNodeBump")                                       # puffy tops catch the low sun
    bump.inputs["Strength"].default_value = 0.6
    bump.inputs["Distance"].default_value = 40.0
    K.L.new(K.math("MULTIPLY", cloud, cum), bump.inputs["Height"])
    K.L.new(bump.outputs["Normal"], bsdf.inputs["Normal"])
    return m


def atmosphere_material(center, radius, shell_height, sun_dir):
    """Limb glow and horizon haze, evaluated from the view ray's closest approach to the planet.

    The glow peaks at the horizon and falls off exponentially into space; over the disk the shell adds haze and
    dims the surface toward the limb.  Back faces are plain transparent so each ray is counted once."""
    m = bpy.data.materials.new("Planet_Atmosphere")
    m.use_nodes = True
    nt = m.node_tree
    nt.nodes.clear()
    K = NodeKit(nt)
    out = K.N.new("ShaderNodeOutputMaterial")
    geo = K.N.new("ShaderNodeNewGeometry")
    h = K.ray_altitude(geo, center, radius)
    above = K.math("GREATER_THAN", h, 0.0)                     # 1: the ray grazes past the planet
    e0 = math.exp(-shell_height / ATMO_SCALE_HEIGHT)
    up = K.math("EXPONENT", K.math("DIVIDE", h, -ATMO_SCALE_HEIGHT))
    up = K.math("DIVIDE", K.math("SUBTRACT", up, e0), 1.0 - e0, clamp=True)   # reaches exactly 0 at the shell
    down = K.math("EXPONENT", K.math("DIVIDE", K.math("MINIMUM", h, 0.0), HAZE_DEPTH))
    below = K.math("SUBTRACT", 1.0, above)
    glow = K.math("ADD", K.math("MULTIPLY", above, up), K.math("MULTIPLY", below, K.math("MULTIPLY", down, 0.5)))
    tint = K.math("EXPONENT", K.math("DIVIDE", K.math("MAXIMUM", h, 0.0), -ATMO_SCALE_HEIGHT * 0.45))
    c_up = K.mix(tint, (0.05, 0.20, 1.0, 1.0), (0.52, 0.74, 1.0, 1.0))
    color = K.mix(above, (0.30, 0.50, 1.0, 1.0), c_up)
    sd = Vector(sun_dir).normalized()
    lit = K.maprange(K.vmath("DOT_PRODUCT", geo.outputs["Normal"], (-sd.x, -sd.y, -sd.z)), -0.3, 0.5, 0.06, 1.0)
    front = K.math("SUBTRACT", 1.0, geo.outputs["Backfacing"])
    strength = K.math("MULTIPLY", K.math("MULTIPLY", glow, lit), K.math("MULTIPLY", front, 1.0))
    em = K.N.new("ShaderNodeEmission")
    K.L.new(color, em.inputs["Color"])
    K.L.new(strength, em.inputs["Strength"])
    # extinction: the surface fades into the haze toward the limb
    dim = K.math("MULTIPLY", K.math("MULTIPLY", below, down), K.math("MULTIPLY", front, 0.6))
    tr = K.N.new("ShaderNodeBsdfTransparent")
    K.L.new(K.math("SUBTRACT", 1.0, dim), tr.inputs["Color"])
    add = K.N.new("ShaderNodeAddShader")
    K.L.new(tr.outputs["BSDF"], add.inputs[0])
    K.L.new(em.outputs["Emission"], add.inputs[1])
    K.L.new(add.outputs["Shader"], out.inputs["Surface"])
    return m


def sphere_object(name, radius, location, mat, coll, seg=192, rings=96):
    me = bpy.data.meshes.new(name)
    bm = bmesh.new()
    bmesh.ops.create_uvsphere(bm, u_segments=seg, v_segments=rings, radius=radius, calc_uvs=True)
    bm.to_mesh(me)
    bm.free()
    me.polygons.foreach_set("use_smooth", [True] * len(me.polygons))
    me.materials.append(mat)
    obj = bpy.data.objects.new(name, me)
    obj.location = location
    coll.objects.link(obj)
    return obj


def build_environment(scene, coll, mats, shot):
    """Planet + atmosphere (own collection, own sun) and the escort fighters.  Returns (planet, fighters)."""
    setup_world(scene)
    pcoll = bpy.data.collections.new("Planet")
    coll.children.link(pcoll)
    fcoll = bpy.data.collections.new("Fighters")
    coll.children.link(fcoll)
    pr, pc = shot["planet_radius"], shot["planet_center"]
    planet = sphere_object("Planet", pr, pc, planet_material(pr), pcoll, seg=384, rings=192)
    planet.rotation_euler = (0.3, -0.5, 1.1)
    # the shell must stay below the camera: its front faces then see every ray that grazes the atmosphere once
    cam_alt = (Vector(shot["cam_loc"]) - Vector(pc)).length - pr
    shell = min(1800.0, 0.9 * cam_alt)
    atmo = sphere_object("Planet_Atmosphere", pr + shell, pc,
                         atmosphere_material(pc, pr, shell, shot["planet_sun_dir"]), pcoll, seg=384, rings=192)
    atmo.visible_shadow = False
    for i, (loc, rot, s) in enumerate(shot["fighters"]):
        f = build_fighter(f"Fighter_{'ABCDEFG'[i]}", fcoll, mats)
        f.location = loc
        f.rotation_euler = rot
        f.scale = (s * 1.6, s * 1.6, s * 1.6)
    return pcoll, fcoll


def setup_lights(scene, coll, shot, ship_coll=None, planet_coll=None, fighter_coll=None):
    """Key/fill suns for the ship and a separate sun for the planet.

    With light linking (Cycles), the ship suns light only the ship and fighters and the planet sun lights only the
    planet without shadows, so the planet's look can be art-directed like the concept and the ship never shadows it.
    """
    def sun(name, direction, energy, color, angle=0.6, shadow=True):
        ld = bpy.data.lights.new(name, "SUN")
        ld.energy = energy
        ld.color = color
        ld.angle = math.radians(angle)
        try:
            ld.use_shadow = shadow
        except AttributeError:
            pass
        ob = bpy.data.objects.new(name, ld)
        coll.objects.link(ob)
        ob.rotation_euler = Vector(direction).normalized().to_track_quat("-Z", "Y").to_euler()
        return ob

    ship_suns = [sun("Sun", shot["sun_dir"], SUN_ENERGY, SUN_COLOR, angle=0.53)]
    ship_suns += [sun(name, d, e, c, shadow=False) for name, (d, e, c) in FILL_LIGHTS.items()]
    if planet_coll is None or ship_coll is None:
        return
    # the planet sun is split so the grazing-angle ocean glint can be dimmed independently of the diffuse light
    p_sun = sun("Sun_Planet", shot["planet_sun_dir"], PLANET_SUN_ENERGY, (1.0, 0.84, 0.68), angle=0.53)
    p_sun.visible_glossy = False
    glint = sun("Sun_Planet_Glint", shot["planet_sun_dir"], PLANET_GLINT_ENERGY, (1.0, 0.78, 0.58), angle=0.53)
    glint.visible_diffuse = False
    try:
        lit = bpy.data.collections.new("LitByShipSuns")
        lit.children.link(ship_coll)
        if fighter_coll is not None:
            lit.children.link(fighter_coll)
        for ob in ship_suns:
            ob.light_linking.receiver_collection = lit
        no_blockers = bpy.data.collections.new("NoBlockers")
        for ob in (p_sun, glint):
            ob.light_linking.receiver_collection = planet_coll
            ob.light_linking.blocker_collection = no_blockers
    except AttributeError as exc:                 # no light linking: everything shares the suns
        print(f"[omega] light linking unavailable: {exc}")


def setup_camera(scene, shot, coll):
    cd = bpy.data.cameras.new("ShotCam")
    cd.lens = shot["lens"]
    cd.sensor_fit = "HORIZONTAL"
    cd.sensor_width = 36.0
    cd.clip_start = 0.5
    cd.clip_end = 2.0e6
    cam = bpy.data.objects.new("ShotCam", cd)
    coll.objects.link(cam)
    cam.location = shot["cam_loc"]
    f, r, u = camera_basis(shot["cam_loc"], shot["cam_target"], shot.get("cam_roll", 0.0))
    cam.rotation_euler = Matrix((r, u, -f)).transposed().to_euler()
    scene.camera = cam
    return cam


def setup_render(scene, res, samples):
    scene.render.engine = "CYCLES"
    cy = scene.cycles
    cy.device = "CPU"
    cy.samples = samples
    cy.use_adaptive_sampling = True
    cy.adaptive_threshold = 0.02
    cy.use_denoising = True
    try:
        cy.denoiser = "OPENIMAGEDENOISE"
    except TypeError:
        pass
    cy.max_bounces = 10
    cy.diffuse_bounces = 3
    cy.glossy_bounces = 4
    cy.transmission_bounces = 8
    cy.transparent_max_bounces = 16
    cy.caustics_reflective = False
    cy.caustics_refractive = False
    cy.blur_glossy = 1.0
    cy.sample_clamp_indirect = 6.0
    scene.render.resolution_x, scene.render.resolution_y = res
    scene.render.resolution_percentage = 100
    scene.render.film_transparent = False
    vs = scene.view_settings
    vs.view_transform = "AgX"
    for look in ("AgX - Medium High Contrast", "Medium High Contrast", "AgX - Base Contrast"):
        try:
            vs.look = look
            break
        except TypeError:
            continue
    vs.exposure = 0.0
    scene.render.image_settings.file_format = "PNG"
    scene.render.image_settings.color_mode = "RGB"
    setup_compositor(scene)


def setup_compositor(scene):
    try:
        tree = bpy.data.node_groups.new("OmegaComp", "CompositorNodeTree")
        scene.compositing_node_group = tree
        rl = tree.nodes.new("CompositorNodeRLayers")
        glare = tree.nodes.new("CompositorNodeGlare")
        glare.inputs["Type"].default_value = "Bloom"
        glare.inputs["Quality"].default_value = "High"
        glare.inputs["Highlights Threshold"].default_value = 1.6
        glare.inputs["Strength"].default_value = 0.35
        glare.inputs["Size"].default_value = 0.5
        out = tree.nodes.new("NodeGroupOutput")
        tree.interface.new_socket(name="Image", in_out="OUTPUT", socket_type="NodeSocketColor")
        tree.links.new(rl.outputs["Image"], glare.inputs["Image"])
        tree.links.new(glare.outputs[0], out.inputs[0])
        scene.render.use_compositing = True
        if hasattr(scene.render, "compositor_device"):
            scene.render.compositor_device = "CPU"   # GPU compositing aborts on headless machines
    except Exception as exc:                   # older/newer API: render without bloom
        print(f"[omega] compositor bloom skipped: {exc}")


def render_still(scene, path):
    scene.render.filepath = path
    t0 = time.time()
    bpy.ops.render.render(write_still=True)
    print(f"[omega] rendered {path} in {time.time() - t0:.0f}s")


REVIEW_VIEWS = {     # name: (camera location, target, lens mm); rendered with a camera-side fill light
    "front_quarter": ((70.0, 52.0, 16.0), (-3.0, 0.0, -1.0), 35.0),
    "rear_quarter": ((-78.0, 56.0, 22.0), (-6.0, 0.0, 0.0), 35.0),
    "top": ((-3.0, -1.0, 150.0), (-3.0, 0.0, 0.0), 35.0),
    "underside": ((10.0, 45.0, -95.0), (-3.0, 0.0, 0.0), 35.0),
    "port_side": ((-3.0, 135.0, 0.0), (-3.0, 0.0, 0.0), 35.0),
    "starboard_low": ((30.0, -95.0, -22.0), (-3.0, 0.0, 0.0), 35.0),
}


# ----------------------------------------------------------------------------- export

def export_for_unreal(ship_coll, out_dir, scale, tex_dir, shot):
    exp = os.path.join(out_dir, "export")
    os.makedirs(exp, exist_ok=True)
    depsgraph = bpy.context.evaluated_depsgraph_get()
    coll = bpy.data.collections.new("OmegaExport")
    bpy.context.scene.collection.children.link(coll)
    groups = {"SM_OmegaShip_Hull": [], "SM_OmegaShip_Glass": []}
    for obj in ship_coll.all_objects:
        if obj.type != "MESH":
            continue
        ev = obj.evaluated_get(depsgraph)
        me = bpy.data.meshes.new_from_object(ev, preserve_all_data_layers=True, depsgraph=depsgraph)
        me.transform(Matrix.Scale(scale, 4) @ obj.matrix_world)
        o = bpy.data.objects.new(obj.name + "_export", me)
        coll.objects.link(o)
        groups["SM_OmegaShip_Glass" if obj.name.startswith("Core_Glass") else "SM_OmegaShip_Hull"].append(o)
    merged = []
    for name, objs in groups.items():
        if not objs:
            continue
        with bpy.context.temp_override(active_object=objs[0], object=objs[0], selected_objects=objs,
                                       selected_editable_objects=objs):
            bpy.ops.object.join()
        o = objs[0]
        o.name = name
        o.data.name = name
        merged.append(o)

    def select_only(objs):
        for ob in bpy.context.view_layer.objects:
            ob.select_set(False)
        for ob in objs:
            ob.select_set(True)
        bpy.context.view_layer.objects.active = objs[0]

    stats = {}
    for o in merged:
        select_only([o])
        bpy.ops.export_scene.fbx(filepath=os.path.join(exp, o.name + ".fbx"), use_selection=True,
                                 object_types={"MESH"}, use_mesh_modifiers=True, mesh_smooth_type="FACE",
                                 use_tspace=False, add_leaf_bones=False, bake_anim=False, path_mode="STRIP",
                                 embed_textures=False, axis_forward="-Z", axis_up="Y",
                                 apply_scale_options="FBX_SCALE_NONE", global_scale=1.0)
        me = o.data
        me.calc_loop_triangles()
        stats[o.name] = dict(vertices=len(me.vertices), triangles=len(me.loop_triangles),
                             materials=[m.name for m in me.materials if m])
    select_only(merged)
    bpy.ops.export_scene.gltf(filepath=os.path.join(exp, "OmegaShip.glb"), export_format="GLB",
                              use_selection=True, export_apply=True, export_yup=True, export_texcoords=True,
                              export_normals=True, export_materials="EXPORT", export_cameras=False,
                              export_lights=False)
    tdir = os.path.join(exp, "textures")
    os.makedirs(tdir, exist_ok=True)
    for fn in os.listdir(tex_dir):
        if fn.endswith(".png"):
            shutil.copy2(os.path.join(tex_dir, fn), os.path.join(tdir, fn))
    mat_table = {}
    for name, spec in MAT_SPECS.items():
        entry = dict(kind=spec["kind"], color=list(spec["color"]))
        for key in ("metal", "nrm", "strength", "emit"):
            if key in spec:
                entry[key] = list(spec[key]) if isinstance(spec[key], tuple) else spec[key]
        mat_table[name] = entry
    sd = Vector(shot["sun_dir"]).normalized()
    psd = Vector(shot["planet_sun_dir"]).normalized()
    cf, cr, cu = camera_basis(shot["cam_loc"], shot["cam_target"], shot.get("cam_roll", 0.0))
    manifest = dict(
        generator="build_omega_ship.py",
        units="metres (FBX/GLB); design units x scale",
        scale=scale,
        axes="+X bow (forward), +Z up, +Y port (Blender); Unreal: x, -y, z in cm",
        meshes=stats,
        uv_tile_metres=8.0 * scale,
        materials=mat_table,
        camera=dict(location=[c * scale for c in shot["cam_loc"]], target=[c * scale for c in shot["cam_target"]],
                    forward=list(cf), up=list(cu), roll_deg=shot.get("cam_roll", 0.0),
                    focal_length_mm=shot["lens"], sensor_width_mm=36.0, aspect=1672.0 / 941.0),
        sun_direction=[sd.x, sd.y, sd.z],
        planet_sun_direction=[psd.x, psd.y, psd.z],
        sun_color=list(SUN_COLOR),
        light_energy=dict(sun=SUN_ENERGY, planet_sun=PLANET_SUN_ENERGY),
        fill_lights=[dict(name=name, direction=list(Vector(d).normalized()), energy=e, color=list(c))
                     for name, (d, e, c) in FILL_LIGHTS.items()],
        planet=dict(center=[c * scale for c in shot["planet_center"]], radius=shot["planet_radius"] * scale),
        fighters=[dict(location=[c * scale for c in loc], rotation_euler=list(rot), scale=s * 1.6 * scale)
                  for loc, rot, s in shot["fighters"]],
    )
    with open(os.path.join(exp, "omega_manifest.json"), "w", encoding="utf-8") as fh:
        json.dump(manifest, fh, indent=2)
    for o in merged:
        bpy.data.objects.remove(o, do_unlink=True)
    bpy.data.collections.remove(coll)
    print(f"[omega] exported to {exp}: {json.dumps(stats)}")
    return exp


# ----------------------------------------------------------------------------- main

def reset_scene():
    for datablocks in (bpy.data.objects, bpy.data.meshes, bpy.data.materials, bpy.data.images,
                       bpy.data.lights, bpy.data.cameras, bpy.data.worlds, bpy.data.node_groups,
                       bpy.data.collections):
        for item in list(datablocks):
            datablocks.remove(item)


def build_ship(coll, mats, seed, engines_on=False):
    t0 = time.time()
    win = MB("Lights_Windows")
    parts = [
        build_bow(coll, mats, seed, win),
        build_mouth(coll, mats, seed, win),
        build_spine_keel(coll, mats, seed, win),
        *build_cores(coll, mats, seed, win),
        build_rear(coll, mats, seed, win),
        build_engines(coll, mats, seed, engines_on),
        build_radiators(coll, mats, seed),
    ]
    parts.append(win.build(coll, mats, seed=seed_of(seed, "winuv")))
    tris = 0
    for p in parts:
        if p is not None:
            p.data.calc_loop_triangles()
            tris += len(p.data.loop_triangles)
    print(f"[omega] ship built: {len(parts)} objects, {tris:,} base triangles in {time.time() - t0:.1f}s")
    return parts


def main():
    args = parse_args()
    t_start = time.time()
    scene = bpy.context.scene
    reset_scene()
    out = os.path.abspath(args.out)
    tex_dir = os.path.join(out, "textures")
    tex = build_textures(tex_dir, args.tex_size, seed=11)
    mats = Materials(tex)

    ship = bpy.data.collections.new("OmegaShip")
    scene.collection.children.link(ship)
    build_ship(ship, mats, args.seed, args.engines_on)

    stage = bpy.data.collections.new("Stage")
    scene.collection.children.link(stage)
    setup_camera(scene, SHOT, stage)
    if not args.no_env:
        pcoll, fcoll = build_environment(scene, stage, mats, SHOT)
        setup_lights(scene, stage, SHOT, ship, pcoll, fcoll)
    else:
        setup_lights(scene, stage, SHOT)
        world = bpy.data.worlds.new("OmegaSpace")
        world.color = (0.0, 0.0, 0.0)
        world.use_nodes = True
        bg = world.node_tree.nodes.get("Background")
        if bg is not None:
            bg.inputs["Color"].default_value = (0.0, 0.0, 0.0, 1.0)
        scene.world = world

    if args.res:
        res = tuple(int(v) for v in args.res.lower().split("x"))
    else:
        res = (836, 470) if args.preview else (1920, 1080)
    samples = args.samples or (24 if args.preview else 256)
    setup_render(scene, res, samples)

    if args.save_blend:
        for img in bpy.data.images:
            try:
                img.pack()
            except RuntimeError:
                pass
        path = os.path.join(out, "omega_ship.blend")
        os.makedirs(out, exist_ok=True)
        bpy.ops.wm.save_as_mainfile(filepath=path, compress=True)
        print(f"[omega] saved {path}")

    rdir = os.path.join(out, "renders")
    if args.render:
        os.makedirs(rdir, exist_ok=True)
        render_still(scene, os.path.join(rdir, "omega_hero.png"))
    if args.views:
        os.makedirs(rdir, exist_ok=True)
        cam = scene.camera
        keep = (cam.location.copy(), cam.rotation_euler.copy(), cam.data.lens)
        planet_objs = [o for o in stage.all_objects if o.name.startswith(("Planet", "Fighter"))]
        for o in planet_objs:
            o.hide_render = True
        vres = (960, 540) if args.preview else (1600, 900)
        scene.render.resolution_x, scene.render.resolution_y = vres
        fill = bpy.data.objects.get("Fill_Camera")
        fill_keep = (fill.rotation_euler.copy(), fill.data.energy) if fill else None
        for name, (loc, tgt, lens) in REVIEW_VIEWS.items():
            cam.location = loc
            look_at(cam, tgt)
            cam.data.lens = lens
            if fill:                                  # light the side facing the camera
                fill.rotation_euler = (Vector(tgt) - Vector(loc)).to_track_quat("-Z", "Y").to_euler()
                fill.data.energy = 1.2
            render_still(scene, os.path.join(rdir, f"omega_view_{name}.png"))
        if fill:
            fill.rotation_euler, fill.data.energy = fill_keep
        for o in planet_objs:
            o.hide_render = False
        cam.location, cam.rotation_euler, cam.data.lens = keep
        scene.render.resolution_x, scene.render.resolution_y = res
    if args.export:
        export_for_unreal(ship, out, args.scale, tex_dir, SHOT)
    print(f"[omega] done in {time.time() - t_start:.0f}s")


if __name__ == "__main__":
    main()
