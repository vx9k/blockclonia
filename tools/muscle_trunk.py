#!/usr/bin/env python3
"""Retargets the back muscles of Christophy's lumbar spine model onto the
game's skeleton and writes them into src/sim/muscle_data.c.

The rest of the muscle table was converted once, by a pipeline that is
gone; this covers the erector spinae (iliocostalis, longissimus), the
multifidus and the quadratus lumborum. Source: MyoTorso in MyoHub's
myo_sim (Apache-2.0), the MuJoCo port of Christophy et al. 2012
(CREDITS.md). Run it on a checkout of myo_sim:

    python3 tools/muscle_trunk.py <myo_sim>/myo_sim/models/torso/assets

Each fascicle's points go to the bone their vertebra or rib belongs to
(sacrum: pelvis, L1-L5: the abdomen, which moves as the whole lumbar
spine, thorax and ribs: the chest). A fascicle within one bone moves
nothing of ours and is dropped; the others keep the points where they
cross from one bone to the next. They are lumped by group and the points
they cross through: forces added, points averaged weighted by force,
which keeps their summed moment about our joints. It also sets MU_SIDE
and MU_POINTS in muscle.h.
"""

import argparse
import math
import re
import sys
import xml.etree.ElementTree as ET
from pathlib import Path

# MyoTorso's sacrum frame is Rajagopal's pelvis frame (x forward, y up,
# z right). Ours is x right, y up, z back, from the hip joints' midpoint,
# 1.075 times the size: the transform the leg muscles were converted with,
# fitted to their pelvis points within 0.7 mm, without the leg muscles'
# sideways shift onto the box figure's wider hips.
SCALE = 1.075
OFFSET = (0.0, 0.0844, -0.0603)

# skeleton.h, for a body 1.75 m tall.
HEIGHT = 1.75
HIP_Y = 0.530 * HEIGHT
SHOULDER_Y = 0.818 * HEIGHT
TRUNK = SHOULDER_Y - HIP_Y + 0.04
NAVEL = (145.7 / 531.9) * TRUNK
XIPHOID = (361.2 / 531.9) * TRUNK

SPINE_Z = 0.048  # SK_SPINE_Z: the abdomen and chest turn at the spine, behind the trunk's middle

PELVIS, ABDOMEN, CHEST = 0, 1, 2
ORIGIN = {PELVIS: (0.0, 0.0), ABDOMEN: (NAVEL, SPINE_Z), CHEST: (XIPHOID, SPINE_Z)}  # each bone's joint at rest: up, back
BONE_OF_BODY = {"sacrum": PELVIS, "lumbar1": ABDOMEN, "lumbar2": ABDOMEN, "lumbar3": ABDOMEN,
                "lumbar4": ABDOMEN, "lumbar5": ABDOMEN, "torso": CHEST}

# Share of slow-twitch fibres (Johnson et al. 1973, as the table's other
# back muscles take it).
SLOW = 0.58

BEGIN = "/* BEGIN tools/muscle_trunk.py */"
END = "/* END tools/muscle_trunk.py */"


def vec(text):
    return tuple(float(v) for v in text.split())


def sites_in_sacrum(chain_xml):
    """Every site's position in the sacrum's frame and the body it is on.
    Only translations are composed: the bodies below the sacrum that carry
    back muscles are not turned at rest (checked)."""
    root = ET.fromstring(chain_xml)
    out = {}

    def walk(body, at, top):
        name = body.get("name")
        here = at if top else tuple(a + b for a, b in zip(at, vec(body.get("pos", "0 0 0"))))
        if not top and (body.get("euler") or body.get("quat")) and name in BONE_OF_BODY:
            raise ValueError(f"body {name} is turned at rest")
        for s in body.findall("site"):
            out[s.get("name")] = (name, tuple(a + b for a, b in zip(here, vec(s.get("pos", "0 0 0")))))
        for child in body.findall("body"):
            walk(child, here, False)

    sacrum = root.find(".//body[@name='sacrum']")
    if sacrum is None:
        raise ValueError("no sacrum body")
    walk(sacrum, (0.0, 0.0, 0.0), True)
    return out


