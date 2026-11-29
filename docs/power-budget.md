# Power budget

**Status: untested design.** These are estimates from datasheets, not measurements. Nobody has measured a built unit.

Tank Pulse is meant to run from a certified 5 V USB adapter on a GFCI outlet. It is not designed for batteries. A USB power bank works as a stopgap; the numbers are below.

## Assumptions

| Load | Current at 5 V | Basis |
|------|----------------|-------|
| ESP32-C3 with the Wi-Fi access point always on | about 95-120 mA average | The radio spends most of its time receiving: 84 mA RX at 3.3 V (ESP32-C3 datasheet v2.5, Table 5-7), plus CPU and beacon transmissions. The XIAO's regulator is linear, so the input current is about equal to the output current. The Seeed wiki lists 75 mA for "Wi-Fi active". The independent review estimated that a SoftAP ESP32-C3 can average 100-120 mA, so the range runs up to that. |
| Wi-Fi transmit peaks | up to 335 mA for milliseconds | ESP32-C3 datasheet Table 5-7 (802.11b at 21 dBm). This sets the adapter and fuse sizing, not the average. |
| Pressure transducer | 6.5 mA ±1 mA | Honeywell MIP Series datasheet 32354483 Issue H, Table 2 (ratiometric) |
| ADS1115 | 0.2 mA (at 3.3 V) | TI SBAS444E: 150 µA typical, 200 µA max while converting |
| Two 10k + 10k dividers | 0.5 mA | 5 V / 20 kΩ = 0.25 mA each |
| **Total (average)** | **about 100-130 mA, i.e. 0.5-0.65 W** | |

## Results

- **Energy:** 0.5-0.65 W × 8,760 h ≈ **4.4-5.7 kWh per year**, about $0.66-0.85 a year at $0.15/kWh.
- **Adapter sizing:** a 1 A adapter has about 3× headroom over the transmit peaks. The XIAO's 500 mA input fuse and 700 mA regulator (schematic) also cover them.
- **Battery (USB power bank, stopgap only):**
  - A 10,000 mAh bank stores 37 Wh at 3.7 V.
  - About 85 % reaches the USB output, so roughly 31 Wh.
  - 31 Wh / 0.5-0.65 W ≈ **48-62 hours, about 2-2.5 days.**
  - Some power banks switch off at low loads; at 100 mA most stay on, but check yours.
- **Solar:** not covered. A 0.5-0.65 W continuous load needs roughly a 10 W panel plus a battery and charge controller, so it is out of scope for v0.

## What happens when power is lost

- The logger stops. Nothing is recorded during the outage.
- On restart:
  - the cycle log and day summaries are read back from flash (a record being written at the moment of the cut is lost; the next one goes to a fresh slot);
  - the baseline and settings come back from NVS;
  - the 24 h clock starts again, so the best state cannot return until 24 h of new, unbroken data exist.
- The partial day in progress at the moment of the outage is lost from the day table. Its individual cycles are already in the cycle log.

To keep monitoring through outages, plug the adapter into a small UPS. That is outside this design.
