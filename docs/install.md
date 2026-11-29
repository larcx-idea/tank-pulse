# Build and install guide

**Status: untested design.** Nobody has built this yet. Build it at your own risk and please report what happened in an issue (use the "Build report" template).

Not engineering advice. A licensed pump contractor or plumber diagnoses and repairs well systems.

## Safety first (read all of this)

- **Observe only.** Tank Pulse never controls anything: there is no relay, no wiring to the pump's 240 V circuit, the control box, the breaker or the pressure switch, and nothing in this repo should be wired to them. Do not add any.
- **Low voltage only.** Power comes from a certified (UL/ETL/CE-listed) 5 V USB adapter plugged into a **GFCI-protected outlet** mounted **above any flood level**. Well rooms and pump houses get wet. Mount the enclosure on a wall or stud above flood level with the cable gland pointing down, and give both cables a drip loop.
- **Fitting the tee is work on a pressurized system.**
  1. Switch the pump's breaker **off**, and leave it off until you have leak-checked.
  2. Open a faucet (an outdoor hose bib is easiest) and drain until the tank gauge reads **0 psi** and the water stops.
  3. Only then unscrew the gauge.
  4. If you are not comfortable doing this, or anything is corroded, seized or leaking, stop and **call a plumber or a licensed pump contractor**.
- **Pressure rating.** The transducer and every fitting must be rated for at least **1.5 times your relief-valve setting**. Read the relief-valve tag; tank-tee relief valves are commonly 75 or 100 psi. The BOM parts are rated as follows:
  - Honeywell MIPAN1XX150PSAAX: measures 0-150 psi; over-pressure 348 psi and burst 3000 psi (Honeywell MIP Series datasheet 32354483 Issue H, Table 6). With a 100 psi relief valve, 150 psi is exactly 1.5 times; with a higher relief setting, choose a higher-range MIP and set its range on the page.
  - Midland street tee: no rating published; brass pipe fittings of this type are commonly rated far higher, but check the part you buy.
  - Budget path only: DFRobot SEN0257 normal operation up to 2.0 MPa (290 psi); Koolance adapter 213 psi at 25 °C; Adaptall bonded seal not rated on the seller's page.
- **Drinking water.** The tee and the transducer sit in your drinking-water line, like the gauge they share the port with.
  - US law (Safe Drinking Water Act) limits "lead free" plumbing to a weighted average of 0.25 % lead. Use lead-free brass only (the BOM tee is sold as lead-free forged brass).
  - **The BOM transducer:** Honeywell's MIP datasheet lists "Drinking water approval: NSF/ANSI/CAN 61"; its wetted parts are a 304L stainless port and a 316L diaphragm. We did not check NSF's own listings for this exact part number.
  - **The street tee** is sold as lead-free, but its page states no NSF/ANSI 61 or 372 mark. Use PTFE tape rated for potable water.
  - **The budget path** (DFRobot sensor, Koolance adapter, bonded seal) states no drinking-water certification, and DFRobot does not publish the sensor's wetted materials. Fitting uncertified parts to a drinking-water line is your decision; ask your plumber if unsure.
- **Do not add air to the pressure tank yourself if Tank Pulse shows a waterlogged-tank signature.** AMTROL's tank manual warns that a tank whose cycle time has dropped may be corroded inside and can rupture if re-pressurized (AMTROL Well-X-Trol Installation & Operation Instructions, Part # 9015-868, 06/19). Have a licensed pump contractor check it.
- **Thermal and freezing.** Do not install where the pipes can freeze. The MIP is rated -40 to 125 °C, but the pipes, the tee and the printed enclosure are not, and the BOM cable is rated only down to -20 °C.
- **Honeywell's own installation cautions for the transducer.** The MIP datasheet (32354483 Issue H, p. 4, "Caution: product misuse") lists them and says "Failure to comply with these instructions may result in product damage". The ones that matter here:
  - mount it vertical with the pressure port down (section 4);
  - keep particles out, because it is a dead-end device (section 4);
  - use a mating connector with seals (section 3);
  - ground the housing (section 4);
  - use the wrench and tightening guidance (section 4).
- **Grounding is an electrician's call.** Honeywell asks for the transducer housing to be grounded. Never run a wire from Tank Pulse, or from the transducer, to the pump circuit, the control box, the pressure switch or the electrical panel. If the housing needs a ground (section 4 explains when), a licensed electrician decides how.

## Tools

