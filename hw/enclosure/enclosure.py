"""Enclosure for a Raspberry Pi 5, a Waveshare PoE M.2 HAT+ and the AES42HAT.

Parametric model for FreeCAD. Run it with FreeCAD's own Python:

    "C:/Program Files/FreeCAD 26.3/bin/python.exe" enclosure.py [output folder]

It writes enclosure.FCStd (the four printed parts, plus simplified boards and
cable for reference) and an STL and STEP file for each printed part.

Coordinates in mm, as in the Pi 5 mechanical drawing: x from the SD card edge
(0) to the USB edge (85), y from the HDMI edge (0) to the GPIO edge (56), z up
from the underside of the Pi's board.

Values marked CHECK are estimates, to be verified on the real parts before
printing.
"""
import os
import sys

for _p in (r'C:\Program Files\FreeCAD 26.3\bin', r'C:\Program Files\FreeCAD 26.3\lib'):
    if os.path.isdir(_p):
        sys.path.append(_p)
import FreeCAD
import Part
import MeshPart
from FreeCAD import Vector as V

# ---- Stack -----------------------------------------------------------------
PI_T = 1.3              # Pi board thickness (Raspberry Pi's STEP model)
SPACER1 = 16.0          # CHECK: standoff Pi - Waveshare board
WS_T = 0.8              # Waveshare board thickness (Waveshare's STEP model)
SPACER2 = 11.0          # Standoff Waveshare board - AES42HAT; the AES42HAT plugs directly onto the header pins
AES_T = 1.6             # AES42HAT board thickness (KiCad)
IDC_H = 5.5             # CHECK: J2, solder-in IDC transition connector with cable (distributor's figure, Harting)
IDC_CABLE = 3.5         # CHECK: height of the cable's centre in J2
SSD_H = 3.8             # SSD top above the Waveshare board: 1.5 mm parts on the card, no heatsink
PIN_H = 7.5             # CHECK: header pins above the Waveshare board
HOLES = [(3.5, 3.5), (61.5, 3.5), (3.5, 52.5), (61.5, 52.5)]

WS_Z = PI_T + SPACER1           # underside of the Waveshare board
WS_TOP = WS_Z + WS_T
AES_Z = WS_TOP + SPACER2        # component side of the AES42HAT, facing down
AES_TOP = AES_Z + AES_T

ETH = (2.28, 18.22, 14.64)      # Ethernet socket: y range, top

# ---- Box -------------------------------------------------------------------
WALL = 2.4
X0, X1 = -9.0, 85.1     # inner walls; 9 mm at the SD edge for the PCIe cable loop
Y0, Y1 = -7.0, 58.0     # 7 mm at the HDMI edge for the ribbon cable
Z0 = -4.0               # inner floor: room for solder joints and the SD card slot
TOP_GAP = 6.0           # above the AES42HAT: folded ribbon, and its way over the D-Sub
Z1 = AES_TOP + TOP_GAP  # inner side of the lid
SPLIT = 18.4            # rim of the lower part, just above the Waveshare board
BAFFLE = 2.0            # thickness of the baffle
LIP = 1.2               # part of the wall that holds the baffle
FIT = 0.2               # clearance between printed parts
R_OUT = 4.0             # outer corner radius

# ---- Access with the box closed --------------------------------------------
# HDMI side: a recess across USB-C and both HDMI sockets, open to the front, so
# that plugs reach the sockets. Its rear wall hangs from the baffle (the sockets
# have to pass when the Pi goes in from above).
NICHE = (2.2, 48.0)             # x range
NICHE_Y = (-2.2, -0.4)          # rear wall
PLUGS = [(11.2, 13.4), (25.8, 12.0), (39.2, 12.0)]     # CHECK: x centre, width of the plug's body
PLUG_Z = (-1.6, 7.0)            # CHECK: height range of the plugs' bodies
# SD side: a recess, open to the front and below, to grip the card
SD_Y = (21.0, 38.0)
SD_ROOF = 3.2                   # underside; the loop of the PCIe cable is above
SD_CARD_X = -2.5                # CHECK: how far the card sticks out
# Pinhole for the power button, beside the SD recess (position from the STEP model)
BTN = (18.4, 3.04)              # y, z of the button's centre
BTN_D = 2.4                     # for a paper clip or a thin screwdriver

