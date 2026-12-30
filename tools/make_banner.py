#!/usr/bin/env python3
"""The HOME Menu banner, animated like NetPass's: a Bunny badge (the game's own badge art)
that hops and flips to a new pose, sparkles, the BadgeCade letters hopping under it, on an
orange background with a swaying badge pattern, both fading out before HOME Menu's oval
like NetPass's.

    python3 tools/make_banner.py /var/www/html/week/badges meta <pycgfx>   # writes meta/banner.cgfx
    python3 tools/make_banner.py --check meta/banner.cgfx                  # build.sh runs this

<pycgfx> is a checkout of github.com/skyfloogle/pycgfx (commit 1f78850, needs gltflib on
PYTHONPATH). Things HOME Menu needs that pycgfx doesn't do itself:
- texture and vertex data at 128-byte file offsets (pycgfx: 16): 1.1.0-1.4.0 froze HOME Menu
  on a real 3DS for this, not in the emulator (PYCGFX_ALIGNED; --check refuses it);
- every texture a power of two: the 1.1.0/1.2.0 banner had a 256x154 picture and HOME Menu
  froze when it was selected;
- every bone a billboard, sitting on the vertical axis (NetPass's are): HOME Menu turns
  banner models round that axis, so anything else spins.
"""
import base64
import json
import math
import os
import re
import shutil
import struct
import subprocess
import sys
from pathlib import Path

from PIL import Image, ImageDraw, ImageFont

FPS = 30
FONT = "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf"
POSES = ["WaveOneHand_M00G", "GladWaveHand_M01G", "GladHandUp_M00G", "RecommendG", "SmugFaceG", "GladCrap_M00G"]
POSE_TIME = 1.5  # seconds per pose; the loop is every pose once
ROOT = "Banner"
CGFX_MAX = 0x80000
POW2 = {8, 16, 32, 64, 128, 256, 512, 1024}
REPEAT, CLAMP = 10497, 33071
HIDDEN, SHOWN = [0.001] * 3, [1.0] * 3
PARK = 80.0  # how far above the picture unused poses wait


LOOP = POSE_TIME * len(POSES)
FRAMES = int(round(LOOP * FPS)) + 1
TIMES = [min(LOOP, f / FPS) for f in range(FRAMES)]


def sample(keys, step=False):
    """(time, value) keys -> one value per frame of the loop, linear in between (or held)."""
    keys = sorted(keys, key=lambda k: k[0])
    values = []
    for t in TIMES:
        i = max([k for k in range(len(keys)) if keys[k][0] <= t + 1e-9] or [0])
        (t0, v0), (t1, v1) = keys[i], keys[min(i + 1, len(keys) - 1)]
        f = 0.0 if step or t1 <= t0 else (t - t0) / (t1 - t0)
        values.append([x + (y - x) * f for x, y in zip(v0, v1)])
    return values


