#!/usr/bin/env python3
"""The Bunny for the 3DS app: badgecade.com's 3D Bunny (the game's own model, COLLADA,
and its animations, JSON at 30 fps) packed for the app's renderer (source/bunny.c).

    python3 tools/bunny_convert.py /var/www/html/bunny3d romfs/bunny gfx/bunny

romfs/bunny/model.bin   bones (rest pose, inverse bind) + skinned meshes per material
romfs/bunny/<clip>.anm  per bone: rest / one value / one value per frame; face frames
gfx/bunny/*.png         textures for tex3ds (body, face, shoes, every eye and mouth frame)
"""
import json
import math
import shutil
import struct
import sys
import xml.etree.ElementTree as ET
from pathlib import Path

NS = {"c": "http://www.collada.org/2005/11/COLLADASchema"}
MATERIALS = ["Body", "Face", "Shoes", "Eye_L", "Eye_R", "Mouth", "EarBase"]


def floats(text):
    return [float(x) for x in text.split()]


def mat_mul(a, b):
    return [[sum(a[i][k] * b[k][j] for k in range(4)) for j in range(4)] for i in range(4)]


def identity():
    return [[1.0 if i == j else 0.0 for j in range(4)] for i in range(4)]


def axis_angle(axis, degrees):
    x, y, z = axis
    a = math.radians(degrees)
    c, s, t = math.cos(a), math.sin(a), 1 - math.cos(a)
    return [[t * x * x + c, t * x * y - s * z, t * x * z + s * y, 0],
            [t * x * y + s * z, t * y * y + c, t * y * z - s * x, 0],
            [t * x * z - s * y, t * y * z + s * x, t * z * z + c, 0],
            [0, 0, 0, 1]]


def quat_from_matrix(m):
    trace = m[0][0] + m[1][1] + m[2][2]
    if trace > 0:
        s = math.sqrt(trace + 1.0) * 2
        return [(m[2][1] - m[1][2]) / s, (m[0][2] - m[2][0]) / s, (m[1][0] - m[0][1]) / s, 0.25 * s]
    if m[0][0] > m[1][1] and m[0][0] > m[2][2]:
        s = math.sqrt(1.0 + m[0][0] - m[1][1] - m[2][2]) * 2
        return [0.25 * s, (m[0][1] + m[1][0]) / s, (m[0][2] + m[2][0]) / s, (m[2][1] - m[1][2]) / s]
    if m[1][1] > m[2][2]:
        s = math.sqrt(1.0 + m[1][1] - m[0][0] - m[2][2]) * 2
        return [(m[0][1] + m[1][0]) / s, 0.25 * s, (m[1][2] + m[2][1]) / s, (m[0][2] - m[2][0]) / s]
    s = math.sqrt(1.0 + m[2][2] - m[0][0] - m[1][1]) * 2
    return [(m[0][2] + m[2][0]) / s, (m[1][2] + m[2][1]) / s, 0.25 * s, (m[1][0] - m[0][1]) / s]


def local_trs(node):
    """A joint's rest transform (translate, rotates, scale in the order listed) as T, Q, S."""
    m = identity()
    scale = [1.0, 1.0, 1.0]
    translate = [0.0, 0.0, 0.0]
    rotation = identity()
    for child in node:
        tag = child.tag.split("}")[1]
        if tag == "translate":
            translate = floats(child.text)
        elif tag == "rotate":
            v = floats(child.text)
            rotation = mat_mul(rotation, axis_angle(v[:3], v[3]))
        elif tag == "scale":
            scale = floats(child.text)
        elif tag == "matrix":
            raise SystemExit(f"joint {node.get('name')} has a matrix transform: not handled")
    return translate, quat_from_matrix(rotation), scale


def collect_bones(root_node, parent, bones, attach=None):
    t, q, s = local_trs(root_node)
    bones.append({"name": root_node.get("name"), "sid": root_node.get("sid"), "parent": parent, "t": t, "q": q, "s": s})
    me = len(bones) - 1
    for child in root_node.findall("c:node", NS):
        if child.get("type") == "JOINT":
            collect_bones(child, me, bones)


