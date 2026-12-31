"""Fetch the lakeshore's photo textures and bake them into assets/room.pak.

The ground round the fire pit (grass and twigs, trodden earth, the burnt
ring, the pebbles at the waterline), the stones of the ring and the bark
of the logs are photo-scanned materials from Poly Haven (polyhaven.com). All of it is CC0,
so it needs no credit; assets/LICENSE-room.txt lists it anyway. This script

    python tools/room.py fetch    downloads each material's colour, normal
                                  and AO/roughness maps into build/polyhaven
    python tools/room.py bake     re-encodes them into assets/room.pak

The pak comes with the source, so building the screensaver does not need
Python; run this only to change the materials. Needs Python 3.8+, numpy and
Pillow (and opencv-python only if VIEWS names a panorama).

Each material becomes three JPEGs in the pak, which the screensaver decodes
into two textures:
    <name>.color   albedo (sRGB)
    <name>.rough   roughness, greyscale (goes into the colour texture's alpha)
    <name>.nrm     tangent-space normal x and y (OpenGL: +y is up the image)
                   in red and green, ambient occlusion in blue
and a material marked "height" a fourth:
    <name>.height  relief, greyscale (goes into the normal texture's alpha,
                   for a shader that marches it)
PICTURES (museum photos) and VIEWS (cuts from panoramas) are kept for
pictures and window views; the lakeshore uses neither, because the shaders
draw the far shore and the sky.
"""
import argparse
import hashlib
import io
import json
import struct
import sys
import urllib.request
from pathlib import Path

import numpy as np
from PIL import Image, ImageFile

ROOT = Path(__file__).resolve().parent.parent
CACHE = ROOT / "build" / "polyhaven"
MET_CACHE = ROOT / "build" / "met"
PAK = ROOT / "assets" / "room.pak"

API = "https://api.polyhaven.com/files/"
MET_API = "https://collectionapi.metmuseum.org/public/collection/v1/objects/"
USER_AGENT = "fireplace-asset-fetch"

# Name in the pak (and in shaders/scene.hlsl), Poly Haven asset, texture size.
# At 5120x1440 the shore round the fire is up to about 700 pixels per metre.
MATERIALS = [
    {"name": "grass", "asset": "forrest_ground_01", "size": 2048},      # the shore away from the fire, grass and twigs, 2 m
    {"name": "earth", "asset": "forest_ground_04", "size": 2048},       # trodden shore, stony earth, 2 m
    {"name": "burnt", "asset": "burned_ground_01", "size": 2048},       # round the fire pit, 2 m
    {"name": "pebbles", "asset": "dry_river_pebbles", "size": 2048},    # the waterline and the lake bed, 2 m
    {"name": "rock_dark", "asset": "lichen_rock", "size": 2048},        # fire-ring stones, weathered, 2 m
    {"name": "rock_pale", "asset": "rock_boulder_dry", "size": 2048},   # fire-ring stones, chipped, 1.8 m
    {"name": "oak_bark", "asset": "bark_brown_02", "size": 1024},       # oak logs, 1 m
    {"name": "pine_bark", "asset": "pine_bark", "size": 1024},          # pine logs, 2 m
]

# Photos from The Met's Open Access collection (public domain, CC0), by
# object id. quad: the object's corners in the photo (upper left, lower
# left, lower right, upper right), straightened to `size`; turn: rotate a
# quarter turn afterwards. None at present: the lakeshore needs none.
PICTURES = []

# Views cut from Poly Haven panoramas: name, asset, centre (azimuth,
# elevation in degrees) and exposure. None at present: the far shore and
# the sky are drawn by the shaders.
VIEWS = []
OUTSIDE_HALF = (21.0, 38.0)     # degrees either side of the centre, across and up
OUTSIDE_PX_PER_DEG = 18         # the window shows about 12 screen pixels per degree at 5120x1440
HDRI_RES = "8k"

# Downloaded maps: Poly Haven map name -> file name in the cache.
MAPS = {"Diffuse": "diff", "nor_gl": "nor_gl", "arm": "arm"}
HEIGHT_MAPS = {"Displacement": "disp"}
# The displacement's grey levels taken as the mortar and the stones' faces.
HEIGHT_LOW = 110.0
HEIGHT_HIGH = 240.0


# ------------------------------------------------------------------ fetch

