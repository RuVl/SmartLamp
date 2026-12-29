#!/usr/bin/env python3
"""Pictures of the stands with the lamp glowing on them (Blender's Cycles through bpy).

  python render.py frame.rgb SCENE out.png [samples] [view]

frame.rgb: one or more 16x16 frames from `.pio/build/preview/program`; the last one is shown.
"""

import sys
from math import cos, pi, radians, sin
from pathlib import Path

import bpy
import numpy as np
from mathutils import Vector

import params as P

HERE = Path(__file__).resolve().parent
MM = 0.01   # 1 Blender unit = 100 mm

GRAPHITE = ((0.055, 0.058, 0.065), 0.5)
IVORY = ((0.72, 0.66, 0.56), 0.5)
TERRACOTTA = ((0.42, 0.13, 0.07), 0.6)
SAGE = ((0.17, 0.23, 0.17), 0.6)
WHITE = ((0.82, 0.81, 0.78), 0.45)
SAND = ((0.45, 0.33, 0.22), 0.6)

# part -> (height it sits at in the assembly, colour); the ledge the lamp stands on
SCENES = {
    "ring": ({"ring": (0, TERRACOTTA)}, 8),
    "float": ({"float_base": (0, IVORY), "float_cup": (19, IVORY)}, 25.5),
    "base": ({"base_tub": (0, GRAPHITE), "base_cup": (25, GRAPHITE)}, 32),
    "arcade": ({"arcade": (0, WHITE)}, 40),
    "sconce": ({"sconce": (0, IVORY)}, 102),
    "bedside": ({"bedside": (0, SAGE)}, 8),
}


def material(name, colour, rough, layers=True):
    m = bpy.data.materials.new(name)
    m.use_nodes = True
    nt = m.node_tree
    b = nt.nodes["Principled BSDF"]
    b.inputs["Base Color"].default_value = (*colour, 1)
    b.inputs["Roughness"].default_value = rough
    if layers:
        # 0.2 mm printed layers, so the picture does not promise injection moulding.
        geo = nt.nodes.new("ShaderNodeNewGeometry")
        sep = nt.nodes.new("ShaderNodeSeparateXYZ")
        mul = nt.nodes.new("ShaderNodeMath"); mul.operation = "MULTIPLY"
        mul.inputs[1].default_value = 2 * pi / (0.2 * MM)
        wave = nt.nodes.new("ShaderNodeMath"); wave.operation = "SINE"
        bump = nt.nodes.new("ShaderNodeBump")
        bump.inputs["Distance"].default_value = 0.00025
        bump.inputs["Strength"].default_value = 0.5
        nt.links.new(geo.outputs["Position"], sep.inputs[0])
        nt.links.new(sep.outputs["Z"], mul.inputs[0])
        nt.links.new(mul.outputs[0], wave.inputs[0])
        nt.links.new(wave.outputs[0], bump.inputs["Height"])
        nt.links.new(bump.outputs[0], b.inputs["Normal"])
    return m


