"""Fetch the visitors' 3D models and bake them into assets/people.pak.

The visitors are Microsoft Rocketbox avatars (MIT licence, see
assets/LICENSE-Rocketbox.txt): rigged, textured people with ARKit-style
facial blend shapes. This script

    python tools/people.py fetch    downloads the FBX files and textures
                                    the cast needs into build/rocketbox
    python tools/people.py bake     turns them into assets/people.pak

The pak comes with the source, so building the screensaver does not need Python;
run this only to change the cast. Needs Python 3.8+, numpy and Pillow.

Model space in the pak: metres, y up, +z the way the figure faces, +x the
figure's left, feet on y = 0. That is the frame the skeleton code uses.
"""
import argparse
import io
import json
import struct
import sys
import urllib.request
from pathlib import Path

import numpy as np
from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parent))
import fbx  # noqa: E402

ROOT = Path(__file__).resolve().parent.parent
CACHE = ROOT / "build" / "rocketbox"
PAK = ROOT / "assets" / "people.pak"

REPO_API = "https://api.github.com/repos/microsoft/Microsoft-Rocketbox/contents/Assets/Avatars"
REPO_RAW = "https://raw.githubusercontent.com/microsoft/Microsoft-Rocketbox/master/Assets/Avatars"
USER_AGENT = "fireplace-asset-fetch"

# The cast: Rocketbox folder, the texture sets to leave out (a hard hat, with
# its visor and ear muffs, has no place by the fire) and texture variants
# baked as extra looks.
CAST = [
    {"name": "Sports_Male_01", "group": "Professions"},
    {"name": "Sports_Male_04", "group": "Professions"},
    {"name": "Construction_Male_01", "group": "Professions", "drop": ["helmet", "opacity"]},
    {"name": "Male_Adult_03", "group": "Adults"},
    {"name": "Male_Adult_06", "group": "Adults"},
    {"name": "Female_Party_01", "group": "Adults"},
    {"name": "Sports_Female_01", "group": "Professions",
     "variants": {"Lingerie_Red": "red", "Lingerie_Black": "black"}},
]

# Facial blend shapes kept, by their ARKit name (the files prefix them AK_nn_).
SHAPES = [
    "BrowDownLeft", "BrowDownRight", "BrowInnerUp", "BrowOuterUpLeft", "BrowOuterUpRight",
    "CheekPuff", "CheekSquintLeft", "CheekSquintRight",
    "EyeBlinkLeft", "EyeBlinkRight", "EyeSquintLeft", "EyeSquintRight", "EyeWideLeft", "EyeWideRight",
    "JawOpen", "MouthFrownLeft", "MouthFrownRight", "MouthFunnel", "MouthPressLeft", "MouthPressRight",
    "MouthPucker", "MouthShrugLower", "MouthSmileLeft", "MouthSmileRight",
    "MouthStretchLeft", "MouthStretchRight", "NoseSneerLeft", "NoseSneerRight", "TongueOut",
]

# Texture sizes: the face and body come close to the camera when someone
# peers out of the screen.
COLOR_SIZE = {"head": 2048, "body": 2048}
DEFAULT_COLOR_SIZE = 1024
NORMAL_SIZE = 1024

SUB_ALPHA = 1          # submesh flag: texture alpha cuts the surface (hair, lashes)
SUB_HEAD = 2           # submesh flag: the head material (skin shading, eyes)


# ------------------------------------------------------------------ fetch

def http_get(url):
    req = urllib.request.Request(url, headers={"User-Agent": USER_AGENT})
    with urllib.request.urlopen(req, timeout=120) as r:
        data = r.read()
    return data


def fetch_avatar(entry):
    name = entry["name"]
    base = "%s/%s" % (entry["group"], name)
    out_dir = CACHE / name
    out_dir.mkdir(parents=True, exist_ok=True)
    listing = json.loads(http_get("%s/%s/Textures" % (REPO_API, base)))
    files = ["Export/%s_facial.fbx" % name]
    drop = entry.get("drop", [])
    for e in listing:
        fname = e["name"]
        tex_set = texture_set_of(fname)
        if fname.lower().endswith(".tga") and tex_set not in drop:
            files.append("Textures/" + fname)
    for f in files:
        target = out_dir / Path(f).name
        if target.exists():
            print("  have %s" % target.name)
        else:
            print("  get  %s" % f)
            data = http_get("%s/%s/%s" % (REPO_RAW, base, f))
            target.write_bytes(data)


