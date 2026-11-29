# Wiring

**Status: untested design.** Nobody has built this yet. These connections were checked against the datasheets listed at the bottom, not against a working unit.

![Wiring diagram](../hardware/wiring.svg)

Everything runs from the USB adapter. The only connection to the well system is the pressure transducer screwed into the tank tee. **Nothing connects to the pump's 240 V circuit, the control box, the breaker or the pressure switch, and there is no relay.**

## Pin-to-pin table

| # | From | To | Wire / part | Notes |
|---|------|----|-------------|-------|
| 1 | XIAO `3V3` | ADS1115 `VDD` (labelled `VIN` on the Adafruit board) | hookup wire | Powers the ADC at 3.3 V, so its I2C pull-ups (10 kΩ to VIN on the Adafruit board) pull to 3.3 V, which is safe for the ESP32-C3. |
| 2 | XIAO `GND` | ADS1115 `GND` | hookup wire | |
| 3 | XIAO `D4` (GPIO6, default SDA) | ADS1115 `SDA` | hookup wire | |
| 4 | XIAO `D5` (GPIO7, default SCL) | ADS1115 `SCL` | hookup wire | |
| 5 | ADS1115 `ADDR` | `GND` | hookup wire | Address 0x48. The firmware uses 0x48. |
| 6 | ADS1115 `A2`, `A3` | `GND` | hookup wire | Unused inputs tied low. |
| 7 | XIAO `5V` (USB VBUS) | transducer pin B (V+), red wire | terminal block | The 5 V pin is the USB bus voltage when the board runs from USB. The MIP is rated for 5.0 V ±0.25 V. |
| 8 | XIAO `GND` | transducer pin A (ground), black wire | terminal block | |
| 9 | transducer pin C (Vout), third wire | R1 10 kΩ, then ADS1115 `A0` | terminal block, perma-proto | |
| 10 | ADS1115 `A0` | R2 10 kΩ to `GND`, and C1 100 nF to `GND` | perma-proto | Halves the 0.5-4.5 V signal; C1 is a charge reservoir for the ADC's sampling input and a 0.5 ms low-pass filter. |
| 11 | XIAO `5V` | R3 10 kΩ, then ADS1115 `A1` | perma-proto | Lets the firmware measure the same 5 V that feeds the sensor. |
| 12 | ADS1115 `A1` | R4 10 kΩ to `GND`, and C2 100 nF to `GND` | perma-proto | Must match R1/R2 so the ratio cancels. The supply check (4.50-5.50 V) also reads this divider: with ±5 % parts a good 5.25 V supply can read up to about 5.51 V and show `UNKNOWN`. 1 % resistors avoid that; calibration fixes the pressure ratio either way. |
| - | ADS1115 `ALRT` | not connected | | The firmware polls the conversion-ready bit instead. |
| - | XIAO `D0`, `D8`, `D9` | not connected | | GPIO2, GPIO8 and GPIO9 are ESP32-C3 strapping pins; D9 is also the BOOT button. |

The transducer pins are Honeywell's Metri-Pack 150 pinout for the ratiometric MIP: **pin A = ground, pin B = V+, pin C = Vout** (MIP Series datasheet 32354483 Issue H, Figure 7). The BOM cable (Alpha Wire 2423C) has black, red and white wires: black = pin A ground, red = pin B +5 V, white = pin C signal. Honeywell uses the same colours on its own MIP cable harness (MIP datasheet, Figure 9). The BOM pigtail's three leads are all black, so tag them A, B and C before splicing (install step 3). The budget-path DFRobot SEN0257 uses yellow signal, red VCC and black GND. A generic transducer may use other colours, so check its label or listing.

The terminal block has a 3.5 mm pitch: rotate it diagonally to fit the board's 2.54 mm holes (Adafruit PID 725 page).

## Checks against the datasheets

