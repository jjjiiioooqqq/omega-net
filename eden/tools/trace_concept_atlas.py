#!/usr/bin/env python3
"""Trace the owner's illustrated concept atlas into structured rasters for the Eden atlas bake.

Input : eden/reference/eden_concept_atlas.webp (1536x1024, Mercator, see docs/CONCEPT_TRACE_NOTES.md)
Output: eden/content/trace/{landness,class,relief,region}.png  (equirectangular, 2048x1024)
        eden/content/trace/trace.json                           (projection, classes, anchors, vents)
        eden/docs/trace/*.png                                    (review images)

The bake never reads illustration pixels directly for heights: it uses these rasters only as
priors (land/ocean, biome family, relief strength, region) and generates real terrain from them.
Dependencies: numpy and Pillow only.
"""
import json, os, sys
import numpy as np
from PIL import Image, ImageDraw

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, 'reference', 'eden_concept_atlas.webp')
OUT = os.path.join(ROOT, 'content', 'trace')
REVIEW = os.path.join(ROOT, 'docs', 'trace')
EW, EH = 2048, 1024  # equirectangular output

# ---------------------------------------------------------------- georeference (Mercator, full wrap)
W, H = 1536, 1024
S = W / (2 * np.pi)          # px per radian
X_HULL, LON_HULL = 1223.5, 114.0
Y_EQ = 301.97                # equator row (puts the Hullfall dot at 24 S)

def px_to_lonlat(x, y):
    lon = LON_HULL + (np.asarray(x, float) - X_HULL) * 360.0 / W
    lon = (lon + 180.0) % 360.0 - 180.0
    lat = np.degrees(np.arctan(np.sinh((Y_EQ - np.asarray(y, float)) / S)))
    return lon, lat

def lonlat_to_px(lon, lat):
    x = X_HULL + (((np.asarray(lon, float) - LON_HULL + 180.0) % 360.0) - 180.0) * W / 360.0
    x = np.mod(x, W)
    y = Y_EQ - S * np.arcsinh(np.tan(np.radians(np.asarray(lat, float))))
    return x, y

# ---------------------------------------------------------------- small image helpers (numpy only)
def box(a, r):
    """Box mean with radius r (window 2r+1), edge-clamped, via an integral image."""
    a = np.asarray(a, np.float64)
    p = np.pad(a, ((r + 1, r), (r + 1, r)) + ((0, 0),) * (a.ndim - 2), mode='edge')
    c = p.cumsum(0).cumsum(1)
    k = 2 * r + 1
    s = c[k:, k:] - c[:-k, k:] - c[k:, :-k] + c[:-k, :-k]
    return s / (k * k)

def dilate(m, r):
    return box(m.astype(np.float64), r) > 1e-9

def erode(m, r):
    return box(m.astype(np.float64), r) > 1 - 1e-9

def label(mask):
    """4-connected component labels (0 = background). Iterative union-find on run segments."""
    h, w = mask.shape
    lab = np.zeros((h, w), np.int32)
    parent = [0]
    def find(i):
        while parent[i] != i:
            parent[i] = parent[parent[i]]
            i = parent[i]
        return i
    prev_runs = []
    for y in range(h):
        row = mask[y]
        d = np.diff(np.concatenate(([0], row.view(np.int8), [0])))
        starts = np.flatnonzero(d == 1)
        ends = np.flatnonzero(d == -1)
        runs = []
        j = 0
        for s, e in zip(starts, ends):
            lbl = 0
            while j < len(prev_runs) and prev_runs[j][1] <= s:
                j += 1
            k = j
            while k < len(prev_runs) and prev_runs[k][0] < e:
                pl = find(prev_runs[k][2])
                if lbl == 0:
                    lbl = pl
                elif pl != lbl:
                    a, b = sorted((lbl, pl))
                    parent[b] = a
                    lbl = a
                k += 1
            if lbl == 0:
                lbl = len(parent)
                parent.append(lbl)
            runs.append((s, e, lbl))
            lab[y, s:e] = lbl
        prev_runs = runs
    roots = np.array([find(i) for i in range(len(parent))], np.int32)
    lab = roots[lab]
    uniq, inv = np.unique(lab, return_inverse=True)
    return inv.reshape(h, w).astype(np.int32), len(uniq) - 1