def cmd_fetch(args):
    for entry in CAST:
        if not args.only or entry["name"] in args.only:
            print(entry["name"])
            fetch_avatar(entry)
    return 0


# ------------------------------------------------------------------- mesh

def texture_set_of(filename):
    """'m021_body_color.tga' -> 'body'."""
    stem = Path(filename.replace("\\", "/")).stem.lower()
    parts = stem.split("_")
    result = stem
    if len(parts) >= 3:
        result = "_".join(parts[1:-1])
    return result


def layer_values(elem, data_name, index_name, width, cp, poly_of_pv):
    """Per polygon-vertex values of a LayerElement, whatever its mapping."""
    mapping = elem.value("MappingInformationType")
    ref = elem.value("ReferenceInformationType")
    data = np.asarray(elem.value(data_name))
    if width > 1:
        data = data.reshape(-1, width)
    npv = len(cp)
    if mapping == "ByPolygonVertex":
        sel = np.arange(npv)
    elif mapping in ("ByVertex", "ByVertice", "ByControlPoint"):
        sel = cp
    elif mapping == "ByPolygon":
        sel = poly_of_pv
    elif mapping == "AllSame":
        sel = np.zeros(npv, dtype=np.int64)
    else:
        raise ValueError("unsupported mapping %s" % mapping)
    if ref == "IndexToDirect" and index_name is not None:
        sel = np.asarray(elem.value(index_name))[sel]
    return data[sel]


def rot_of(m):
    r = m[:3, :3].copy()
    for i in range(3):
        r[:, i] /= np.linalg.norm(r[:, i])
    return r


def skeleton(sc, bind, unit):
    """Bones parent-first: list of (model id, name, parent index, bind position in metres)."""
    ids = [oid for oid, n in sc.of_type("Model") if n.props[2] in ("Root", "LimbNode", "Null")]
    parent_of = {}
    for oid in ids:
        ups = [p for p, _ in sc.ups(oid, "Model") if p in ids]
        parent_of[oid] = ups[0] if ups else None
    order = []
    placed = set()
    pending = list(ids)
    while pending:
        rest = []
        for oid in pending:
            if parent_of[oid] is None or parent_of[oid] in placed:
                order.append(oid)
                placed.add(oid)
            else:
                rest.append(oid)
        if len(rest) == len(pending):
            raise ValueError("bone hierarchy has a cycle")
        pending = rest
    index = {oid: i for i, oid in enumerate(order)}
    bones = []
    for oid in order:
        par = parent_of[oid]
        pos = bind[oid][:3, 3] * unit
        bones.append((oid, sc.name_of(oid), index[par] if par is not None else -1, pos))
    return bones


