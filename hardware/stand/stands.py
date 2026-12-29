"""The SmartLamp stands. z = 0 is the table, the lamp's axis is x = y = 0, the back is +y."""

from math import cos, radians, sin, sqrt

from build123d import (Align, Axis, Box, Circle, Cone, Cylinder, Edge, Face, Plane, Polyline,
                       Pos, Rectangle, RectangleRounded, Rot, SlotOverall, Sphere, ThreePointArc,
                       Vector, Wire, chamfer, extrude, fillet, loft, revolve)

from params import *

UP = (Align.CENTER, Align.CENTER, Align.MIN)


# --- helpers ------------------------------------------------------------------------

def rounded(points):
    """A closed wire from (x, y) or (x, y, radius) corners.

    Rounding the profile before the revolve never fails, unlike filleting the solid after.
    """
    pts = [Vector(p[0], p[1]) for p in points]
    radii = [p[2] if len(p) > 2 else 0 for p in points]
    ends = []
    for i, p in enumerate(pts):
        a, b = (pts[i - 1] - p).normalized(), (pts[(i + 1) % len(pts)] - p).normalized()
        if not radii[i]:
            ends.append((p, None, p))
            continue
        half = a.get_angle(b) / 2
        reach = radii[i] / sin(radians(half)) * cos(radians(half))
        bis = (a + b).normalized()
        mid = p + bis * (radii[i] / sin(radians(half)) - radii[i])
        ends.append((p + a * reach, mid, p + b * reach))
    edges = []
    for i, (start, mid, end) in enumerate(ends):
        if mid is not None:
            edges.append(ThreePointArc(start, mid, end).edge())
        nxt = ends[(i + 1) % len(ends)][0]
        if (nxt - end).length > 1e-6:
            edges.append(Edge.make_line(end, nxt))
    return Wire(edges)


def turned(points):
    """A solid of revolution from an (r, z[, radius]) outline."""
    return revolve(Plane.XZ * Face(rounded(points)), Axis.Z)


def cyl(r, z0, z1, x=0.0, y=0.0):
    return Pos(x, y, z0) * Cylinder(r, z1 - z0, align=UP)


def cone(r0, r1, z0, z1, x=0.0, y=0.0):
    return Pos(x, y, z0) * Cone(r0, r1, z1 - z0, align=UP)


def polar(r, deg):
    return r * cos(radians(deg)), r * sin(radians(deg))


def seat(ledge, top, shelf=True):
    """What is cut out for the glass, with a lead-in at the lip and the support's socket."""
    cut = cyl(SEAT_R, ledge, top + 1) + cone(SEAT_R, SEAT_R + 1.2, top - 1.2, top + 0.001)
    if shelf:
        cut += cyl(SUPPORT_R, ledge - SUPPORT_T, ledge + 1)
        cut += cyl(SUPPORT_SHELF_R, -1, ledge)
    return cut


def feet(r, n=8, start=22.5):
    return [Pos(*polar(r, start + i * 360 / n), 0) *
            Cylinder(FOOT_D / 2 + 0.3, 2 * FOOT_RECESS) for i in range(n)]


def cable_channel(r0, r1, width=CABLE_D + 1.0, depth=CABLE_D + 0.9):
    """A groove under the base to the back. Three bumps make the cable weave: a pull on it
    ends there and not on the solder joints."""
    groove = Pos(0, (r0 + r1) / 2, 0) * Box(width, r1 - r0, 2 * depth)
    mid = (r0 + r1) / 2
    for i, side in ((-1, 1), (0, -1), (1, 1)):
        groove -= cyl(1.9, -1, depth + 1, side * (width / 2 + 0.35), mid + i * 6.5)
    return groove


def screw_from_below(x, y, head_z, top):
    """Countersunk M3 with its head at head_z: 45 degree seat, so it prints unsupported."""
    return (cyl(M3_HEAD / 2, -1, head_z, x, y)
            + cone(M3_HEAD / 2, M3_FREE / 2, head_z, head_z + (M3_HEAD - M3_FREE) / 2, x, y)
            + cyl(M3_FREE / 2, head_z, top, x, y))


