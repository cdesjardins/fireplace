"""Fetch the shore's 3D models and bake them into assets/props.pak.

Round the fire pit stand CC0 models from Poly Haven (polyhaven.com),
photo-scanned: a tree stump, a fallen trunk, mossy rocks, ferns and dry
branches. The spruces, two big ones and two young ones, are made here, from
Poly Haven's photographs of fir twigs and bark: a trunk flaring into its
roots, dead stubs low down, then whorls of drooping branches, each carrying
cards of fir spray. This script

    python tools/props.py fetch    downloads each model's glTF file, its
                                   buffer and textures, the alpha masks the
                                   glTF files leave out, and the spruce's
                                   textures, into build/polyhaven_models
    python tools/props.py bake     turns them into assets/props.pak

The pak comes with the source, so building the screensaver does not need
Python; run this only to change the props. Needs Python 3.8+, numpy and
Pillow. assets/LICENSE-props.txt credits the models and textures.

Model space in the pak: metres, y up, the ground at y = 0, the model (or
each group) centred on the origin in x and z. The screensaver places,
turns and scales each one (src/render_props.cpp).

Each model is one mesh blob, <name>/mesh (layout in mesh_blob), and three
JPEGs per material, numbered in the mesh's material order:
    <name>/<i>.color   albedo (sRGB)
    <name>/<i>.nrm     tangent-space normal x and y (OpenGL: +y is up the
                       image) in red and green, occlusion in blue
    <name>/<i>.rm      roughness in red, metalness in green
and for foliage a fourth, <name>/<i>.alpha, its coverage (grey).

A model whose nodes are separate objects (the rocks of a set, the ferns)
keeps each node as a group of its own, for the screensaver to stand each
one where it likes. Each group also brings its shadow proxies: capsules
standing in for it in the ray-traced scene, where they cast the sun's, the
moon's and the fire's shadows and darken the ground under them.
"""
import argparse
import hashlib
import io
import json
import math
import struct
import sys
import urllib.request
from pathlib import Path

import numpy as np
from PIL import Image

ROOT = Path(__file__).resolve().parent.parent
CACHE = ROOT / "build" / "polyhaven_models"
PAK = ROOT / "assets" / "props.pak"

API = "https://api.polyhaven.com/files/"
USER_AGENT = "fireplace-asset-fetch"

# name: what the screensaver calls it; asset and res: the Poly Haven model
# and texture size; groups: keep each node as a group of its own; alpha:
# per material, the Poly Haven map with its coverage (the glTF leaves it
# out); foliage: materials lit as leaves (both sides, light through them);
# proxy: how its shadow proxies are made ("solid" or "bush").
PROPS = [
    # A mossy stump with spreading roots, 57 cm tall.
    {"name": "stump", "asset": "tree_stump_01", "res": "2k", "proxy": "solid"},
    # A fallen trunk, 3 m long, low enough to sit on.
    {"name": "trunk", "asset": "dead_tree_trunk", "res": "2k", "proxy": "solid"},
    # Six mossy boulders, each about 2 m across (the screensaver shrinks them).
    {"name": "rocks", "asset": "rock_moss_set_01", "res": "2k", "groups": True, "proxy": "solid"},
    # Four ferns.
    {"name": "ferns", "asset": "fern_02", "res": "2k", "groups": True, "alpha": {"fern_02": "Alpha"},
     "foliage": ["fern_02"], "proxy": "bush"},
    # Three dry branches.
    {"name": "branches", "asset": "dry_branches_medium_01", "res": "1k", "groups": True, "proxy": "solid"},
    # The spruces, made by spruce_mesh in fir_tree_01's bark and twigs.
    {"name": "spruce", "spruce": "fir_tree_01", "res": "2k"},
]

# The spruces, one group each: (seed, height, how high the live crown
# starts, base radius of the trunk, radius of the crown at its base). Two
# big ones, whose crowns start high enough for the visitors to walk under,
# and two young ones, green to the ground.
SPRUCES = [
    (7, 17.0, 1.75, 0.25, 2.7),
    (19, 19.5, 2.05, 0.29, 3.0),
    (31, 3.3, 0.2, 0.055, 1.05),
    (43, 4.6, 0.3, 0.075, 1.4),
]

# fir_tree_01's twig atlas (2048 square): the sprays, each (x0, y0, x1, y1)
# in pixels with its stem at the bottom middle. A big spray is about 45 cm
# long. The branches under them are the trunk's bark.
TWIG_ATLAS = 2048
SPRAYS = [
    (628, 820, 1320, 1588),
    (1300, 924, 1960, 1700),
    (1336, 84, 1920, 756),
    (388, 96, 880, 640),
    (1008, 532, 1292, 820),
    (792, 592, 940, 784),
    (1104, 200, 1208, 468),
]
SPRAY_WEIGHTS = [3.0, 3.0, 2.5, 2.0, 1.2, 0.6, 0.6]
SPRAY_METRES_PER_PX = 0.45 / 768.0
# fir_tree_01's bark photo covers about this many metres.
BARK_TILE = 1.2
# The fir's sprays are a yellow green, about (0.08, 0.11, 0.03) linear; a
# spruce's needles are darker and bluer, about (0.04, 0.075, 0.04).
SPRUCE_TINT = (0.5, 0.68, 1.4)