def http_get(url):
    req = urllib.request.Request(url, headers={"User-Agent": USER_AGENT})
    with urllib.request.urlopen(req, timeout=120) as r:
        data = r.read()
    return data


def res_key(size):
    return "%dk" % (size // 1024)


def fetch_material(m):
    asset = m["asset"]
    out_dir = CACHE / asset
    out_dir.mkdir(parents=True, exist_ok=True)
    files = json.loads(http_get(API + asset))
    maps = dict(MAPS)
    if m.get("height"):
        maps.update(HEIGHT_MAPS)
    for map_name, short in maps.items():
        entry = files[map_name][res_key(m["size"])]["jpg"]
        target = out_dir / ("%s_%s.jpg" % (short, res_key(m["size"])))
        if target.exists() and hashlib.md5(target.read_bytes()).hexdigest() == entry["md5"]:
            print("  have %s" % target.name)
        else:
            print("  get  %s" % entry["url"])
            data = http_get(entry["url"])
            if hashlib.md5(data).hexdigest() != entry["md5"]:
                raise RuntimeError("%s: checksum mismatch" % entry["url"])
            target.write_bytes(data)


def fetch_view(view):
    asset = view["asset"]
    out_dir = CACHE / asset
    out_dir.mkdir(parents=True, exist_ok=True)
    entry = json.loads(http_get(API + asset))["hdri"][HDRI_RES]["hdr"]
    target = out_dir / ("%s_%s.hdr" % (asset, HDRI_RES))
    if target.exists() and hashlib.md5(target.read_bytes()).hexdigest() == entry["md5"]:
        print("  have %s" % target.name)
    else:
        print("  get  %s" % entry["url"])
        data = http_get(entry["url"])
        if hashlib.md5(data).hexdigest() != entry["md5"]:
            raise RuntimeError("%s: checksum mismatch" % entry["url"])
        target.write_bytes(data)


def fetch_picture(pic):
    target = MET_CACHE / ("%d.jpg" % pic["met"])
    if target.exists():
        print("  have %s" % target.name)
    else:
        obj = json.loads(http_get(MET_API + str(pic["met"])))
        if not obj.get("isPublicDomain"):
            raise RuntimeError("Met object %d is not marked public domain" % pic["met"])
        print("  get  %s" % obj["primaryImage"])
        MET_CACHE.mkdir(parents=True, exist_ok=True)
        target.write_bytes(http_get(obj["primaryImage"]))


def cmd_fetch(args):
    for m in MATERIALS:
        if not args.only or m["name"] in args.only:
            print("%s (%s)" % (m["name"], m["asset"]))
            fetch_material(m)
    for pic in PICTURES:
        if not args.only or pic["name"] in args.only:
            print("%s (The Met, object %d)" % (pic["name"], pic["met"]))
            fetch_picture(pic)
    for view in VIEWS:
        if not args.only or view["name"] in args.only:
            print("%s (%s)" % (view["name"], view["asset"]))
            fetch_view(view)
    return 0


# ------------------------------------------------------------------- bake

def jpeg(img, quality, subsampling):
    out = io.BytesIO()
    # An optimised JPEG is written in one block: a busy 2k normal map
    # overflows Pillow's default block and fails with "broken data stream".
    ImageFile.MAXBLOCK = max(ImageFile.MAXBLOCK, img.size[0] * img.size[1] * 4)
    img.save(out, format="JPEG", quality=quality, subsampling=subsampling, optimize=True)
    return out.getvalue()


def load(path, size, mode):
    img = Image.open(path).convert(mode)
    if img.size != (size, size):
        img = img.resize((size, size), Image.LANCZOS)
    return img


def bake_material(m):
    folder = CACHE / m["asset"]
    size = m["size"]
    key = res_key(size)
    color = load(folder / ("diff_%s.jpg" % key), size, "RGB")
    arm = np.asarray(load(folder / ("arm_%s.jpg" % key), size, "RGB"))
    nrm = np.asarray(load(folder / ("nor_gl_%s.jpg" % key), size, "RGB")).copy()
    rough = Image.fromarray(arm[:, :, 1])
    nrm[:, :, 2] = arm[:, :, 0]
    blobs = {
        "%s.color" % m["name"]: jpeg(color, 90, 2),
        "%s.rough" % m["name"]: jpeg(rough, 90, 0),
        # Full-resolution chroma: the channels are data, not colour.
        "%s.nrm" % m["name"]: jpeg(Image.fromarray(nrm), 92, 0),
    }
    if m.get("height"):
        # Stretched so the stones' faces reach 1 and the mortar 0; the
        # deepest holes between them clip to 0.
        disp = np.asarray(load(folder / ("disp_%s.jpg" % key), size, "L")).astype(np.float32)
        height = np.clip((disp - HEIGHT_LOW) / (HEIGHT_HIGH - HEIGHT_LOW), 0.0, 1.0)
        blobs["%s.height" % m["name"]] = jpeg(Image.fromarray((height * 255.0 + 0.5).astype(np.uint8)), 92, 0)
    return blobs


def bake_picture(pic):
    img = Image.open(MET_CACHE / ("%d.jpg" % pic["met"])).convert("RGB")
    quad = [c for corner in pic["quad"] for c in corner]
    img = img.transform(pic["size"], Image.QUAD, quad, Image.BICUBIC)
    if pic["turn"]:
        img = img.transpose(Image.ROTATE_90)
    return {"%s.color" % pic["name"]: jpeg(img, 90, 2)}


def bake_view(view):
    # OpenCV reads Radiance .hdr; it is only needed here.
    import cv2

    path = CACHE / view["asset"] / ("%s_%s.hdr" % (view["asset"], HDRI_RES))
    pano = cv2.imread(str(path), cv2.IMREAD_UNCHANGED)
    if pano is None:
        raise RuntimeError("%s: cannot read" % path)
    h, w = pano.shape[:2]
    az, el = view["centre"]
    half_az, half_el = OUTSIDE_HALF
    # Equirectangular: azimuth -180..180 across, elevation 90..-90 down.
    c0 = int(round((az - half_az + 180.0) / 360.0 * w))
    c1 = int(round((az + half_az + 180.0) / 360.0 * w))
    r0 = int(round((90.0 - (el + half_el)) / 180.0 * h))
    r1 = int(round((90.0 - (el - half_el)) / 180.0 * h))
    if c0 < 0 or c1 > w or r0 < 0 or r1 > h:
        raise RuntimeError("%s: the view runs off the panorama" % view["name"])
    size = (int(2 * half_az * OUTSIDE_PX_PER_DEG), int(2 * half_el * OUTSIDE_PX_PER_DEG))
    crop = cv2.resize(pano[r0:r1, c0:c1, ::-1], size, interpolation=cv2.INTER_AREA)
    c = np.maximum(crop.astype(np.float32) * view["exposure"], 0.0)
    y = c / (1.0 + c)
    # sRGB-encode, so the texture (an sRGB format) hands the shader y again.
    srgb = np.where(y <= 0.0031308, y * 12.92, 1.055 * np.power(y, 1.0 / 2.4) - 0.055)
    img = Image.fromarray((np.clip(srgb, 0.0, 1.0) * 255.0 + 0.5).astype(np.uint8))
    return {"%s.color" % view["name"]: jpeg(img, 90, 2)}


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
    for m in MATERIALS:
        b = bake_material(m)
        total = sum(len(v) for v in b.values())
        print("%-10s %-20s %4d px  %.1f MB" % (m["name"], m["asset"], m["size"], total / 1e6))
        blobs.update(b)
    for pic in PICTURES:
        b = bake_picture(pic)
        total = sum(len(v) for v in b.values())
        print("%-10s Met %-16d %4d px  %.1f MB" % (pic["name"], pic["met"], max(pic["size"]), total / 1e6))
        blobs.update(b)
    for view in VIEWS:
        b = bake_view(view)
        total = sum(len(v) for v in b.values())
        print("%-10s %-20s %4d px  %.1f MB" % (view["name"], view["asset"], int(2 * OUTSIDE_HALF[1] * OUTSIDE_PX_PER_DEG),
                                             total / 1e6))
        blobs.update(b)
    target = Path(args.out) if args.out else PAK
    write_pak(target, blobs)
    print("wrote %s (%.1f MB)" % (target, target.stat().st_size / 1e6))
    return 0


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    f = sub.add_parser("fetch", help="download the materials' maps")
    f.add_argument("only", nargs="*", help="material names (default: all)")
    b = sub.add_parser("bake", help="bake assets/room.pak")
    b.add_argument("--out", help="write the pak here instead")
    args = ap.parse_args()
    result = cmd_fetch(args) if args.cmd == "fetch" else cmd_bake(args)
    return result


if __name__ == "__main__":
    sys.exit(main())
