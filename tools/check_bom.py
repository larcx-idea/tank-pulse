"""Check hardware/bom.csv: columns, arithmetic, links, dates, and that the README total matches.

Also runs tools/check_fit.py: the mating connector is the one Honeywell names, the cable fits the
gland (and any loose seals), every special tool is priced in hardware/tools.csv, and the README shows
the first-build cost.

Run from the repo root: python3 tools/check_bom.py
"""
import csv
import os
import re
import sys

import check_fit

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
REQUIRED = ["item", "part", "orderable_part_number_or_listing", "qty", "unit_price_usd", "line_total_usd",
            "source_url", "date_checked", "what_we_saw", "alternative"]
TOOL_COLS = ["item", "tool", "orderable_part_number_or_listing", "unit_price_usd", "source_url", "date_checked",
             "what_we_saw", "needed_for", "alternative"]


def main():
    errors = []
    with open(os.path.join(ROOT, "hardware", "bom.csv"), newline="", encoding="utf-8") as f:
        rows = list(csv.DictReader(f))
    if not rows or list(rows[0].keys()) != REQUIRED:
        errors.append(f"columns must be {REQUIRED}")
    parts = [r for r in rows if r["item"] != "TOTAL"]
    totals = [r for r in rows if r["item"] == "TOTAL"]
    if len(totals) != 1:
        errors.append("exactly one TOTAL row expected")
    total = 0.0
    for r in parts:
        name = f"item {r['item']}"
        try:
            qty, unit, line = int(r["qty"]), float(r["unit_price_usd"]), float(r["line_total_usd"])
        except ValueError:
            errors.append(f"{name}: qty/price not numeric")
            continue
        if abs(qty * unit - line) > 0.005:
            errors.append(f"{name}: {qty} x {unit} != {line}")
        if not r["source_url"].startswith("https://"):
            errors.append(f"{name}: source_url must be https")
        if not re.fullmatch(r"\d{4}-\d{2}-\d{2}", r["date_checked"]):
            errors.append(f"{name}: date_checked must be YYYY-MM-DD")
        for col in ("part", "orderable_part_number_or_listing", "what_we_saw", "alternative"):
            if not r[col].strip():
                errors.append(f"{name}: {col} is empty")
        total += line
    if totals and abs(float(totals[0]["line_total_usd"]) - total) > 0.005:
        errors.append(f"TOTAL row {totals[0]['line_total_usd']} != sum {total:.2f}")
    with open(os.path.join(ROOT, "README.md"), encoding="utf-8") as f:
        readme = f.read()
    if f"**{total:.2f}**" not in readme:
        errors.append(f"README BOM table does not show the total **{total:.2f}**")
    for r in parts:
        if r["source_url"] not in readme:
            errors.append(f"item {r['item']}: source_url missing from the README table")
    # Tools a builder may have to buy (priced, so the README can show a realistic first-build cost).
    tools_path = os.path.join(ROOT, "hardware", "tools.csv")
    if os.path.exists(tools_path):
        with open(tools_path, newline="", encoding="utf-8") as f:
            trows = list(csv.DictReader(f))
        if not trows or list(trows[0].keys()) != TOOL_COLS:
            errors.append(f"tools.csv columns must be {TOOL_COLS}")
        for t in trows:
            if not re.fullmatch(r"\d{4}-\d{2}-\d{2}", t.get("date_checked", "")):
                errors.append(f"tools.csv {t.get('item')}: date_checked must be YYYY-MM-DD")
    # Mating connector, cable vs gland and seals, tool prices, first-build cost (tools/check_fit.py).
    errors.extend(check_fit.all_errors(ROOT))
    if errors:
        print("BOM check FAILED:")
        for e in errors:
            print(" -", e)
        sys.exit(1)
    print(f"BOM check passed: {len(parts)} lines, total ${total:.2f}; mating connector, cable fit, tool prices "
          "and first-build cost checked")


if __name__ == "__main__":
    main()
