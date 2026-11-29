"""Check that the install guide and README carry the transducer maker's installation cautions.

Regression test for an independent review finding: Honeywell's MIP datasheet
(32354483 Issue H, p. 4, "Caution: product misuse") asks for the transducer to be
mounted vertical with its pressure port down, for a filter upstream (it is a
dead-end device and particles can clog the port), for a mating connector with
seals, and for a grounded housing. The install guide used to say only "Screw the
gauge into one branch and the transducer into the other", and the BOM had no
cable seals for the sealed Metri-Pack housing. A clogged port reads as a quiet
house ("No change seen") for up to about 11-24 h, so these are not cosmetic.

Run from the repo root: python3 tools/check_docs.py  (or --root DIR to check another copy)
"""
import argparse
import csv
import os
import re
import sys

DEFAULT_ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def read(root, rel):
    with open(os.path.join(root, rel), encoding="utf-8") as f:
        return f.read()


def section(md, heading_re):
    """Text of the first '## ' section whose heading matches heading_re, up to the next '## '."""
    m = re.search(r"^## " + heading_re + r".*?$", md, flags=re.M)
    if not m:
        return None
    nxt = re.search(r"^## ", md[m.end():], flags=re.M)
    return md[m.end(): m.end() + nxt.start()] if nxt else md[m.end():]