CASE_SCREWS = [(-5.2, -3.6), (-5.2, 54.4), (81.2, -4.0)]
BOSS = 3.7              # radius of the case screw columns
INSERT_D, INSERT_L = 4.0, 8.0   # M3 heat-set insert; hole deeper than the screw

# ---- D-Sub, IDC type -------------------------------------------------------
# It sits on a panel of its own, which the upper part slides over. So the cable
# needs no slack for assembly.
DS_Y = 28.0
DS_Z = SPLIT + BAFFLE + 1.8 + 6.3
DS_FLANGE = (53.1, 12.6)
DS_PITCH = 47.04        # distance of the screws
DS_CUT = (39.6, 9.0)    # CHECK: opening for the shell of the female connector
DS_DEPTH = 17.0         # CHECK: depth behind the panel, with the cable
DS_PANEL = 1.2          # panel thickness in front of the flange
PAN_Y = (0.6, 55.4)     # visible part of the panel
PAN_TOP = DS_Z + 7.0
TONGUE = 1.4            # tongue behind the wall, holds the panel against pulling
RIB_Y = 55.6            # rib behind the tongue, holds it against pushing

SLOT, RIB = 2.6, 1.8    # ventilation slots
FLOOR_Z = Z0 - WALL
LID_Z = Z1 + WALL


def box(x0, x1, y0, y1, z0, z1):
    return Part.makeBox(x1 - x0, y1 - y0, z1 - z0, V(x0, y0, z0))


def rbox(x0, x1, y0, y1, z0, z1, r):
    b = box(x0, x1, y0, y1, z0, z1)
    return b.makeFillet(r, [e for e in b.Edges if abs(e.tangentAt(e.FirstParameter).z) > 0.99])


def cyl(x, y, z0, z1, r):
    return Part.makeCylinder(r, z1 - z0, V(x, y, z0))


