"""Buildability checks for the BOM: mating connector, cable fit, tools and the first-build cost.

Regression checks for the independent review of 2026-11-28, which found that the sealed-connector
fix could not be built at the stated cost or with any part the repo named:

  1. The Metri-Pack crimp tool it needed (Aptiv 13782722) was listed as "price not checked".
     Mouser shows $259.73 at qty 1, more than twice the whole $125.55 BOM, and the README total
     left it out. A builder who crimps with pliers leaves the cable seals loose.
  2. No cable fitted both the loose cable seals (each wire 2.03-2.80 mm over its insulation) and
     the PG-9 gland (jacket 4.0-6.4 mm). Common 18/3 PVC control cable has wires of about 2.0 mm;
     18/3 SJOOW cord fits the seals, but its 7-8 mm jacket does not fit the gland.

While fixing that we also found that the housing the BOM used, Aptiv 12110293, is listed in Aptiv's
Metri-Pack 150 Sealed Series datasheet (CS-SP169-MP-EN0325) among inline connections, next to the
inline male 12129615. Honeywell's PX2 datasheet (50069942 Issue L, Table 6) names Delphi 12110192 as
the mate for its Metri-Pack 150 connector, and Honeywell lists one mating cable for the MIP, MLH,
PX2 and PX3. Aptiv drawing 12078088 lists 12110192, 12065287 and 12078090 with the same connector
body and connector seal (they differ only in the cable seal).

The functions take parsed CSV rows and document text, so tools/test_check_fit.py can replay the
review's cases. tools/check_bom.py runs them on the repo.
"""
import csv
import os
import re

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

# Mating connectors Honeywell names (PX2 datasheet Table 6: 12110192) and the parts that share its
# connector body and connector seal on Aptiv drawing 12078088.
HONEYWELL_MATE_FAMILY = ("12110192", "12065287", "12078090")
# Housings that must not come back as the transducer mate.
WRONG_MATES = {
    "12110293": "Aptiv lists 12110293 among inline connections (with the inline male 12129615), not the "
                "mate Honeywell names (12110192)",
}

MM = r"(\d+(?:\.\d+)?)"


def read_csv(path):
    with open(path, newline="", encoding="utf-8") as f:
        return list(csv.DictReader(f))


def load_repo(root=ROOT):
    """BOM rows (without TOTAL), tool rows, README and install guide text."""
    bom = [r for r in read_csv(os.path.join(root, "hardware", "bom.csv")) if r["item"] != "TOTAL"]
    tools_path = os.path.join(root, "hardware", "tools.csv")
    tools = read_csv(tools_path) if os.path.exists(tools_path) else []
    with open(os.path.join(root, "README.md"), encoding="utf-8") as f:
        readme = f.read()
    with open(os.path.join(root, "docs", "install.md"), encoding="utf-8") as f:
        install = f.read()
    return bom, tools, readme, install


def _text(r):
    return " ".join([r.get("part", ""), r.get("orderable_part_number_or_listing", "")])


def _rows(rows, part_re):
    return [r for r in rows if re.search(part_re, r.get("part", ""), re.I)]


def mate_errors(bom):
    """The transducer mate must be sealed and from the family Honeywell names."""
    errors = []
    mates = _rows(bom, r"^Mating connector")
    if len(mates) != 1:
        return [f"bom.csv: expected exactly one 'Mating connector' line, found {len(mates)}"]
    text = mates[0]["orderable_part_number_or_listing"]
    for pn, why in WRONG_MATES.items():
        if pn in text:
            errors.append(f"bom.csv item {mates[0]['item']}: {why}")
    if not any(pn in text for pn in HONEYWELL_MATE_FAMILY):
        errors.append(f"bom.csv item {mates[0]['item']}: the mating connector must be Honeywell's named mate "
                      f"(Delphi 12110192) or a part with the same body on Aptiv drawing 12078088 "
                      f"({', '.join(HONEYWELL_MATE_FAMILY)})")
    if not re.search(r"\bsealed\b", text, re.I):
        errors.append(f"bom.csv item {mates[0]['item']}: the mating connector must be sealed "
                      "(Honeywell: 'the proper mating electrical connector with a seal')")
    return errors