def bake_mesh(sc, drop):
    """Vertices, triangles, submeshes, bones and blend shapes of one avatar."""
    unit = 0.01 * float(sc.global_setting("UnitScaleFactor", 1.0))
    if sc.global_setting("UpAxis", 1) != 1 or sc.global_setting("FrontAxis", 2) != 2:
        raise ValueError("expected a y-up, z-front file")
    bind = sc.bind_pose()
    bones = skeleton(sc, bind, unit)
    bone_index = {b[0]: i for i, b in enumerate(bones)}

    pos_all, nrm_all, uv_all, cpid_all, mat_all, bw_all, bi_all = [], [], [], [], [], [], []
    tex_sets = []
    shape_parts = {}
    cp_base = 0
    poly_base = 0
    for gid, geo in sc.of_type("Geometry", "Mesh"):
        model = sc.ups(gid, "Model")[0][0]
        mesh_m = bind[model]
        mesh_r = rot_of(mesh_m)
        cps = geo.value("Vertices").reshape(-1, 3)
        cps_w = (cps @ mesh_m[:3, :3].T + mesh_m[:3, 3]) * unit

        pvi = np.asarray(geo.value("PolygonVertexIndex"))
        cp = np.where(pvi < 0, ~pvi, pvi)
        ends = np.nonzero(pvi < 0)[0]
        starts = np.concatenate(([0], ends[:-1] + 1))
        poly_of_pv = np.repeat(np.arange(len(ends)), ends - starts + 1)

        normals = layer_values(geo.find("LayerElementNormal"), "Normals", "NormalsIndex", 3, cp, poly_of_pv)
        normals = normals @ mesh_r.T
        normals /= np.linalg.norm(normals, axis=1, keepdims=True)
        uvs = layer_values(geo.find("LayerElementUV"), "UV", "UVIndex", 2, cp, poly_of_pv)
        mats = layer_values(geo.find("LayerElementMaterial"), "Materials", None, 1, cp, poly_of_pv)

        # Material slots of this mesh -> texture set names.
        slot_sets = []
        for mid, _ in sc.kids(model, "Material"):
            diffuse = [t for t, prop in sc.kids(mid, "Texture") if prop == "DiffuseColor"]
            tset = sc.name_of(mid)
            if diffuse:
                tset = texture_set_of(sc.objects[diffuse[0]].value("RelativeFilename") or
                                      sc.objects[diffuse[0]].value("FileName"))
            slot_sets.append(tset)
        for s in slot_sets:
            if s not in tex_sets:
                tex_sets.append(s)
        mat_ids = np.array([tex_sets.index(slot_sets[m]) for m in mats], dtype=np.int64)

        # Skin weights per control point, the four strongest.
        bi = np.zeros((len(cps), 4), dtype=np.int64)
        bw = np.zeros((len(cps), 4), dtype=np.float64)
        skins = sc.kids(gid, "Deformer", "Skin")
        for cid, _ in sc.kids(skins[0][0], "Deformer", "Cluster"):
            cl = sc.objects[cid]
            idx = cl.value("Indexes")
            if idx is not None and len(idx):
                bone = sc.kids(cid, "Model")[0][0]
                link = fbx.matrix(cl, "TransformLink")
                if np.abs(link[:3, 3] * unit - bones[bone_index[bone]][3]).max() > 1e-4:
                    raise ValueError("cluster %s is not bound at its bind pose" % sc.name_of(bone))
                for v, w in zip(idx, cl.value("Weights")):
                    slot = int(np.argmin(bw[v]))
                    if w > bw[v, slot]:
                        bw[v, slot] = w
                        bi[v, slot] = bone_index[bone]
        total = bw.sum(axis=1, keepdims=True)
        if (total[cp] <= 0.0).any():
            raise ValueError("unskinned control points in use")
        # Stray points no polygon uses may have no weights: pin them to the root.
        bw[total[:, 0] <= 0.0, 0] = 1.0
        bw /= bw.sum(axis=1, keepdims=True)

        # Blend shapes, sparse deltas per control point, in model space.
        for bs, _ in sc.kids(gid, "Deformer", "BlendShape"):
            for ch, _ in sc.kids(bs, "Deformer", "BlendShapeChannel"):
                cname = sc.name_of(ch).split(".")[-1]
                short = cname.split("_", 2)[-1] if cname.startswith("AK_") else None
                if short in SHAPES:
                    shp = sc.objects[sc.kids(ch, "Geometry")[0][0]]
                    idx = np.asarray(shp.value("Indexes"))
                    dp = shp.value("Vertices").reshape(-1, 3) @ mesh_m[:3, :3].T * unit
                    dn = shp.value("Normals").reshape(-1, 3) @ mesh_r.T
                    shape_parts.setdefault(short, []).append((idx + cp_base, dp, dn))

        pos_all.append(cps_w)
        bi_all.append(bi)
        bw_all.append(bw)
        cpid_all.append(cp + cp_base)
        nrm_all.append(normals)
        uv_all.append(uvs)
        mat_all.append(np.stack([mat_ids, poly_of_pv + poly_base], axis=1))
        cp_base += len(cps)
        poly_base += len(ends)

    cps_w = np.concatenate(pos_all)
    bi = np.concatenate(bi_all)
    bw = np.concatenate(bw_all)
    cp = np.concatenate(cpid_all)
    normals = np.concatenate(nrm_all)
    uvs = np.concatenate(uv_all)
    pv_mat = np.concatenate(mat_all)
    return split_and_pack(cps_w, bi, bw, cp, normals, uvs, pv_mat, tex_sets, drop, bones, shape_parts)