FLAG_CUTOUT = 2
FLAG_FOLIAGE = 4
SPRUCE_MAPS = ["bark_diff", "bark_nor_gl", "bark_arm", "twig_diff", "twig_alpha", "twig_nor_gl", "twig_arm"]


# ------------------------------------------------------------------ fetch

def http_get(url):
    req = urllib.request.Request(url, headers={"User-Agent": USER_AGENT})
    with urllib.request.urlopen(req, timeout=120) as r:
        data = r.read()
    return data


def fetch_file(url, md5, target):
    target.parent.mkdir(parents=True, exist_ok=True)
    if target.exists() and hashlib.md5(target.read_bytes()).hexdigest() == md5:
        print("  have %s" % target.name)
    else:
        print("  get  %s" % url)
        data = http_get(url)
        if hashlib.md5(data).hexdigest() != md5:
            raise RuntimeError("%s: checksum mismatch" % url)
        target.write_bytes(data)


def map_path(asset, key, res):
    """Where a single map fetched by its Poly Haven key is kept."""
    return CACHE / asset / "textures" / ("%s_%s_%s.jpg" % (asset, key, res))


def fetch_maps(asset, res, keys):
    files = json.loads(http_get(API + asset))
    for key in keys:
        item = files[key][res]["jpg"]
        fetch_file(item["url"], item["md5"], map_path(asset, key, res))


def fetch_model(asset, res):
    entry = json.loads(http_get(API + asset))["gltf"][res]["gltf"]
    files = [(Path(entry["url"]).name, entry)] + sorted(entry.get("include", {}).items())
    for rel, item in files:
        fetch_file(item["url"], item["md5"], CACHE / asset / rel)


def cmd_fetch(args):
    for p in PROPS:
        if not args.only or p["name"] in args.only:
            if "spruce" in p:
                print("%s (%s maps, %s)" % (p["name"], p["spruce"], p["res"]))
                fetch_maps(p["spruce"], p["res"], SPRUCE_MAPS)
            else:
                print("%s (%s, %s)" % (p["name"], p["asset"], p["res"]))
                fetch_model(p["asset"], p["res"])
                if "alpha" in p:
                    fetch_maps(p["asset"], p["res"], sorted(set(p["alpha"].values())))
    return 0


# ------------------------------------------------------------------- glTF

class Gltf:
    """Just enough of glTF 2.0 for Poly Haven's models: meshes, node transforms, PBR materials."""

    TYPES = {"SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4}
    COMPONENTS = {5121: np.uint8, 5123: np.uint16, 5125: np.uint32, 5126: np.float32}

    def __init__(self, path):
        self.dir = path.parent
        self.doc = json.loads(path.read_text(encoding="utf-8"))
        self.buffers = [(self.dir / b["uri"]).read_bytes() for b in self.doc["buffers"]]

    def accessor(self, index):
        a = self.doc["accessors"][index]
        view = self.doc["bufferViews"][a["bufferView"]]
        n = self.TYPES[a["type"]]
        dtype = np.dtype(self.COMPONENTS[a["componentType"]])
        offset = view.get("byteOffset", 0) + a.get("byteOffset", 0)
        stride = view.get("byteStride", n * dtype.itemsize)
        raw = np.frombuffer(self.buffers[view["buffer"]], dtype=np.uint8, count=stride * (a["count"] - 1) + n * dtype.itemsize,
                            offset=offset)
        rows = np.lib.stride_tricks.as_strided(raw, shape=(a["count"], n * dtype.itemsize), strides=(stride, 1))
        out = np.ascontiguousarray(rows).view(dtype).reshape(a["count"], n)
        return out if n > 1 else out[:, 0]

    def node_matrix(self, node):
        if "matrix" in node:
            m = np.array(node["matrix"], dtype=np.float64).reshape(4, 4).T
        else:
            t = np.array(node.get("translation", [0.0, 0.0, 0.0]))
            x, y, z, w = node.get("rotation", [0.0, 0.0, 0.0, 1.0])
            s = np.array(node.get("scale", [1.0, 1.0, 1.0]))
            r = np.array([
                [1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)],
                [2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)],
                [2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)],
            ])
            m = np.eye(4)
            m[:3, :3] = r * s[None, :]
            m[:3, 3] = t
        return m

    def mesh_nodes(self):
        """(node name, world matrix, mesh index) for the scene's meshes, children included."""
        found = []

        def walk(index, parent):
            node = self.doc["nodes"][index]
            m = parent @ self.node_matrix(node)
            if "mesh" in node:
                found.append((node.get("name"), m, node["mesh"]))
            for c in node.get("children", []):
                walk(c, m)

        scene = self.doc["scenes"][self.doc.get("scene", 0)]
        for root in scene["nodes"]:
            walk(root, np.eye(4))
        return found

    def image_path(self, texture_ref):
        tex = self.doc["textures"][texture_ref["index"]]
        return self.dir / self.doc["images"][tex["source"]]["uri"]


# ------------------------------------------------------------------- bake