# --- parts shared by the stands -------------------------------------------------------

def pipe_support():
    """Drops into the socket of every stand, centres the pipe and carries it level with the
    glass. The one part to reprint when PIPE_DROP was guessed wrong."""
    inner = PIPE_OD / 2 - PIPE_WALL - SUPPORT_CLEAR
    t = SUPPORT_T - PIPE_DROP
    return turned([
        (inner - 2.4, 0, 0.4), (SUPPORT_R - SUPPORT_CLEAR, 0, 0.4),
        (SUPPORT_R - SUPPORT_CLEAR, t, 0.4), (inner, t), (inner, t + 7), (inner - 1.2, t + 8.5),
        (inner - 2.4, t + 8.5)])


def gauge():
    """Stepped ring: slide it over the shade's lower edge, count the steps that go on."""
    steps = [99.0, 99.5, 100.0, 100.5, 101.0, 101.5]
    h, wall = 2.4, 1.7
    pts = []
    for i, d in enumerate(steps):
        pts += [(d / 2, i * h), (d / 2, (i + 1) * h)]
    outer = [(steps[-1] / 2 + wall, len(steps) * h), (steps[-1] / 2 + wall, len(steps) * h - 2),
             (steps[0] / 2 + wall, 0)]
    ring = turned(pts + outer)
    # Marks on the outside: as many notches as the step's number is not readable in 2.4 mm,
    # so the one gap in the ring sits at the nominal 100 mm step.
    return ring - Pos(0, -SHADE_OD / 2 - 1.5, 2.5 * h) * Box(6, 4, 0.8)


def coupon():
    """Every fit of the "База" stand on one small plate: touch slot, socket hole, screw, cable."""
    w, h = 62.0, 24.0
    body = Pos(0, 0, 0) * Box(w, 9, h, align=UP)
    body -= Pos(-19, -4.5 + TOUCH_SKIN, h - TOUCH_H - 4) * Box(TOUCH_W + 0.6, TOUCH_T, 40, align=(Align.CENTER, Align.MIN, Align.MIN))
    body -= Pos(-19, 0, h - TOUCH_H - 4) * Box(TOUCH_W - 2.6, 30, 40, align=(Align.CENTER, Align.MIN, Align.MIN))
    body -= Pos(3, 0, 12) * Rot(90, 0, 0) * Cylinder(JACK_HOLE / 2, 30)
    body -= Pos(3, -4.5 + JACK_WALL, 12) * Box(17, 20, 40, align=(Align.CENTER, Align.MIN, Align.CENTER))
    body -= cyl(M3_THREAD / 2, h - 9, h + 1, 17, 0)
    body -= Pos(25, 0, 0) * Box(CABLE_D + 1.0, 20, 2 * (CABLE_D + 0.9))
    return body


# --- 1. Кольцо ------------------------------------------------------------------------

def ring():
    """Low and quiet: a pebble-shaped ring, the cable leaves underneath to the back."""
    ledge, top = 8.0, 17.0
    body = turned([(0, 0), (59.0, 0), (60.6, 1.6, 1.2), (59.8, 9, 14), (LIP_R + 0.4, top, 2.2), (LIP_R - 3, top), (0, top)])
    body -= seat(ledge, top)
    body -= cable_channel(20, 70)
    for f in feet(53):
        body -= f
    return {"ring": body}


# --- 2. Парение -----------------------------------------------------------------------

FLOAT_DISC, FLOAT_GAP, FLOAT_LEDGE = 9.0, 10.0, 25.5