def inpaint(img, mask, iters=400):
    """Diffusion fill of masked pixels from their unmasked surroundings."""
    out = img.astype(np.float64).copy()
    known = ~mask
    out[mask] = 0
    wsum = known.astype(np.float64)
    acc = out * wsum[..., None]
    for _ in range(iters):
        nb = np.zeros_like(acc)
        nw = np.zeros_like(wsum)
        for dy, dx in ((1, 0), (-1, 0), (0, 1), (0, -1)):
            nb += np.roll(np.roll(acc, dy, 0), dx, 1)
            nw += np.roll(np.roll(wsum, dy, 0), dx, 1)
        upd = mask & (nw > 0)
        acc[upd] = nb[upd] / nw[upd][:, None] * 1.0
        wsum[upd] = 1.0
    out[mask] = acc[mask]
    return out

# ---------------------------------------------------------------- authored corrections (map pixels)
# Text, title, legend, painted clouds/smoke: inpainted before classification.
LABEL_BOXES = [  # x0, y0, x1, y1
    (0, 0, 300, 108),         # title
    (0, 930, 1536, 1024),     # legend strip
    (168, 220, 258, 240), (630, 282, 760, 300), (1225, 220, 1290, 240), (1250, 345, 1352, 375),
    (893, 512, 962, 530), (254, 535, 372, 553), (526, 688, 602, 706),
]
CLOUD_BOXES = [(28, 676, 178, 812), (1222, 496, 1290, 548)]
# Water the colour classifier cannot separate from marsh (lagoons, harbours): polygons in map px.
WATER_POLYS = {
    'Hullfall inlet': [(1112, 428), (1150, 412), (1190, 400), (1232, 392), (1262, 386), (1298, 378),
                       (1302, 386), (1262, 402), (1238, 411), (1214, 421), (1188, 433), (1160, 446),
                       (1132, 455), (1112, 448)],
    'Redglass harbour': [(403, 588), (412, 576), (420, 566), (440, 560), (462, 555), (478, 548), (490, 556),
                         (488, 572), (500, 580), (520, 590), (538, 600), (542, 640), (530, 662), (505, 662),
                         (495, 640), (480, 632), (460, 640), (440, 632), (425, 615), (406, 604)],
    'Undertide lagoon': [(652, 752), (655, 735), (665, 722), (685, 716), (705, 718), (718, 728), (725, 745),
                         (722, 765), (712, 782), (700, 795), (692, 812), (690, 830), (676, 830), (674, 805),
                         (662, 790), (652, 772)],
    'Drowned Archive lagoon': [(803, 380), (810, 372), (822, 368), (838, 372), (850, 382), (858, 398), (860, 415),
                               (852, 430), (846, 445), (842, 472), (828, 472), (826, 440), (818, 425), (806, 410),
                               (800, 395)],
    'Wavegate strait': [(928, 561), (953, 553), (978, 548), (1002, 543), (1032, 546), (1052, 553), (1047, 566),
                        (1027, 566), (1010, 568), (995, 576), (988, 582), (986, 591), (973, 598), (958, 596),
                        (943, 601), (928, 603)],
}
# Land that must exist for authored anchors (Hullfall headland: the wreck lies in shallow water
# against a cliffed shore at exactly 24 S, 114 E, so the headland's south edge passes the dot).
LAND_POLYS = {
    'Hullfall headland': [(1212, 386), (1222, 384), (1230, 392), (1228, 400), (1226.5, 407.6), (1221, 407.6),
                          (1216, 398)],
}
# Region seeds (map px): every land pixel takes the region of its nearest seed.
REGION_SEEDS = {
    'Orison': [(700, 520), (650, 650), (630, 760), (660, 470)],
    'Vesper': [(900, 480), (1050, 430), (1200, 400), (1000, 650), (1150, 600), (1100, 800), (1300, 500), (900, 760)],
    'Tarn': [(200, 600), (300, 700), (400, 650), (150, 450), (470, 520), (200, 780)],
    'Kesh': [(1050, 250), (1200, 250), (1300, 300), (980, 220)],
    'Morrow': [(790, 380), (800, 300)],
    'Aster': [(280, 320), (200, 300), (360, 290)],
    'SunderIsles': [(400, 400), (580, 330), (540, 610), (310, 420)],
    'Hoarcap': [(450, 150), (300, 140), (370, 60), (530, 170), (600, 130)],
    'Rimeshield': [(1180, 70), (1300, 130), (1350, 80), (1250, 60)],
    'LanternArchipelago': [(1420, 330), (1460, 180), (1480, 340), (1440, 260)],
    'EmberChain': [(50, 470)],
}
REGION_IDS = {'Orison': 1, 'Morrow': 2, 'Vesper': 3, 'Tarn': 4, 'Kesh': 5, 'Aster': 6, 'Rimeshield': 7,
              'Hoarcap': 8, 'LanternArchipelago': 9, 'SunderIsles': 10, 'EmberChain': 11}