def compute_tangents(pos, nrm, uv, tris):
    """Per-vertex tangent (xyz) and bitangent sign (w); uv with v up the image."""
    p0, p1, p2 = pos[tris[:, 0]], pos[tris[:, 1]], pos[tris[:, 2]]
    t0, t1, t2 = uv[tris[:, 0]], uv[tris[:, 1]], uv[tris[:, 2]]
    e1, e2 = p1 - p0, p2 - p0
    d1, d2 = t1 - t0, t2 - t0
    det = d1[:, 0] * d2[:, 1] - d2[:, 0] * d1[:, 1]
    r = np.where(np.abs(det) > 1e-14, 1.0 / np.where(det == 0.0, 1.0, det), 0.0)[:, None]
    sdir = (e1 * d2[:, 1:2] - e2 * d1[:, 1:2]) * r
    tdir = (e2 * d1[:, 0:1] - e1 * d2[:, 0:1]) * r
    tan = np.zeros_like(pos)
    bit = np.zeros_like(pos)
    for k in range(3):
        np.add.at(tan, tris[:, k], sdir)
        np.add.at(bit, tris[:, k], tdir)
    t = tan - nrm * np.sum(nrm * tan, axis=1, keepdims=True)
    length = np.linalg.norm(t, axis=1, keepdims=True)
    fallback = np.cross(nrm, np.array([0.0, 1.0, 0.0]))
    fallback_len = np.linalg.norm(fallback, axis=1, keepdims=True)
    fallback = np.where(fallback_len > 1e-6, fallback / np.maximum(fallback_len, 1e-6), np.array([1.0, 0.0, 0.0]))
    t = np.where(length > 1e-12, t / np.maximum(length, 1e-15), fallback)
    w = np.where(np.sum(np.cross(nrm, t) * bit, axis=1) < 0.0, -1.0, 1.0)
    return np.concatenate([t, w[:, None]], axis=1)


def load_gltf_prop(prop):
    """The model's meshes in one list: each node a group if asked, standing on y = 0 at its centre."""
    folder = CACHE / prop["asset"]
    gl = Gltf(folder / ("%s_%s.gltf" % (prop["asset"], prop["res"])))
    pos, nrm, uv, tris, tri_mat, tri_group = [], [], [], [], [], []
    materials = []
    base = 0
    for node_index, (_, m, mesh_index) in enumerate(gl.mesh_nodes()):
        group = node_index if prop.get("groups") else 0
        for prim in gl.doc["meshes"][mesh_index]["primitives"]:
            mat = gl.doc["materials"][prim["material"]]
            if mat["name"] not in [x["name"] for x in materials]:
                materials.append(mat)
            p = gl.accessor(prim["attributes"]["POSITION"]).astype(np.float64)
            p = p @ m[:3, :3].T + m[:3, 3]
            n = gl.accessor(prim["attributes"]["NORMAL"]).astype(np.float64) @ np.linalg.inv(m[:3, :3]).T
            n /= np.maximum(np.linalg.norm(n, axis=1, keepdims=True), 1e-12)
            idx = gl.accessor(prim["indices"]).astype(np.int64).reshape(-1, 3)
            pos.append(p)
            nrm.append(n)
            uv.append(gl.accessor(prim["attributes"]["TEXCOORD_0"]).astype(np.float64))
            tris.append(idx + base)
            tri_mat.append(np.full(len(idx), [x["name"] for x in materials].index(mat["name"])))
            tri_group.append(np.full(len(idx), group))
            base += len(p)
    pos = np.concatenate(pos)
    tris = np.concatenate(tris)
    tri_group = np.concatenate(tri_group)
    # The scans' own ground is y = 0 (their roots and buried parts go
    # below it): keep it, and centre each group on its own middle.
    for g in np.unique(tri_group):
        verts = np.unique(tris[tri_group == g].ravel())
        glo, ghi = pos[verts].min(axis=0), pos[verts].max(axis=0)
        pos[verts] -= np.array([(glo[0] + ghi[0]) * 0.5, 0.0, (glo[2] + ghi[2]) * 0.5])
    return {
        "gltf": gl, "pos": pos, "nrm": np.concatenate(nrm), "uv": np.concatenate(uv), "tris": tris,
        "tri_mat": np.concatenate(tri_mat), "tri_group": tri_group, "materials": materials,
    }


# -------------------------------------------------------------- the spruce

class MeshBuilder:
    """Vertices, normals, uv, occlusion and triangles, added a piece at a time."""

    def __init__(self):
        self.pos, self.nrm, self.uv, self.occ = [], [], [], []
        self.tris, self.mat = [], []
        self.count = 0

    def add(self, pos, nrm, uv, occ, tris, material):
        self.pos.append(np.asarray(pos, dtype=np.float64))
        self.nrm.append(np.asarray(nrm, dtype=np.float64))
        self.uv.append(np.asarray(uv, dtype=np.float64))
        self.occ.append(np.asarray(occ, dtype=np.float64))
        t = np.asarray(tris, dtype=np.int64) + self.count
        self.tris.append(t)
        self.mat.append(np.full(len(t), material))
        self.count += len(pos)

    def arrays(self):
        return (np.concatenate(self.pos), np.concatenate(self.nrm), np.concatenate(self.uv), np.concatenate(self.occ),
                np.concatenate(self.tris), np.concatenate(self.mat))