def fascicles(tendon_xml, muscle_xml, prefixes):
    """(name, Fmax N, [site names]) of each right-side fascicle whose name
    starts with one of prefixes."""
    forces = {}
    for g in ET.fromstring(muscle_xml).iter():
        if g.tag in ("general", "muscle") and g.get("tendon"):
            if g.get("force"):
                f = float(g.get("force"))
            else:
                f = vec(g.get("gainprm", "0 0 0"))[2]
            forces[g.get("tendon")] = abs(f)
    out = []
    for t in ET.fromstring(tendon_xml).iter("spatial"):
        name = t.get("name", "")
        if not name.endswith("_r_tendon") or not name.startswith(prefixes):
            continue
        # Wrapping surfaces are left out (their side sites are not path points):
        # the via points around them carry the path's course.
        sites = [s.get("site") for s in t.findall("site") if "sidesite" not in s.get("site", "")]
        out.append((name[: -len("_tendon")], forces.get(name, 0.0), sites))
    return out


def to_ours(p, bone):
    """A point in the sacrum's frame, in our bone's frame at rest."""
    x, y, z = p
    up, back = ORIGIN[bone]
    return (SCALE * z + OFFSET[0], SCALE * y + OFFSET[1] - up, -SCALE * x + OFFSET[2] - back)


def group_of(name):
    """The lump a fascicle goes to: multifidus by the vertebra it starts
    from (MF_m3...), the quadratus by its layer (QL_ant...), iliocostalis
    and longissimus by whether they reach a vertebra or a rib."""
    for pat, fmt in ((r"MF_m(\d)", "MF_L{}"), (r"QL_(ant|mid|post)", "QL_{}"), (r"IL_([LR])\d", "IL_{}"),
                     (r"LTpT_([TR])\d", "LTpT_{}"), (r"LTpL_(L)\d", "LTpL")):
        m = re.match(pat, name)
        if m:
            return fmt.format(m.group(1))
    raise ValueError(f"no group for {name}")


def reduce_path(ends):
    """A path of (bone, point) cut to what moves our joints: where it passes
    from one bone to the next, the last point on the one and the first on
    the other. A piece within one bone turns with it: it changes no moment
    arm, and its constant length goes into the tendon's slack at the fit."""
    out = []
    for i in range(1, len(ends)):
        if ends[i][0] != ends[i - 1][0]:
            for e in (ends[i - 1], ends[i]):
                if not out or out[-1] is not e:
                    out.append(e)
    return out


BONE_NAME = {PELVIS: "pel", ABDOMEN: "abd", CHEST: "che"}


def lumps(fasc, sites):
    """[(name, Fmax, [(bone, point)] lower bone first)] lumped as the module
    says, and the names dropped for lying within one bone."""
    acc = {}
    dropped = []
    for name, f, path in fasc:
        ends = []
        for s in path:
            body, p = sites[s]
            if body not in BONE_OF_BODY:
                raise ValueError(f"{name}: site {s} is on {body}")
            ends.append((BONE_OF_BODY[body], p))
        if all(e[0] == ends[0][0] for e in ends):
            dropped.append(name)
            continue
        # Lower bone first, so fascicles running either way lump together.
        if ends[0][0] > ends[-1][0]:
            ends.reverse()
        ends = reduce_path(ends)
        key = (group_of(name), tuple(e[0] for e in ends))
        a = acc.setdefault(key, [0.0, [[0.0] * 3 for _ in ends]])
        a[0] += f
        for i, e in enumerate(ends):
            for k in range(3):
                a[1][i][k] += f * e[1][k]
    out = []
    for (grp, bones), (f, sums) in sorted(acc.items()):
        if f <= 0.0:
            continue
        path = [(b, to_ours(tuple(v / f for v in sm), b)) for b, sm in zip(bones, sums)]
        names = []
        for b in bones:
            if not names or names[-1] != BONE_NAME[b]:
                names.append(BONE_NAME[b])
        name = f"{grp}_{'_'.join(names)}"
        if any(o[0] == name for o in out):
            name += str(len(path))  # the same bones, crossed through other points
        out.append((name, f, path))
    return out, dropped


