#!/usr/bin/env python3
"""Builds every stand: STL, STEP and 3MF, checks them, slices them, writes report.json.

  python build.py [part ...]        only the named stands
  PRUSA_SLICER=/path/to/AppRun      without it slicing is skipped

Needs: build123d trimesh manifold3d scipy rtree networkx (uv pip install ...).
"""

import json
import os
import re
import subprocess
import sys
from math import atan2, degrees
from pathlib import Path

import numpy as np
import trimesh
from build123d import Mesher, Pos, export_step, export_stl

import params as P
import stands as S

HERE = Path(__file__).resolve().parent
SLICER = os.environ.get("PRUSA_SLICER")


def check_mesh(path):
    m = trimesh.load(path)
    assert m.is_watertight and m.is_winding_consistent, f"{path.name}: not watertight"
    assert m.body_count == 1, f"{path.name}: {m.body_count} bodies"
    size = m.extents
    assert size[0] <= P.BED and size[1] <= P.BED, f"{path.name}: does not fit the bed"
    # Thickness: from points on the surface straight through to the other side.
    pts, faces = trimesh.sample.sample_surface(m, 20000, seed=1)
    n = m.face_normals[faces]
    hit, ray, _ = m.ray.intersects_location(pts - n * 1e-3, -n, multiple_hits=False)
    t = np.linalg.norm(hit - pts[ray], axis=1)
    # Overhang flatter than 45 degrees and not on the bed: these are the bridges.
    down = (m.face_normals[:, 2] < -0.72) & (m.triangles_center[:, 2] > 0.3)
    return {"size": [round(float(x), 1) for x in size],
            "volume_cm3": round(m.volume / 1000, 1),
            "wall_p1_mm": round(float(np.percentile(t, 1)), 2),
            "thin_share": round(float((t < 0.8).mean()), 4),
            "ceiling_cm2": round(float(m.area_faces[down].sum()) / 100, 1)}


def slice_part(path):
    out = HERE / "out" / (path.stem + ".gcode")
    out.parent.mkdir(exist_ok=True)
    r = subprocess.run([SLICER, "--load", str(HERE / "slicer.ini"), "--center", "110,110",
                        "-g", str(path), "-o", str(out)], capture_output=True, text=True)
    assert r.returncode == 0, r.stdout + r.stderr
    text = out.read_text()
    grams = float(re.search(r"filament used \[g\] = ([\d.]+)", text)[1])
    time = re.search(r"estimated printing time \(normal mode\) = (.+)", text)[1]
    log = [x for x in (r.stdout + r.stderr).splitlines()
           if x.strip() and not re.match(r"\s*\d+ =>|Slicing result|Sliced", x)]
    types = sorted(set(re.findall(r"^;TYPE:(.+)$", text, re.M)))
    return {"grams": round(grams, 1), "time": time, "warnings": log, "types": types}


def overlap(parts, ledge):
    """Volume where the lamp and the stand would occupy the same space."""
    lamp = S.lamp(ledge)
    support = Pos(0, 0, ledge - P.SUPPORT_T) * S.pipe_support()
    total = 0.0
    for a in list(parts.values()) + [support]:
        for b in lamp.values():
            # Lifted by a hair: touching faces are meant to touch.
            both = a & (Pos(0, 0, 0.02) * b)
            total += sum(s.volume for s in both.solids()) if both else 0
    for a in parts.values():
        both = a & (Pos(0, 0, 0.02) * support)
        total += sum(s.volume for s in both.solids()) if both else 0
    names = list(parts.values())
    for i in range(len(names)):
        for j in range(i):
            both = names[i] & names[j]
            total += sum(s.volume for s in both.solids()) if both else 0
    return round(total, 3)


def main():
    only = sys.argv[1:]
    for d in ("stl", "step", "3mf"):
        (HERE / d).mkdir(exist_ok=True)
    file = HERE / "report.json"
    report = json.loads(file.read_text()) if file.exists() else {}
    jobs = {"common": (lambda: {"pipe_support": S.pipe_support(), "gauge": S.gauge(),
                                "coupon": S.coupon()}, None, None), **S.STANDS}
    for name, (make, ledge, foot_r) in jobs.items():
        if only and name not in only:
            continue
        parts, entry = make(), {"parts": {}}
        mesher = Mesher()
        for pname, solid in parts.items():
            assert solid.is_valid and len(solid.solids()) == 1, f"{pname}: broken solid"
            down = solid.bounding_box().min.Z
            flat = Pos(0, 0, -down) * solid
            stl = HERE / "stl" / f"{pname}.stl"
            export_stl(flat, stl, tolerance=0.025, angular_tolerance=0.2)
            export_step(flat, HERE / "step" / f"{pname}.step")
            mesher.add_shape(flat, part_number=pname, linear_deflection=0.03, angular_deflection=0.2)
            entry["parts"][pname] = check_mesh(stl)
            if SLICER:
                entry["parts"][pname].update(slice_part(stl))
        mesher.write(HERE / "3mf" / f"{name}.3mf")
        if ledge is not None:
            entry["overlap_mm3"] = overlap(parts, ledge)
            if name == "base":
                inside = S.mockups()
                entry["inside_overlap_mm3"] = {
                    k: round(sum(s.volume for p in parts.values() for s in (p & m).solids()), 2)
                    for k, m in inside.items()}
                (HERE / "out").mkdir(exist_ok=True)
                for k, m in inside.items():
                    export_stl(m, HERE / "out" / f"mock_{k}.stl")
            grams = sum(p.get("grams", 0) for p in entry["parts"].values())
            entry["grams"] = round(grams, 1)
            if foot_r:
                lamp_kg = P.MASS_SHADE + P.MASS_CORE
                z = (lamp_kg * (ledge + P.LAMP_COG_Z) + grams / 1000 * ledge / 2) / (lamp_kg + grams / 1000) + P.FOOT_OUT
                entry["tip_deg"] = round(degrees(atan2(foot_r, z)), 1)
                # Sideways push at the very top that starts to tip the lamp, in newtons.
                entry["push_N"] = round((lamp_kg + grams / 1000) * 9.81 * foot_r / (ledge + P.SHADE_H), 1)
        report[name] = entry
        print(name, json.dumps(entry, ensure_ascii=False), flush=True)
    file.write_text(json.dumps(report, indent=1, ensure_ascii=False) + "\n")


if __name__ == "__main__":
    main()