- Two adjustable wrenches (one to hold the tank tee, one to turn).
- PTFE thread tape rated for potable water.
- A soldering iron, solder, wire strippers and a small screwdriver.
- A multimeter with a continuity beeper (for the bench checks and for tagging the pigtail's leads).
- A heat gun, for the adhesive-lined heat-shrink on the cable splices. If you need to buy one, [hardware/tools.csv](../hardware/tools.csv) has the cheapest we saw ($42.49). A lighter can work, but it easily scorches the tubing.
- No crimp tool: the BOM pigtail (item 4) comes with its terminals crimped and its seals fitted.
- A computer with [uv](https://docs.astral.sh/uv/) installed (for `uvx`) and a USB-C data cable.
- A phone or laptop with Wi-Fi to open the page.

## 1. Build the electronics (bench, nothing plumbed yet)

1. Solder headers to the XIAO ESP32-C3 (or buy the pre-soldered version) and to the ADS1115 board.
2. Place both on the Perma-Proto half board.
   - The enclosure has an empty 30 mm bay at its bottom end for the USB-C plug and the cable gland's nut. Put the XIAO at the board's edge that faces the bay, with its USB-C port pointing into the bay, on the same side as the notch in the rim.
   - Follow the [pin-to-pin table](wiring.md).
   - **Test-fit first.** Nobody has printed the enclosure yet. Before soldering, set the board on its standoffs, plug in the USB-C cable and route it to the notch, and fit the gland. If anything collides, change `cad/enclosure.py` (the parameters are at the top) and report it in an issue.
3. Fit R1-R4 and C1-C2 as in the table. Keep the two dividers next to each other (they should match).
4. Solder the 3-pin terminal block for the transducer wires: +5 V, GND and signal. Its pins are 3.5 mm apart, so they do not drop into the board's 2.54 mm holes in a straight line: Adafruit's page says they fit most perf-board when **rotated diagonally**. Do that, or solder the wires straight to the board.
5. Before connecting the transducer, plug the board into your computer and check with a multimeter:
   - **XIAO 5V to GND:** 4.75-5.30 V. (USB supplies are 4.75-5.25 V nominal and the BOM adapter is designed for 5.25 V. The MIP transducer is rated for 4.75-5.25 V; a reading a little above that is not dangerous for it, but replace an adapter that reads more than 5.30 V.)
   - **XIAO 3V3 to GND:** 3.2-3.4 V.
   - **ADS1115 A1 to GND:** half the 5 V reading (2.4-2.6 V).
   - **ADS1115 A0 to GND:** about 0 V with no transducer connected.
   - **ADS1115 SDA and SCL:** about 3.3 V at idle. **Never 5 V.**

   Write down the 5V reading. Once the firmware runs, the page shows "5 V supply (as measured)". If that differs from your multimeter by more than about 0.1 V, the R3/R4 divider is mismatched (the BOM resistors are ±5 %). The page may then show `UNKNOWN` with a supply-out-of-range message (the firmware accepts 4.50-5.50 V as measured) even though the supply is fine. Replace R3 and R4 with 1 % resistors.

## 2. Flash the firmware

From the repo root:

```sh
uvx --from platformio pio run -e xiao_esp32c3 -t upload
uvx --from platformio pio device monitor
```

The serial monitor prints a line like

```
[tank-pulse] Wi-Fi network: TankPulse-1A2B  password: k7m...  page: http://192.168.4.1/
```

Write the network name and password on your well passport (`docs/well-passport.md`). The password is generated on the board the first time it starts and is kept across restarts. It is printed again every minute for the first 10 minutes after each start.

If the upload fails, hold the XIAO's BOOT button while plugging in the USB cable, then release it and retry (Seeed wiki, Troubleshooting).

## 3. Bench sanity checks (sensor connected, not plumbed)

1. Make the sensor cable from the pigtail (BOM item 4), the cable (item 13) and the two sizes of adhesive-lined heat-shrink (items 14 and 15). Nothing is crimped: the pigtail comes with its terminals crimped and its seals fitted.
   - **Why the seals matter.** Honeywell's datasheet asks for "the proper mating electrical connector with a seal". It warns that "improper or damaged seals can compromise ingress protection, leading to short circuits". Well rooms are damp. Do not pull hard on the pigtail's leads, and do not cut or push anything into the back of its connector.
   - **Dry-fit first.** Push the pigtail's connector (Aptiv 12065287) onto the transducer's connector until it latches, then unlatch it and pull it off. The MIP datasheet names no mating part. Honeywell's PX2 datasheet (50069942 Issue L, Table 6) names Delphi 12110192 for the same Metri-Pack 150 connector. Aptiv's drawing 12078088 shows the pigtail with the same connector body and seal as 12110192. Nobody has tried it on a MIP, so this is the check. If it does not latch, stop: do not cut anything, and report it in an issue.
   - **Tag the three leads before you cut anything.** All three pigtail leads are black. Honeywell's pinout is pin A = ground, pin B = +5 V, pin C = signal (MIP datasheet, Figure 7). Set the multimeter to continuity. Hold one probe on a lead's bare end, and rest the other probe's tip on the terminal at the front of each cavity. Do not push it in, because that can spread the contact. Mark each lead A, B or C with a piece of tape.
     - If you mix two leads up, the bench check below shows a wrong reading. Honeywell specifies the MIP for ±40 V reverse voltage and short-circuit protection (datasheet Table 2), so a mix-up should not damage it. Redo the splices before going further.
   - **Splice the leads to the cable.** Leave the pigtail's leads at least 15 cm long, so the splices sit in the cable run and not against the transducer.
     1. Cut about 150 mm of the 3/8 in tubing (item 15) and slide it onto the cable. Cut three pieces of about 40 mm from the 3/16 in tubing (item 14) and slide one onto each pigtail lead. Do this now: you cannot fit them after soldering.
     2. Strip the cable's outer jacket back about 120 mm. Cut the foil shield and the bare drain wire off flush with the jacket; Tank Pulse does not use them.
     3. Cut the pigtail's three leads to three lengths about 40 mm apart, and the cable's three wires the other way round (longest cable wire to the shortest lead), so the finished splices sit side by side, not on top of each other. Join A to the cable's black wire, B to red and C to white. Those are the cable's colours (Alpha Wire 2423C specification), and Honeywell uses the same colours on its own MIP cable (MIP datasheet, Figure 9).
     4. Strip about 12 mm from each end. Twist each pair together in line, and solder it.
     5. Slide a 3/16 in sleeve over each joint, centred, and shrink it with the heat gun until a little adhesive shows at both ends.
     6. Slide the 3/8 in sleeve over the whole splice area, so that it covers at least 20 mm of the cable's jacket and at least 20 mm of the pigtail's leads. Shrink it the same way.
   - Pull gently on each wire. Nothing should move. If a sleeve is split, or shows no adhesive at an end, cut it off and redo that splice.
   - At the other end, pass the cable through the PG-9 gland. The cable is 5.4-5.7 mm across, and the gland takes 4.0-6.4 mm. Strip the jacket, cut the foil and drain wire off flush, and land the wires on the terminal block: red to +5 V, black to GND, white to signal.
2. Connect the transducer. Leave its port open to the air.
3. Join the TankPulse Wi-Fi network and open `http://192.168.4.1/`. Expect:
   - **State:** `LEARNING`, or `CHECK` after 2 minutes, because a dry sensor reads near 0 psi, which is below the 20 psi low-pressure line. Both are correct. It must **not** show "No change seen".
   - **Tank pressure:** within a few psi of 0. The sensor is sealed gauge (referenced to sea-level air pressure), so at altitude it reads a little low until you zero it: about 2.5 psi low at 1,500 m.
   - **Sensor:** `reading`.
4. Loosen the terminal block's signal screw and pull out the white signal wire. The device switches to `UNKNOWN` within a second; the page polls every 5 s, so allow up to about 5 s. It must show `UNKNOWN` with "sensor unplugged, a wire is broken, or the sensor is signalling a fault", and the pressure must turn to `-`. Put the wire back and tighten the screw.
5. Unplug the USB cable. The page must show `UNKNOWN: lost contact with the logger` within about 15 s.

If any of these behaves differently, stop and open an issue: the design or your build has a problem.

## 4. Plumb it in

**The transducer must stand vertical, with its pressure port pointing down.** It sits on top of the street tee with the connector up. Never mount it sideways, and never let it hang below the tee with the port facing up. Honeywell's MIP datasheet (32354483 Issue H, p. 4, "Caution: product misuse") asks for the transducer to be "mounted in a vertical position with the process connection (pressure port) downward" so particles do not settle in it. The MIP is a dead-end device: water does not flow through it. Sediment that falls into an upward- or sideways-facing port stays there, and the datasheet warns that "particulate accumulation may clog the port or damage the diaphragm".

**Sediment and well water.** The same caution asks for "filters ... upstream of the transducers" to keep particles out. Tank Pulse's plumbing has no filter in front of the transducer, and we did not choose or verify one. A sediment filter protects the gauge port only if it sits between the well and the tank tee, so check where yours is.

- If your water carries sand, silt, iron or manganese (grit in the toilet tank, orange or black staining), a clogged port is a real risk. Ask your pump contractor whether a filter can go in front of the transducer.
- Honeywell also asks that the water not leave a residue when it dries, because residue inside the transducer "may affect its output". Hard-water scale is that kind of residue.
- **A clogged port freezes the reading.** Tank Pulse then sees what looks like a quiet house and can show "No change seen" for up to about 11-24 h before `no_cycles` flags it ([README](../README.md), Honest limitations). Do the monthly tap test (section 7), because it catches that.

1. Breaker **off**, faucet open, tank gauge at **0 psi** (see Safety).
2. Unscrew the existing gauge from the tank tee's 1/4 in gauge port. Note which way the port faces: sideways, up or down. Check there is room above it for the transducer, its connector and the cable's bend.
3. Wrap PTFE tape rated for potable water (3-4 turns, clockwise looking at the thread end) on every tapered (NPT) male thread:
   - the street tee's male thread;
   - the gauge's thread;
   - the transducer's 1/4-18 NPT thread.
4. Screw the lead-free street tee into the gauge port so that **one of its two female outlets ends up facing straight up**. The transducer goes in that outlet and the gauge in the other.
   - **Gauge port faces sideways:** tighten the street tee until its side branch points straight up. The transducer goes in the side branch and the gauge in the end outlet.
   - **Gauge port faces up:** the street tee's end outlet faces up. The transducer goes there and the gauge in the side branch.
   - **Gauge port faces down, or no outlet ends up facing straight up:** stop. Do not mount the transducer sideways or port-up instead. The fix needs a fitting that is not in the BOM, and we have not chosen one. Ask a plumber or pump contractor.
   - Tapered threads seal only within a range of turns, so you cannot stop at any angle you like. Do not back the tee off to line it up, because that can open a leak path. If it goes past straight up, take it out, re-tape it and start again. If it will not come out right, ask a plumber.
   - Hold the tank tee with one wrench while turning with the other.
   - Turn the transducer only by its **22 mm hex**, with an open-ended wrench or a deep socket, never by the connector. Honeywell's datasheet gives "two to three turns from finger tight" for this NPT port. It also says torque depends on the mating material and the sealant, so treat that as a guide. Do not over-tighten into a plastic tank tee.
   - Check by eye that the transducer stands straight up.
5. **Grounding check.** Honeywell asks for the transducer housing to be "properly grounded". Honeywell specifies an insulation resistance of over 100 MΩ at 1,000 V dc (datasheet p. 1 and Table 5). We read that as between the pins and the housing, so grounding the housing should not connect Tank Pulse's circuit to anything.
   - **Metal pipe at the tank tee:** the housing touches the pipework through the brass threads, though PTFE tape can break that contact. Whether that counts as properly grounded depends on how your plumbing is bonded. A licensed electrician can tell you.
   - **PEX, poly or a plastic tank tee:** the housing is not grounded at all. Tank Pulse has no grounding method of its own. Ask a licensed electrician whether and how to ground it. Honeywell says an ungrounded housing risks damage to the transducer.
   - Either way, never run a wire to the pump circuit, the control box, the pressure switch or the panel yourself.
6. Plug the pigtail onto the transducer until the connector latches. The connector is on top. Bring the cable down from it in a loop so water drips off at the bottom of the loop, not into the connector. The loop's lowest point should be below both the connector and the splices. Keep the splices and the cable off the floor: the BOM cable is not a wet-location cord.
7. Close the faucet. Switch the breaker on and let the pump run to cut-out.
8. **Leak check:** dry every joint, wait 10 minutes and look again. Look again after the next few pump cycles. If anything weeps, switch the breaker off, drain to 0 psi and redo that joint.
9. Mount the enclosure above flood level, gland down. Route the transducer cable through the PG-9 gland and the USB cable through the notch under the lid. Leave drip loops in both.

**Budget path only (DFRobot SEN0257 with the Koolance adapter and bonded seal): dry-fit the sensor joint on the bench first.** The independent review found the Koolance adapter's female G1/4 thread is only about 5-6 mm deep, and DFRobot publishes no thread length.

The DFRobot sensor is a dead-end device too: mount it the same way, vertical with its port down.

1. The DFRobot sensor ships with a **G1/2-to-G1/4 connector already screwed on** (DFRobot's shipping list). Unscrew it with two wrenches to expose the sensor's own G1/4 thread.
2. Slide the bonded seal over the sensor's G1/4 thread, against the sensor's shoulder, and screw the sensor into the adapter **by hand**.
3. **If the thread bottoms out before the seal is pinched flat between the sensor's shoulder and the adapter's face, the joint cannot seal. Do not pressurize it.** Use the BOM transducer instead.
4. Do not tape the G1/4 (BSPP) thread: it is a parallel thread and the bonded seal does the sealing. Tape only the adapter's NPT thread.
5. The DFRobot cable ends in a 3-pin Gravity plug. Cut it off (or feed the cable through the PG-9 gland first) and land yellow (signal), red (+5 V) and black (GND) on the terminal block. Set the transducer range to 232.06 psi on the page.

## 5. Calibrate

Follow [calibration.md](calibration.md):

1. Zero the sensor with the system drained. You can do this during step 4, before closing the faucet, by connecting the logger first.
2. Match the span to the tank gauge.

Then set your motor size under **Settings** so the starts limit matches your motor (the motor or control-box label gives hp and phase).

## 6. What to expect

- **First day:** `LEARNING`, with "Only N h of continuous data".
- **After at least 7 days and 30 clean refills:** a baseline is set.
- **One day after that:** the best state the page can show is **"No change seen in the last N days"**. That is not an all-clear. It only means nothing measurable changed against your own well's baseline.
- **Restarts and gaps:** after a power cut or a sensor gap, the 24 h clock restarts.

- **Every month:** do the tap test (section 7). The page cannot tell a clogged port or a slowly drifting sensor from a quiet, healthy well.

Download the CSVs now and then (or before a contractor visit). The board keeps at least 8,192 cycle records (about 11 months at 25 cycles a day) and 512 day summaries. When it is full the oldest records are overwritten, and the page says how many.

The first start with this firmware erases the history area of the flash (a few seconds), and the page notes that history was formatted. Records go straight to flash in order, with no file system, so a write costs at most one 4 KB sector erase.

## 7. Monthly tap test

This takes about five minutes. It catches a clogged transducer port, a damp connector that has shifted the reading, and a sensor that has drifted. Tank Pulse cannot catch these quickly by itself, because each one can look like a quiet, healthy well for hours.

1. Open the page on your phone next to the tank gauge. Note both pressures. They should agree within a few psi.
2. Open a tap and leave it running. Within a minute or so, the page's pressure must fall along with the gauge (the page refreshes every 5 s).
3. When the gauge reaches cut-in, the pump starts. The page's pressure must turn and rise with the gauge.
4. Close the tap. Both should rise to cut-out and stop.

**If the page does not follow the gauge**, the transducer's port may be clogged or its reading has shifted. This is true even if the page says "No change seen". Switch the breaker off, drain to 0 psi and look at the transducer's port and the street tee for sediment, or ask your pump contractor. Then re-zero ([calibration.md](calibration.md)). **If neither the gauge nor the page moves** while water runs, the street tee itself may be blocked. Call your pump contractor.

## Enclosure

Print `cad/out/tank-pulse-box.stl` and `cad/out/tank-pulse-lid.stl`. Generate them with:

```sh
uvx --python 3.12 --from cadquery==2.5.2 python cad/export.py
```

- **Size:** the box is about 152 x 64 x 32 mm including the wall tabs, and the lid about 124 x 64 x 5 mm. Together they are about 82 cm³ of plastic (about 100 g).
- **Test-fit before soldering** (see step 1): the fit has not been checked on a print. `cad/export.py` prints the clearances it was designed to.
- **Material:** PETG is a better choice than PLA in a damp room.
- **Print settings:** 0.2 mm layers, 3 walls, no supports needed for the box.
- **Hardware:**
  - The board fastens with two M2.5 self-tapping screws into the standoffs.
  - The lid fastens with four M3 self-tapping screws.
  - Two wood screws (#8 or M4) go through the end tabs.
- **Drain hole:** a 2 mm hole in the bottom wall lets condensation out. Keep it clear.
