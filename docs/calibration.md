# Calibration and sanity checks

**Status: untested design.** Not engineering advice.

Trend checks compare the well with its own baseline, so they work even if the absolute psi is a little off. Calibration matters for the absolute numbers you read on the page, for the low and high pressure checks, and for the setpoint-drift check over the years.

Any calibration change starts a new baseline (7+ days of learning). That is deliberate: comparing new numbers with an old baseline would invent a change.

## 1. Zero: with the system drained

Do this at install time while the system is already drained, and again about once a year. Transducer zero drifts with time, and a drift of more than 3 psi shows up as a "cut-in/cut-out moved" check.

1. Switch the pump breaker **off**.
2. Open a faucet until the tank gauge reads **0 psi** and water stops flowing. Leave the faucet open.
3. On the page, open **Calibration and baseline**, tick "The pump breaker is off and the system is drained to 0 psi", and press **Set zero**.
4. The logger refuses the zero if:
   - it has not had 10 s of steady, valid readings;
   - the reading moved by more than 0.3 psi (standard deviation) over those 10 s;
   - the sensor reads more than about 0.03 of its 0-5 V ratio away from the nominal 0.5 V point. That is about 5.6 psi for the 150 psi BOM sensor and about 8.7 psi for the 232 psi DFRobot sensor. Such a reading does not look like 0 psi, so the system is probably not drained.

   The BOM sensor is sealed gauge: Honeywell references it to one standard atmosphere (14.7 psia), so with the system drained it reads a little below 0 at altitude (about 2.5 psi low at 1,500 m). Zeroing removes that offset. Weather moves it by a few tenths of a psi.
5. Close the faucet, switch the breaker on, and leak-check.

## 2. Span: against the tank gauge

1. Let the pump reach cut-out, then let the pressure settle with no water running.
2. Read the tank gauge carefully, straight on.
3. Enter that reading under "Tank gauge reading now" and press **Match the gauge**.
4. The logger refuses if:
   - the sensor was not zeroed first;
   - the reading is not steady;
   - the pressure is under 5 psi;
   - the gauge and the sensor differ by more than 25 %. That usually means the transducer range setting is wrong: 150 for the BOM's Honeywell MIPAN1XX150PSAAX (the default), 232.06 for the DFRobot SEN0257.

A typical tank gauge is itself only accurate to a few percent of its scale, so the span is only as good as the gauge. For a better span, borrow a test gauge with a known accuracy and fit it in place of the tank gauge.

## 3. Sanity checks you can repeat any time

| Check | Expected | If not |
|-------|----------|--------|
| Page "Tank pressure" vs the tank gauge, at rest | Within about 2 psi after calibration | Recalibrate; check the transducer range setting |
| "Learned cut-in / cut-out" vs the pressure switch setting (e.g. 40/60) | Within about 2 psi | Re-zero; the switch may also be out of adjustment |
| Unplug the transducer signal wire | `UNKNOWN` on the device within 1 s; the page polls every 5 s, so allow up to about 5 s. Pressure shows `-` | Wiring fault: do not trust the logger until fixed |
| Unplug the logger's USB | Page shows `UNKNOWN: lost contact` within about 15 s | Page fault: report it |
| `/api/status` → `live.supply_v` | Within about 0.1 V of your multimeter reading at the XIAO 5V pin, which should be 4.75-5.30 V (install step 1) | Reading differs from the multimeter: replace R3/R4 with 1 % resistors. Multimeter outside 4.75-5.30 V: replace the USB adapter or cable |
| Run a faucet until the pump starts, then close it | One new row in `cycles.csv` with cut-in and cut-out close to your switch settings | Check the transducer is not valved off; open an issue with the CSV |

## Why the dividers need matching, and why calibration fixes it

The firmware divides the sensor channel by the supply channel. With two identical 10k/10k dividers the division ratios cancel. With ±5 % resistors they can differ by up to about 10 %, which shows up as:

- a gain error on the ratio;
- after zeroing, a pure span error.

The span step removes it. ±1 % resistors keep the uncalibrated error near 2 %.