| Check | Result | Source |
|-------|--------|--------|
| Mating connector | Not verified on a real MIP. The MIP datasheet names only the family (Metri-Pack 150). Honeywell's PX2 datasheet names Delphi 12110192 as the mate for the same connector, and Honeywell lists one mating cable (3685301/3685302) for the MIP, MLH, PX2 and PX3. Aptiv drawing 12078088 gives the BOM pigtail (12065287) the same connector body and seal as 12110192. | Honeywell PX2 datasheet 50069942 Issue L, Table 6; Aptiv drawing 12078088; Digi-Key 3685301 listing |
| Cable through the gland | Alpha Wire 2423C jacket: 5.44 mm nominal, 5.69 mm max. The Adafruit PG-9 gland takes 4.0-6.4 mm. | Alpha Wire 2423C specification; Adafruit PID 761 page |
| Logic level | ESP32-C3 GPIO input high is at most VDD + 0.3 V, so 3.3 V only. The ADS1115 runs at 3.3 V, so I2C never sees 5 V. | ESP32-C3 datasheet v2.5, Table 5-4; Adafruit ADS1115 guide (pull-ups to VIN) |
| ADS1115 supply | 2.0-5.5 V; 3.3 V is in range. | TI SBAS444E; Adafruit PID 1085 page |
| ADC input limit | Analog inputs must stay between GND - 0.3 V and VDD + 0.3 V = 3.6 V. With the 10k/10k dividers, A0 and A1 see at most half the 5 V rail: 2.63 V with the 5.25 V Adafruit adapter, and the sensor output cannot exceed its own supply. | TI SBAS444E, Absolute Maximum Ratings |
| ADC range setting | PGA ±4.096 V (125 µV per count). The input never exceeds VDD, as the datasheet requires. | TI SBAS444E, Table 7-1 |
| ADC loading | The divider's source impedance is 5 kΩ against a 6 MΩ common-mode input impedance (about 0.1 %), and it is the same on both channels, so it largely cancels in the ratio. C1/C2 hold the charge the switched-capacitor input draws. | TI SBAS444E, Electrical Characteristics |
| I2C address | ADDR to GND gives 1001000b = 0x48. | TI SBAS444E, Table 7-2 |
| I2C pins | D4 = GPIO6 = SDA, D5 = GPIO7 = SCL are the XIAO ESP32-C3 default I2C pins. | Seeed XIAO ESP32-C3 wiki, pin list |
| I2C speed | 100 kHz Standard-mode. With 10 kΩ pull-ups the rise time (about 0.85 × R × C) stays under Standard-mode's 1000 ns up to about 100 pF of bus capacitance; it is marginal for Fast-mode's 300 ns, so 400 kHz is not used. Two conversions per 100 ms need far less than 100 kHz. | NXP UM10204, I2C-bus specification: bus-line rise time t_r and the pull-up sizing rule R_p(max) = t_r / (0.8473 × C_b) (table and section numbers not re-checked: NXP's PDF link returned 404 on 2026-11-28) |
| Strapping pins | GPIO2, GPIO8 and GPIO9 are strapping pins and are left unconnected. GPIO6 and GPIO7 are not strapping pins. | ESP32-C3 datasheet v2.5, section 3; Seeed wiki |
| Input-only pins | The ESP32-C3 has none (unlike the original ESP32), so none apply. | ESP32-C3 datasheet v2.5, pin list |
| ADC2 | Not used. The on-chip ADC is not used at all, because the ADS1115 does the measuring. | Seeed wiki warns that A3 (ADC2) is unreliable |
| 5 V pin | The XIAO's 5 V pin is the USB VBUS net, ahead of the board's 500 mA fuse and 3.3 V regulator. The transducer draws 6.5 mA ±1 mA. | Seeed XIAO ESP32-C3 schematic; Honeywell MIP datasheet, Table 2 |
| Transducer supply and output | Ratiometric output 10-90 % of the supply on a 5.0 V ±0.25 V supply; output load must be over 2 kΩ (the divider is 20 kΩ); over/reverse voltage ±40 V. Fault outputs: 97.5 % of supply for over-pressure or an internal failure (the firmware reads it as `rail_high`, a CHECK) and 2.5 % far under range (read as `disconnected`, UNKNOWN). | Honeywell MIP datasheet, Table 2, Figure 2 and Table 7 |
| Current budget | ESP32-C3 Wi-Fi transmit peaks at 335 mA. That is under the 500 mA fuse, the 700 mA regulator and the 1 A adapter. | ESP32-C3 datasheet v2.5, Table 5-7; schematic |

## Register settings used by the firmware

`src/main.cpp` writes the ADS1115 Config register as `0xC383` for AIN0 and `0xD383` for AIN1:

- OS = 1: start a single conversion
- MUX = 100b (AIN0 vs GND) or 101b (AIN1 vs GND)
- PGA = 001b: ±4.096 V
- MODE = 1: single-shot
- DR = 100b: 128 samples/s
- comparator off: COMP_QUE = 11b

It then polls the OS bit until the conversion finishes and reads the Conversion register. Field definitions: TI SBAS444E, Table 8-3.

## Pressure from the two channels

```
ratio    = counts(A0) / counts(A1)          # = Vsignal / Vsupply, because the dividers match
pressure = (ratio - zero_ratio) / 0.8 * full_scale_psi * span
```

`zero_ratio` starts at 0.10 (0.5 V of 5 V). `zero_ratio` and `span` come from the calibration in [calibration.md](calibration.md). For a regulated (non-ratiometric) sensor, set "Transducer output: Regulated" on the page; the firmware then uses Vsignal / 5.000 V.

## Datasheets

- Seeed Studio XIAO ESP32-C3 wiki and pin list: https://wiki.seeedstudio.com/XIAO_ESP32C3_Getting_Started/
- XIAO ESP32-C3 schematic: https://files.seeedstudio.com/wiki/XIAO_WiFi/Resources/Seeeduino-XIAO-ESP32C3-SCH.pdf
- Espressif ESP32-C3 Series Datasheet v2.5: https://www.espressif.com/sites/default/files/documentation/esp32-c3_datasheet_en.pdf
- TI ADS111x datasheet SBAS444E (May 2009, revised December 2024): https://www.ti.com/lit/ds/symlink/ads1115.pdf
- Adafruit 4-channel ADC breakouts guide (pinouts): https://learn.adafruit.com/adafruit-4-channel-adc-breakouts/pinouts
- Honeywell MIP Series datasheet 32354483 Issue H: https://prod-edam.honeywell.com/content/dam/honeywell-edam/sps/siot/en-us/products/sensors/pressure-sensors/industrial-pressure-sensors/mip-series/documents/hon-ia-hss-mip-series-high-pressure-datasheet-en.pdf
- NXP UM10204, I2C-bus specification and user manual (cited from memory of the published values; the nxp.com PDF link returned 404 on 2026-11-28)
- Budget path only, DFRobot SEN0257 wiki: https://wiki.dfrobot.com/Gravity__Water_Pressure_Sensor_SKU__SEN0257