def split_and_pack(cps_w, bi, bw, cp, normals, uvs, pv_mat, tex_sets, drop, bones, shape_parts):
    """Unique (control point, normal, uv) vertices, triangles grouped by material."""
    mat_of_pv = pv_mat[:, 0]
    poly = pv_mat[:, 1]
    key = np.stack([cp,
                    np.round(normals[:, 0] * 1e4).astype(np.int64),
                    np.round(normals[:, 1] * 1e4).astype(np.int64),
                    np.round(normals[:, 2] * 1e4).astype(np.int64),
                    np.round(uvs[:, 0] * 1e5).astype(np.int64),
                    np.round(uvs[:, 1] * 1e5).astype(np.int64)], axis=1)
    uniq, first, inverse = np.unique(key, axis=0, return_index=True, return_inverse=True)
    inverse = inverse.reshape(-1)
    v_cp = cp[first]
    v_pos = cps_w[v_cp]
    v_nrm = normals[first]
    v_uv = uvs[first]

    # Triangles as fans over each polygon.
    tris = []
    tri_mat = []
    pv = 0
    npv = len(cp)
    while pv < npv:
        count = 0
        p = poly[pv]
        while pv + count < npv and poly[pv + count] == p:
            count += 1
        for k in range(1, count - 1):
            tris.append((inverse[pv], inverse[pv + k], inverse[pv + k + 1]))
            tri_mat.append(mat_of_pv[pv])
        pv += count
    tris = np.array(tris, dtype=np.int64)
    tri_mat = np.array(tri_mat, dtype=np.int64)

    # Leave out dropped materials, then the vertices nothing uses any more.
    keep_tri = np.array([tex_sets[m] not in drop for m in tri_mat], dtype=bool)
    tris = tris[keep_tri]
    tri_mat = tri_mat[keep_tri]
    used = np.zeros(len(v_cp), dtype=bool)
    used[tris.reshape(-1)] = True
    remap = np.cumsum(used) - 1
    tris = remap[tris]
    v_cp = v_cp[used]
    v_pos = v_pos[used]
    v_nrm = v_nrm[used]
    v_uv = v_uv[used]

    tangents = compute_tangents(v_pos, v_nrm, v_uv, tris)

    # Group triangles by material, in a fixed order: opaque first.
    sets_used = [s for i, s in enumerate(tex_sets) if (tri_mat == i).any()]
    order = sorted(sets_used, key=lambda s: (s == "opacity", s))
    index_list = []
    submeshes = []
    for s in order:
        t = tris[tri_mat == tex_sets.index(s)]
        flags = 0
        if s == "opacity":
            flags |= SUB_ALPHA
        if s == "head":
            flags |= SUB_HEAD
        submeshes.append((sum(len(x) for x in index_list) * 3, len(t) * 3, s, flags))
        index_list.append(t)
    indices = np.concatenate(index_list).reshape(-1)

    # Skin weights as bytes that add up to 255.
    vbi = bi[v_cp]
    vbw = bw[v_cp]
    wq = np.floor(vbw * 255.0 + 0.5).astype(np.int64)
    order_w = np.argsort(-vbw, axis=1)
    vbi = np.take_along_axis(vbi, order_w, axis=1)
    wq = np.take_along_axis(wq, order_w, axis=1)
    wq[:, 0] += 255 - wq.sum(axis=1)

    shapes = bake_shapes(cps_w, v_cp, v_nrm, tris, shape_parts)

    mesh = {
        "pos": v_pos, "nrm": v_nrm, "uv": v_uv, "tan": tangents,
        "bi": vbi, "bw": wq, "indices": indices, "submeshes": submeshes,
        "bones": bones, "shapes": shapes,
    }
    return mesh


def cp_normals(cps, v_cp, tris):
    """Area-weighted normal per control point (summed over every split copy)."""
    p = cps[v_cp]
    fn = np.cross(p[tris[:, 1]] - p[tris[:, 0]], p[tris[:, 2]] - p[tris[:, 0]])
    acc = np.zeros_like(cps)
    for k in range(3):
        np.add.at(acc, v_cp[tris[:, k]], fn)
    return acc


def rotate_between(v, a, b):
    """Rotate each row of v by the rotation that takes a onto b (rows, unit length)."""
    axis = np.cross(a, b)
    s = np.linalg.norm(axis, axis=1, keepdims=True)
    c = np.sum(a * b, axis=1, keepdims=True)
    k = axis / np.maximum(s, 1e-12)
    out = v * c + np.cross(k, v) * s + k * np.sum(k * v, axis=1, keepdims=True) * (1.0 - c)
    return np.where(s > 1e-9, out, v)


def bake_shapes(cps, v_cp, v_nrm, tris, shape_parts):
    """Sparse (vertex, position delta, normal delta) lists per kept blend shape.

    The files carry no normal deltas, so they come from how the shape turns
    the faces around each control point.
    """
    def unit(x):
        return x / np.maximum(np.linalg.norm(x, axis=1, keepdims=True), 1e-12)

    base_n = unit(cp_normals(cps, v_cp, tris))
    shapes = []
    for name in SHAPES:
        delta = np.zeros_like(cps)
        for idx, dp, _ in shape_parts.get(name, []):
            delta[idx] = dp
        if np.abs(delta).max() > 1e-5:
            moved_n = unit(cp_normals(cps + delta, v_cp, tris))
            dn = rotate_between(v_nrm, base_n[v_cp], moved_n[v_cp]) - v_nrm
            dp = delta[v_cp]
            keep = np.nonzero((np.abs(dp).max(axis=1) > 1e-5) | (np.abs(dn).max(axis=1) > 2e-3))[0]
            shapes.append((name, [(int(i), (dp[i], dn[i])) for i in keep]))
    return shapes