# City icons are drawn far larger than the cities (40-100 px = 600-2,500 km). Inside these circles
# the class is replaced by the surrounding lowland class and relief is flattened.
CITY_ICONS = [(320, 327.5, 34), (807.5, 369, 40), (1189, 277.5, 36), (398.5, 596, 46), (992, 586.5, 36),
              (634, 753.5, 40)]
CLASSES = ['ocean', 'bluegreen', 'crimson', 'marsh', 'desert', 'volcanic', 'highland', 'frost']
# Prototype colours (mean RGB). Legend swatch means from CONCEPT_TRACE_NOTES.md plus map-sampled
# olive lowland (treated as bluegreen) and bright crimson canopy.
PROTOS = [
    ('bluegreen', (21, 61, 62)), ('bluegreen', (64, 78, 48)), ('bluegreen', (45, 70, 50)),
    ('crimson', (76, 50, 52)), ('crimson', (120, 45, 45)),
    ('marsh', (61, 103, 92)), ('bluegreen', (54, 82, 70)),
    ('desert', (167, 134, 97)), ('desert', (130, 105, 75)),
    ('volcanic', (49, 46, 43)), ('volcanic', (35, 33, 32)),
    ('highland', (133, 136, 137)), ('highland', (95, 98, 96)),
    ('frost', (140, 170, 191)), ('frost', (190, 205, 215)),
]

def poly_mask(polys, w=W, h=H):
    m = Image.new('L', (w, h), 0)
    d = ImageDraw.Draw(m)
    for pts in polys:
        d.polygon(pts, fill=255)
    return np.array(m) > 0