def floating():
    """The lamp hovers over a disc, and its own light leaks out through the gap."""
    under = FLOAT_DISC + FLOAT_GAP
    top = FLOAT_LEDGE + 9
    posts = [polar(47.5, a) for a in (45, 135, 225, 315)]
    base = turned([(0, 0), (58.6, 0), (60, 1.4, 1), (60, 5, 3), (52, FLOAT_DISC, 14), (0, FLOAT_DISC)])
    # The column hides the wires and carries the pipe support.
    base += cyl(SUPPORT_R + 2.4, 1, FLOAT_LEDGE)
    for x, y in posts:
        base += cyl(4.2, 1, under, x, y)
    base -= cyl(SUPPORT_R, FLOAT_LEDGE - SUPPORT_T, FLOAT_LEDGE + 1)
    base -= cone(SUPPORT_SHELF_R - 8, SUPPORT_SHELF_R, FLOAT_LEDGE - SUPPORT_T - 9, FLOAT_LEDGE - SUPPORT_T + 0.001)
    base -= cyl(SUPPORT_SHELF_R - 8, -1, FLOAT_LEDGE - SUPPORT_T)
    for x, y in posts:
        base -= screw_from_below(x, y, 4.0, under + 1)   # M3x20
    base -= cable_channel(15, 70)
    for f in feet(53):
        base -= f
    cup = turned([(LEDGE_R - 2.6, under), (LIP_R - 1.4, under, 0.6), (LIP_R + 1.8, under + 3.2, 3), (LIP_R + 1.8, top - 4, 8),
                  (LIP_R - 0.4, top, 1.4), (LIP_R - 3, top), (LEDGE_R - 2.6, top)])
    cup -= seat(FLOAT_LEDGE, top, shelf=False)
    for x, y in posts:
        cup -= cyl(M3_THREAD / 2, under - 1, FLOAT_LEDGE - 0.8, x, y)
    return {"float_base": base, "float_cup": cup}


# --- 3. База --------------------------------------------------------------------------

BASE_R, BASE_WALL, BASE_FLOOR = 61.0, 2.4, 2.4
BASE_SEAM, BASE_LEDGE, BASE_TOP = 25.0, 32.0, 42.0
BOARD_DEG = 140
BASE_POSTS = [polar(51.5, a) for a in (52, 180, 235, 325)]
CORE_R = BASE_R - BASE_WALL


def flutes(z0, z1, skip):
    """Vertical fluting: hides the layer lines and gives fingers something to hold."""
    n, cuts = 84, []
    for i in range(n):
        a = i * 360 / n
        if any(abs((a - c + 180) % 360 - 180) < half for c, half in skip):
            continue
        cuts.append(cyl(1.9, z0, z1, *polar(BASE_R + 1.2, a)))
    return cuts