def cable_fit_errors(bom):
    """The cable must be a priced BOM line whose jacket fits the gland and whose wires fit any loose seals."""
    errors = []
    glands = _rows(bom, r"\bgland\b")
    cables = [r for r in bom if re.search(r"\bcable\b", r["part"], re.I) and re.search(r"conductor", r["part"], re.I)]
    # Loose seals and crimp terminals each fit only a range of wire diameters (over the insulation).
    seals = [r for r in _rows(bom, r"cable seal|crimp terminal")
             if re.search(r"(\d\.\d\d)-(\d\.\d\d) mm", r["orderable_part_number_or_listing"])]
    if len(glands) != 1:
        errors.append(f"bom.csv: expected exactly one cable gland line, found {len(glands)}")
    if not cables:
        errors.append("bom.csv: no cable line. The sensor cable must be a checked, priced part whose jacket fits "
                      "the gland (review: no cable was found that fits both the seals and the gland)")
    if errors:
        return errors
    g = re.search(r"cable " + MM + "-" + MM + " mm", glands[0]["orderable_part_number_or_listing"])
    if not g:
        return [f"bom.csv item {glands[0]['item']}: the gland listing must give its cable range as 'cable a-b mm'"]
    g_lo, g_hi = float(g.group(1)), float(g.group(2))
    for c in cables:
        listing = c["orderable_part_number_or_listing"]
        j = re.search(r"jacket " + MM + " mm nominal, " + MM + " mm max", listing)
        if not j:
            errors.append(f"bom.csv item {c['item']}: the cable listing must give 'jacket N mm nominal, M mm max'")
            continue
        j_nom, j_max = float(j.group(1)), float(j.group(2))
        if j_max > g_hi:
            errors.append(f"bom.csv item {c['item']}: cable jacket up to {j_max} mm does not fit the gland "
                          f"({g_lo}-{g_hi} mm)")
        if j_nom < g_lo:
            errors.append(f"bom.csv item {c['item']}: cable jacket {j_nom} mm is too thin for the gland "
                          f"({g_lo}-{g_hi} mm) to seal on")
        if seals:
            ins = re.search(r"conductor insulation " + MM + " mm", listing)
            if not ins:
                errors.append(f"bom.csv item {c['item']}: loose cable seals need the cable's 'conductor insulation N mm'")
                continue
            d = float(ins.group(1))
            for s in seals:
                rng = re.search(r"(\d\.\d\d)-(\d\.\d\d) mm", s["orderable_part_number_or_listing"])
                lo, hi = sorted((float(rng.group(1)), float(rng.group(2))))
                what = "cable seal" if re.search(r"cable seal", s["part"], re.I) else "sealed terminal"
                if not lo <= d <= hi:
                    errors.append(f"bom.csv item {c['item']}: each wire is {d} mm over its insulation, outside the "
                                  f"{lo:.2f}-{hi:.2f} mm range of the item {s['item']} {what}, so it cannot seal")
    return errors


def tool_errors(bom, tools, docs):
    """A part that needs a special tool must come with a priced tool; no tool may be 'price not checked'."""
    errors = []
    loose_terminals = [r for r in bom if re.search(r"crimp terminal", r["part"], re.I)]
    crimp_tools = [t for t in tools if re.search(r"crimp", t.get("tool", ""), re.I)]
    if loose_terminals and not crimp_tools:
        errors.append(f"bom.csv item {loose_terminals[0]['item']}: loose crimp terminals need a crimp tool priced in "
                      "hardware/tools.csv (review: Aptiv 13782722 is $259.73 at Mouser and was left out)")
    for t in tools:
        try:
            if float(t["unit_price_usd"]) <= 0:
                raise ValueError
        except (KeyError, ValueError):
            errors.append(f"tools.csv {t.get('item', '?')}: unit_price_usd must be a checked price")
        if not t.get("source_url", "").startswith("https://"):
            errors.append(f"tools.csv {t.get('item', '?')}: source_url must be https")
    for name, text in docs.items():
        if re.search(r"price not checked", text, re.I):
            errors.append(f"{name}: a tool is listed with 'price not checked'; price it in hardware/tools.csv")
    return errors


def first_build_errors(readme, bom, tools):
    """The README states the first-build cost: the BOM total and the total with the tools in tools.csv."""
    total = sum(float(r["line_total_usd"]) for r in bom)
    tool_sum = sum(float(t["unit_price_usd"]) for t in tools)
    m = re.search(r"^.*\*\*First-build cost.*$", readme, flags=re.M)
    if not m:
        return ["README: no '**First-build cost' line next to the BOM total (review: the realistic first-build "
                "cost was not shown)"]
    line = m.group(0)
    errors = []
    for want in (f"${total:.2f}", f"${total + tool_sum:.2f}"):
        if want not in line:
            errors.append(f"README first-build cost line must show {want} (BOM {total:.2f} + tools {tool_sum:.2f})")
    for t in tools:
        if f"${float(t['unit_price_usd']):.2f}" not in line:
            errors.append(f"README first-build cost line must show the {t['tool']} price ${float(t['unit_price_usd']):.2f}")
        if t["source_url"] not in readme:
            errors.append(f"README must link the {t['tool']} listing {t['source_url']}")
    return errors


def all_errors(root=ROOT):
    bom, tools, readme, install = load_repo(root)
    return (mate_errors(bom) + cable_fit_errors(bom)
            + tool_errors(bom, tools, {"README.md": readme, "docs/install.md": install})
            + first_build_errors(readme, bom, tools))


if __name__ == "__main__":
    errs = all_errors()
    if errs:
        print("Fit check FAILED:")
        for e in errs:
            print(" -", e)
        raise SystemExit(1)
    print("Fit check passed: Honeywell-named sealed mate, cable fits the gland, tools priced, first-build cost shown")