def load(path, bones, attach_to=None):
    root = ET.parse(path).getroot()
    scene = root.find(".//c:library_visual_scenes/c:visual_scene", NS)
    first = len(bones)
    for node in scene.findall("c:node", NS):
        if node.get("type") == "JOINT":
            collect_bones(node, attach_to if attach_to is not None else -1, bones)
    by_name = {b["name"]: i for i, b in enumerate(bones)}
    by_sid = {b["sid"]: i for i, b in enumerate(bones) if b["sid"]}

    materials_of = {}
    for node in scene.iter(f"{{{NS['c']}}}node"):
        ic = node.find("c:instance_controller", NS)
        if ic is None:
            continue
        for im in ic.iterfind(".//c:instance_material", NS):
            materials_of[(ic.get("url")[1:], im.get("symbol"))] = im.get("target")[1:].replace("_mat_id", "").replace("MtSalesman_", "")

    meshes = []
    for ctrl in root.iterfind(".//c:library_controllers/c:controller", NS):
        skin = ctrl.find("c:skin", NS)
        bind_shape = floats(skin.find("c:bind_shape_matrix", NS).text)
        assert bind_shape == [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1], "bind shape matrix isn't identity"
        sources = {s.get("id"): s for s in skin.iterfind("c:source", NS)}
        joints_input = skin.find("c:joints/c:input[@semantic='JOINT']", NS).get("source")[1:]
        ibm_input = skin.find("c:joints/c:input[@semantic='INV_BIND_MATRIX']", NS).get("source")[1:]
        names = sources[joints_input].find("c:Name_array", NS).text.split()
        ibms = floats(sources[ibm_input].find("c:float_array", NS).text)
        joint_bone = []
        for j, name in enumerate(names):
            bone = by_sid.get(name, by_name.get(name))
            if bone is None:
                raise SystemExit(f"unknown joint {name}")
            ibm = ibms[j * 16:(j + 1) * 16]
            old = bones[bone].get("ibm")
            if old and max(abs(a - b) for a, b in zip(old, ibm)) > 1e-3:
                raise SystemExit(f"joint {name}: different inverse bind matrices")
            bones[bone]["ibm"] = ibm
            joint_bone.append(bone)
        vw = skin.find("c:vertex_weights", NS)
        weight_src = vw.find("c:input[@semantic='WEIGHT']", NS).get("source")[1:]
        weights = floats(sources[weight_src].find("c:float_array", NS).text)
        vcount = [int(x) for x in vw.find("c:vcount", NS).text.split()]
        v = [int(x) for x in vw.find("c:v", NS).text.split()]
        per_vertex, at = [], 0
        for n in vcount:
            pairs = []
            for k in range(n):
                pairs.append((weights[v[at + 1]], joint_bone[v[at]]))
                at += 2
            pairs.sort(reverse=True)
            pairs = pairs[:4]
            total = sum(w for w, _ in pairs) or 1
            per_vertex.append([(w / total, b) for w, b in pairs])

        geometry = root.find(f".//c:geometry[@id='{skin.get('source')[1:]}']", NS)
        mesh = geometry.find("c:mesh", NS)
        src = {s.get("id"): floats(s.find("c:float_array", NS).text) for s in mesh.iterfind("c:source", NS)}
        verts_el = mesh.find("c:vertices", NS)
        positions = src[verts_el.find("c:input[@semantic='POSITION']", NS).get("source")[1:]]
        normals = src[verts_el.find("c:input[@semantic='NORMAL']", NS).get("source")[1:]]
        for tri in mesh.findall("c:triangles", NS):
            material = materials_of[(ctrl.get("id"), tri.get("material"))]
            inputs = {i.get("semantic"): (int(i.get("offset")), i.get("source")[1:]) for i in tri.findall("c:input", NS)}
            stride = max(o for o, _ in inputs.values()) + 1
            uvs = src[inputs["TEXCOORD"][1]]
            p = [int(x) for x in tri.find("c:p", NS).text.split()]
            unique, out_verts, indices = {}, [], []
            for k in range(0, len(p), stride):
                vi, ti = p[k + inputs["VERTEX"][0]], p[k + inputs["TEXCOORD"][0]]
                key = (vi, ti)
                if key not in unique:
                    unique[key] = len(out_verts)
                    out_verts.append((positions[vi * 3:vi * 3 + 3], normals[vi * 3:vi * 3 + 3], uvs[ti * 2:ti * 2 + 2], per_vertex[vi]))
                indices.append(unique[key])
            meshes.append({"material": MATERIALS.index(material), "verts": out_verts, "indices": indices})
    return bones, meshes, range(first, len(bones))


