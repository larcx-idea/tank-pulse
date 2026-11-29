"""Regression tests for tools/check_fit.py, built from the independent review of 2026-11-28.

Each test replays a concrete case from the review (or the fix) and checks that the BOM checks
reject it, and that the repo as shipped passes.

Run from the repo root: python3 -m unittest discover -s tools
"""
import os
import re
import unittest

import check_fit

# The previous BOM's sealed-connector lines, as shipped (abridged to the fields the checks read).
OLD_HOUSING = {"item": "4", "part": "Mating connector for the transducer",
               "orderable_part_number_or_listing": "Aptiv 12110293 Metri-Pack 150 3-way sealed female housing "
               "(terminals, cable seals and TPA lock are items 13-15); Mouser 829-12110293",
               "line_total_usd": "1.95"}
PG9 = {"item": "12", "part": "Cable gland",
       "orderable_part_number_or_listing": "Adafruit Cable Gland PG-9 (PID 761), for cable 4.0-6.4 mm",
       "line_total_usd": "1.95"}
OLD_TERMINALS = {"item": "13", "part": "Sealed crimp terminals for the mating connector",
                 "orderable_part_number_or_listing": "Aptiv 12048074-L Metri-Pack 150 sealed female terminal, tin, "
                 "17-20 AWG, cable range 2.03-2.80 mm; Mouser 829-12048074", "line_total_usd": "0.60"}
OLD_SEALS = {"item": "14", "part": "Cable seals for the mating connector (one per wire)",
             "orderable_part_number_or_listing": "Aptiv 15324973 Metri-Pack 150 cable seal, dark red (reddish brown), "
             "silicone, for cable 2.03-2.85 mm across; Mouser 829-15324973", "line_total_usd": "0.30"}
OLD_BOM = [OLD_HOUSING, PG9, OLD_TERMINALS, OLD_SEALS]
OLD_README_TOOL_LINE = ("The terminals (item 13) need a Metri-Pack crimp tool; Mouser lists Aptiv 13782722 for them "
                        "(price not checked).")


def cable(jacket_nom, jacket_max, insulation, item="16"):
    return {"item": item, "part": "Sensor cable, 3 conductors",
            "orderable_part_number_or_listing": f"test cable, PVC jacket {jacket_nom:.2f} mm nominal, "
            f"{jacket_max:.2f} mm max; conductor insulation {insulation:.2f} mm", "line_total_usd": "5.00"}


def gland(lo, hi):
    return dict(PG9, orderable_part_number_or_listing=f"test gland, for cable {lo}-{hi} mm")


class ReviewCase1CrimpTool(unittest.TestCase):
    """Review: the crimp tool had no price ($259.73 at Mouser) and the total left it out."""

    def test_old_bom_with_unpriced_crimp_tool_is_rejected(self):
        errs = check_fit.tool_errors(OLD_BOM, [], {"README.md": OLD_README_TOOL_LINE})
        self.assertTrue(any("crimp tool priced" in e for e in errs), errs)
        self.assertTrue(any("price not checked" in e for e in errs), errs)

    def test_priced_crimp_tool_is_accepted(self):
        tool = {"item": "T9", "tool": "Crimp tool for Metri-Pack 150 sealed terminals", "unit_price_usd": "259.73",
                "source_url": "https://www.mouser.com/ProductDetail/829-13782722"}
        self.assertEqual(check_fit.tool_errors(OLD_BOM, [tool], {"README.md": "priced"}), [])

    def test_readme_without_first_build_cost_is_rejected(self):
        bom = [dict(r, line_total_usd="100.00") for r in OLD_BOM[:1]]
        tools = [{"item": "T1", "tool": "Heat gun", "unit_price_usd": "42.49", "source_url": "https://example.com/hg"}]
        self.assertTrue(check_fit.first_build_errors("**Total** **100.00**", bom, tools))
        wrong = "**First-build cost: $100.00 in parts.** https://example.com/hg"
        errs = check_fit.first_build_errors(wrong, bom, tools)
        self.assertTrue(any("$142.49" in e for e in errs), errs)
        good = "**First-build cost: $100.00 in parts, or $142.49 with a heat gun ($42.49).** https://example.com/hg"
        self.assertEqual(check_fit.first_build_errors(good, bom, tools), [])