def compute_tangents(pos, nrm, uv, tris):
    """Per-vertex tangent (xyz) and bitangent sign (w) from the uv layout."""
    p0, p1, p2 = pos[tris[:, 0]], pos[tris[:, 1]], pos[tris[:, 2]]
    t0, t1, t2 = uv[tris[:, 0]], uv[tris[:, 1]], uv[tris[:, 2]]
    e1, e2 = p1 - p0, p2 - p0
    d1, d2 = t1 - t0, t2 - t0
    det = d1[:, 0] * d2[:, 1] - d2[:, 0] * d1[:, 1]
    r = np.where(np.abs(det) > 1e-12, 1.0 / np.where(det == 0.0, 1.0, det), 0.0)[:, None]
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
    t = np.where(length > 1e-9, t / np.maximum(length, 1e-12), fallback)
    w = np.where(np.sum(np.cross(nrm, t) * bit, axis=1) < 0.0, -1.0, 1.0)
    return np.concatenate([t, w[:, None]], axis=1)


def mesh_blob(mesh):
    """The binary mesh layout the screensaver reads (see src/avatar.cpp)."""
    nv = len(mesh["pos"])
    if nv > 65535:
        raise ValueError("too many vertices for 16-bit indices")
    out = io.BytesIO()
    out.write(b"AVM1")
    out.write(struct.pack("<6I", nv, len(mesh["indices"]), len(mesh["submeshes"]),
                          len(mesh["bones"]), len(mesh["shapes"]), 0))
    vert = np.zeros(nv, dtype=[("pos", "<f4", 3), ("nrm", "<f4", 3), ("tan", "<f4", 4),
                               ("uv", "<f4", 2), ("bi", "u1", 4), ("bw", "u1", 4)])
    vert["pos"] = mesh["pos"]
    vert["nrm"] = mesh["nrm"]
    vert["tan"] = mesh["tan"]
    uv = mesh["uv"].copy()
    uv[:, 1] = 1.0 - uv[:, 1]
    vert["uv"] = uv
    vert["bi"] = mesh["bi"]
    vert["bw"] = mesh["bw"]
    out.write(vert.tobytes())
    idx = mesh["indices"].astype("<u2")
    out.write(idx.tobytes())
    if len(idx) % 2:
        out.write(b"\0\0")
    for first, count, name, flags in mesh["submeshes"]:
        out.write(struct.pack("<II16sI", first, count, name.encode()[:15], flags))
    for _, name, parent, pos in mesh["bones"]:
        out.write(struct.pack("<32si3f", name.encode()[:31], parent, *[float(x) for x in pos]))
    for name, entries in mesh["shapes"]:
        out.write(struct.pack("<32sI", name.encode()[:31], len(entries)))
        rec = np.zeros(len(entries), dtype=[("v", "<u4"), ("dp", "<f4", 3), ("dn", "<f4", 3)])
        rec["v"] = [e[0] for e in entries]
        rec["dp"] = [e[1][0] for e in entries]
        rec["dn"] = [e[1][1] for e in entries]
        out.write(rec.tobytes())
    return out.getvalue()


# --------------------------------------------------------------- textures

def find_texture(folder, tset, kind):
    found = None
    for f in sorted(folder.glob("*_%s_%s.tga" % (tset, kind))):
        if found is None:
            found = f
    return found


def jpeg(img, quality):
    out = io.BytesIO()
    img.save(out, format="JPEG", quality=quality, subsampling=0, optimize=True)
    return out.getvalue()


def png(img):
    out = io.BytesIO()
    img.save(out, format="PNG", optimize=True)
    return out.getvalue()


