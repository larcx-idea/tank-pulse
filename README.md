Status: untested design. Nobody has built this yet. Build it at your own risk and please report what happened in an issue.

# Tank Pulse

**A USB-powered logger for a private well that watches the pump through the pressure tank's gauge port.** It reads the pump's health from the pressure sawtooth alone:

- pump starts per day;
- run time per cycle;
- the refill-rate trend;
- the waterlogged-tank signature.

It serves its own small web page over its own Wi-Fi network: no cloud, no account, no app. Stale, flatlined or out-of-range data reads **UNKNOWN**. There is **no "OK" state**; the best it ever says is "no change seen in the last N days".

> Not engineering advice. A licensed pump contractor diagnoses. Tank Pulse only observes: it has no relay and no connection to the pump circuit or the pressure switch.

![Wiring diagram](hardware/wiring.svg)

## The problem and who it is for

- **Owners have no early warning.** More than 43 million people in the US rely on private wells, and "individual homeowners are responsible for maintaining their domestic well systems" ([USGS](https://www.usgs.gov/mission-areas/water-resources/science/domestic-private-supply-wells)). Most only learn the submersible pump has died when the taps stop, and then pay for an emergency pull.
- **Short cycling kills pumps, and the limits are published but unwatched.** Franklin Electric's pump-motor manual caps starts per 24 h by motor size and asks for at least one minute of run time per start. It lists a waterlogged tank, leaks and a stuck check valve as causes of "motor starts too often" ([Franklin Electric AIM Manual, 2026 Edition, M1311](https://www.franklinwater.com/franklin-aim), pp. 4 and 26). Nothing in a typical well room counts starts.
- **Owners are already building this by hand.** A [July 2026 Home Assistant community guide](https://community.home-assistant.io/t/house-well-pump-health-monitoring-via-power-and-pressure/1018860) monitors a well with a current clamp on the pump circuit plus a pressure sensor. The open-source [wellmon](https://github.com/galets/wellmon) project logs raw tank pressure into Home Assistant, and its schematic is still marked TODO. Both need Home Assistant and YAML skills.

**Who it is for:**

- private-well households (US, rural Canada, Ireland, Europe);
- DIY owners on well and pump forums;
- small pump contractors who want a history before pulling a pump. The CSV export and the printable [well passport](docs/well-passport.md) are for them.

## What it does in 60 seconds

1. **Plumbing.** A lead-free brass street tee goes into the tank tee's 1/4 in gauge port. A 0-150 psi, 0.5-4.5 V pressure transducer with a 1/4 in NPT thread (Honeywell MIP; its datasheet states NSF/ANSI/CAN 61 drinking-water approval) screws with PTFE tape into the outlet of the street tee that faces **straight up**, so the transducer stands vertical with its pressure port pointing down. Honeywell's datasheet asks for exactly that, so sediment settles away from the dead-end port instead of into it. The existing gauge goes in the other outlet. No adapter is needed. If no outlet faces up, stop and ask a plumber: see [install.md](docs/install.md), section 4. (Breaker off and system drained first.)
2. **Sampling.** An ESP32-C3 reads the transducer through a 16-bit ADS1115 ADC at 10 Hz. It measures the 5 V supply on a second channel, so supply changes cancel out.
3. **Cycle detection.** The firmware finds each pump cycle in the sawtooth and logs it to raw flash (at least 8,192 cycles kept; if the flash cannot hold that many, the page shows a storage error). Each record costs at most one 4 KB sector erase, so writing never pauses sampling anywhere near the 5 s that counts as a data gap:
   - cut-in psi;
   - cut-out psi;
   - pump-on seconds;
   - refill psi/s, measured only on clean, no-draw refills;
   - draw seconds before the start.

   It also writes a summary for every 24 h.
4. **Learning.** After at least 7 days and 30 clean refills it sets a baseline for *your* well.
5. **Checks.** The rules are listed in [docs/rules.md](docs/rules.md) with their sources:
   - starts per 24 h and minimum run time (Franklin AIM, by motor size);
   - waterlogged-tank signature;
   - refill-rate decline;
   - setpoint drift;
   - low pressure, high pressure and long runs;
   - pressure above the switch's cut-out (a stuck pressure switch);
   - a reading past the top of the sensor's range (`CHECK`, never just `UNKNOWN`, because it may be real over-pressure);
   - no pump start for longer than the longest quiet spell seen while learning.

   Constant-pressure (VFD) systems are detected and reported as **UNSUPPORTED**.
6. **The page.** Join the `TankPulse-XXXX` Wi-Fi network and open `http://192.168.4.1/`. You get the state, the findings with sources, the last 30 days, and CSV downloads.

## Examples

These are synthetic test traces run through the real firmware logic (`test/test_scenarios`, `test/test_redteam`, `test/test_faults`, `test/test_storage`, `test/test_boot_storage`; `pio test -e native -v` prints the wording). They are **not** real wells. The wording below is the firmware's actual output.

| Scenario (simulated) | What Tank Pulse shows |
|---|---|
| Normal 40/60 well, 44 gal tank, about 20 starts a day | `LEARNING` until about day 7. Day 10: **"No change seen in the last 2 days"**. |
| Undersized tank (about 1 gal drawdown) | `CHECK`: "172 pump starts in the last 24 h, above the limit of 100 per 24 h (single-phase motor 1-5.5 hp)…" and "Typical pump run in the last 24 h is 17 s … under the 60 s minimum run time." |
| Tank loses its air charge after a 10-day baseline | `CHECK` within 3 days: "Waterlogged-tank signature: a clean refill now takes 33 s (baseline 111 s) and pressure rises 3.6x faster, while cut-in and cut-out are unchanged. Do not add air yourself: AMTROL warns that a tank whose cycle time dropped may be corroded inside and can rupture. Ask a licensed pump contractor to check the tank…" |
| Pump output falls 1 % per day | Day 14: no flag. Day 32: `CHECK`: "Refill rate is down 29% (now 0.164 psi/s, baseline 0.230 psi/s), past the 20% alert level. The pump's output or the water level is changing: check." |
| Transducer unplugged | `UNKNOWN` on the device within 1 s, and the pressure shows `-` (the page polls every 5 s, so it can take up to about 5 s to appear). After it is plugged back in, "no change seen" returns only after 24 h of unbroken data. |
| ADC value stuck | `UNKNOWN` ("the raw reading has not changed at all for 2 minutes") within 2 min. |
| Constant-pressure (VFD) system | `UNSUPPORTED: constant-pressure system. Tank Pulse cannot judge this pump` within 12 h. |
| Pressure switch stuck closed, relief valve holding the tank at 75 psi (50/70, 40/60 and 30/50 switches) | `CHECK` (`above_cut_out`, plus `high_pressure` when 75 psi is more than 10 psi past cut-out) within about a minute of reaching the relief setting. "No change seen" in 0 of about 1,400 minutes at relief. |
| Switch stuck closed on a pump that dead-heads at 66 or 68 psi (40/60 switch): the pump runs non-stop | `CHECK` (`above_cut_out`) 8 minutes after the stuck run starts (the test allows up to 15), and never "no change seen" after that. |
| Switch stuck closed with **no** working relief valve: pressure climbs past the 150 psi sensor's range (the sensor then outputs its 97.5 % fault level) | `CHECK` 3 minutes into the stuck run, and `CHECK` at every later minute, including the 352 minutes spent above 165 psi: "Look at the tank gauge now. If it reads at or above the relief-valve setting, or the pump is running without stopping, switch the pump breaker off and call a licensed pump contractor…" |
| Dead pump, or a worn pump that cannot reach cut-out | `CHECK` (`low_pressure`, or `long_run`). |
| Nobody using water, or the gauge port blocked | `CHECK` (`no_cycles`) once no pump has started for 1.5x the longest gap between starts seen while learning (at least 6 h). In the simulated well that is 11.2 h, so "no change seen" can still show for up to about 11 h after a blockage. |
| Water in the transducer connector | Signal shorted to ground: `UNKNOWN` at every minute for 6 h. A leak pulling the signal 7 % low (about 4-5 psi): `CHECK` from the second hourly check on (`long_run`, because the reading never reaches the learned cut-out, then also `setpoints_moved` from 22 h). A leak pulling it 2 % low (about 1.3 psi): "no change seen" in 48 of 48 hourly checks (see Honest limitations). |
| Logger restart or a sensor gap of 5 s or more | `UNKNOWN` ("Only N h of continuous data…") until 24 h of unbroken data exist again. |
| Flash writes, with the device's storage layout and the flash datasheet's worst-case erase time | Each cycle record pauses sampling for at most 0.41 s. The best state shows in 96 of 96 hourly checks on days 10-14, the same as with instant storage. Simulated only, not measured on a board. |
| The board's start-up order: storage objects are built before `setup()` finds the flash partition (`test_boot_storage`) | Storage opens once the partition is found, keeps at least 8,192 cycle slots, sets the baseline after 7 days and shows "No change seen" by day 10, and the records survive a restart. If the partition is missing or too small, the page shows a storage error. |

## Bill of materials

Every link below was opened on 2026-11-28 and the price is the one shown on the page. Mouser blocks scripted page fetches and Waytek builds its pages by script, so those pages were opened in a real browser. The full table with what we saw and the alternatives is in [hardware/bom.csv](hardware/bom.csv). The one tool you may have to buy is in [hardware/tools.csv](hardware/tools.csv).

| # | Part | Exact part / listing | Qty | Unit USD | Source |
|---|------|----------------------|-----|----------|--------|
| 1 | Microcontroller | Seeed Studio XIAO ESP32-C3, SKU 113991054 | 1 | 4.90 | [seeedstudio.com](https://www.seeedstudio.com/Seeed-XIAO-ESP32C3-p-5431.html) |
| 2 | 16-bit ADC | Adafruit ADS1115 breakout, PID 1085 | 1 | 14.95 | [adafruit.com](https://www.adafruit.com/product/1085) |
| 3 | Pressure transducer | Honeywell MIPAN1XX150PSAAX: 1/4-18 NPT male, 0-150 psi sealed gauge, 0.5-4.5 V ratiometric on 5 V, Metri-Pack 150 connector (134 in stock) | 1 | 69.85 | [mouser.com](https://www.mouser.com/ProductDetail/785-MIPAN1XX150PSAAX) |
| 4 | Mating connector (sealed pigtail) | Aptiv 12065287, Metri-Pack 150 sealed 3-way female with 10 in leads of 18 AWG, terminals crimped and seals fitted (Waytek #39076, 970 in stock) | 1 | 5.34 | [waytekwire.com](https://www.waytekwire.com/product/aptiv-12065287-metri-pack-150-series-sealed) |
| 5 | Lead-free brass street tee | Midland 706227-04, 1/4 in FIP x MIP x FIP | 1 | 9.14 | [nassauelectrical.com](https://www.nassauelectrical.com/products/706227-04-1-4-in-fip-x-1-4-in-mip-x-1-4-in-fip-lead-free-brass-street-tee) |
| 6 | Certified USB power supply | Adafruit 5 V 1 A, UL Listed, PID 501 | 1 | 5.95 | [adafruit.com](https://www.adafruit.com/product/501) |
| 7 | USB cable | Adafruit USB A to C, 1 m, PID 4474 | 1 | 4.95 | [adafruit.com](https://www.adafruit.com/product/4474) |
| 8 | 10 kΩ resistors (4 used) | SparkFun PRT-14491, 20-pack, ±5 % | 1 | 1.50 | [sparkfun.com](https://www.sparkfun.com/products/14491) |
| 9 | 100 nF capacitors | SparkFun COM-08375 | 2 | 0.32 | [sparkfun.com](https://www.sparkfun.com/products/8375) |
| 10 | Prototyping board | Adafruit Perma-Proto Half, PID 1609 | 1 | 4.50 | [adafruit.com](https://www.adafruit.com/product/1609) |
| 11 | Screw terminals | Adafruit 3-pin 3.5 mm, 5-pack, PID 725 (fit the board only when rotated diagonally) | 1 | 3.95 | [adafruit.com](https://www.adafruit.com/product/725) |
| 12 | Cable gland | Adafruit PG-9, PID 761 (cable 4.0-6.4 mm) | 1 | 1.95 | [adafruit.com](https://www.adafruit.com/product/761) |
| 13 | Sensor cable (per foot) | Alpha Wire 2423C SL010: 3 x 18 AWG, black/red/white, foil shield, PVC jacket 5.44 mm (5.69 mm max) | 7 | 1.13 | [digikey.com](https://www.digikey.com/en/products/detail/alpha-wire/2423C-SL010/12471148) |
| 14 | Splice sleeves | Qualtek Q5-3X-3/16-01-QB48IN-25: 3/16 in 3:1 adhesive-lined heat-shrink, 4 ft | 1 | 3.07 | [digikey.com](https://www.digikey.com/en/products/detail/qualtek/Q5-3X-3-16-01-QB48IN-25/754970) |
| 15 | Splice boot | Qualtek Q5-3X-3/8-01-QB48IN-25: 3/8 in 3:1 adhesive-lined heat-shrink, 4 ft | 1 | 4.19 | [digikey.com](https://www.digikey.com/en/products/detail/qualtek/Q5-3X-3-8-01-QB48IN-25/754974) |
| | **Total** (before tax and shipping; plus PTFE tape, solder, screws, about 100 g of filament) | | | **142.79** | checked 2026-11-28 |

**First-build cost: $142.79 in parts, or $185.28 if you also have to buy a heat gun** (the cheapest we saw is the Master Appliance EC-MINI, $42.49 at [digikey.com](https://www.digikey.com/en/products/detail/master-appliance-co/EC-MINI/13629006); it shrinks items 14-15). Both figures assume you already own the other tools in [install.md](docs/install.md) (soldering iron, multimeter, wire strippers, two wrenches) and leave out tax and shipping from seven stores. No crimp tool is needed.

**Why the BOM no longer asks you to crimp.** The previous BOM used a loose Aptiv 12110293 housing with loose sealed terminals, cable seals and a terminal lock. The independent review found two problems with it:

- **The crimp tool was not priced.** Mouser lists Aptiv's hand tool 13782722 for those terminals at **$259.73** (we re-opened the page: $259.73 at qty 1, 88 in stock). That is more than twice the parts. A builder who crimps with pliers is likely to leave the cable seals loose, which is exactly the wet-connector failure they are there to stop.
- **No cable fitted.** Each wire had to be 2.03-2.80 mm over its insulation for the seals, and the jacket 4.0-6.4 mm for the gland. Common 18/3 PVC cable has wires of about 2.0 mm; this BOM's cable has 2.01 mm wires, for example. Wet-location 18/3 SJOOW cord has thick enough wires but a 7-8 mm jacket.

Item 4 removes both problems. Its terminals come crimped and its seals fitted, and you join its leads to the cable with three soldered splices under adhesive-lined heat-shrink (items 14-15; [install.md](docs/install.md), section 3). The cable then only has to fit the gland, and item 13 does (5.44 mm nominal, 5.69 mm at most, against 4.0-6.4 mm). `tools/check_fit.py` checks these fits, and its tests replay the review's cases.

If you would rather crimp your own, item 4's alternative column in `bom.csv` lists the bare housing (Aptiv 12110192, $5.27 at Mouser) and three crimp tools we saw: Aptiv's at $259.73, Crimp Supply 37A11019 at $49.42, and S&G Tool Aid 18910 at $28.50. Both cheaper tools are sold for Metri-Pack 150 terminals and seals, and we have used neither. We did not check which wire size that housing's seals fit.

**On the $40 target: we did not hit it.** The transducer alone is $69.85. It is the only transducer whose thread, pressure rating, drinking-water approval and stock we could verify. Its connector fit is still unverified (below).

- **Budget path ($101.53 in total, fit not verified).** Replace items 3 and 4 ($75.19) with a DFRobot SEN0257 G1/4 sensor ($15.90), a Koolance ADT-N14M-G14F-SS G1/4-to-1/4 NPT adapter ($13.49) and an Adaptall SS9500-04 bonded seal ($4.54), as listed in `bom.csv`. The independent review read the Koolance drawing: its female G1/4 thread is only about 5-6 mm deep, while industrial G1/4 sensor threads are commonly 10-13 mm and DFRobot publishes no thread length. The sensor may bottom out before the seal is squeezed, and then the joint cannot seal. If you try it, do the dry-fit check in [install.md](docs/install.md) first, never pressurize a joint that fails it, and set the transducer range to 232.06 psi on the page. The DFRobot sensor comes with its own cable. We did not check its length or whether its jacket fits the PG-9 gland. If it is too short, extend it with items 13-15 the same way.
- **Generic 1/4 in NPT 0.5-4.5 V transducers** sell for about $15-20, but the stores we tried blocked automated checks, so no listing, thread, rating or material was verified.

**Plumbing and wiring details the vendor pages leave out.**

- **The transducer seals on its NPT thread.** Use PTFE tape and tighten "two to three turns from finger tight" (Honeywell MIP datasheet, N1 port). Hold the sensor by its 22 mm hex, never by the connector.
- **Honeywell's installation cautions** (MIP datasheet 32354483 Issue H, p. 4, "Caution: product misuse"; ignoring them "may result in product damage"). Four of them matter in a well room, and [install.md](docs/install.md) covers each one:
  - **Mount it vertical, port down.** The datasheet says to mount the transducer "in a vertical position with the process connection (pressure port) downward". It sits on top of the street tee, connector up. Never mount it sideways or hanging port-up.
  - **Sediment can clog the port.** The MIP is a dead-end device, and the datasheet asks for a filter upstream because particles "may clog the port or damage the diaphragm". The BOM has no such filter. On sandy, silty or iron-laden well water this is a real risk. A clogged port freezes the reading, and Tank Pulse can then show "No change seen" for up to about 11-24 h. Do the monthly tap test (install.md, section 7).
  - **Use a sealed connector.** The datasheet asks for "the proper mating electrical connector with a seal", because bad seals let water in and can short the pins. Item 4 is a sealed Metri-Pack 150 connector with its terminals and seals already fitted. Waytek's page does not say who assembles it. The three splices to the cable are sealed with adhesive-lined heat-shrink.
  - **Ground the housing.** The datasheet asks for the transducer housing to be grounded. Honeywell specifies an insulation resistance of over 100 MΩ at 1,000 V dc (datasheet p. 1 and Table 5). We read that as between the pins and the housing, so grounding the housing should not connect the logger's circuit to anything. In metal plumbing the housing touches the pipe through the threads, though PTFE tape can break that contact. In PEX, poly or a plastic tank tee it is not grounded at all. Tank Pulse has no grounding method of its own and never wires to the electrical system. Ask a licensed electrician whether and how to ground it.
- **The mating connector is the least certain part.** The MIP datasheet names the connector family (Metri-Pack 150; pin A ground, B +5 V, C signal) but no mating part. Three other sources point to item 4:
  - Honeywell's PX2 datasheet (50069942 Issue L, Table 6) gives the PX2's Metri-Pack 150 connector as Delphi 12078088 and its mating connector as **Delphi 12110192**.
  - Honeywell sells one mating cable, 3685301 (1 m), listed on Digi-Key for the MIP, MLH, PX2 and PX3 series alike. It costs $297.07, so it is not in the BOM.
  - Aptiv drawing 12078088, which Mouser links for 12110192, lists 12110192 and 12065287 (item 4) with the same connector body (12065286) and connector seal (12052893). They differ only in the cable seal fitted at the factory.

  Nobody has plugged item 4 into a MIP. Dry-fit it **before** you cut or splice anything.
- **The previous housing was probably the wrong one.** Aptiv's Metri-Pack 150 Sealed Series datasheet (CS-SP169-MP-EN0325) lists 12110293 among its inline connections, next to the 3-way inline male housing 12129615, and not among its device connections. An even earlier BOM listed Aptiv 12124075-L, an unsealed 150.2 terminal ("Seal(s): NONE" in all 41 of its crimp applications).
- **The cable is item 13.** Alpha Wire 2423C has black, red and white 18 AWG conductors: black = pin A ground, red = pin B +5 V, white = pin C signal. Honeywell uses the same colours on its own MIP cable harness (MIP datasheet, Figure 9). Its jacket is 5.44 mm nominal and 5.69 mm at most (Alpha Wire specification), inside the PG-9 gland's 4.0-6.4 mm. It is PVC, rated -20 to 75 °C, and **not a wet-location cord**: keep it off the floor and out of standing water. Tank Pulse does not use its foil shield or drain wire.
- **All three pigtail leads are black.** Tag them A, B and C before you splice (install.md, section 3).
- **The screw terminals have a 3.5 mm pitch.** Adafruit's page says they do not fit 2.54 mm holes but fit most perf-board when rotated diagonally, so mount them diagonally on the Perma-Proto.

**Drinking-water note.** Honeywell's MIP datasheet (32354483 Issue H) lists "Drinking water approval: NSF/ANSI/CAN 61". Its wetted parts are a 304L stainless port and a 316L diaphragm. We did not look the exact part number up in NSF's own listings. The street tee is sold as lead-free forged brass, but its page states no NSF/ANSI 61 or 372 mark. Use PTFE tape rated for potable water. The budget-path sensor and bonded seal state no drinking-water certification at all.

## Wiring

All logic is 3.3 V, and the ADS1115 is powered from 3.3 V. The sensor gets 5 V straight from USB (the MIP is rated for 4.75-5.25 V). Two matched 10k/10k dividers bring the sensor signal and the 5 V rail into ADS1115 A0 and A1 (at most about 2.63 V, under the chip's 3.6 V input limit). I2C runs at 100 kHz on XIAO D4/D5 (GPIO6/7) at address 0x48, and the strapping pins are left unused.

The pin-to-pin table and the datasheet checks are in [docs/wiring.md](docs/wiring.md). The power budget is in [docs/power-budget.md](docs/power-budget.md): about 0.5-0.65 W from USB, roughly 2-2.5 days on a 10,000 mAh power bank (estimates, not measured).

## Quickstart

You need [uv](https://docs.astral.sh/uv/) (for `uvx`), Node 22 and Python 3 (for the scripts in `tools/`). No hardware is needed for the first three steps.

```sh
# 1. Host tests: firmware logic replayed against synthetic wells (about 2 minutes)
uvx --from platformio pio test -e native

# 2. Web page logic tests; BOM arithmetic and part-fit checks (and their review regression tests); install-guide checks
node --test web/test/page.test.mjs
python3 tools/check_bom.py
python3 -m unittest discover -s tools
python3 tools/check_docs.py

# 3. Compile the firmware for the board, and export the enclosure STLs to cad/out/ (prints fit clearances)
uvx --from platformio pio run -e xiao_esp32c3
uvx --python 3.12 --from cadquery==2.5.2 python cad/export.py

# 4. With a XIAO ESP32-C3 plugged in: flash it, then read the Wi-Fi name and password
uvx --from platformio pio run -e xiao_esp32c3 -t upload
uvx --from platformio pio device monitor
```

Then follow [docs/install.md](docs/install.md) (safety first) and [docs/calibration.md](docs/calibration.md).

## Safety in one paragraph

- **Observe only:** no relay, no wiring to the 240 V pump circuit, the control box or the pressure switch.
- **Power:** a certified 5 V USB adapter on a GFCI outlet above flood level.
- **Fitting the tee:** this is work on a pressurized system. Switch the pump breaker off, drain to 0 psi, use parts rated for at least 1.5x the relief-valve setting, and leak-check. The transducer stands vertical with its port pointing down (Honeywell's caution). **Call a plumber or a licensed pump contractor if unsure.**
- **Grounding:** if the transducer housing needs a ground (plastic plumbing), a licensed electrician decides how. Never run a wire from Tank Pulse to the pump circuit, the control box, the pressure switch or the panel.
- **Waterlogged tank:** never add air to a tank that Tank Pulse flags as waterlogged. AMTROL warns that such a tank may be corroded inside and can rupture.

## Honest limitations

- **Untested.** Nobody has built it or run it on a real well. Every threshold was tuned on synthetic traces only and may be wrong for your well.
- **A stuck pressure switch is caught only if pressure goes more than 3 psi past the cut-out.** Tank Pulse cannot hear the pump; it infers it from pressure. If the switch sticks closed and the pump's shut-off pressure is within about 3 psi of the cut-out, pressure just sits at cut-out like a quiet house. Then only `sawtooth_lost` (after several water draws) or `no_cycles` (after the no-start window, up to 24 h) flags it. Before any cut-out has been learned (the first few cycles after install), only `high_pressure` above 85 psi and `no_cycles` apply.
- **A blocked gauge port shows as "no change" for a while.** The frozen reading looks like a quiet house until the no-start window passes: 1.5x the longest gap between starts seen while learning, at least 6 h and at most 24 h. Sediment is the likely cause on well water, and the design has no filter in front of the transducer, although Honeywell's datasheet asks for one. Mounting the transducer vertical with its port down ([install.md](docs/install.md), section 4) lowers the risk but does not remove it. Only the monthly tap test (install.md, section 7) catches a blockage sooner.
- **The transducer housing may not be grounded.** Honeywell asks for a grounded housing. In PEX, poly or a plastic tank tee it is not, and Tank Pulse has no grounding method of its own. What that risks is damage to the sensor; Honeywell does not say how likely it is. A damaged sensor that drives its fault levels reads `UNKNOWN` or `CHECK`, but one that drifts can read wrong without any fault. The tap test and the yearly re-zero are the only checks for that.
- **The connector and the splices are untested.** Item 4 comes with its terminals crimped and its seals fitted, but nobody has plugged one into a MIP. Nobody has made the three soldered, heat-shrunk splices to the cable on a real build either. A wet connector or splice that shorts the signal to ground reads `UNKNOWN`; one that shorts it to +5 V reads `CHECK`. Partial leakage only shifts the reading. In the simulation, a leak that pulled the signal 7 % low (about 4-5 psi) read `CHECK` within 2 h. A leak that pulled it 2 % low (about 1.3 psi) still showed "no change seen" at every hourly check for 48 h (`test_faults`). The monthly tap test is the check for that.
- **Storage start-up is tested on the host, not on a board.** An earlier version could never open its flash on the real board: the storage objects were built before the partition was found, and they refused every write from then on (it failed safe, as a permanent `CHECK: Storage error`). The fix checks the flash on every call, and `test_boot_storage` replays the board's start-up order. Nobody has run it on a XIAO yet.
- **Flash timing is simulated.** The storage layout bounds each write to one sector erase, and the tests replay that with the worst-case datasheet erase time of a common SPI flash (Winbond W25Q128JV: 400 ms). The XIAO's actual flash part was not checked, and nothing was measured on a board.
- **Enclosure fit is unverified.** The box has a 30 mm bay for the USB-C plug and the gland nut, but nobody has printed it. Test-fit before soldering.
- **The supply check depends on resistor matching.** With the ±5 % BOM resistors and the 5.25 V adapter, R3/R4 can read up to about 5.51 V, just over the 5.50 V limit, and the page then stays `UNKNOWN` (it fails safe). Compare the page's supply reading with a multimeter (install step 1); 1 % resistors avoid it. The MIP itself is rated for 5.0 V ±0.25 V, and the BOM adapter is designed for 5.25 V, the top of that range.
- **The transducer is sealed gauge.** Honeywell references it to one standard atmosphere (14.7 psia), so at altitude it reads low until zeroed: about 2.5 psi low at 1,500 m. The zero step in [calibration.md](docs/calibration.md) removes that; weather moves it by a few tenths of a psi.
- **Over-range reads `CHECK`.** A reading past the top of the sensor's range is either a failed sensor or real over-pressure, so it is never just `UNKNOWN`. The finding tells the owner to look at the tank gauge and switch the breaker off if the pressure is really high.
- **The flatline check is untested on real hardware.** It treats 120 s of identical raw ADC counts as a stuck reading. An unusually quiet sensor could trip it at night; that reads `UNKNOWN` and restarts the 24 h clock (fails safe). Please report it if it happens.
- **Refill rate is not pump flow.** It also depends on the tank's air charge. A waterlogged tank refills faster, which can hide a weakening pump. Tank Pulse flags the waterlogged pattern separately, but **a tank failing and a pump weakening at the same time can cancel out**.
- **"Clean" (no-draw) refills may be rarer in real houses than in the simulation.** If fewer than 10 occur in 3 days, the trend checks say `incomplete`, and the best state is not shown.
- **The baseline is whatever the well did while learning.** If the tank was already waterlogged at install, only the absolute checks (starts per day, one-minute minimum run) can flag it.
- **Transducer drift.** Zero drift over the years needs a yearly re-zero with the system drained. Drift of more than 3 psi shows up as `setpoints_moved`.
- **Thresholds.** The start limits come from Franklin's table for *submersible encapsulated motors*. Jet pumps and other makers need "Custom" values from their manuals. Franklin's minimum time between starts for its larger motors is not implemented: check your motor's manual. The 30-minute long-run, 20 % refill-decline, 0.6x/1.5x waterlogged, ±3 psi setpoint, 3 psi above-cut-out and 1.5x no-start thresholds are Tank Pulse heuristics, not published standards.
- **Power cuts.** The 24 h clock restarts after a power cut, and the partial day in progress is lost from the day table (its cycles are kept).
- **The connector fit is unverified** (see the BOM notes). Honeywell names Delphi 12110192 as the mate in its PX2 datasheet, not in the MIP's, and item 4 is a sibling part on Aptiv's drawing. Dry-fit item 4 on the transducer before you cut or splice anything.
- **The cable is not a wet-location cord.** Alpha Wire 2423C is PVC, rated -20 to 75 °C (UL AWM 2093 and CMG). It suits a damp well room when it is kept off the floor. It does not suit a cable lying in water, or a well house that freezes. A wet-location cord such as 18/3 SJOOW is about 7-8 mm across and needs a larger gland than the PG-9 and a bigger hole in `cad/enclosure.py`. We have not designed or checked that.
- **Security.** The Wi-Fi access point is WPA2 with a password generated on the device after the radio starts (so the hardware random source is active). Anyone who has the password can change settings. Settings changes must carry a header that only the device's own page sends, so another web page open on the same phone cannot post to it. There is no internet connection.
- **Storage format.** The first start with this firmware erases the history area (about 4.5 s) and the page says so. A power cut during a write costs at most that one record.

### Not covered yet

- slow-leak detection with no water use;
- jet-pump-specific limits;
- galvanized or air-volume-control tanks, multiple tanks, and switch differentials under 10 psi;
- an ESPHome external component (so Home Assistant users can reuse the cycle detector);
- a status LED;
- battery or solar power;
- outreach to real installers for threshold review.

## How it differs from what exists

- **The [Home Assistant guide](https://community.home-assistant.io/t/house-well-pump-health-monitoring-via-power-and-pressure/1018860)** is free and already monitors run time, short cycling and leaks. It needs Home Assistant, a current clamp inside the electrical panel and YAML skills. Tank Pulse is one low-voltage board with its own page. It reads pressure only, tracks a baseline for your own well, refuses to judge constant-pressure systems, and turns stale data into `UNKNOWN`.
- **[wellmon](https://github.com/galets/wellmon)** (MIT) streams raw tank pressure into Home Assistant. It does not detect cycles, and it has no unknown-state handling. Tank Pulse's wiring and cycle detector could be contributed back to it.
- **Commercial pump controllers and leak-protection kits** act on the pump (shut it off). Tank Pulse never does.

## Repository layout

```
lib/tankpulse/   firmware logic (pure C++, host-tested): transducer model, cycle detector, rules, raw-flash record log and device storage layout, JSON/CSV
src/main.cpp     board glue: ADS1115 over I2C, raw flash partition, Wi-Fi access point, web server
web/index.html   the page served by the board (embedded in the firmware); web/test/ tests its banner logic
lib/wellsim/     synthetic well (tank, pump, switch, relief valve, household, flash timing) used only by tests
test/            PlatformIO native tests: core, detector, scenarios, red-team, faults (review repros), storage, boot_storage (board start-up order)
hardware/        bom.csv, tools.csv (the one tool you may need to buy), wiring.svg
cad/             CadQuery enclosure source and STL export script
docs/            install, wiring, calibration, rules and sources, power budget, well passport
tools/           check_bom.py (BOM arithmetic, README total, runs check_fit.py), check_fit.py (mating connector, cable vs gland, tool prices, first-build cost),
                 check_docs.py (install cautions, connector and splice steps), test_*.py (the reviews' cases)
```

## Feedback wanted

Please open an issue, especially if you build it or use it on a real well:

- **Build report** (issue template): what you built, what worked, and what broke.
- **Real traces:** a `cycles.csv` or `days.csv` from your well, with your switch settings, tank size and motor size. Real data is how the thresholds get fixed.
- **Contractors:** which numbers you would trust, and what would make a logged history useful before a pull.
- **Wrong or unavailable parts,** datasheet mistakes, or anything unsafe.

Built with AI agents (Claude Code) as part of the larcx-idea open-source factory. Reviewed by an independent agent before release; please report anything wrong.

## License

MIT, copyright larcx-idea contributors. Covers the code, firmware, CAD source and design files. See [LICENSE](LICENSE).