def electronics():
    """The finished product: board, socket, capacitor and touch key inside, two shells."""
    # The tub is an open box, the cup is its lid; the thin groove between them hides the joint.
    tub = turned([(0, 0), (BASE_R - 1, 0), (BASE_R, 1), (BASE_R, BASE_SEAM - 0.5), (BASE_R - 0.5, BASE_SEAM),
                  (CORE_R, BASE_SEAM), (CORE_R, BASE_FLOOR), (0, BASE_FLOOR)])
    inside = cyl(CORE_R + 0.2, BASE_FLOOR - 0.5, BASE_SEAM)
    adds = [cyl(4.6, 1, BASE_SEAM, x, y) for x, y in BASE_POSTS]
    # A flat pad behind the socket for its nut, and one behind the touch key.
    adds.append(Pos(0, CORE_R - 1, 1) * Box(20, 6, BASE_SEAM - 1, align=UP))
    adds.append(Pos(0, -CORE_R + 0.2, 1) * Box(TOUCH_W + 8, 11.6, BASE_SEAM - 1, align=UP))
    # Rails: the board slides in from the middle until its USB socket meets the wall.
    rail_h = BOARD_Z + BOARD_T + 3.4
    r_in, r_out = CORE_R - 1.6 - BOARD_L, CORE_R + 0.6
    for s in (-1, 1):
        rail = Pos((r_in + r_out) / 2, s * (BOARD_W / 2 + 1.0), 1) * Box(r_out - r_in, 4.4, rail_h - 1, align=UP)
        # The groove's roof climbs at 45 degrees: no support, and any board thickness fits.
        w = BOARD_W / 2 + 0.25
        g = Polyline((0, BOARD_Z), (s * w, BOARD_Z), (s * w, BOARD_Z + BOARD_T + 0.2),
                     (s * (w - 1.8), BOARD_Z + BOARD_T + 2.0), (0, BOARD_Z + BOARD_T + 2.0), close=True)
        rail -= extrude(Plane.YZ * Face(Wire(g.edges())), 80, both=True)
        adds.append(Rot(0, 0, BOARD_DEG) * rail)
    # Ramp and step behind the board: it rides up in the grooves' slack, then drops behind.
    ramp = Polyline((r_in - 5, 1), (r_in - 5, BOARD_Z - 0.6), (r_in - 0.7, BOARD_Z + 0.6),
                    (r_in - 0.2, BOARD_Z + 0.6), (r_in - 0.2, 1), close=True)
    adds.append(Rot(0, 0, BOARD_DEG) * extrude(Plane.XZ * Face(Wire(ramp.edges())), 4.5, both=True))
    # Cradle for the capacitor.
    cx, cy = 42.0, 4.0
    cradle = Pos(cx, cy, 1) * Box(CAP_D + 3.2, CAP_L, BASE_FLOOR + CAP_D * 0.62 - 1, align=UP)
    cradle -= Pos(cx, cy, BASE_FLOOR + CAP_D / 2 + 0.6) * Rot(90, 0, 0) * Cylinder(CAP_D / 2 + 0.15, 40)
    adds.append(cradle)
    # Loops for cable ties: strain relief for the wires that go up into the pipe.
    for x, y, a in ((12, -28, 0), (24, 26, 45), (-22, -26, 0)):
        loop = Pos(0, 0, 1) * Box(10, 5, 6.4, align=UP) - Pos(0, 0, BASE_FLOOR) * Box(4.6, 9, 1.6, align=UP)
        loop -= Pos(0, 0, BASE_FLOOR + 1.6) * extrude(Plane.XZ * Face(Wire(Polyline((-2.3, 0), (2.3, 0), (0, 2.3), close=True).edges())), 9, both=True)
        adds.append(Pos(x, y, 0) * Rot(0, 0, a) * loop)
    tub += [a & inside for a in adds]
    # Touch key: stands upright in a slot open at the top, 1.2 mm behind the front.
    face_y = -BASE_R + TOUCH_SKIN + 0.55     # 0.55: the dimple outside
    tub -= Pos(0, face_y, BASE_SEAM - TOUCH_H - 4) * Box(TOUCH_W + 0.6, TOUCH_T, 40, align=(Align.CENTER, Align.MIN, Align.MIN))
    tub -= Pos(0, face_y + 1, BASE_SEAM - TOUCH_H - 4) * Box(TOUCH_W - 2.6, 30, 40, align=(Align.CENTER, Align.MIN, Align.MIN))
    # Socket: a flat for the flange outside, a flat for the nut inside.
    jack_z = 13.0
    tub -= Pos(0, BASE_R + 5 - 1.4, jack_z) * Rot(90, 0, 0) * Cylinder(JACK_FLANGE / 2 + 0.3, 10)
    tub -= Pos(0, BASE_R - 1.4, jack_z) * Rot(90, 0, 0) * Cylinder(JACK_HOLE / 2, 30)
    tub -= Pos(0, BASE_R - 1.4 - JACK_WALL, jack_z) * Box(17, 20, 17.6, align=(Align.CENTER, Align.MAX, Align.CENTER))
    tub -= Pos(0, BASE_R - 1.4 - JACK_WALL, jack_z + 8) * Box(17, 20, 40, align=(Align.CENTER, Align.MAX, Align.MIN))
    # USB, for the one time WiFi cannot help.
    usb = Pos(BASE_R, 0, BOARD_Z - 1.4) * Rot(0, 90, 0) * extrude(RectangleRounded(USB_H, USB_W, 2.5), 8, both=True)
    tub -= Rot(0, 0, BOARD_DEG) * usb
    # Air in from below; it leaves through the pipe opening.
    for a in range(0, 360, 30):
        slot = Pos(*polar(24, a), 0) * Rot(0, 0, a) * extrude(SlotOverall(12, 2.6), 5, both=True)
        tub -= slot
    for x, y in BASE_POSTS:
        tub -= screw_from_below(x, y, BASE_SEAM - 10.4, BASE_SEAM + 1)   # M3x16
    for f in feet(54):
        tub -= f
    # The dimple tells the finger where the key is.
    tub -= Pos(0, -BASE_R - 60 + 0.75, 14.5) * Sphere(60)

    cup = turned([(0, BASE_SEAM), (BASE_R - 0.8, BASE_SEAM), (BASE_R - 0.8, BASE_SEAM + 0.8), (BASE_R, BASE_SEAM + 1.6),
                  (BASE_R, BASE_TOP - 4, 7), (LIP_R + 1, BASE_TOP, 2.5), (LIP_R - 3, BASE_TOP), (0, BASE_TOP)])
    cup -= seat(BASE_LEDGE, BASE_TOP)
    for x, y in BASE_POSTS:
        cup -= cyl(M3_THREAD / 2, BASE_SEAM - 1, BASE_LEDGE - 0.8, x, y)
    skip = [(270, 11), (90, 10.5), (BOARD_DEG, 9)]
    tub -= flutes(2.4, BASE_SEAM + 1, skip)
    return {"base_tub": tub, "base_cup": cup}