def grid_tris(rows, cols):
    """Triangles over a rows x cols grid of vertices."""
    tris = []
    for i in range(rows - 1):
        for j in range(cols - 1):
            a = i * cols + j
            b = a + 1
            c = a + cols + 1
            d = a + cols
            tris.append((a, b, c))
            tris.append((a, c, d))
    return tris


def trunk_radius(y, height, rb):
    return rb * max(1.0 - y / height, 0.0) ** 0.9 + 0.008


def spruce_trunk(mb, rng, height, rb, crown_low):
    """The trunk: bark round a tapering stem, flaring into buttress roots at the ground."""
    sides = 28
    ys = np.concatenate([np.linspace(-0.12, 0.6, 10), np.linspace(0.75, 3.0, 10), np.linspace(3.6, height, 18)])
    phase = rng.uniform(0.0, 2.0 * math.pi)
    lobes = int(rng.integers(4, 7))
    repeat = max(1, round(2.0 * math.pi * rb * 1.3 / BARK_TILE))
    pos, nrm, uv, occ = [], [], [], []
    for y in ys:
        r = trunk_radius(max(y, 0.0), height, rb)
        lean = 0.0025 * y * y / height
        for j in range(sides + 1):
            a = 2.0 * math.pi * j / sides
            buttress = 0.55 * math.exp(-max(y, 0.0) / 0.32) * (0.35 + 0.65 * max(math.cos(lobes * a + phase), 0.0) ** 2)
            rr = r * (1.0 + buttress)
            pos.append((math.cos(a) * rr + lean, y, math.sin(a) * rr))
            nrm.append((math.cos(a), 0.25 * buttress, math.sin(a)))
            uv.append((repeat * j / sides, -y / BARK_TILE))
            occ.append(0.5 if y > crown_low else 0.78)
    mb.add(pos, nrm, uv, occ, grid_tris(len(ys), sides + 1), 0)


def branch_point(start, d, length, slope, droop, upturn, s):
    """A point s (0 to 1) along a branch and its direction there."""
    h = length * (slope * s - droop * s * s + upturn * s * s * s)
    p = start + d * (length * s) + np.array([0.0, h, 0.0])
    dh = length * (slope - 2.0 * droop * s + 3.0 * upturn * s * s)
    t = d * length + np.array([0.0, dh, 0.0])
    return p, t / np.linalg.norm(t)


def stem_tube(mb, path, radii, occlusion):
    """A thin tube of the trunk's bark along the points of path, lit as wood, not needles."""
    sides = 4
    pos, nrm, uv, occ = [], [], [], []
    along = 0.0
    for i, (p, t) in enumerate(path):
        if i > 0:
            along += np.linalg.norm(p - path[i - 1][0])
        side = np.cross(t, [0.0, 1.0, 0.0])
        if np.linalg.norm(side) > 1e-6:
            side = side / np.linalg.norm(side)
        else:
            side = np.array([1.0, 0.0, 0.0])
        up = np.cross(side, t)
        for j in range(sides + 1):
            a = 2.0 * math.pi * j / sides
            n = side * math.cos(a) + up * math.sin(a)
            pos.append(p + n * radii[i])
            nrm.append(n)
            uv.append((0.25 * j / sides, along / BARK_TILE))
            occ.append(occlusion)
    mb.add(pos, nrm, uv, occ, grid_tris(len(path), sides + 1), 0)


def spray_card(mb, base, direction, plate_normal, size, bend_normal, occlusion, spray):
    """One card of fir spray: its stem at base, pointing along direction, in the plate of plate_normal."""
    x0, y0, x1, y1 = SPRAYS[spray]
    k = SPRAY_METRES_PER_PX * size
    width = np.cross(plate_normal, direction)
    width /= max(np.linalg.norm(width), 1e-6)
    xc = (x0 + x1) * 0.5
    # The stem tucks back into the branch a little.
    b = base - direction * (0.06 * (y1 - y0) * k)
    corners = [(x0, y1), (x1, y1), (x1, y0), (x0, y0)]
    pos = [b + width * ((x - xc) * k) + direction * ((y1 - y) * k) for x, y in corners]
    # A spray that would hang into the ground rests on it instead.
    low = min(q[1] for q in pos)
    if low < 0.03:
        pos = [q + np.array([0.0, 0.03 - low, 0.0]) for q in pos]
    uv = [(x / TWIG_ATLAS, y / TWIG_ATLAS) for x, y in corners]
    # Foliage is lit with normals bent out of the crown, the same on both faces.
    n = bend_normal + plate_normal * (0.35 if plate_normal[1] >= 0.0 else -0.35)
    n /= np.linalg.norm(n)
    mb.add(pos, [n] * 4, uv, [occlusion] * 4, [(0, 1, 2), (0, 2, 3)], 1)