def slots_x(x0, x1, y0, y1, z0, z1):
    """Vertical slots in a wall that runs along x."""
    n = int((x1 - x0 + RIB) // (SLOT + RIB))
    s = x0 + (x1 - x0 - n * SLOT - (n - 1) * RIB) / 2
    return [box(s + i * (SLOT + RIB), s + i * (SLOT + RIB) + SLOT, y0, y1, z0, z1) for i in range(n)]


def slots_y(y0, y1, x0, x1, z0, z1):
    """Vertical slots in a wall that runs along y."""
    n = int((y1 - y0 + RIB) // (SLOT + RIB))
    s = y0 + (y1 - y0 - n * SLOT - (n - 1) * RIB) / 2
    return [box(x0, x1, s + i * (SLOT + RIB), s + i * (SLOT + RIB) + SLOT, z0, z1) for i in range(n)]


def cavity(z0, z1, grow=0.0):
    return rbox(X0 - grow, X1 + grow, Y0 - grow, Y1 + grow, z0, z1, R_OUT - WALL + grow)


def dsub_opening():
    w, h = DS_CUT
    dx = h * 0.176 / 2          # 10 degree flanks; the row of 13 (wide side) is on top
    p = [(-w / 2 - 0 + 2 * dx, -h / 2), (w / 2 - 2 * dx, -h / 2), (w / 2, h / 2), (-w / 2, h / 2)]
    p = [V(X1 - 1, DS_Y + a, DS_Z + b) for a, b in p]
    s = Part.Face(Part.makePolygon(p + p[:1])).extrude(V(WALL + 2, 0, 0))
    return s.makeFillet(1.8, [e for e in s.Edges if abs(e.tangentAt(e.FirstParameter).x) > 0.99])


def ws_outline(grow):
    """Waveshare board outline, from its STEP model, turned to Pi coordinates."""
    p = [(0, 0), (70, 0), (70, 16.5), (65, 16.5), (65, 36.5), (70, 36.5), (70, 56.5),
         (4, 56.5), (4, 37.5), (0, 37.5)]           # slot for the ribbon at x 19.5..23 left out
    p = [V(70 - a, 56.53 - b, 0) for a, b in p]
    w = Part.makePolygon(p + p[:1])
    return Part.Face(w.makeOffset2D(grow, 2) if grow else w)


# Intake: from the baffle to the lid. The upper part of the slots feeds the gap
# between the two HATs through the free space beside the AES42HAT.
IN_Z = (SPLIT + BAFFLE + 1.2, Z1 - 1.6)
# Exhaust: level of the Pi's heatsink, on the HDMI side only
OUT_Z = (1.5, SPLIT - 3.0)


def lower():
    s = rbox(X0 - WALL, X1 + WALL, Y0 - WALL, Y1 + WALL, FLOOR_Z, SPLIT + BAFFLE, R_OUT)
    s = s.cut(cavity(Z0, SPLIT + BAFFLE + 1))
    # above the rim only the baffle and the upper part's skirt
    s = s.cut(box(X0 - 9, X1 + 9, Y0 - 9, Y1 + 9, SPLIT, SPLIT + 9))
    add = [cyl(x, y, FLOOR_Z, 0, 3.2) for x, y in HOLES]
    add += [cyl(x, y, FLOOR_Z, SPLIT, BOSS) for x, y in CASE_SCREWS]
    s = s.fuse(add)
    cut = []
    for x, y in HOLES:          # M2.5 from below into the lower standoffs
        cut += [cyl(x, y, FLOOR_Z - 1, 1, 1.4), cyl(x, y, FLOOR_Z - 1, FLOOR_Z + 3.0, 2.6)]
    for x, y in CASE_SCREWS:    # M3 from below into the inserts of the upper part
        cut += [cyl(x, y, FLOOR_Z - 1, SPLIT + 1, 1.7), cyl(x, y, FLOOR_Z - 1, FLOOR_Z + 2.8, 3.1)]
    c = 0.6
    a, b = X1 - 1, X1 + WALL + 1
    cut += [box(a, b, ETH[0] - c, ETH[1] + c, -0.66 - c, SPLIT + 1),  # Ethernet and USB, open to
            box(a, b, 21.75 - c, 36.25 + c, -0.3 - c, SPLIT + 1),       # the rim, so that the Pi goes in from above
            box(a, b, 39.75 - c, 54.25 + c, -0.3 - c, SPLIT + 1)]
    cut += slots_x(NICHE[1] + 3.0, 76.0, Y0 - WALL - 1, Y0 + 1, *OUT_Z)
    s = s.cut(cut)

    # recess for USB-C and HDMI
    yo = Y0 - WALL
    s = s.cut(box(NICHE[0], NICHE[1], yo - 1, Y0 + 1, Z0, SPLIT + 1))
    s = s.fuse([box(NICHE[0] - 1.8, NICHE[0], Y0 - 1, NICHE_Y[1], Z0 - 1, SPLIT),
                box(NICHE[1], NICHE[1] + 1.8, Y0 - 1, NICHE_Y[1], Z0 - 1, SPLIT),
                box(NICHE[0] - 1, NICHE[1] + 1, *NICHE_Y, Z0 - 1, PLUG_Z[0])])

    # recess for the SD card
    y0, y1 = SD_Y
    xo = X0 - WALL
    s = s.fuse([box(X0 - 1, -0.6, y0 - 1.6, y1 + 1.6, FLOOR_Z, SD_ROOF + 1.2),
                box(-1, 1.6, y0 - 1.6, y1 + 1.6, FLOOR_Z, -1.9)])
    s = s.cut([box(xo - 1, -1.8, y0, y1, FLOOR_Z - 1, SD_ROOF),
               box(-2.0, 0.2, y0, y1, FLOOR_Z - 1, 0.6)])

    # pinhole for the power button: a long guide, with a funnel outside and
    # room for the button at the inner end, open to the top for assembly
    by, bz = BTN
    s = s.fuse(box(X0 - 1, -0.6, by - 3.0, y0, FLOOR_Z, bz + 2.6))
    s = s.cut([Part.makeCylinder(BTN_D / 2, 14, V(xo - 1, by, bz), V(1, 0, 0)),
               Part.makeCone(BTN_D / 2 + 1.0, BTN_D / 2, 1.0, V(xo, by, bz), V(1, 0, 0)),
               box(-1.6, 0, by - 1.7, by + 1.7, bz - 1.7, bz + 4)])
    return s.removeSplitter()


def baffle():
    s = cavity(SPLIT, SPLIT + BAFFLE, LIP - FIT)
    # tab that closes the opening above the Ethernet socket
    s = s.fuse(box(X1 - 0.6, X1 + LIP - FIT, ETH[0] - 0.4, ETH[1] + 0.4, ETH[2] + 0.5, SPLIT + 0.5))
    s = s.cut(ws_outline(0.4).extrude(V(0, 0, 60)).translated(V(0, 0, SPLIT - 1)))
    s = s.cut(box(-8.4, 5.5, 22.0, 38.0, SPLIT - 1, SPLIT + 9))         # loop of the PCIe cable
    # rear wall of the recess for USB-C and HDMI, with the upper row of exhaust slots
    x0, x1 = NICHE
    w = box(x0 + FIT, x1 - FIT, *NICHE_Y, PLUG_Z[0] + FIT, SPLIT + 0.5)
    w = w.cut([box(c - b / 2, c + b / 2, NICHE_Y[0] - 1, NICHE_Y[1] + 1, PLUG_Z[0] - 1, PLUG_Z[1]) for c, b in PLUGS])
    w = w.cut(slots_x(x0 + 2, x1 - 2, NICHE_Y[0] - 1, NICHE_Y[1] + 1, PLUG_Z[1] + 1.8, SPLIT - 0.8))
    s = s.fuse(w)
    for x, y in CASE_SCREWS:
        s = s.cut(cyl(x, y, SPLIT - 1, SPLIT + 9, 1.8))
    return s.removeSplitter()


def panel():
    y0, y1 = PAN_Y
    s = box(X1, X1 + WALL, y0, y1, SPLIT + 0.1, PAN_TOP)
    s = s.cut(box(X1 - 1, X1 + WALL - LIP + FIT, y0 - 1, y1 + 1, SPLIT, SPLIT + BAFFLE + 0.1))
    s = s.fuse(box(X1 - TONGUE, X1, y0 - 1.6, y1 + 1.6, SPLIT + BAFFLE + 0.1, PAN_TOP + 1.6))
    w, h = DS_FLANGE[0] + 0.6, DS_FLANGE[1] + 0.6
    cut = [dsub_opening(),
           box(X1 - 9, X1 + WALL - DS_PANEL, DS_Y - w / 2, DS_Y + w / 2, DS_Z - h / 2, DS_Z + h / 2)]
    for i in (-1, 1):
        cut.append(Part.makeCylinder(1.6, WALL + 2, V(X1 - 1, DS_Y + i * DS_PITCH / 2, DS_Z), V(1, 0, 0)))
    return s.cut(cut).removeSplitter()


def upper():
    s = rbox(X0 - WALL, X1 + WALL, Y0 - WALL, Y1 + WALL, SPLIT, LID_Z, R_OUT)
    s = s.cut([cavity(SPLIT - 1, Z1), cavity(SPLIT - 1, SPLIT + BAFFLE, LIP)])
    s = s.fuse([cyl(x, y, SPLIT + BAFFLE, Z1, BOSS) for x, y in CASE_SCREWS]
               + [box(X1 - TONGUE - 0.3 - 2.5, X1 - TONGUE - 0.3, RIB_Y, Y1 + 0.5, SPLIT + BAFFLE, Z1)])
    cut = [cyl(x, y, SPLIT, SPLIT + BAFFLE + INSERT_L, INSERT_D / 2) for x, y in CASE_SCREWS]
    y0, y1 = PAN_Y
    cut += [box(X1 - 0.1, X1 + WALL + 1, y0 - FIT, y1 + FIT, SPLIT - 1, PAN_TOP + FIT),
            box(X1 - TONGUE - 0.3, X1, y0 - 1.6 - 0.3, y1 + 1.6 + 0.3, SPLIT - 1, PAN_TOP + 1.6 + 0.3)]
    cut += slots_y(-0.5, 49.5, X0 - WALL - 1, X0 + 1, *IN_Z)            # SD side, main intake
    cut += slots_x(59.0, 80.0, Y1 - 1, Y1 + WALL + 1, *IN_Z)            # GPIO side, beside the header
    return s.cut(cut).removeSplitter()


RIB_T = 1.0                         # ribbon cable, thickness
RIB_XD = X1 - 11.0                  # where it enters the D-Sub
RIB_ZP = AES_Z - IDC_CABLE - RIB_T / 2          # level in J2
RIB_ZT = AES_TOP + 2.0                          # on the back of the AES42HAT
RIB_ZD = max(RIB_ZT + RIB_T, DS_Z + 5.6 + 0.3)  # above the D-Sub


def ribbon():
    """Ribbon cable, 33 mm wide, from J2 over the AES42HAT to the D-Sub."""
    t, w = RIB_T, 33.0
    xc, zp, zt, xd, zd = 32.5, RIB_ZP, RIB_ZT, RIB_XD, RIB_ZD
    ya, yb = DS_Y - w / 2, DS_Y + w / 2
    xr = 68.0                                                       # rises here, before the D-Sub
    return Part.makeCompound([
        box(xc - w / 2, xc + w / 2, -5.0, 0.2, zp, zp + t),         # out of the connector
        box(xc - w / 2, xc + w / 2, -5.0, -5.0 + t, zp, zt + t),    # up past the board edge
        box(xc - w / 2, xc + w / 2, -5.0, yb, zt, zt + t),          # onto the back of the board
        box(xc - w / 2, xr, ya, yb, zt + t, zt + 2 * t),            # folded towards the D-Sub
        box(xr - t, xr, ya, yb, zt + t, zd + t),
        box(xr - t, xd, ya, yb, zd, zd + t),                        # over the D-Sub
        box(xd - t, xd, ya, yb, DS_Z + 5.6, zd + t)])               # down into it


def ribbon_length():
    return 5 + 5 + (RIB_ZT - RIB_ZP) + (DS_Y + 5) + (RIB_XD - 32.5) + (RIB_ZD - RIB_ZT) + (RIB_ZD - DS_Z)


def envelopes():
    """Simplified boards and parts, named, for the collision check and for reference."""
    e = {
        'Pi5': [box(0, 85, 0, 56, 0, PI_T), box(66.45, 88.05, 2.28, 18.22, -0.6, 14.64),
                box(70.3, 88.0, 21.75, 36.25, -0.17, 17.53), box(70.3, 88.0, 39.75, 54.25, -0.17, 17.53)],
        'Waveshare': [ws_outline(0).extrude(V(0, 0, WS_T)).translated(V(0, 0, WS_Z)),
                      box(7.7, 16.4, 0.9, 22.8, WS_TOP, WS_TOP + 3.2)],
        'Fan': [box(20.2, 45.2, 23.4, 48.4, WS_Z - 7.0, WS_Z)],         # 25 mm; CHECK: thickness
        'SSD2242': [box(12.0, 54.0, 0.9, 22.9, WS_TOP + 1.5, WS_TOP + SSD_H)],
        'AES42HAT': [box(0, 65, 0.33, 56.18, AES_Z, AES_TOP), box(1, 64, 9.5, 49, AES_Z - 3.2, AES_Z)],
        'J2_plug': [box(11.5, 53.5, 0.3, 9.4, AES_Z - IDC_H, AES_Z)],
        'Tails': [box(17, 48, 3, 6.4, AES_TOP, AES_TOP + 1.6), box(8, 57.5, 50.9, 54.1, AES_TOP, AES_TOP + 2.0),
                  box(29, 35.5, 43.4, 44.4, AES_TOP, AES_TOP + 1.6)],
        'Header': [box(7.1, 57.9, 49.96, 55.04, PI_T, WS_Z), box(7.1, 57.9, 49.96, 55.04, WS_TOP, AES_Z)],
        'Standoffs': [cyl(x, y, PI_T, WS_Z, 2.8) for x, y in HOLES] + [cyl(x, y, WS_TOP, AES_Z, 2.8) for x, y in HOLES],
        'DSub': [box(X1 + WALL - DS_PANEL - 1.0, X1 + WALL - DS_PANEL, DS_Y - DS_FLANGE[0] / 2, DS_Y + DS_FLANGE[0] / 2,
                     DS_Z - DS_FLANGE[1] / 2, DS_Z + DS_FLANGE[1] / 2),
                 box(X1 + WALL - DS_DEPTH, X1 + WALL - DS_PANEL, DS_Y - 20.8, DS_Y + 20.8, DS_Z - 5.6, DS_Z + 5.6)],
        'PCIe_cable': [box(-7.8, -7.4, 23.5, 36.5, 5.5, WS_TOP + 1), box(-7.8, 7, 23.5, 36.5, WS_TOP + 0.6, WS_TOP + 1)],
    }
    e['Plugs'] = [box(c - b / 2, c + b / 2, -26.0, -1.6, z0, z1)
                  for c, b, z0, z1 in ((11.2, 12.4, -1.0, 5.8), (25.8, 11.4, -1.0, 6.4), (39.2, 11.4, -1.0, 6.4))]
    e['SD_card'] = [box(SD_CARD_X, SD_CARD_X + 15, 22.6, 33.6, -1.2, -0.4)]
    r = {k: Part.makeCompound(v) for k, v in e.items()}
    r['Ribbon'] = ribbon()
    return r




def main():
    out = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else os.path.dirname(__file__))
    parts = {'Lower': lower(), 'Baffle': baffle(), 'Panel': panel(), 'Upper': upper()}
    doc = FreeCAD.newDocument('enclosure')
    for name, s in parts.items():
        assert s.isValid() and len(s.Solids) == 1, (name, s.isValid(), len(s.Solids))
        o = doc.addObject('Part::Feature', name)
        o.Shape = s
        s.exportStep(os.path.join(out, name.lower() + '.step'))
        MeshPart.meshFromShape(Shape=s, LinearDeflection=0.05, AngularDeflection=0.3).write(
            os.path.join(out, name.lower() + '.stl'))
    g = doc.addObject('App::DocumentObjectGroup', 'Reference')
    for name, s in envelopes().items():
        o = doc.addObject('Part::Feature', name)
        o.Shape = s
        g.addObject(o)
    doc.recompute()
    doc.saveAs(os.path.join(out, 'enclosure.FCStd'))
    print('Outside: %.1f x %.1f x %.1f mm' % (X1 - X0 + 2 * WALL, Y1 - Y0 + 2 * WALL, LID_Z - FLOOR_Z))
    print('Ribbon between the connectors: about %.0f mm' % ribbon_length())
    for name, s in parts.items():
        print('%s: %.0f cm3' % (name, s.Volume / 1000))


if __name__ == '__main__':
    main()