# --- 4. Аркада ------------------------------------------------------------------------

def arcade():
    """A night light: the lamp's own light falls through an arcade on to the table."""
    ledge, top, n = 40.0, 49.0, 20
    outer = turned([(0, 0), (61.4, 0), (63, 1.6, 1.2), (62.4, 6, 3), (58.4, 9, 8), (LIP_R + 2.6, 30, 60), (LIP_R + 2.0, top - 5, 8),
                    (LIP_R - 0.2, top, 1.6), (LIP_R - 3, top), (0, top)])
    # Inside: straight up, then a 45 degree corbel out to the ledge under the glass.
    inner = turned([(0, 4), (53.2, 4), (52.2, ledge - 9.4, 6), (LEDGE_R, ledge - 2.2), (LEDGE_R, ledge + 1), (0, ledge + 1)])
    body = outer - inner - seat(ledge, top, shelf=False)
    # Pointed arches need no support whatever their width.
    w, spring, foot = 13.2, 26.0, 9.0
    apex = spring + w / 2 * 1.45
    arch = Face(rounded([(-w / 2, foot), (w / 2, foot), (w / 2, spring, 10), (0, apex), (-w / 2, spring, 10)]))
    for i in range(n):
        a = 360 / n * (i + 0.5)
        body -= Rot(0, 0, a) * extrude(Plane.YZ.offset(40) * arch, 40)
    # The reflector throws the light outwards, hides the wires and carries the pipe.
    r_top = SUPPORT_R + 2.2
    reflector = turned([(0, 1), (52.8, 1), (52.8, 8.8), (46, 11, 8), (r_top, 27, 26), (r_top, ledge), (0, ledge)])
    hollow = cyl(SUPPORT_R, ledge - SUPPORT_T, ledge + 1) + cyl(SUPPORT_SHELF_R, 20, ledge) + cyl(20, -1, ledge)
    hollow += cone(20, SUPPORT_SHELF_R, 11, 20.001)
    body = body + reflector - hollow - cable_channel(15, 74)
    for f in feet(56):
        body -= f
    return {"arcade": body}


# --- 5. Бра ---------------------------------------------------------------------------

SCONCE_GAP = 6.0     # between the cup and the wall
SCONCE_LEDGE, SCONCE_TOP, SCONCE_CORBEL = 102.0, 120.0, 96.0