def glow_image(path):
    """What the frosted glass shows: every LED as the halo measured in docs/sim-calibration.md."""
    raw = np.frombuffer(Path(path).read_bytes(), np.uint8).reshape(-1, 16, 16, 3)[-1]
    led = (raw[::-1] / 255.0) ** 2.2                     # row 0 at the bottom, linear light
    w, h = 512, 256
    ax = np.arange(w) / w * 16
    z = np.arange(h) / h * P.SHADE_H
    img = np.zeros((h, w, 3))
    for x in range(16):
        dx = np.abs(ax - x - 0.5); dx = np.minimum(dx, 16 - dx) * 2 * pi * 50 / 16 / 1.9
        for y in range(16):
            dz = z - (P.MATRIX_ROW0_Z + 10 * y)
            fall = np.exp(-(dx[None, :] ** 2 + dz[:, None] ** 2) / (2 * 13.0 ** 2))
            core = 0.5 * np.exp(-(dx[None, :] ** 2 + dz[:, None] ** 2) / (2 * 5.0 ** 2))
            img += (fall + core)[..., None] * led[y, x]
    img /= max(np.percentile(img.max(axis=2), 97), 1e-6)
    img = np.roll(img, -w // 4, axis=1)                  # the middle column faces the front
    out = np.ones((h, w, 4), np.float32)
    out[..., :3] = img
    im = bpy.data.images.new("glow", w, h, float_buffer=True, alpha=False)
    im.colorspace_settings.name = "Non-Color"
    im.pixels.foreach_set(out.ravel())
    return im


def glass_material(image, power):
    m = bpy.data.materials.new("glass")
    m.use_nodes = True
    nt = m.node_tree
    b = nt.nodes["Principled BSDF"]
    b.inputs["Base Color"].default_value = (0.42, 0.42, 0.42, 1)
    b.inputs["Roughness"].default_value = 0.45
    tex = nt.nodes.new("ShaderNodeTexImage"); tex.image = image; tex.extension = "REPEAT"
    # Cylinder mapping from the position, so the mesh needs no UVs.
    geo = nt.nodes.new("ShaderNodeTexCoord")
    sep = nt.nodes.new("ShaderNodeSeparateXYZ")
    ang = nt.nodes.new("ShaderNodeMath"); ang.operation = "ARCTAN2"
    u = nt.nodes.new("ShaderNodeMath"); u.operation = "MULTIPLY_ADD"
    u.inputs[1].default_value = 1 / (2 * pi); u.inputs[2].default_value = 0.5
    v = nt.nodes.new("ShaderNodeMath"); v.operation = "DIVIDE"; v.inputs[1].default_value = P.SHADE_H * MM
    comb = nt.nodes.new("ShaderNodeCombineXYZ")
    L = nt.links.new
    L(geo.outputs["Object"], sep.inputs[0])
    L(sep.outputs["Y"], ang.inputs[0]); L(sep.outputs["X"], ang.inputs[1])
    L(ang.outputs[0], u.inputs[0]); L(u.outputs[0], comb.inputs["X"])
    L(sep.outputs["Z"], v.inputs[0]); L(v.outputs[0], comb.inputs["Y"])
    L(comb.outputs[0], tex.inputs["Vector"])
    L(tex.outputs["Color"], b.inputs["Emission Color"])
    # The eye adapts to the lamp, a tone curve does not: the camera sees the glass dimmer than
    # it lights the room, or every colour on it would wash out to white.
    lp = nt.nodes.new("ShaderNodeLightPath")
    mix = nt.nodes.new("ShaderNodeMapRange")
    mix.inputs["To Min"].default_value = power; mix.inputs["To Max"].default_value = 1.9
    L(lp.outputs["Is Camera Ray"], mix.inputs["Value"])
    L(mix.outputs[0], b.inputs["Emission Strength"])
    return m


def lathe(name, pts, mat, z0):
    """A turned mesh from (r, z) in mm."""
    n, verts, faces = 128, [], []
    for r, z in pts:
        for i in range(n):
            a = 2 * pi * i / n
            verts.append((r * cos(a) * MM, r * sin(a) * MM, z * MM))
    for j in range(len(pts)):
        k = (j + 1) % len(pts)
        for i in range(n):
            faces.append((j * n + i, j * n + (i + 1) % n, k * n + (i + 1) % n, k * n + i))
    me = bpy.data.meshes.new(name); me.from_pydata(verts, [], faces); me.update()
    me.polygons.foreach_set("use_smooth", [True] * len(me.polygons))
    ob = bpy.data.objects.new(name, me); bpy.context.collection.objects.link(ob)
    ob.location.z = z0 * MM
    ob.data.materials.append(mat)
    m = ob.modifiers.new("e", "EDGE_SPLIT"); m.split_angle = radians(35)
    return ob


def lamp(image, ledge, power):
    g = glass_material(image, power)
    r, w, h = P.SHADE_OD / 2, P.SHADE_WALL, P.SHADE_H
    arc = [(r - 6 + 6 * cos(a), h - 6 + 6 * sin(a)) for a in np.linspace(0, pi / 2, 8)]
    lathe("glass", [(r - w, 0), (r - 0.4, 0), (r, 0.5)] + arc + [(21, h), (21, h - w), (r - w - 2, h - w), (r - w, h - w - 2)], g, ledge)
    plug = material("plug", (0.35, 0.35, 0.36), 0.5, False)
    lathe("plug", [(0.01, h + 2.5), (22, h + 2.5), (23.5, h + 1), (23.5, h), (0.01, h)], plug, ledge)
    lathe("pipe", [(0.01, 0), (25, 0), (25, h - 4), (0.01, h - 4)], material("pipe", (0.2, 0.2, 0.2), 0.8, False), ledge)


def add_part(name, z, colour, folder="stl"):
    bpy.ops.wm.stl_import(filepath=str(HERE / folder / f"{name}.stl"), global_scale=MM)
    ob = bpy.context.selected_objects[0]
    ob.location.z = z * MM
    ob.data.materials.clear(); ob.data.materials.append(material(name, *colour))
    bpy.ops.object.shade_smooth_by_angle(angle=radians(30))
    return ob


def area(loc, target, size, power, colour):
    d = bpy.data.lights.new("a", "AREA"); d.size = size; d.energy = power; d.color = colour
    o = bpy.data.objects.new("a", d); bpy.context.collection.objects.link(o)
    o.location = loc
    o.rotation_euler = (Vector(target) - Vector(loc)).to_track_quat("-Z", "Y").to_euler()


def room(wall_y, table=True):
    wall = material("wall", (0.50, 0.46, 0.42), 0.9, False)
    bpy.ops.mesh.primitive_plane_add(size=40, location=(0, wall_y, 0), rotation=(pi / 2, 0, 0))
    bpy.context.object.data.materials.append(wall)
    if not table:
        return
    wood = material("wood", (0.13, 0.07, 0.04), 0.38, False)
    nt = wood.node_tree
    co = nt.nodes.new("ShaderNodeTexCoord"); mp = nt.nodes.new("ShaderNodeMapping")
    mp.inputs["Scale"].default_value = (0.35, 5.0, 1)
    ns = nt.nodes.new("ShaderNodeTexNoise"); ns.inputs["Scale"].default_value = 2.2; ns.inputs["Detail"].default_value = 8
    ns.inputs["Distortion"].default_value = 0.6
    rp = nt.nodes.new("ShaderNodeValToRGB")
    rp.color_ramp.elements[0].position = 0.35; rp.color_ramp.elements[0].color = (0.26, 0.145, 0.075, 1)
    rp.color_ramp.elements[1].position = 0.7; rp.color_ramp.elements[1].color = (0.42, 0.26, 0.145, 1)
    L = nt.links.new
    L(co.outputs["Object"], mp.inputs[0]); L(mp.outputs[0], ns.inputs["Vector"]); L(ns.outputs[0], rp.inputs[0])
    L(rp.outputs[0], nt.nodes["Principled BSDF"].inputs["Base Color"])
    bpy.ops.mesh.primitive_plane_add(size=40, location=(0, 0, -P.FOOT_OUT * MM))
    bpy.context.object.data.materials.append(wood)


VIEWS = {   # azimuth from the front, elevation, distance, target height, lens
    "hero": (-24, 13, 7.6, 1.12, 70),
    "low": (-18, 9, 5.2, 0.36, 70),
    "top": (-30, 38, 8.0, 0.8, 70),
    "back": (155, 14, 7.5, 0.5, 70),
    "under": (150, -48, 5.2, 0.15, 70),  # feet, cable groove, screws
    "inside": (-14, 56, 4.0, 0.1, 70),   # "База" without its lid, with the parts in place
}


def main():
    argv = [a for a in sys.argv[1:]]
    frame, scene, out = argv[:3]
    samples = int(argv[3]) if len(argv) > 3 else 64
    view = argv[4] if len(argv) > 4 else "hero"
    bpy.ops.wm.read_factory_settings(use_empty=True)
    sc = bpy.context.scene
    parts, ledge = SCENES[scene]
    if view == "inside":
        parts = {"base_tub": parts["base_tub"]}
        for n, c in {"board": ((0.02, 0.09, 0.22), 0.4), "jack": ((0.3, 0.3, 0.32), 0.3),
                     "cap": ((0.03, 0.05, 0.12), 0.3), "key": ((0.4, 0.03, 0.03), 0.4)}.items():
            add_part("mock_" + n, 0, c, "out")
    for n, (z, c) in parts.items():
        add_part(n, z, SAND if view == "inside" else c)
    power = 4.0
    if view not in ("inside", "under"):
        lamp(glow_image(frame), ledge, power)
    az, el, dist, th, lens = VIEWS[view]
    centre_x = 0.0
    if scene == "sconce" and view != "back":
        room((P.LIP_R + 0.6 + 6) * MM, table=False)
        if view != "back":
            th += 0.3; dist *= 1.2; el = 4
    elif view == "under":
        room(-9, table=False)
        area((0.5, 5, -6), (0, 0, 0), 4, 700, (1, 0.96, 0.92))
    elif view == "back":
        room(-14)
    else:
        room(6)
    if scene == "bedside":
        centre_x = 0.38; dist *= 1.08
        if view == "hero":
            el += 9; az = 22
        phone()
    bright = 5 if view == "inside" else 1
    area((-6, -5, 7), (0, 0, 1), 4, 260 * bright, (1, 0.94, 0.87))     # soft room light
    area((6, -2, 4), (0, 0, 1), 3, 80, (0.8, 0.88, 1))       # cool rim
    area((-2.5, -7, 1.6), (0, 0, 0.3), 2.5, 45, (1, 0.95, 0.9))   # low fill: shows the stand
    world = bpy.data.worlds.new("w"); sc.world = world; world.use_nodes = True
    world.node_tree.nodes["Background"].inputs[0].default_value = (0.05, 0.055, 0.07, 1)
    world.node_tree.nodes["Background"].inputs[1].default_value = 0.6
    a, e = radians(az), radians(el)
    target = Vector((centre_x, 0, th))
    cam = bpy.data.cameras.new("c"); cam.lens = lens
    co = bpy.data.objects.new("c", cam); bpy.context.collection.objects.link(co)
    co.location = target + Vector((sin(a) * cos(e), -cos(a) * cos(e), sin(e))) * dist
    co.rotation_euler = (target - co.location).to_track_quat("-Z", "Y").to_euler()
    sc.camera = co
    sc.render.engine = "CYCLES"
    sc.cycles.samples = samples
    sc.cycles.use_denoising = True
    sc.cycles.max_bounces = 8
    sc.render.threads_mode = "FIXED"; sc.render.threads = 8
    sc.view_settings.view_transform = "Khronos PBR Neutral"
    sc.render.resolution_x, sc.render.resolution_y = (1100, 1300) if view == "hero" and scene != "bedside" else (1400, 1000)
    if samples < 40:
        sc.render.resolution_percentage = 55
    sc.render.filepath = str(Path(out).resolve())
    sc.render.image_settings.file_format = "PNG" if out.endswith("png") else "JPEG"
    sc.render.image_settings.quality = 90
    bpy.ops.render.render(write_still=True)


def phone():
    """A phone in the slot, for scale."""
    bpy.ops.mesh.primitive_cube_add(size=1)
    o = bpy.context.object
    o.scale = (0.74, 0.082, 1.55)
    bpy.ops.object.transform_apply(scale=True)
    m = o.modifiers.new("b", "BEVEL"); m.width = 0.035; m.segments = 4
    a = radians(-14)
    o.rotation_euler = (a, 0, 0)
    o.location = (1.02, 0.27 + 0.775 * sin(-a), 0.045 + 0.775 * cos(a) + 0.02)
    o.data.materials.append(material("phone", (0.012, 0.012, 0.014), 0.12, False))
    screen = material("screen", (0.01, 0.01, 0.01), 0.1, False)
    e = screen.node_tree.nodes["Principled BSDF"].inputs
    e["Emission Color"].default_value = (0.10, 0.14, 0.22, 1); e["Emission Strength"].default_value = 0.35
    bpy.ops.mesh.primitive_plane_add(size=1, rotation=(pi / 2 + a, 0, 0),
                                     location=o.location + Vector((0, -0.0425 * cos(a), -0.0425 * sin(a))))
    bpy.context.object.scale = (0.68, 1.47, 1)
    bpy.context.object.data.materials.append(screen)


main()