def flat(s):
    return re.sub(r"\s+", " ", s or "")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--root", default=DEFAULT_ROOT)
    root = ap.parse_args().root
    errors = []

    def need(cond, msg):
        if not cond:
            errors.append(msg)

    install = read(root, "docs/install.md")
    readme = read(root, "README.md")
    s3 = flat(section(install, r"3\."))
    s4 = flat(section(install, r"4\."))
    s7 = section(install, r"7\. Monthly tap test")
    safety = flat(section(install, r"Safety first"))
    limits = flat(section(readme, r"Honest limitations"))
    what = flat(section(readme, r"What it does"))
    low4 = s4.lower()

    # 1. Orientation: vertical, pressure port down, with Honeywell's caution cited.
    need(section(install, r"4\.") is not None, "install.md: no '## 4.' plumbing section")
    need("Screw the gauge into one branch and the transducer into the other" not in install,
         "install.md: plumbing step still places the transducer on either branch with no orientation")
    need(re.search(r"vertical[^.]{0,80}port[^.]{0,40}(down|downward)", low4) is not None,
         "install.md section 4: must say the transducer stands vertical with its pressure port down")
    need("32354483" in s4 and "p. 4" in s4,
         "install.md section 4: must cite Honeywell MIP datasheet 32354483 p. 4 for the orientation caution")
    need("straight up" in low4 and "stop" in low4 and "plumber" in low4,
         "install.md section 4: must say which outlet (the one facing straight up) and to stop and ask a plumber "
         "when no outlet faces up")
    need("screws into the other branch with PTFE tape" not in readme,
         "README: plumbing step still places the transducer on either branch with no orientation")
    need("straight up" in what and re.search(r"port (pointing|facing) down", what) is not None,
         "README 'What it does': plumbing step must put the transducer in the upward outlet, port down")

    # 2. Sediment: dead-end device, filter upstream, clog risk on well water, and the tap test.
    for word in ("dead-end", "filter", "clog", "sand", "iron", "No change seen", "no_cycles"):
        need(word.lower() in low4, f"install.md section 4: sediment warning must mention '{word}'")
    need(s7 is not None, "install.md: no '## 7. Monthly tap test' section")
    if s7 is not None:
        need("gauge" in s7 and "tap" in s7 and "No change seen" in s7,
             "install.md section 7: the tap test must compare the page with the gauge while a tap runs")
    blocked = re.search(r"\*\*A blocked gauge port[^\n]*", readme)
    need(blocked is not None and "filter" in blocked.group(0) and "tap test" in blocked.group(0),
         "README Honest limitations: the blocked-port item must mention the missing filter and the tap test")

    # 3. Sealed connector and cable (review of 2026-11-28). The previous design used a loose Aptiv 12110293
    #    housing with loose sealed terminals and seals: the crimp tool it needed was not priced (Aptiv
    #    13782722: $259.73 at Mouser) and no cable fitted both the seals and the gland. 12110293 is also an
    #    inline housing in Aptiv's datasheet, while Honeywell names Delphi 12110192 as the mate. The BOM now
    #    uses a ready-made sealed pigtail from that family, spliced to the cable under adhesive-lined
    #    heat-shrink. tools/check_fit.py checks the BOM side; this checks that the docs tell the builder how.
    with open(os.path.join(root, "hardware", "bom.csv"), newline="", encoding="utf-8") as f:
        rows = [r for r in csv.DictReader(f) if r["item"] != "TOTAL"]
    mates = [r for r in rows if r["part"].startswith("Mating connector")]
    need(len(mates) == 1, "bom.csv: expected exactly one 'Mating connector' line")
    if mates:
        m = re.match(r"Aptiv (\d+)", mates[0]["orderable_part_number_or_listing"])
        need(m is not None and m.group(1) in s3,
             "install.md section 3: the dry-fit step must name the BOM mating connector's part number")
    need("12110293" not in install,
         "install.md: still names Aptiv 12110293, an inline housing, not the mate Honeywell names (12110192)")
    need("12124075" not in install, "install.md: still names the unsealed 12124075 terminal")
    need("12110192" in s3 and "50069942" in s3,
         "install.md section 3: must say Honeywell names Delphi 12110192 as the mate (PX2 datasheet 50069942)")
    need("12110192" in readme and "50069942" in readme and "12078088" in readme,
         "README: must cite the PX2 datasheet (50069942) and Aptiv drawing 12078088 for the mating connector")
    need(re.search(r"dry-fit", s3, re.I) is not None and "do not cut anything" in s3,
         "install.md section 3: dry-fit the pigtail on the transducer before cutting or splicing anything")
    need("All three pigtail leads are black" in s3 and "A, B or C" in s3 and "Figure 7" in s3,
         "install.md section 3: the pigtail leads are all black, so the guide must say how to tag them A, B or C")
    need("adhesive" in s3 and "cannot fit them after soldering" in s3,
         "install.md section 3: slide the adhesive-lined heat-shrink on before soldering")
    need("side by side, not on top of each other" in s3,
         "install.md section 3: stagger the splices so the overall boot fits")
    need("with a seal" in s3 and "short circuits" in s3,
         "install.md section 3: must quote Honeywell's sealed-connector caution")
    glands = [r for r in rows if re.search(r"\bgland\b", r["part"], re.I)]
    if glands:
        g = re.search(r"cable (\d+\.\d)-(\d+\.\d) mm", glands[0]["orderable_part_number_or_listing"])
        need(g is not None and f"{g.group(1)}-{g.group(2)} mm" in s3,
             "install.md section 3: must give the gland's cable range when the cable goes through it")
    tools_sec = section(install, r"Tools")
    need(tools_sec is not None and re.search(r"heat gun", tools_sec, re.I) is not None,
         "install.md Tools: must list the heat gun the splices need")
    need(tools_sec is not None and re.search(r"^- (?!No crimp tool)[^\n]*crimp", tools_sec, re.I | re.M) is None,
         "install.md Tools: asks for a crimp tool, but the BOM pigtail needs none (review: the tool was $259.73)")

    # 4. Grounding: say when the housing is not grounded, and that an electrician decides; never wire to mains.
    need(re.search(r"properly grounded", s4) is not None, "install.md section 4: must cite Honeywell's 'properly grounded' caution")
    for word in ("PEX", "poly", "plastic", "licensed electrician"):
        need(word.lower() in low4, f"install.md section 4: grounding check must mention '{word}'")
    need(re.search(r"never run a wire to the pump circuit", low4) is not None,
         "install.md section 4: must say never to run a ground wire to the pump circuit, control box, switch or panel")
    need("electrician" in safety, "install.md Safety first: must say grounding is an electrician's call")
    need("grounded" in limits and "electrician" in readme,
         "README: must say the transducer housing may not be grounded and an electrician decides how")

    # 5. The README lists Honeywell's cautions with their source.
    need(re.search(r"32354483 Issue H, p\. 4", readme) is not None,
         "README: must cite Honeywell MIP datasheet 32354483 Issue H, p. 4 for the installation cautions")

    if errors:
        print("Docs check FAILED:")
        for e in errors:
            print(" -", e)
        sys.exit(1)
    print("Docs check passed: orientation, sediment, sealed connector and splices, and grounding cautions are in the "
          "install guide, README and BOM")


if __name__ == "__main__":
    main()