def spruce_branch(mb, rng, y, az, length, frac, live, height, rb, crown_r):
    """A branch from the trunk at height y, azimuth az: a drooping stem with sprays along it, or a dead stub."""
    d = np.array([math.cos(az), 0.0, math.sin(az)])
    start = np.array([0.0, y, 0.0]) + d * (trunk_radius(y, height, rb) * 0.85)
    low = 1.0 - frac
    slope = 0.35 * frac - 0.25 * low + rng.uniform(-0.08, 0.08)
    droop = (0.08 + 0.35 * low) * rng.uniform(0.7, 1.3) if live else 0.05
    turn = rng.uniform(0.4, 0.8) if live else 0.0
    # A low branch of a young tree droops no further than the ground lets it.
    lowest = (0.15 - y) / length
    if slope - droop * (1.0 - turn) < lowest:
        droop = max((slope - lowest) / (1.0 - turn), 0.0)
    upturn = droop * turn
    steps = 6
    path = [branch_point(start, d, length, slope, droop, upturn, s) for s in np.linspace(0.0, 1.0, steps)]
    rb_branch = 0.006 + 0.010 * min(length / 2.5, 1.2)
    radii = [rb_branch * (1.0 - 0.85 * s) for s in np.linspace(0.0, 1.0, steps)]
    rel_mid = min(length * 0.6 / max(crown_r, 0.3), 1.0)
    stem_tube(mb, path, radii, 0.3 + 0.3 * rel_mid if live else 0.5)
    if live:
        n_pos = max(2, int(length / 0.16))
        probs = np.array(SPRAY_WEIGHTS) / sum(SPRAY_WEIGHTS)
        bare = 0.14 if height > 8.0 else 0.06
        for i, s in enumerate(np.linspace(bare, 1.0, n_pos)):
            p, t = branch_point(start, d, length, slope, droop, upturn, s)
            side_h = np.cross(t, [0.0, 1.0, 0.0])
            side_h /= max(np.linalg.norm(side_h), 1e-6)
            plate_n = np.cross(side_h, t)
            radial = np.array([p[0], 0.0, p[2]])
            r_now = np.linalg.norm(radial)
            radial = radial / max(r_now, 1e-6)
            bend = radial * 0.8 + np.array([0.0, 0.55, 0.0])
            bend /= np.linalg.norm(bend)
            rel = min(r_now / max(crown_r * (1.0 - (y / height) * 0.9), 0.3), 1.0)
            occ = float(np.clip(0.28 + 0.72 * rel ** 1.3, 0.25, 1.0) * (0.62 + 0.38 * min(y / 5.0, 1.0)))
            mid = math.sin(math.pi * min(s, 0.92))
            last = i == n_pos - 1
            for side in ((0.0,) if last else (-1.0, 1.0)):
                # Each spray leaves the branch at an angle, in a plate tilted
                # round the branch, the lower ones hanging their twigs down.
                roll = rng.uniform(-0.9, 0.9)
                side_r = side_h * math.cos(roll) + plate_n * math.sin(roll)
                pn = np.cross(side_r, t)
                pn /= np.linalg.norm(pn)
                angle = rng.uniform(0.45, 1.05)
                direction = t * math.cos(angle) + side_r * (side * math.sin(angle))
                direction = direction + np.array([0.0, -rng.uniform(0.05, 0.55) * (0.3 + 0.7 * low), 0.0])
                direction /= np.linalg.norm(direction)
                pn = pn - direction * np.dot(pn, direction)
                pn /= max(np.linalg.norm(pn), 1e-6)
                if last:
                    spray = int(rng.choice([2, 3, 4]))
                else:
                    spray = int(rng.choice(len(SPRAYS), p=probs))
                size = rng.uniform(0.75, 1.25) * (0.7 + 0.45 * mid) * (0.75 + 0.35 * min(length / 2.5, 1.0))
                spray_card(mb, p, direction, pn, size, bend, occ, spray)
            if not last and rng.uniform() < 0.8:
                # A shoot rising from the top of the branch, leaning outwards.
                rise = rng.uniform(0.35, 0.8)
                lean = rng.uniform(-0.35, 0.35)
                direction = t * math.cos(rise) + plate_n * math.sin(rise) + side_h * lean
                direction /= np.linalg.norm(direction)
                pn = side_h * math.cos(lean * 1.5) + plate_n * math.sin(lean * 1.5) * 0.3
                pn = pn - direction * np.dot(pn, direction)
                pn /= max(np.linalg.norm(pn), 1e-6)
                spray = int(rng.choice(len(SPRAYS), p=probs))
                size = rng.uniform(0.6, 1.0) * (0.7 + 0.45 * mid) * (0.75 + 0.35 * min(length / 2.5, 1.0))
                spray_card(mb, p, direction, pn, size, bend, occ, spray)