def main():
    os.makedirs(OUT, exist_ok=True)
    os.makedirs(REVIEW, exist_ok=True)
    rgb = np.array(Image.open(SRC).convert('RGB'), np.float64)
    assert rgb.shape == (H, W, 3), rgb.shape
    lum = rgb.mean(axis=2)
    sat = (rgb.max(axis=2) - rgb.min(axis=2)) / np.maximum(rgb.max(axis=2), 1)

    # 1. inpaint text, leader lines, clouds and smoke
    boxes = np.zeros((H, W), bool)
    for x0, y0, x1, y1 in LABEL_BOXES:
        boxes[y0:y1, x0:x1] = True
    white = (lum > 150) & (sat < 0.22)
    thin_white = white & ~dilate(erode(white, 2), 2)
    text = boxes | thin_white
    text[930:, :] = True
    text[:108, :300] = (lum[:108, :300] > 60) | text[:108, :300]
    clouds = np.zeros((H, W), bool)
    for x0, y0, x1, y1 in CLOUD_BOXES:
        sub = (lum[y0:y1, x0:x1] > 120) & (sat[y0:y1, x0:x1] < 0.25)
        clouds[y0:y1, x0:x1] = sub
    fill = dilate(text | dilate(clouds, 1), 1)
    clean = inpaint(rgb, fill)
    # legend strip and title are ocean: force dark ocean colour there
    clean[935:, :] = (1, 26, 37)

    # 2. land / ocean
    r5 = box(clean[..., 0], 2)
    land = r5 > 10
    g, r, b = clean[..., 1], clean[..., 0], clean[..., 2]
    std5 = np.sqrt(np.maximum(box(clean.mean(2) ** 2, 2) - box(clean.mean(2), 2) ** 2, 0))
    teal = land & ~fill & (g > 104) & (b > 88) & (g - r > 48) & (std5 < 9)
    ocean = ~land
    tl, n = label(teal)
    touch = np.unique(tl[dilate(ocean, 2) & (tl > 0)])
    teal_water = np.isin(tl, touch[touch > 0])
    water = ocean | teal_water | poly_mask(WATER_POLYS.values())
    water &= ~poly_mask(LAND_POLYS.values())
    land = ~water
    # remove specks: land components smaller than 6 px, water holes smaller than 6 px (not ocean-connected)
    ll, nl = label(land)
    sizes = np.bincount(ll.ravel())
    land &= sizes[ll] >= 6
    wl, nw = label(~land)
    sizes = np.bincount(wl.ravel())
    big = sizes >= 6
    big[0] = False
    land |= ~big[wl] & (wl > 0)

    # 3. biome class (nearest prototype on 7x7 mean colour), mode filtered
    mean7 = box(clean, 3)
    feats = mean7.reshape(-1, 3)
    pc = np.array([p[1] for p in PROTOS], np.float64)
    d2 = ((feats[:, None, :] - pc[None, :, :]) ** 2).sum(-1)
    nearest = d2.argmin(1)
    cls_of_proto = np.array([CLASSES.index(p[0]) for p in PROTOS])
    cls = cls_of_proto[nearest].reshape(H, W)
    # lava (bright orange) marks volcanic ground strongly
    lava = ((clean[..., 0] > 200) & (clean[..., 1] > 80) & (clean[..., 1] < 170) & (clean[..., 2] < 80) &
            (clean[..., 0] - clean[..., 1] > 60))
    cls[dilate(lava, 6) & land] = CLASSES.index('volcanic')
    cls[~land] = 0
    onehot = np.stack([(cls == k).astype(np.float64) for k in range(len(CLASSES))], -1)
    votes = box(onehot, 4)
    votes[..., 0] = -1
    cls = np.where(land, votes.argmax(-1), 0)
    # pale salt flats inside the deserts look like grey highland rock: they are desert floor
    clean_lum = box(clean.mean(2), 2)
    clean_sat = box((clean.max(2) - clean.min(2)) / np.maximum(clean.max(2), 1), 2)
    pale = (clean_lum > 140) & (clean_sat < 0.25)
    near_desert = dilate(cls == CLASSES.index('desert'), 10)
    cls[pale & near_desert & land & (cls == CLASSES.index('highland'))] = CLASSES.index('desert')
    # tidal marsh is a coastal / riverside family: far from water it is lowland forest
    near_water = dilate(~land, 14)
    cls[(cls == CLASSES.index('marsh')) & ~near_water] = CLASSES.index('bluegreen')
    # city icons: surrounding lowland class, no relief
    yy0, xx0 = np.mgrid[0:H, 0:W]
    icon_mask = np.zeros((H, W), bool)
    for cx, cy, rad in CITY_ICONS:
        d2c = (xx0 - cx) ** 2 + (yy0 - cy) ** 2
        inner = (d2c <= rad * rad) & land
        ring = (d2c > rad * rad) & (d2c <= (rad + 14) ** 2) & land
        lowland = [CLASSES.index(c) for c in ('bluegreen', 'crimson', 'marsh', 'desert')]
        counts = [np.count_nonzero(ring & (cls == k)) for k in lowland]
        cls[inner] = lowland[int(np.argmax(counts))] if max(counts) > 0 else CLASSES.index('bluegreen')
        icon_mask |= d2c <= rad * rad

    # 4. relief strength: mountain classes + texture energy
    mountain = np.isin(cls, [CLASSES.index('highland'), CLASSES.index('frost')]).astype(np.float64)
    volc = (cls == CLASSES.index('volcanic')).astype(np.float64)
    tex = np.sqrt(np.maximum(box(lum ** 2, 4) - box(lum, 4) ** 2, 0))
    texn = np.clip((tex - 8) / 30, 0, 1)
    relief = np.clip(0.65 * box(mountain, 6) + 0.30 * box(volc, 6) + 0.35 * box(texn, 3) * land, 0, 1)
    relief[~land] = 0
    relief[icon_mask] = np.minimum(relief[icon_mask], 0.06)

    # 5. regions (nearest seed, land only)
    seeds = [(x, y, REGION_IDS[name]) for name, pts in REGION_SEEDS.items() for x, y in pts]
    yy, xx = np.mgrid[0:H, 0:W]
    best = np.full((H, W), 1e18)
    region = np.zeros((H, W), np.uint8)
    for x, y, rid in seeds:
        dx = np.abs(xx - x)
        dx = np.minimum(dx, W - dx)
        d = dx * dx + (yy - y) ** 2
        upd = d < best
        best[upd] = d[upd]
        region[upd] = rid
    region[~land] = 0

    # 6. vents: lava clusters
    vl, nv = label(dilate(lava, 2))
    vents = []
    for k in range(1, nv + 1):
        ys, xs = np.nonzero(vl == k)
        if len(xs) < 12:
            continue
        lon, lat = px_to_lonlat(xs.mean(), ys.mean())
        vents.append({'px': [round(float(xs.mean()), 1), round(float(ys.mean()), 1)], 'lat': round(float(lat), 3),
                      'lon': round(float(lon), 3), 'pixels': int(len(xs))})

    # 7. resample to equirectangular (lon -180..180 west->east, lat 90..-90 top->bottom)
    lon = -180.0 + (np.arange(EW) + 0.5) * 360.0 / EW
    lat = 90.0 - (np.arange(EH) + 0.5) * 180.0 / EH
    LON, LAT = np.meshgrid(lon, lat)
    px, py = lonlat_to_px(LON, np.clip(LAT, -89.9, 89.9))
    inside = (py >= 0) & (py <= H - 1)
    pyc = np.clip(py, 0, H - 1)

    def bilinear(a):
        x0 = np.floor(px - 0.5).astype(int)
        y0 = np.floor(pyc - 0.5).astype(int)
        fx = px - 0.5 - x0
        fy = pyc - 0.5 - y0
        x0m, x1m = np.mod(x0, W), np.mod(x0 + 1, W)
        y0c, y1c = np.clip(y0, 0, H - 1), np.clip(y0 + 1, 0, H - 1)
        return (a[y0c, x0m] * (1 - fx) * (1 - fy) + a[y0c, x1m] * fx * (1 - fy) +
                a[y1c, x0m] * (1 - fx) * fy + a[y1c, x1m] * fx * fy)

    def nearest_s(a):
        return a[np.clip(np.floor(pyc).astype(int), 0, H - 1), np.mod(np.floor(px).astype(int), W)]

    landness = bilinear(box(land.astype(np.float64), 1))
    landness[~inside] = 0
    e_cls = nearest_s(cls).astype(np.uint8)
    e_cls[~inside] = 0
    e_relief = bilinear(relief)
    e_relief[~inside] = 0
    e_region = nearest_s(region).astype(np.uint8)
    e_region[~inside] = 0

    Image.fromarray(np.clip(landness * 255 + 0.5, 0, 255).astype(np.uint8)).save(os.path.join(OUT, 'landness.png'), optimize=True)
    Image.fromarray(e_cls).save(os.path.join(OUT, 'class.png'), optimize=True)
    Image.fromarray(np.clip(e_relief * 255 + 0.5, 0, 255).astype(np.uint8)).save(os.path.join(OUT, 'relief.png'), optimize=True)
    Image.fromarray(e_region).save(os.path.join(OUT, 'region.png'), optimize=True)

    meta = {
        'source': 'eden/reference/eden_concept_atlas.webp', 'trace_version': 1,
        'projection': {'type': 'mercator', 'px_per_rad': S, 'x_hullfall': X_HULL, 'lon_hullfall': LON_HULL,
                       'y_equator': Y_EQ, 'map_lat_top': float(px_to_lonlat(0, 0)[1]),
                       'map_lat_bottom': float(px_to_lonlat(0, H)[1])},
        'raster': {'width': EW, 'height': EH, 'layout': 'equirectangular, row 0 = 90N, col 0 = 180W'},
        'classes': CLASSES, 'regions': REGION_IDS, 'vents': vents,
        'land_fraction_map_px': float(land[:930].mean()),
        'land_fraction_globe': float((landness > 0.5).astype(np.float64).mean()),
    }
    with open(os.path.join(OUT, 'trace.json'), 'w') as f:
        json.dump(meta, f, indent=1)

    # review images
    pal = np.array([(6, 30, 44), (30, 110, 100), (170, 50, 55), (90, 170, 150), (205, 165, 110),
                    (60, 50, 45), (150, 150, 150), (200, 225, 245)], np.uint8)
    rev = pal[cls]
    edge = land ^ erode(land, 1)
    rev[edge] = (255, 255, 0)
    side = np.concatenate([rgb.astype(np.uint8), rev], axis=1)
    Image.fromarray(side).resize((W, H // 2)).save(os.path.join(REVIEW, 'trace_review.png'))
    over = rgb.astype(np.uint8).copy()
    over[edge] = (255, 255, 0)
    over[fill] = (255, 0, 255)
    Image.fromarray(over).save(os.path.join(REVIEW, 'trace_coast_overlay.png'))
    Image.fromarray(pal[e_cls]).save(os.path.join(REVIEW, 'trace_equirect_classes.png'))
    print(json.dumps({k: meta[k] for k in ('land_fraction_map_px', 'land_fraction_globe')}), 'vents', len(vents))

if __name__ == '__main__':
    main()