def recolor_lingerie(img, style):
    """Turn the pink bikini into red or black underwear; skin stays as it is."""
    rgb = np.asarray(img.convert("RGB"), dtype=np.float32) / 255.0
    r, g, b = rgb[..., 0], rgb[..., 1], rgb[..., 2]
    mx = rgb.max(axis=2)
    mn = rgb.min(axis=2)
    sat = (mx - mn) / np.maximum(mx, 1e-4)
    # Pink and magenta: blue well above green. Skin has blue below green.
    pinkness = np.clip((b - g) * 6.0, 0.0, 1.0) * np.clip((sat - 0.15) * 5.0, 0.0, 1.0)
    pinkness = np.clip(pinkness * np.clip((r - g) * 5.0, 0.0, 1.0), 0.0, 1.0)
    lum = 0.30 * r + 0.59 * g + 0.11 * b
    if style == "red":
        target = np.stack([lum * 1.35 + 0.08, lum * 0.10, lum * 0.14], axis=2)
    else:
        target = np.stack([lum * 0.22 + 0.02, lum * 0.20 + 0.02, lum * 0.22 + 0.025], axis=2)
    m = pinkness[..., None]
    out = np.clip(rgb * (1.0 - m) + target * m, 0.0, 1.0)
    return Image.fromarray((out * 255.0 + 0.5).astype(np.uint8), "RGB")


def bake_textures(folder, tex_sets, variant=None):
    """Blobs: <set>.color (JPEG, or PNG with alpha) and <set>.nrm (JPEG: normal xy, spec)."""
    blobs = {}
    for tset in tex_sets:
        color = find_texture(folder, tset, "color")
        normal = find_texture(folder, tset, "normal")
        spec = find_texture(folder, tset, "specular")
        if color is None:
            raise ValueError("%s: no colour texture for %s" % (folder.name, tset))
        size = COLOR_SIZE.get(tset, DEFAULT_COLOR_SIZE)
        img = Image.open(color)
        img.load()
        if img.size[0] > size:
            img = img.resize((size, size), Image.LANCZOS)
        if variant is None or tset == "body":
            if variant is not None:
                img = recolor_lingerie(img, variant)
            if img.mode == "RGBA" and tset == "opacity":
                blobs[tset + ".color"] = png(img)
            else:
                blobs[tset + ".color"] = jpeg(img.convert("RGB"), 90)
        if variant is None and normal is not None:
            n = Image.open(normal).convert("RGB")
            if n.size[0] > NORMAL_SIZE:
                n = n.resize((NORMAL_SIZE, NORMAL_SIZE), Image.LANCZOS)
            nr, ng, _ = n.split()
            if spec is not None:
                s = Image.open(spec).convert("L")
                if s.size != n.size:
                    s = s.resize(n.size, Image.LANCZOS)
            else:
                s = Image.new("L", n.size, 40)
            blobs[tset + ".nrm"] = jpeg(Image.merge("RGB", (nr, ng, s)), 92)
    return blobs


# -------------------------------------------------------------------- pak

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


def cmd_bake(args):
    blobs = {}
    for entry in CAST:
        name = entry["name"]
        if not args.only or name in args.only:
            folder = CACHE / name
            src = folder / ("%s_facial.fbx" % name)
            print("%s: reading %s" % (name, src.name))
            sc = fbx.Scene(src)
            drop = entry.get("drop", [])
            mesh = bake_mesh(sc, drop)
            tex_sets = [s for _, _, s, _ in mesh["submeshes"]]
            blobs["%s/mesh" % name] = mesh_blob(mesh)
            for k, v in bake_textures(folder, tex_sets).items():
                blobs["%s/%s" % (name, k)] = v
            for var, style in entry.get("variants", {}).items():
                for k, v in bake_textures(folder, ["body"], style).items():
                    blobs["%s/%s" % (var, k)] = v
            print("  %d vertices, %d triangles, %d bones, %d shapes, sets %s" % (
                len(mesh["pos"]), len(mesh["indices"]) // 3, len(mesh["bones"]),
                len(mesh["shapes"]), ", ".join(tex_sets)))
    target = Path(args.out) if args.out else PAK
    write_pak(target, blobs)
    print("wrote %s (%.1f MB)" % (target, target.stat().st_size / 1e6))
    return 0


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    f = sub.add_parser("fetch", help="download the cast's FBX files and textures")
    f.add_argument("only", nargs="*", help="avatar names (default: the whole cast)")
    b = sub.add_parser("bake", help="bake assets/people.pak")
    b.add_argument("only", nargs="*", help="avatar names (default: the whole cast)")
    b.add_argument("--out", help="write the pak here instead")
    args = ap.parse_args()
    result = cmd_fetch(args) if args.cmd == "fetch" else cmd_bake(args)
    return result


if __name__ == "__main__":
    sys.exit(main())