class Builder:
    def __init__(self, out):
        self.out = out
        self.buf = bytearray()
        self.views, self.accessors, self.nodes, self.meshes = [], [], [], []
        self.materials, self.textures, self.images, self.samplers = [], [], [], []
        self.channels, self.anim_samplers = [], []
        self.skins, self.mesh_nodes, self.rest = [], [], {}

    def accessor(self, values, ctype, atype, minmax=False):
        while len(self.buf) % 4:
            self.buf.append(0)
        off = len(self.buf)
        rows = [list(v) if isinstance(v, (tuple, list)) else [v] for v in values]
        flat = [x for r in rows for x in r]
        self.buf += struct.pack(f"<{len(flat)}{ {5126: 'f', 5123: 'H', 5121: 'B'}[ctype]}", *flat)
        self.views.append({"buffer": 0, "byteOffset": off, "byteLength": len(self.buf) - off})
        acc = {"bufferView": len(self.views) - 1, "componentType": ctype, "count": len(rows), "type": atype}
        if minmax:
            acc["min"] = [min(r[k] for r in rows) for k in range(len(rows[0]))]
            acc["max"] = [max(r[k] for r in rows) for k in range(len(rows[0]))]
        self.accessors.append(acc)
        return len(self.accessors) - 1

    def node(self, name, parent, **fields):
        i = len(self.nodes)
        self.nodes.append({"name": name, **fields})
        # where the node sits at rest (no rotations here): world = t + s * local
        ps, pt = self.rest[parent] if parent is not None else ([1.0] * 3, [0.0] * 3)
        s, t = fields.get("scale", [1.0] * 3), fields.get("translation", [0.0] * 3)
        self.rest[i] = ([a * b for a, b in zip(ps, s)], [a + b * c for a, b, c in zip(pt, ps, t)])
        if parent is not None:
            self.nodes[parent].setdefault("children", []).append(i)
        return i

    def material(self, name, picture, mode="MASK", wrap=CLAMP):
        w, h = Image.open(self.out / picture).size
        assert w in POW2 and h in POW2, f"{picture} is {w}x{h}: 3DS textures must be powers of two"
        self.samplers.append({"magFilter": 9729, "minFilter": 9729, "wrapS": wrap, "wrapT": wrap})
        self.images.append({"uri": picture, "name": Path(picture).stem})
        self.textures.append({"sampler": len(self.samplers) - 1, "source": len(self.images) - 1})
        m = {"name": name, "pbrMetallicRoughness": {"baseColorTexture": {"index": len(self.textures) - 1},
                                                    "metallicFactor": 0.0, "roughnessFactor": 1.0}}
        if mode != "OPAQUE":
            m["alphaMode"] = mode
        if mode == "MASK":
            m["alphaCutoff"] = 0.4
        self.materials.append(m)
        return len(self.materials) - 1

    def sprite(self, name, parent, w, h, material, uv=((0.0, 1.0), (0.0, 1.0)), at=(0, 0, 0), **fields):
        """A picture on its own billboard bone; returns the bone. HOME Menu turns banner models
        round the vertical axis, so bones stay on it (x = z = 0, like NetPass's) and `at` moves
        the corners instead. The picture is skinned to the bone (all weight on it), as in
        pycgfx's Cesium Man: a plain mesh on an animated bone doesn't move in HOME Menu."""
        bone = self.node(name, parent, **fields)
        (u0, u1), (v0, v1) = uv
        x, y, z = at
        local = [(x - w / 2, y - h / 2, z), (x + w / 2, y - h / 2, z), (x + w / 2, y + h / 2, z), (x - w / 2, y + h / 2, z)]
        (sx, sy, sz), (tx, ty, tz) = self.rest[bone]
        p = [(tx + sx * a, ty + sy * b, tz + sz * c) for a, b, c in local]
        attrs = {"POSITION": self.accessor(p, 5126, "VEC3", True),
                 "NORMAL": self.accessor([(0, 0, 1)] * 4, 5126, "VEC3"),
                 "TEXCOORD_0": self.accessor([(u0, v1), (u1, v1), (u1, v0), (u0, v0)], 5126, "VEC2"),
                 "JOINTS_0": self.accessor([(0, 0, 0, 0)] * 4, 5121, "VEC4"),
                 "WEIGHTS_0": self.accessor([(1.0, 0, 0, 0)] * 4, 5126, "VEC4")}
        self.meshes.append({"name": name, "primitives": [{"attributes": attrs, "material": material, "mode": 4,
                                                          "indices": self.accessor([0, 1, 2, 0, 2, 3], 5123, "SCALAR")}]})
        inverse_bind = [1 / sx, 0, 0, 0, 0, 1 / sy, 0, 0, 0, 0, 1 / sz, 0, -tx / sx, -ty / sy, -tz / sz, 1]
        self.skins.append({"joints": [bone], "inverseBindMatrices": self.accessor([inverse_bind], 5126, "MAT4")})
        self.mesh_nodes.append(self.node(f"{name} picture", None, mesh=len(self.meshes) - 1, skin=len(self.skins) - 1))
        return bone

    def animate(self, node, path, keys, step=False):
        """Keys every 1/30 s: evenly spaced linear keys are what HOME Menu plays (pycgfx's
        Cesium Man walks). `keys` are (time, value) pairs or, already sampled, one value per key."""
        values = sample(keys, step) if isinstance(keys[0][1], list) else keys
        width = {"translation": "VEC3", "scale": "VEC3"}[path]
        self.anim_samplers.append({"input": self.accessor(TIMES, 5126, "SCALAR", True),
                                   "output": self.accessor(values, 5126, width), "interpolation": "LINEAR"})
        self.channels.append({"sampler": len(self.anim_samplers) - 1, "target": {"node": node, "path": path}})

    def scene_order(self):
        """Pictures with see-through (BLEND) materials last. pycgfx moves their bones to the end
        of the bone list but doesn't rebuild the list's name lookup, so from then on HOME Menu
        finds the wrong bone for each animation (a pose's moves went to the whole banner)."""
        def blend(n):
            return self.materials[self.meshes[self.nodes[n]["mesh"]]["primitives"][0]["material"]].get("alphaMode") == "BLEND"
        return sorted(self.mesh_nodes, key=blend)

    def gltf(self):
        return {"asset": {"version": "2.0", "generator": "BadgeCade banner builder (tools/make_banner.py)"},
                "scene": 0, "scenes": [{"nodes": [0] + self.scene_order()}], "nodes": self.nodes,
                "meshes": self.meshes, "skins": self.skins,
                "materials": self.materials, "textures": self.textures, "images": self.images, "samplers": self.samplers,
                "animations": [{"name": "Banner", "samplers": self.anim_samplers, "channels": self.channels}],
                "buffers": [{"uri": "data:application/octet-stream;base64," + base64.b64encode(self.buf).decode(),
                             "byteLength": len(self.buf)}],
                "bufferViews": self.views, "accessors": self.accessors}