def sconce():
    """A wall bracket: a bud growing out of the wall, flat behind, printed as it hangs."""
    r_cup = LIP_R + 0.8
    wall = r_cup + SCONCE_GAP      # the wall is the plane y = wall

    def radius(z):
        # Slow, fast, slow: a soft outline whose front never leans out over 46 degrees.
        t = z / SCONCE_CORBEL
        return 15 + (r_cup - 15) * (0.6 * t * t * (3 - 2 * t) + 0.4 * t)

    def section(z):
        """A circle carried straight back to the wall: U-shaped, flat behind."""
        r = radius(z)
        cy = r_cup - r
        e = [ThreePointArc((-r, cy), (0, cy - r), (r, cy)).edge(), Edge.make_line((r, cy), (r, wall)),
             Edge.make_line((r, wall), (-r, wall)), Edge.make_line((-r, wall), (-r, cy))]
        return Plane((0, 0, z)) * Face(Wire(e))

    def hollow(z, inset=2.8):
        r = radius(z)
        return (Plane((0, r_cup - r, z)) * Circle(r - inset)).face()

    zs = [i * SCONCE_CORBEL / 7 for i in range(8)]
    body = loft([section(z) for z in zs])
    head = extrude(section(SCONCE_CORBEL), SCONCE_TOP - SCONCE_CORBEL)
    head = fillet(head.edges().group_by(Axis.Z)[-1], 1.4)
    body += head
    # Room for the cable, and electronics if wanted; open at the bottom for the plug.
    neck = 73.0
    body -= loft([hollow(z) for z in (0, 12, 24, 36, 48, 60, neck)])
    body -= loft([hollow(neck), (Plane((0, 0, SCONCE_LEDGE - SUPPORT_T)) * Circle(SUPPORT_SHELF_R)).face()], ruled=True)
    body -= seat(SCONCE_LEDGE, SCONCE_TOP, shelf=False)
    body -= cyl(SUPPORT_R, SCONCE_LEDGE - SUPPORT_T, SCONCE_LEDGE + 1)
    # Keyholes: the screw's head goes in below and the bracket slides down on to the neck.
    behind = Plane.XZ.offset(-wall)
    z = 92.0
    for x in (-22, 22):
        slot = extrude(behind * Pos(x, z - 10) * Circle(4.7), 6)
        slot += extrude(behind * Pos(x, z - 5) * Rectangle(4.7, 10), 6)
        slot += extrude(behind * Pos(x, z) * Circle(2.35), 6)
        room = Face(Wire(Polyline((x - 4.7, z - 10), (x + 4.7, z - 10), (x + 4.7, z + 1), (x, z + 5.7),
                                  (x - 4.7, z + 1), close=True).edges()))
        slot += extrude(Plane.XZ.offset(-wall + 2.8) * room, 3.2)
        body -= slot
    return {"sconce": body}


# --- 6. Тумбочка ----------------------------------------------------------------------

def bedside():
    """For the night stand: lamp, phone and small things on one plate."""
    ledge, top, plate_h = 8.0, 18.0, 13.0
    cx, length, width = 38.0, 206.0, 122.0
    def slab(l, w, r, z0, z1):
        return Pos(cx, 0, z0) * extrude(RectangleRounded(l, w, r), z1 - z0)
    plate = slab(length, width, 60.9, 0, plate_h)
    plate = fillet(plate.edges().group_by(Axis.Z)[-1], 4)
    plate = chamfer(plate.edges().group_by(Axis.Z)[0], 0.8)
    body = plate + turned([(0, 1), (58, 1), (58, plate_h - 1), (LIP_R + 1.4, top, 3), (LIP_R - 3, top), (0, top)])
    # Tray for rings, pills, earphones: the shape left between lamp and phone.
    tray = slab(length - 16, width - 16, 52.5, 4, 40) - cyl(LIP_R + 7.5, -1, 60)
    tray &= Pos(cx, -100 + 12, 0) * Box(400, 200, 200)
    tray = fillet(tray.edges().filter_by(Axis.Z), 5)
    tray = fillet(tray.edges().group_by(Axis.Z)[0], 3)
    body -= tray
    # Phone slot, leaning back; open to the right so that a charging cable fits.
    lean = Pos(0, 27, 4.5) * Rot(-14, 0, 0) * Pos(105, 0, 0) * Box(88, 12.5, 60, align=UP)
    body -= lean
    body -= seat(ledge, top)
    body -= cable_channel(20, 70)
    for x, y in ((-45, 28), (-45, -28), (15, 52), (15, -52), (90, 46), (90, -46), (122, 0)):
        body -= Pos(x, y, 0) * Cylinder(FOOT_D / 2 + 0.3, 2 * FOOT_RECESS)
    return {"bedside": body}