class ReviewCase2CableFit(unittest.TestCase):
    """Review: no cable fits both the loose seals (2.03-2.80 mm per wire) and the PG-9 gland (4.0-6.4 mm)."""

    def test_old_bom_has_no_cable_line(self):
        errs = check_fit.cable_fit_errors(OLD_BOM)
        self.assertTrue(any("no cable line" in e for e in errs), errs)

    def test_pvc_control_cable_wires_too_thin_for_the_seals(self):
        # Common 18/3 PVC control cable: conductors about 2.0 mm, just under the seal's 2.03 mm minimum.
        errs = check_fit.cable_fit_errors(OLD_BOM + [cable(5.4, 5.6, 2.0)])
        self.assertTrue(any("cannot seal" in e for e in errs), errs)

    def test_sjoow_cord_too_thick_for_pg9(self):
        # 18/3 SJOOW: conductors about 2.5-2.7 mm fit the seals, but the 7-8 mm jacket does not fit PG-9.
        errs = check_fit.cable_fit_errors(OLD_BOM + [cable(7.5, 8.0, 2.6)])
        self.assertTrue(any("does not fit the gland" in e for e in errs), errs)
        self.assertFalse(any("cannot seal" in e for e in errs), errs)

    def test_sjoow_cord_with_a_pg11_gland_would_pass(self):
        # The review's other suggested fix: a PG-11 gland (about 5-10 mm) takes the SJOOW cord.
        bom = [OLD_HOUSING, gland(5.0, 10.0), OLD_TERMINALS, OLD_SEALS, cable(7.5, 8.0, 2.6)]
        self.assertEqual(check_fit.cable_fit_errors(bom), [])

    def test_bom_cable_would_not_fit_the_old_loose_seals(self):
        # Alpha Wire 2423C (this BOM's cable): 2.01 mm wires, under 15324973's 2.03 mm. This is why the BOM
        # now uses a pigtail whose seals come fitted.
        errs = check_fit.cable_fit_errors(OLD_BOM + [cable(5.44, 5.69, 2.01)])
        self.assertTrue(any("2.01 mm" in e and "cannot seal" in e for e in errs), errs)

    def test_cable_without_jacket_figures_is_rejected(self):
        bad = dict(cable(5.0, 5.2, 2.1), orderable_part_number_or_listing="some 18/3 cable, measure it")
        errs = check_fit.cable_fit_errors([PG9, bad])
        self.assertTrue(any("jacket N mm nominal" in e for e in errs), errs)


class MatingConnector(unittest.TestCase):
    """Found while fixing: 12110293 is an inline housing; Honeywell names 12110192 as the mate."""

    def test_inline_housing_is_rejected(self):
        errs = check_fit.mate_errors(OLD_BOM)
        self.assertTrue(any("inline" in e for e in errs), errs)

    def test_honeywell_named_mate_family_is_accepted(self):
        for pn in check_fit.HONEYWELL_MATE_FAMILY:
            row = dict(OLD_HOUSING, orderable_part_number_or_listing=f"Aptiv {pn} Metri-Pack 150 sealed 3-way female")
            self.assertEqual(check_fit.mate_errors([row]), [], pn)

    def test_unsealed_mate_is_rejected(self):
        row = dict(OLD_HOUSING, orderable_part_number_or_listing="Aptiv 12110192 Metri-Pack 150 3-way female")
        self.assertTrue(check_fit.mate_errors([row]))


class RepoAsShipped(unittest.TestCase):
    def test_repo_passes_all_fit_checks(self):
        self.assertEqual(check_fit.all_errors(), [])

    def test_bom_has_no_loose_crimp_parts_and_install_needs_no_crimp_tool(self):
        bom, tools, readme, install = check_fit.load_repo()
        self.assertFalse([r for r in bom if re.search(r"crimp terminal|cable seal|TPA", r["part"], re.I)])
        tools_section = re.search(r"^## Tools\n(.*?)^## ", install, flags=re.M | re.S).group(1)
        # The review: the tools list asked for a Metri-Pack crimp tool with no price. Only a "No crimp tool" note may remain.
        self.assertNotRegex(tools_section, re.compile(r"^- (?!No crimp tool)[^\n]*crimp", re.I | re.M))
        self.assertRegex(tools_section, re.compile(r"heat gun", re.I))

    def test_tools_csv_exists(self):
        self.assertTrue(os.path.exists(os.path.join(check_fit.ROOT, "hardware", "tools.csv")))


if __name__ == "__main__":
    unittest.main()