def c_float(v):
    s = f"{v:.3f}"
    return ("0.000" if s == "-0.000" else s) + "f"


def emit(table, first):
    """The C lines for the points (from index first) and the definitions."""
    points, defs = [], []
    for name, f, path in table:
        defs.append(f'    {{"{name}", {f:.1f}f, {SLOW:.2f}f, MU_TRUNK, {first}, {len(path)}}},')
        for bone, p in path:
            points.append(f"    {{{bone}, {c_float(p[0])}, {c_float(p[1])}, {c_float(p[2])}}},")
        first += len(path)
    return points, defs


def splice(text, block, lines):
    """text with its block-th BEGIN..END region (0: the points, 1: the
    definitions) holding lines."""
    starts = [m.start() for m in re.finditer(re.escape(BEGIN), text)]
    if len(starts) != 2:
        raise ValueError(f"expected 2 marked regions, found {len(starts)}")
    a = starts[block] + len(BEGIN)
    b = text.index(END, a)
    return text[:a] + "\n" + "\n".join(lines) + "\n    " + text[b:]


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("assets", type=Path, help="myo_sim/models/torso/assets")
    ap.add_argument("--data", type=Path, default=Path(__file__).resolve().parent.parent / "src/sim/muscle_data.c")
    ap.add_argument("--check", action="store_true", help="print the lumps, write nothing")
    a = ap.parse_args(argv)
    sites = sites_in_sacrum((a.assets / "myotorso_chain.xml").read_text())
    fasc = fascicles((a.assets / "myotorso_tendon.xml").read_text(), (a.assets / "myotorso_muscle.xml").read_text(),
                     ("MF_", "QL_", "IL_", "LTpT_", "LTpL_"))
    table, dropped = lumps(fasc, sites)
    for name, f, path in table:
        print(f"{name:20s} {f:7.1f} N  " + "  ".join(f"{b}:({p[0]:+.3f},{p[1]:+.3f},{p[2]:+.3f})" for b, p in path))
    if dropped:
        print("within one bone, dropped:", " ".join(dropped))
    if a.check:
        return 0
    text = a.data.read_text()
    starts = [m.start() for m in re.finditer(re.escape(BEGIN), text)]
    if len(starts) != 2:
        raise SystemExit(f"{a.data}: expected 2 marked regions")
    # The generated points follow every other point.
    head = text[: starts[0]]
    pts_start = head.index("MUSCLE_POINTS")
    first = len(re.findall(r"\{\d+, -?[\d.]+f, -?[\d.]+f, -?[\d.]+f\}", head[pts_start:]))
    points, defs = emit(table, first)
    text = splice(splice(text, 0, points), 1, defs)
    a.data.write_text(text)
    side = len(re.findall(r'\{"[^"]+", [\d.]+f, [\d.]+f, MU_\w+, \d+, \d+\}', text))
    header = a.data.with_name("muscle.h")
    h = header.read_text()
    h = re.sub(r"#define MU_SIDE \d+", f"#define MU_SIDE {side}", h)
    h = re.sub(r"#define MU_POINTS \d+", f"#define MU_POINTS {first + len(points)}", h)
    h = re.sub(r"skeletal muscles: \d+ a side", f"skeletal muscles: {side} a side", h)
    header.write_text(h)
    print(f"wrote {len(table)} muscles, {len(points)} points from index {first}; {side} a side")
    return 0


if __name__ == "__main__":
    sys.exit(main())
