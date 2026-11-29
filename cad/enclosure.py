"""Tank Pulse enclosure: parametric CadQuery source (untested design).

A wall-mounted box for an Adafruit Perma-Proto half-size board carrying the
XIAO ESP32-C3 and the ADS1115 breakout. Mount it on a wall or stud near the
pressure tank, above flood level, with the gland pointing DOWN so drips run off.

The box is splash-resistant at best, not waterproof: the USB cable enters
through a notch under the lid. All sizes are millimetres.

Layout (looking at the open box, "bottom" end = -X, the end that points down
when mounted):
  - an empty END_BAY at the bottom end holds the USB-C plug and its overmold
    (20-30 mm long) and the PG-9 gland's inner locknut, clear of the board;
  - the board sits at the top end; mount the XIAO at the board's bottom edge
    with its USB-C port facing the bay, on the notch side (-Y);
  - the gland is off-centre toward +Y, away from the USB plug and the notch.
Fit is unverified: nobody has printed this yet. Test-fit the board, the plug
and the gland before soldering anything in place.
Build STL files with:  uvx --python 3.12 --from cadquery==2.5.2 python cad/export.py
"""
import cadquery as cq

# Board: Adafruit Perma-Proto Half-sized (PID 1609): 81 x 51 mm, two mounting
# holes 73.7 mm apart on the long axis (adafruit.com/product/1609).
BOARD_L = 81.0
BOARD_W = 51.0
BOARD_HOLE_SPACING = 73.7
STANDOFF_H = 5.0
STANDOFF_D = 6.5
STANDOFF_PILOT_D = 2.2  # for M2.5 self-tapping screws

CLEAR = 4.0          # gap around the board
END_BAY = 30.0       # extra room at the bottom end for the USB-C plug and the gland nut
INNER_H = 30.0       # XIAO + ADS1115 on headers + wires
WALL = 2.4
FLOOR = 2.4
CORNER_R = 3.0

GLAND_HOLE_D = 15.5  # PG-9 cable gland, 15.2 mm thread (Adafruit PID 761)
GLAND_NUT_R = 12.0   # clearance radius for the gland's inner locknut (assumed; check yours)
GLAND_Z = 15.0       # gland centre height above the outside of the floor
USB_NOTCH_W = 5.5    # USB cable (not the plug) passes under the lid
USB_NOTCH_DEPTH = 7.0
DRAIN_D = 2.0        # lets condensation out at the lowest point

LID_T = 2.4
LID_LIP = 1.6        # lip that sits inside the walls
LID_SCREW_D = 3.2    # M3 clearance
BOSS_D = 7.0
BOSS_PILOT_D = 2.6   # M3 self-tapping into the boss

TAB_W = 14.0         # wall-mount tabs at both ends
TAB_HOLE_D = 4.5     # #8 / M4 wood screw

INNER_L = BOARD_L + 2 * CLEAR + END_BAY
INNER_W = BOARD_W + 2 * CLEAR
BOARD_X = END_BAY / 2  # board centre, shifted away from the bay
GLAND_Y = INNER_W / 2 - GLAND_NUT_R - 1.5
NOTCH_Y = -INNER_W / 2 + 12
OUTER_L = INNER_L + 2 * WALL
OUTER_W = INNER_W + 2 * WALL
OUTER_H = INNER_H + FLOOR


def boss_points():
    dx = INNER_L / 2 - BOSS_D / 2 + 0.5
    dy = INNER_W / 2 - BOSS_D / 2 + 0.5
    return [(-dx, -dy), (dx, -dy), (-dx, dy), (dx, dy)]