# --- pictures ------------------------------------------------------------------------------

# HOME Menu shows the banner through an oval with a hard edge. Measured on the emulator's HOME
# Menu (1.4.0 capture, 400x240 top screen): the oval is 392 x 208 px; at the background's depth
# that is 21.9 x 11.6 world units either side of (0, 0.43). Like NetPass, the background fades
# to see-through before it, so the theme shows round it instead of a cut-off edge.
OVAL_A, OVAL_B, OVAL_Y = 21.9, 11.6, 0.43
FADE = (0.62, 0.96)  # solid inside this much of the oval, gone by the second number
BG_W, BG_H, BG_Y = 46.0, 28.0, 1.0  # the background quad and its middle's height
TILE = 8.0  # world units per pattern tile
PATTERN_FADE = (0.45, 0.85)
# The pattern can't drift on for ever any more: its fade would travel with it. It goes round a
# circle once a loop instead (radius in world units)
PATTERN_SWAY = 2.0


def smoothstep(e0, e1, x):
    t = min(1.0, max(0.0, (x - e0) / (e1 - e0)))
    return t * t * (3 - 2 * t)


def oval_alpha(wx, wy, fade=FADE):
    return 1 - smoothstep(*fade, math.hypot(wx / OVAL_A, (wy - OVAL_Y) / OVAL_B))


def bg_picture(path, colour):
    """A 256 x 128 picture for a quad the size of the background, coloured by
    colour(u, v, world x, world y) -> RGBA."""
    out_w, out_h = 256, 128
    im = Image.new("RGBA", (out_w, out_h))
    px = im.load()
    for y in range(out_h):
        for x in range(out_w):
            u, v = (x + 0.5) / out_w, (y + 0.5) / out_h
            px[x, y] = colour(x, y, u, v, (u - 0.5) * BG_W, BG_Y + (0.5 - v) * BG_H)
    im.save(path, optimize=True)