def spruce_mesh(seed, height, crown_low, rb, crown_r):
    """One spruce: (positions, normals, uv, occlusion, triangles, triangle materials, shadow proxies)."""
    rng = np.random.default_rng(seed)
    mb = MeshBuilder()
    spruce_trunk(mb, rng, height, rb, crown_low)
    # A young tree grows less between its whorls.
    spacing = min(max(height / 12.0, 0.55), 1.0)
    y = min(0.45, crown_low * 0.5 + 0.12)
    while y < height - 0.25 * spacing:
        live = y >= crown_low
        frac = min(max((y - crown_low) / (height - crown_low), 0.0), 1.0)
        reach = crown_r * (1.0 - frac) ** 1.05 + 0.15
        count = int(rng.integers(5, 8)) if live else int(rng.integers(1, 4))
        az0 = rng.uniform(0.0, 2.0 * math.pi)
        for b in range(count):
            az = az0 + 2.0 * math.pi * b / count + rng.uniform(-0.3, 0.3)
            length = reach * rng.uniform(0.75, 1.1) if live else rng.uniform(0.12, 0.5)
            spruce_branch(mb, rng, y, az, length, frac, live, height, rb, crown_r)
        y += (rng.uniform(0.3, 0.48) if live else rng.uniform(0.25, 0.5)) * spacing
    pos, nrm, uv, occ, tris, mat = mb.arrays()
    nrm /= np.maximum(np.linalg.norm(nrm, axis=1, keepdims=True), 1e-12)
    # Shadow proxies: the bare trunk under the crown, and the crown's cone
    # as a column of overlapping spheres, letting some light through.
    proxies = [((0.0, 0.0, 0.0), (0.0, crown_low, 0.0), rb * 1.1, 1.0)]
    sin_half = math.sin(math.atan(crown_r / (height - crown_low)))
    r = (height - crown_low) * sin_half / (1.0 + sin_half)
    yc = crown_low + r * 0.8
    while yc + r * 0.5 < height and len(proxies) < 6:
        proxies.append(((0.0, yc, 0.0), (0.0, yc, 0.0), r, 0.55))
        yc += r * 1.1
        r = max((height - yc) * sin_half, 0.2)
    return pos, nrm, uv, occ, tris, mat, proxies


def load_spruces(prop):
    pos, nrm, uv, occ, tris, tri_mat, tri_group = [], [], [], [], [], [], []
    proxies = []
    base = 0
    for group, (seed, height, crown_low, rb, crown_r) in enumerate(SPRUCES):
        p, n, t, o, tr, m, px = spruce_mesh(seed, height, crown_low, rb, crown_r)
        pos.append(p)
        nrm.append(n)
        uv.append(t)
        occ.append(o)
        tris.append(tr + base)
        tri_mat.append(m)
        tri_group.append(np.full(len(tr), group))
        proxies += [(group, a, b, r, opacity) for a, b, r, opacity in px]
        base += len(p)
    asset, res = prop["spruce"], prop["res"]
    return {
        "gltf": None, "pos": np.concatenate(pos), "nrm": np.concatenate(nrm), "uv": np.concatenate(uv),
        "tris": np.concatenate(tris), "tri_mat": np.concatenate(tri_mat), "tri_group": np.concatenate(tri_group),
        "occlusion": np.concatenate(occ), "proxies": proxies,
        "materials": [
            {"name": asset + "_bark", "maps": [map_path(asset, k, res) for k in ("bark_diff", "bark_nor_gl", "bark_arm")],
             "flags": 0},
            {"name": asset + "_twig", "maps": [map_path(asset, k, res) for k in ("twig_diff", "twig_nor_gl", "twig_arm")],
             "alpha": map_path(asset, "twig_alpha", res), "tint": SPRUCE_TINT, "flags": FLAG_CUTOUT | FLAG_FOLIAGE},
        ],
    }


# --------------------------------------------------------------- proxies

def fit_proxies(model, kind):
    """Shadow proxies for each group: (group, a, b, radius, opacity)."""
    pos, tris, tri_group = model["pos"], model["tris"], model["tri_group"]
    proxies = []
    for g in np.unique(tri_group):
        p = pos[np.unique(tris[tri_group == g].ravel())]
        top = p[:, 1].max()
        if kind == "solid" and top > 0.02:
            # One capsule, lying along the group's long axis and sunk into
            # the ground as far as it must be to be no taller than the group.
            upper = p[p[:, 1] > top * 0.25]
            xz = upper[:, [0, 2]]
            c = xz.mean(axis=0)
            w, v = np.linalg.eigh(np.cov((xz - c).T))
            axis = v[:, np.argmax(w)]
            perp = np.array([-axis[1], axis[0]])
            along = (xz - c) @ axis
            across = (xz - c) @ perp
            lo_a, hi_a = np.percentile(along, [3, 97])
            lo_w, hi_w = np.percentile(across, [3, 97])
            r = min((hi_w - lo_w) * 0.5, top)
            mid = c + axis * ((lo_a + hi_a) * 0.5) + perp * ((lo_w + hi_w) * 0.5)
            half = max((hi_a - lo_a) * 0.5 - r, 0.0)
            y = top - r
            a = (mid[0] - axis[0] * half, y, mid[1] - axis[1] * half)
            b = (mid[0] + axis[0] * half, y, mid[1] + axis[1] * half)
            proxies.append((int(g), a, b, float(r), 1.0))
        elif kind == "bush" and top > 0.02:
            r_h = np.percentile(np.hypot(p[:, 0], p[:, 2]), 85)
            r = min(r_h * 0.8, top * 0.45)
            opacity = 0.55 if top > 0.5 else 0.35
            a = (0.0, max(r, top * 0.3), 0.0)
            b = (0.0, max(r, top - r * 1.2), 0.0)
            proxies.append((int(g), a, b, float(r), opacity))
    return proxies


# ------------------------------------------------------------ the pak