def pack_model(bones, meshes):
    out = bytearray(b"BNY1")
    out += struct.pack("<H", len(bones))
    for b in bones:
        ibm = b.get("ibm") or [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1]
        out += struct.pack("<24sh", b["name"].encode()[:23], b["parent"])
        out += struct.pack("<3f4f3f", *b["t"], *b["q"], *b["s"])
        out += struct.pack("<12f", *ibm[:12])  # rows 0-2 of the 4x4 (row-major, column vectors)
    out += struct.pack("<H", len(meshes))
    for m in meshes:
        out += struct.pack("<BBHH", m["material"], 0, len(m["verts"]), len(m["indices"]))
        for pos, nrm, uv, w in m["verts"]:
            joints = [b for _, b in w] + [0] * (4 - len(w))
            weights = [round(x * 255) for x, _ in w] + [0] * (4 - len(w))
            weights[0] += 255 - sum(weights)
            out += struct.pack("<3f3f2f4B4B", *pos, *nrm, *uv, *joints, *weights)
        out += struct.pack(f"<{len(m['indices'])}H", *m["indices"])
        while len(out) % 4:
            out += b"\0"
    return bytes(out)


def pack_anim(clip, bones):
    frames = clip["frames"]
    tracks = {**clip.get("body", {}), **(clip.get("ears") or {})}
    out = bytearray(b"ANM1")
    out += struct.pack("<HH", frames, len(bones))
    for b in bones:
        channels = tracks.get(b["name"], {})
        for key, width in (("p", 3), ("q", 4), ("s", 3)):
            values = channels.get(key)
            if not values:
                out += struct.pack("<B", 0)
                continue
            n = len(values) // width
            out += struct.pack("<BH", 1 if n == 1 else 2, n)
            out += struct.pack(f"<{len(values)}f", *values)
    face = clip.get("face") or {}
    for key in ("L", "R", "M"):
        values = face.get(key) or []
        out += struct.pack("<H", len(values)) + bytes(values)
    while len(out) % 4:
        out += b"\0"
    return bytes(out)


def main():
    source, romfs, gfx = (Path(a) for a in sys.argv[1:4])
    romfs.mkdir(parents=True, exist_ok=True)
    gfx.mkdir(parents=True, exist_ok=True)
    bones, meshes, _ = load(source / "body.dae", [])
    ear_set = next(i for i, b in enumerate(bones) if b["name"] == "EarSet")
    bones, ear_meshes, _ = load(source / "ears.dae", bones, attach_to=ear_set)
    meshes += ear_meshes
    (romfs / "model.bin").write_bytes(pack_model(bones, meshes))
    clips = sorted((source / "anim").glob("*.json"))
    for clip in clips:
        (romfs / (clip.stem + ".anm")).write_bytes(pack_anim(json.loads(clip.read_text()), bones))
    # textures: tex3ds wants one .t3s per texture; the eye and mouth frames are their own
    pictures = ["Body.0", "Face.0", "Shoes"] + sorted(p.stem for p in source.glob("Ch*.png"))
    for name in pictures:
        safe = "bunny_" + name.replace(".", "_")
        shutil.copy(source / f"{name}.png", gfx / f"{safe}.png")
        (gfx / f"{safe}.t3s").write_text(f"-f rgba8888 -z auto\n{safe}.png\n")
    print(f"{len(bones)} bones, {len(meshes)} meshes, {sum(len(m['verts']) for m in meshes)} vertices, "
          f"{sum(len(m['indices']) for m in meshes) // 3} triangles, {len(clips)} animations, {len(pictures)} textures")


if __name__ == "__main__":
    main()