def draw_background(path):
    """Orange like the app: a warm glow behind the badge, darker out, fading away before
    HOME Menu's oval."""
    def colour(x, y, u, v, wx, wy):
        d = min(1.0, math.hypot((u - 0.5) / 0.62, (v - 0.34) / 0.75))
        k = d * d * (3 - 2 * d)
        rgb = [round(a + (b - a) * k) for a, b in zip((255, 178, 52), (218, 76, 12))]
        return (*rgb, round(255 * oval_alpha(wx, wy)))
    bg_picture(path, colour)


def draw_pattern(path):
    """Faint badges and stars, drawn in world units (16 px each) and squeezed into 256 x 128
    (the quad stretches it back). It fades out a little inside the orange's own fade, so
    the edge doesn't show while the layer sways (PATTERN_SWAY)."""
    ppu = 16
    W, H = int(BG_W * ppu), int(BG_H * ppu)
    big = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    d = ImageDraw.Draw(big)
    white = (255, 255, 255, 52)
    t = TILE * ppu
    for ty in range(-1, int(H / t) + 2):
        for tx in range(-1, int(W / t) + 2):
            ox, oy = tx * t + (W / 2) % t, ty * t + (H / 2) % t
            for fx, fy in ((0.25, 0.25), (0.75, 0.75)):
                cx, cy, r = ox + fx * t, oy + fy * t, 0.11 * t
                d.ellipse((cx - r, cy - r, cx + r, cy + r), outline=white, width=round(t / 32))
                d.ellipse((cx - t * 0.04, cy - t * 0.04, cx + t * 0.04, cy + t * 0.04), fill=white)
            for fx, fy in ((0.75, 0.25), (0.25, 0.75)):
                d.polygon(star(ox + fx * t, oy + fy * t, 0.086 * t, 0.027 * t), fill=white)
    small = big.resize((256, 128), Image.Resampling.LANCZOS).load()
    def colour(x, y, u, v, wx, wy):
        r, g, b, a = small[x, y]
        return (255, 255, 255, round(a * oval_alpha(wx, wy, PATTERN_FADE)))
    bg_picture(path, colour)


def star(cx, cy, outer, inner, points=4):
    return [(cx + (outer if k % 2 == 0 else inner) * math.cos(math.pi / points * k - math.pi / 2),
             cy + (outer if k % 2 == 0 else inner) * math.sin(math.pi / points * k - math.pi / 2))
            for k in range(points * 2)]


def draw_sparkle(path):
    s = 128
    im = Image.new("RGBA", (s, s), (0, 0, 0, 0))
    ImageDraw.Draw(im).polygon(star(64, 64, 60, 14), fill=(255, 250, 220, 255))
    im.resize((32, 32), Image.Resampling.LANCZOS).save(path, optimize=True)