def mockups():
    """The parts that go inside "База", at their places in the tub: for the fit check."""
    r_out = CORE_R - 1.4
    board = Pos(r_out - BOARD_L / 2, 0, BOARD_Z + 0.05) * Box(BOARD_L, BOARD_W, BOARD_T, align=UP)
    board += Pos(r_out - 2.4, 0, BOARD_Z - 2.6) * Box(6.4, 7.8, 2.8, align=UP)              # micro-USB
    board += Pos(r_out - 26, 0, BOARD_Z + BOARD_T) * Box(15, 12, 3.2, align=UP)              # radio module
    y = BASE_R - 1.4
    jack = Pos(0, y + 0.8, 13) * Rot(90, 0, 0) * Cylinder(JACK_FLANGE / 2, 1.4)
    jack += Pos(0, y - 11, 13) * Rot(90, 0, 0) * Cylinder(JACK_HOLE / 2 - 0.2, 22)
    jack += Pos(0, y - JACK_WALL - 1.6, 13) * Rot(90, 0, 0) * Cylinder(8.0, 2.4)
    cap = Pos(42, 4, BASE_FLOOR + CAP_D / 2 + 0.6) * Rot(90, 0, 0) * Cylinder(CAP_D / 2 - 0.3, CAP_L)
    key = Pos(0, -BASE_R + TOUCH_SKIN + 0.6, BASE_SEAM - TOUCH_H - 3.9) * Box(TOUCH_W, 1.2, TOUCH_H, align=(Align.CENTER, Align.MIN, Align.MIN))
    return {"board": Rot(0, 0, BOARD_DEG) * board, "jack": jack, "cap": cap, "key": key}


# --- the lamp itself, for the fit check and the pictures --------------------------------

def lamp(ledge):
    """The lamp standing on a ledge at the given height."""
    r = SHADE_OD / 2
    glass = turned([(r - SHADE_WALL, 0), (r, 0), (r, SHADE_H, 6), (SHADE_TOP_HOLE / 2, SHADE_H),
                    (SHADE_TOP_HOLE / 2, SHADE_H - SHADE_WALL), (r - SHADE_WALL, SHADE_H - SHADE_WALL, 3.5)])
    pipe = cyl(PIPE_OD / 2, -PIPE_DROP, SHADE_H - 4) - cyl(PIPE_OD / 2 - PIPE_WALL, -PIPE_DROP - 1, SHADE_H)
    return {"glass": Pos(0, 0, ledge) * glass, "pipe": Pos(0, 0, ledge) * pipe}


# name -> (parts, ledge height, how far from the lamp axis the nearest line between feet runs,
# None on a wall)
STANDS = {
    "ring": (ring, 8.0, 53 * cos(radians(22.5))),
    "float": (floating, FLOAT_LEDGE, 53 * cos(radians(22.5))),
    "base": (electronics, BASE_LEDGE, 54 * cos(radians(22.5))),
    "arcade": (arcade, 40.0, 56 * cos(radians(22.5))),
    "sconce": (sconce, SCONCE_LEDGE, None),
    "bedside": (bedside, 8.0, 42.7),
}
