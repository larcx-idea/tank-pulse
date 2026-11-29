"""Export the Tank Pulse enclosure to STL files in cad/out/ (not committed).

Usage (from the repo root):
    uvx --python 3.12 --from cadquery==2.5.2 python cad/export.py
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import cadquery as cq  # noqa: E402

import enclosure  # noqa: E402

OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "out")


def main():
    os.makedirs(OUT, exist_ok=True)
    c = enclosure.clearances()
    print("clearances mm:", {k: round(v, 1) for k, v in c.items()})
    # Review finding: a 4 mm gap left no room for the USB-C plug or the gland nut.
    if c["usb_plug_room"] < 30 or c["gland_nut_to_side_wall"] < 0.5 or c["gland_nut_to_floor"] < 0.5:
        raise SystemExit("enclosure clearances too small for the USB-C plug or the gland nut")
    parts = {"tank-pulse-box.stl": enclosure.box(), "tank-pulse-lid.stl": enclosure.lid()}
    for name, part in parts.items():
        solid = part.val()
        if not solid.isValid():
            raise SystemExit(f"{name}: invalid solid")
        path = os.path.join(OUT, name)
        cq.exporters.export(part, path, tolerance=0.05, angularTolerance=0.2)
        bb = solid.BoundingBox()
        size = os.path.getsize(path)
        print(f"{path}: {bb.xlen:.1f} x {bb.ylen:.1f} x {bb.zlen:.1f} mm, volume {solid.Volume() / 1000:.1f} cm3, {size} bytes")
        if size > 5_000_000:
            raise SystemExit(f"{name}: unexpectedly large export")


if __name__ == "__main__":
    main()