def box():
    outer = (cq.Workplane("XY").box(OUTER_L, OUTER_W, OUTER_H, centered=(True, True, False))
             .edges("|Z").fillet(CORNER_R))
    cavity = (cq.Workplane("XY").workplane(offset=FLOOR)
              .box(INNER_L, INNER_W, INNER_H + 1, centered=(True, True, False))
              .edges("|Z").fillet(max(CORNER_R - WALL, 0.5)))
    body = outer.cut(cavity)

    # Board standoffs on the floor.
    for x in (BOARD_X - BOARD_HOLE_SPACING / 2, BOARD_X + BOARD_HOLE_SPACING / 2):
        post = (cq.Workplane("XY").workplane(offset=FLOOR).center(x, 0)
                .circle(STANDOFF_D / 2).circle(STANDOFF_PILOT_D / 2).extrude(STANDOFF_H))
        body = body.union(post)

    # Lid screw bosses in the corners.
    for (x, y) in boss_points():
        boss = (cq.Workplane("XY").workplane(offset=FLOOR).center(x, y)
                .circle(BOSS_D / 2).circle(BOSS_PILOT_D / 2).extrude(INNER_H - LID_LIP - 0.2))
        body = body.union(boss)

    # "Bottom" end wall (-X when mounted): gland hole and drain hole.
    gland = (cq.Workplane("YZ").workplane(offset=-OUTER_L / 2 - 1)
             .center(GLAND_Y, GLAND_Z).circle(GLAND_HOLE_D / 2).extrude(WALL + 2))
    body = body.cut(gland)
    drain = (cq.Workplane("YZ").workplane(offset=-OUTER_L / 2 - 1)
             .center(-INNER_W / 2 + 6, FLOOR + DRAIN_D / 2 + 0.3).circle(DRAIN_D / 2).extrude(WALL + 2))
    body = body.cut(drain)

    # USB cable notch in the same (bottom) wall, open at the rim, under the lid.
    notch = (cq.Workplane("XY").workplane(offset=OUTER_H - USB_NOTCH_DEPTH)
             .center(-OUTER_L / 2 + WALL / 2, NOTCH_Y)
             .box(WALL + 2, USB_NOTCH_W, USB_NOTCH_DEPTH + 1, centered=(True, True, False)))
    body = body.cut(notch)

    # Wall-mount tabs flush with the back (floor) at both ends.
    for sign in (-1, 1):
        tab = (cq.Workplane("XY").center(sign * (OUTER_L / 2 + TAB_W / 2 - 1), 0)
               .rect(TAB_W + 2, OUTER_W * 0.6).extrude(FLOOR + 1.0)
               .faces(">Z").workplane().center(sign * 1, 0).hole(TAB_HOLE_D))
        body = body.union(tab)
    return body


def lid():
    plate = (cq.Workplane("XY").box(OUTER_L, OUTER_W, LID_T, centered=(True, True, False))
             .edges("|Z").fillet(CORNER_R))
    lip = (cq.Workplane("XY").workplane(offset=-LID_LIP)
           .box(INNER_L - 0.6, INNER_W - 0.6, LID_LIP, centered=(True, True, False))
           .edges("|Z").fillet(max(CORNER_R - WALL - 0.3, 0.5)))
    # Clear the bosses with the lip.
    for (x, y) in boss_points():
        lip = lip.cut(cq.Workplane("XY").workplane(offset=-LID_LIP - 1).center(x, y)
                      .circle(BOSS_D / 2 + 0.4).extrude(LID_LIP + 2))
    # Tongue that closes most of the USB notch, leaving a cable-size slot.
    tongue = (cq.Workplane("XY").workplane(offset=-USB_NOTCH_DEPTH + 4.0)
              .center(-OUTER_L / 2 + WALL / 2, NOTCH_Y)
              .box(WALL - 0.4, USB_NOTCH_W - 0.4, USB_NOTCH_DEPTH - 4.0, centered=(True, True, False)))
    body = plate.union(lip).union(tongue)
    for (x, y) in boss_points():
        body = body.cut(cq.Workplane("XY").workplane(offset=-LID_LIP - 1).center(x, y)
                        .circle(LID_SCREW_D / 2).extrude(LID_T + LID_LIP + 2))
    return body


def clearances():
    """Fit numbers worth checking on a print (mm)."""
    board_edge = -INNER_L / 2 + END_BAY + CLEAR  # bottom edge of the board (x)
    return {
        # Board edge to the inside of the bottom wall: room for the USB-C plug and
        # overmold, and for the gland's inner nut, which sits in the bay, not over the board.
        "usb_plug_room": board_edge - (-INNER_L / 2),
        "gland_nut_to_side_wall": INNER_W / 2 - (GLAND_Y + GLAND_NUT_R),
        "gland_nut_to_floor": GLAND_Z - GLAND_NUT_R - FLOOR,
        "gland_to_notch_y": GLAND_Y - NOTCH_Y,
    }


if __name__ == "__main__":
    print("clearances mm:", {k: round(v, 1) for k, v in clearances().items()})
    b, l = box(), lid()
    print("box bbox mm:", [round(v, 1) for v in (b.val().BoundingBox().xlen, b.val().BoundingBox().ylen, b.val().BoundingBox().zlen)])
    print("lid bbox mm:", [round(v, 1) for v in (l.val().BoundingBox().xlen, l.val().BoundingBox().ylen, l.val().BoundingBox().zlen)])