def bake_parts(model):
    """Index order and parts: (first index, count, material, group, flags)."""
    tris = model["tris"]
    tri_mat = model["tri_mat"]
    tri_group = model["tri_group"]
    order = []
    parts = []
    first = 0
    for group in np.unique(tri_group):
        for mi, mat in enumerate(model["materials"]):
            sel = np.nonzero((tri_mat == mi) & (tri_group == group))[0]
            if len(sel):
                order.append(sel)
                parts.append((first * 3, len(sel) * 3, mi, int(group), mat.get("flags", 0)))
                first += len(sel)
    return tris[np.concatenate(order)], parts


def mesh_blob(model, tris, parts):
    """'PRP3', vertex, index, part, material and proxy counts; vertices
    (position, normal, tangent, uv: 48 bytes; the tangent's w is the
    bitangent's sign times the vertex's occlusion); 32-bit indices; parts
    (first, count, material, kind (0), group, flags, pivot xyz, rest
    angle: 40 bytes, the last four unused); material names (32 bytes, for
    reading the pak by eye: the textures are found by number); shadow
    proxies (group, end a xyz, end b xyz, radius, opacity: 36 bytes)."""
    pos, nrm, uv = model["pos"], model["nrm"], model["uv"]
    uv_up = uv.copy()
    uv_up[:, 1] = 1.0 - uv_up[:, 1]
    tan = compute_tangents(pos, nrm, uv_up, tris)
    if "occlusion" in model:
        tan[:, 3] *= np.clip(model["occlusion"], 0.05, 1.0)
    proxies = model["proxies"]
    out = io.BytesIO()
    out.write(b"PRP3")
    out.write(struct.pack("<5I", len(pos), tris.size, len(parts), len(model["materials"]), len(proxies)))
    vert = np.zeros(len(pos), dtype=[("pos", "<f4", 3), ("nrm", "<f4", 3), ("tan", "<f4", 4), ("uv", "<f4", 2)])
    vert["pos"] = pos
    vert["nrm"] = nrm
    vert["tan"] = tan
    vert["uv"] = uv
    out.write(vert.tobytes())
    out.write(tris.astype("<u4").tobytes())
    for first, count, mat, group, flags in parts:
        out.write(struct.pack("<6I4f", first, count, mat, 0, group, flags, 0.0, 0.0, 0.0, 0.0))
    for m in model["materials"]:
        out.write(struct.pack("<32s", m["name"].encode()[:31]))
    for group, a, b, r, opacity in proxies:
        out.write(struct.pack("<I8f", group, a[0], a[1], a[2], b[0], b[1], b[2], r, opacity))
    return out.getvalue()


def jpeg(img, quality, subsampling):
    out = io.BytesIO()
    img.save(out, format="JPEG", quality=quality, subsampling=subsampling, optimize=True)
    return out.getvalue()


def pack_maps(color, nrm, rough, metal, occlusion, alpha):
    """The JPEGs of a material from its maps (arrays at the colour's size)."""
    nrm = nrm.copy()
    nrm[:, :, 2] = occlusion
    rm = np.zeros(nrm.shape, dtype=np.uint8)
    rm[:, :, 0] = rough
    rm[:, :, 1] = metal
    out = {
        "color": jpeg(color, 90, 2),
        # Full-resolution chroma: these channels are data, not colour.
        "nrm": jpeg(Image.fromarray(nrm), 92, 0),
        "rm": jpeg(Image.fromarray(rm), 90, 0),
    }
    if alpha is not None:
        out["alpha"] = jpeg(alpha, 92, 0)
    return out


def load_rgb(path, size):
    img = Image.open(path).convert("RGB")
    if img.size != size:
        img = img.resize(size, Image.LANCZOS)
    return np.asarray(img)


def load_alpha(path, size):
    alpha = Image.open(path).convert("L")
    if alpha.size != size:
        alpha = alpha.resize(size, Image.LANCZOS)
    return alpha


def bake_gltf_material(gl, mat, alpha_path):
    """A glTF material's JPEGs: colour, normal with occlusion, roughness with metalness, and its coverage."""
    pbr = mat.get("pbrMetallicRoughness", {})
    color = Image.open(gl.image_path(pbr["baseColorTexture"])).convert("RGB")
    size = color.size
    factor = pbr.get("baseColorFactor", [1.0, 1.0, 1.0, 1.0])
    if any(abs(f - 1.0) > 1e-6 for f in factor[:3]):
        c = np.asarray(color, dtype=np.float32) * np.array(factor[:3], dtype=np.float32)
        color = Image.fromarray(np.clip(c + 0.5, 0, 255).astype(np.uint8))
    if "normalTexture" in mat:
        nrm = load_rgb(gl.image_path(mat["normalTexture"]), size)
    else:
        nrm = np.full((size[1], size[0], 3), 128, dtype=np.uint8)
    rough_k = pbr.get("roughnessFactor", 1.0)
    metal_k = pbr.get("metallicFactor", 1.0)
    occlusion = np.full((size[1], size[0]), 255, dtype=np.uint8)
    if "metallicRoughnessTexture" in pbr:
        path = gl.image_path(pbr["metallicRoughnessTexture"])
        mr = load_rgb(path, size)
        rough = np.clip(mr[:, :, 1] * rough_k, 0, 255).astype(np.uint8)
        metal = np.clip(mr[:, :, 2] * metal_k, 0, 255).astype(np.uint8)
        if "_arm_" in path.name:
            # Poly Haven's ARM maps carry the occlusion in red.
            occlusion = mr[:, :, 0]
    else:
        rough = np.full((size[1], size[0]), int(255 * rough_k), dtype=np.uint8)
        metal = np.full((size[1], size[0]), int(255 * metal_k), dtype=np.uint8)
    if "occlusionTexture" in mat:
        occlusion = load_rgb(gl.image_path(mat["occlusionTexture"]), size)[:, :, 0]
    alpha = load_alpha(alpha_path, size) if alpha_path is not None else None
    return pack_maps(color, nrm, rough, metal, occlusion, alpha)