def draw_wordmark(path, text):
    """White letters with a brown outline and drop shadow, each in its own cell (5 x 2 cells
    of 51 x 64), so a hopping letter takes all of itself along and none of its neighbours.
    Returns per letter: its cell as u/v ranges and where its middle sits in a 256 px wide word."""
    cols, cw, ch = 5, 256 / 5, 64
    font = ImageFont.truetype(FONT, 40)
    x0 = (256 - font.getlength(text)) / 2
    im = Image.new("RGBA", (256, 128), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    letters = []
    for i, c in enumerate(text):
        left, top = (i % cols) * cw, (i // cols) * ch
        width = font.getlength(c)
        x = left + (cw - width) / 2
        d.text((x + 2, top + 10), c, font=font, fill=(122, 40, 6, 255), stroke_width=4, stroke_fill=(122, 40, 6, 255))
        d.text((x, top + 6), c, font=font, fill=(255, 255, 255, 255), stroke_width=4, stroke_fill=(150, 52, 8, 255))
        middle = x0 + font.getlength(text[:i]) + width / 2
        letters.append((((left + 1) / 256, (left + cw - 1) / 256), (top / 128, (top + ch) / 128), middle))
    im.save(path, optimize=True)
    return letters


# --- the banner ----------------------------------------------------------------------------

def build(badges, out):
    g = Builder(out)
    loop = POSE_TIME * len(POSES)
    # at the camera's height: HOME Menu doesn't billboard identity bones
    root = g.node(ROOT, None, translation=[0, 1, 0])

    draw_background(out / "banner-bg.png")
    g.sprite("Background", root, BG_W, BG_H, g.material("Orange", "banner-bg.png", "BLEND"), at=(0, 0, -3))
    draw_pattern(out / "banner-pattern.png")
    pattern = g.sprite("Pattern", root, BG_W, BG_H, g.material("Badge pattern", "banner-pattern.png", "BLEND"),
                       at=(0, 0, -2.5))
    g.animate(pattern, "translation", [[PATTERN_SWAY * math.sin(2 * math.pi * t / loop),
                                        PATTERN_SWAY * (math.cos(2 * math.pi * t / loop) - 1), 0] for t in TIMES])

    # The Bunny badge: hops, turns edge-on at the top of each hop and lands showing a new pose.
    # HOME Menu shows the banner through an oval: keep everything inside it
    badge_y, size = 2.1, 11.8
    hop_keys, squash_keys, flip_keys = [], [], []
    for i in range(len(POSES)):
        t = i * POSE_TIME
        hop_keys += [(t, [0, badge_y, 0]), (t + 0.22, [0, badge_y + 0.8, 0]), (t + 0.44, [0, badge_y, 0]),
                     (t + 0.56, [0, badge_y + 0.25, 0]), (t + 0.66, [0, badge_y, 0])]
        squash_keys += [(t, [1.12, 0.88, 1]), (t + 0.1, [0.94, 1.06, 1]), (t + 0.22, SHOWN),
                        (t + 0.44, [1.1, 0.9, 1]), (t + 0.54, SHOWN)]
        # edge-on at the top of the hop, where the pose changes
        flip_keys += [(t + 0.08, SHOWN), (t + 0.22, [0.02, 1, 1]), (t + 0.36, SHOWN)]
    hop = sample(hop_keys + [(loop, [0, badge_y, 0])])
    squash = sample(squash_keys + [(loop, [1.12, 0.88, 1])])
    flip = sample([(0.0, SHOWN)] + flip_keys + [(loop, SHOWN)])
    scale = [[a * b for a, b in zip(s1, s2)] for s1, s2 in zip(squash, flip)]
    for i, pose in enumerate(POSES):
        picture = f"banner-bunny-{i}.png"
        shutil.copy(badges / f"Pr_BTCenter_Chara_Salesman{pose}.png", out / picture)
        node = g.sprite(f"Bunny {pose}", root, size, size, g.material(f"Bunny {i}", picture),
                        translation=[0, badge_y, 0])
        # Pose i shows from the top of hop i to the top of hop i + 1 (the last one wraps round);
        # the others wait far above the picture. Each pose carries the hop itself: in HOME Menu,
        # an animated bone under another animated bone, or one scaled away, blanks the banner.
        on, off = i * POSE_TIME + 0.22, ((i + 1) * POSE_TIME + 0.22) % loop
        shown = [on <= t < off if off > on else not off <= t < on for t in TIMES]
        g.animate(node, "translation", [p if v else [p[0], p[1] + PARK, p[2]] for p, v in zip(hop, shown)])
        g.animate(node, "scale", scale)

    draw_sparkle(out / "banner-sparkle.png")
    sparkle = g.material("Sparkle", "banner-sparkle.png")
    for n, (x, y, start) in enumerate(((-7.4, 6.2, 0.3), (7.0, 0.4, 0.95), (6.0, 7.4, 1.2))):
        s = g.sprite(f"Sparkle {n}", g.node(f"Sparkle {n} spot", root, translation=[0, y, 0]), 2.4, 2.4, sparkle,
                     at=(x, 0, 1))
        keys = [(0.0, HIDDEN)]
        for i in range(len(POSES)):
            t = i * POSE_TIME + start
            keys += [(t, HIDDEN), (t + 0.15, [1.1] * 3), (t + 0.35, HIDDEN)]
        g.animate(s, "scale", keys + [(loop, HIDDEN)])

    # BadgeCade under the badge, its letters hopping one after another twice a loop
    text = "BadgeCade"
    letters = draw_wordmark(out / "banner-wordmark.png", text)
    word = g.material("Wordmark", "banner-wordmark.png")
    unit = 24.0 / 256  # world units per pixel of the 256 px wide word
    word_y = -7.0
    for i, ((u0, u1), (v0, v1), middle) in enumerate(letters):
        letter = g.sprite(f"Letter {i}", root, (u1 - u0) * 256 * unit, 64 * unit, word, uv=((u0, u1), (v0, v1)),
                          at=((middle - 128) * unit, 0, 0.5 + 0.01 * i), translation=[0, word_y, 0])
        keys = [(0.0, [0, word_y, 0])]
        for start in (0.5, loop / 2 + 0.5):
            for dt, dy in ((0, 0), (0.12, 1.0), (0.24, 0), (0.32, 0.22), (0.4, 0)):
                keys.append((start + i * 0.06 + dt, [0, word_y + dy, 0]))
        g.animate(letter, "translation", keys + [(loop, [0, word_y, 0])])

    (out / "banner.gltf").write_text(json.dumps(g.gltf(), separators=(",", ":")))
    print(f"{loop:.1f} s loop, {len(g.channels)} animated channels, {len(g.textures)} textures")


# --- after pycgfx ---------------------------------------------------------------------------

PYCGFX_ROOT = "Scene root"
DATA_ALIGN = 128
# pycgfx's main.py, with texture and vertex data at 128-byte file offsets like Nintendo's tools
# (NetPass's banner). pycgfx only aligns them to 16; that froze HOME Menu on a real 3DS when the
# banner was selected (1.1.0-1.4.0), though the emulator played it. Test G was
# 1.4.0 with only this changed and worked on hardware.
PYCGFX_ALIGNED = f"""
import sys
from cgfx import shared

def add(self, s):
    binary = not isinstance(s, str)
    s = self.correct(s)
    if s not in self.table:
        self.table[s] = self.total
        self.total += len(s)
        if binary:
            self.binary = getattr(self, "binary", set()) | {{s}}

def prepare(self, offset):
    self.offset = offset
    self.pads, pos = [], 0
    for k in self.table:
        pad = -(offset + pos) % {DATA_ALIGN} if k in getattr(self, "binary", ()) else 0
        self.pads.append(pad)
        self.table[k] = pos = pos + pad
        pos += len(k)
    self.total = pos
    self.padding = -(offset + self.total) % 16 ^ 8
    self.total += self.padding
    return offset + self.total

def write(self):
    return b"".join(b"\\0" * p + k for p, k in zip(self.pads, self.table)) + b"\\0" * self.padding

shared.StringTable.add, shared.StringTable.prepare, shared.StringTable.write = add, prepare, write
sys.argv = ["main.py"] + sys.argv[1:]
import main
main.main()
"""
BONE_IS_IDENTITY = 1
BONE_SHORTCUTS = 0x3f  # IsIdentity, IsTranslateZero, IsRotateZero, IsScaleOne, IsUniformScale, IsSegmentScaleCompensate
BONE_CALCULATE = 0x1c0  # IsNeedRendering, IsLocalMatrixCalculate, IsWorldMatrixCalculate
BONE_SIZE = 224  # pycgfx cgfx/sobj.py Bone: name, flags, ids, 4 links, S/R/T, 3 matrices, billboard


def bones(data):
    """(offset, name, billboard mode) of every bone in a CGFX file."""
    found = []
    for o in range(0, len(data) - BONE_SIZE, 4):
        rel, flags, joint, parent = struct.unpack_from("<iIii", data, o)
        target = o + rel
        if rel <= 0 or target >= len(data) or not (0 <= joint < 256 and -1 <= parent < 256):
            continue
        name = data[target:data.find(b"\0", target)]
        if not 0 < len(name) <= 64 or not re.fullmatch(rb"[ -~]+", name):
            continue
        floats = struct.unpack_from("<9f", data, o + 32)
        mode = struct.unpack_from("<i", data, o + 212)[0]
        if all(abs(f) < 1e4 for f in floats) and 0.0005 < abs(floats[0]) < 1e3 and 0 <= mode <= 6:
            found.append((o, name.decode(), mode))
    return found


def textures(data):
    """(width, height) of every texture in a CGFX file."""
    sizes = []
    for m in re.finditer(b"TXOB", data):
        vals = struct.unpack_from("<12i", data, m.start() + 4)
        sizes += [(vals[i + 1], vals[i]) for i in range(len(vals) - 1)
                  if 4 <= vals[i] <= 1024 and 4 <= vals[i + 1] <= 1024][:1]
    return sizes


def texture_data(data):
    """File offset of every texture's pixels (TXOB -> image at +0x38 -> pixels at +0xC)."""
    rel = lambda o: o + struct.unpack_from("<i", data, o)[0]
    return [rel(rel(m.start() - 4 + 0x38) + 0xC) for m in re.finditer(b"TXOB", data)
            if struct.unpack_from("<I", data, m.start() - 4)[0] == 0x20000011]


def check(path):
    data = Path(path).read_bytes()
    problems = []
    loose = [hex(o) for o in texture_data(data) if o % DATA_ALIGN]
    if loose or not texture_data(data):
        problems.append(f"texture data not at {DATA_ALIGN}-byte offsets (HOME Menu freezes): {loose or 'none found'}")
    if len(data) > CGFX_MAX:
        problems.append(f"{len(data)} bytes (HOME Menu's limit is {CGFX_MAX})")
    bad = [s for s in textures(data) if s[0] not in POW2 or s[1] not in POW2]
    if bad:
        problems.append(f"textures that aren't powers of two (HOME Menu freezes): {bad}")
    flat = [name for o, name, mode in bones(data) if name != PYCGFX_ROOT
            and (mode != 1 or struct.unpack_from("<I", data, o + 4)[0] & BONE_IS_IDENTITY)]
    if flat:
        problems.append(f"bones that aren't billboards (HOME Menu turns them round): {flat}")
    if problems:
        raise SystemExit(f"{path}: " + "; ".join(problems))
    print(f"{path}: {len(data)} bytes, {len(textures(data))} textures, every bone a billboard: OK")


def main():
    if sys.argv[1] == "--check":
        check(sys.argv[2])
        return
    badges, meta, pycgfx = Path(sys.argv[1]), Path(sys.argv[2]), Path(sys.argv[3]).resolve()
    out = meta / "banner"
    if out.exists():
        shutil.rmtree(out)
    out.mkdir(parents=True)
    build(badges, out)
    cgfx = (meta / "banner.cgfx").resolve()
    subprocess.run([sys.executable, "-c", PYCGFX_ALIGNED, str((out / "banner.gltf").resolve()), str(cgfx)], cwd=pycgfx, check=True)
    data = bytearray(cgfx.read_bytes())
    for o, name, _ in bones(data):
        # pycgfx marks bones "identity / no move / no turn / no scale" from their rest pose,
        # even ones the animation moves; clear those so the animation is applied
        flags = struct.unpack_from("<I", data, o + 4)[0] & ~BONE_SHORTCUTS | BONE_CALCULATE
        struct.pack_into("<I", data, o + 4, flags)
        if name != PYCGFX_ROOT:
            struct.pack_into("<i", data, o + 212, 1)  # BillboardMode.World, like NetPass's bones
    cgfx.write_bytes(data)
    check(cgfx)


if __name__ == "__main__":
    main()