def bake_map_material(mat):
    """A material made of Poly Haven maps: colour, normal (OpenGL) and ARM, and maybe its coverage."""
    color_path, nrm_path, arm_path = mat["maps"]
    color = Image.open(color_path).convert("RGB")
    size = color.size
    if "tint" in mat:
        # Tinted in linear light, as the renderer will see it.
        c = np.asarray(color, dtype=np.float32) / 255.0
        c = np.where(c <= 0.04045, c / 12.92, ((c + 0.055) / 1.055) ** 2.4) * np.array(mat["tint"], dtype=np.float32)
        c = np.where(c <= 0.0031308, c * 12.92, 1.055 * np.power(np.clip(c, 0.0031308, 1.0), 1.0 / 2.4) - 0.055)
        color = Image.fromarray(np.clip(c * 255.0 + 0.5, 0, 255).astype(np.uint8))
    nrm = load_rgb(nrm_path, size)
    arm = load_rgb(arm_path, size)
    alpha = load_alpha(mat["alpha"], size) if "alpha" in mat else None
    return pack_maps(color, nrm, arm[:, :, 1], arm[:, :, 2], arm[:, :, 0], alpha)


def write_pak(path, blobs):
    """Container: 'FPPK', version, count, then (name[48], offset, size) entries."""
    names = sorted(blobs)
    header = 16 + len(names) * 56
    out = io.BytesIO()
    out.write(b"FPPK")
    out.write(struct.pack("<3I", 1, len(names), 0))
    offset = header
    for n in names:
        out.write(struct.pack("<48sII", n.encode()[:47], offset, len(blobs[n])))
        offset += (len(blobs[n]) + 15) & ~15
    for n in names:
        out.write(blobs[n])
        pad = ((len(blobs[n]) + 15) & ~15) - len(blobs[n])
        out.write(b"\0" * pad)
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(out.getvalue())


def load_model(prop):
    """The model, its materials marked with their flags, and its shadow proxies."""
    if "spruce" in prop:
        model = load_spruces(prop)
    else:
        model = load_gltf_prop(prop)
        for mat in model["materials"]:
            flags = 0
            if mat["name"] in prop.get("alpha", {}):
                flags |= FLAG_CUTOUT
            if mat["name"] in prop.get("foliage", []):
                flags |= FLAG_FOLIAGE
            mat["flags"] = flags
        model["proxies"] = fit_proxies(model, prop.get("proxy", "none"))
    return model


def bake_textures(prop, model):
    textures = []
    for mat in model["materials"]:
        if "maps" in mat:
            textures.append(bake_map_material(mat))
        else:
            key = prop.get("alpha", {}).get(mat["name"])
            alpha_path = map_path(prop["asset"], key, prop["res"]) if key else None
            textures.append(bake_gltf_material(model["gltf"], mat, alpha_path))
    return textures


def cmd_bake(args):
    blobs = {}
    for prop in PROPS:
        print("%s (%s)" % (prop["name"], prop.get("asset", prop.get("spruce"))))
        model = load_model(prop)
        textures = bake_textures(prop, model)
        tris, parts = bake_parts(model)
        blobs["%s/mesh" % prop["name"]] = mesh_blob(model, tris, parts)
        for mi, maps in enumerate(textures):
            for kind, data in maps.items():
                blobs["%s/%d.%s" % (prop["name"], mi, kind)] = data
        print("  %d vertices, %d triangles, %d parts, %d proxies" % (len(model["pos"]), len(tris), len(parts),
                                                                   len(model["proxies"])))
        for g in np.unique(model["tri_group"]):
            v = model["pos"][np.unique(model["tris"][model["tri_group"] == g].ravel())]
            print("    group %d: size %s m, top %.2f m" % (g, np.round(v.max(axis=0) - v.min(axis=0), 2), v[:, 1].max()))
        for group, a, b, r, opacity in model["proxies"]:
            print("    proxy g%d %s-%s r %.2f opacity %.2f" % (group, np.round(a, 2), np.round(b, 2), r, opacity))
    target = Path(args.out) if args.out else PAK
    write_pak(target, blobs)
    print("wrote %s (%.1f MB)" % (target, target.stat().st_size / 1e6))
    return 0


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    f = sub.add_parser("fetch", help="download the models and maps")
    f.add_argument("only", nargs="*", help="prop names (default: all)")
    b = sub.add_parser("bake", help="bake assets/props.pak")
    b.add_argument("--out", help="write the pak here instead")
    args = ap.parse_args()
    result = cmd_fetch(args) if args.cmd == "fetch" else cmd_bake(args)
    return result


if __name__ == "__main__":
    sys.exit(main())
