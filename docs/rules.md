# Rules, thresholds and sources

**Not engineering advice. A licensed pump contractor diagnoses.** Every threshold below either cites a manufacturer manual (title, edition, page) or is labelled a Tank Pulse v0 heuristic. Heuristics were chosen by reasoning and tested only on synthetic traces, never on a real well.

Sources:

- **[Franklin]** Franklin Electric, *AIM Manual 60 Hz Submersible Systems: Application, Installation, Maintenance*, 2026 Edition, form M1311 06-26.
  - Official download page: https://www.franklinwater.com/franklin-aim
  - Copy we read: https://dwee.nebraska.gov/sites/default/files/water/2026_60Hz_AIM_Manual_Submersible_Systems.pdf
- **[AMTROL]** AMTROL, *Well-X-Trol Residential Pre-Pressurized Well Tanks: Installation & Operation Instructions*, models WX-101 through WX-350, Part # 9015-868 MC10185 (06/19). https://www.amtrol.com/wp-content/uploads/2019/06/9015-868-MC10185-06_19-WXT-IO-manual.pdf

## States

There is **no OK state**. Most serious first:

| State | Meaning |
|-------|---------|
| `UNKNOWN` | The reading is unusable, stale or missing, or there is not enough recent data to compare. |
| `CHECK` | At least one finding needs a look. A reading past the top of the sensor's range is a `CHECK` too (see below). |
| `UNSUPPORTED` | Looks like a constant-pressure (variable-speed) system, which has no pressure-switch sawtooth to read. Only shown when no baseline exists and nothing else needs checking. |
| `LEARNING` | No baseline yet. Not an all-clear. |
| `NO_CHANGE_SEEN` | The best state. Shown as "No change seen in the last N days". It needs all of the following: a baseline at least 1 day old; 24 h of unbroken valid data; at least 10 clean refills in the last 3 days and 1 in the last 24 h; and no finding of any other kind. N counts whole days since the later of the last gap or restart and the baseline. |

## Sensor checks (UNKNOWN, or CHECK above range)

Implemented in `lib/tankpulse/src/tp_core.cpp` and `monitor.cpp`. Every row reads `UNKNOWN` except the two "above" rows, which read `CHECK`: a signal at or past the top of the range is either a failed sensor or real over-pressure (for example a stuck switch with no working relief valve), and the Honeywell MIP drives 97.5 % of its supply for both (MIP datasheet 32354483 Issue H, Table 7). An `UNKNOWN` there would hide the `high_pressure` and `above_cut_out` checks it replaces, so the finding tells the owner to look at the tank gauge and switch the breaker off if the pressure is really high. Tested by `test_faults: test_over_pressure_past_sensor_range_stays_check` and `test_redteam: test_over_range_is_check`.

| Condition | Threshold |
|-----------|-----------|
| ADC does not answer | any I2C failure |
| 5 V supply out of range | outside 4.50-5.50 V |
| Signal near 0 V (open wire, unpowered sensor, the MIP's 2.5 % low fault level) | output/supply < 0.05. The sensor's live zero is 0.10, so 0 psi is never confused with a broken wire. |
| Signal near supply (short, the MIP's 97.5 % fault level, far over range): **CHECK** | output/supply > 0.95 |
| Below range | < -5 psi |
| Above range: **CHECK** | > 105 % of the transducer's full scale (157.5 psi for the 150 psi BOM sensor) |
| Stuck reading (flatline) | identical raw ADC counts for 120 s (1,200 samples). A real transducer's noise should move the 16-bit count, but this is untested: ADS1115 noise at this range and rate is about 1 count, so a very quiet sensor could trip it at night. That reads `UNKNOWN` and restarts the 24 h clock (it fails safe). |
| Stale | no sample for 3 s |
| Gap | invalid for 5 s or more, or a restart. Any pump cycle in progress is logged as `interrupted`, never dropped, and the 24 h clock restarts. Flash writes pause sampling for at most one 4 KB sector erase per record (400 ms at the datasheet maximum), so they never open a gap (`test_storage`). |

## Cycle detection

Implemented in `lib/tankpulse/src/detector.cpp`. Samples arrive at 10 Hz and are averaged into 2 Hz points.

- **Rise start (pump on):** the 3-second slope stays at or above 0.04 psi/s for 2 s, and pressure is at least 1 psi above the trough of the last 60 s. Cut-in is that trough.
- **Cut-out:** the rise stops (0.5 psi below the peak, or no 0.15 psi gain for 8 s). The cycle counts only if the rise was at least 10 psi. Pressure switches typically use a 20 psi differential, and smaller rises are counted as "micro rises".
- **Stall:** once the switch setpoints are learned (median of the last 7 cycles), a rise that stops more than 3 psi below the learned cut-out means the pump is still running against a draw. It stays one run. If the next rise starts within 3 psi of cut-in, the earlier stop is logged as `ambiguous` and a new start is counted. When unsure, Tank Pulse over-counts starts, which is the conservative direction.
- **Refill rate ("no-draw part of the curve"):** the least-squares slope of the upper half of the rise. It is accepted as clean only if:
  - the two halves of that segment agree within 35 %;
  - pressure holds flat (|slope| ≤ 0.03 psi/s) from 3 to 18 s after cut-out, so nobody was drawing water at the end;
  - the run had no stall.
- **Draw seconds:** time from the previous cut-out to this cut-in.
- **Long run:** a run longer than 30 min is logged as `long_run`. The pump is then presumed still running: later records are `continuation`s and are not counted as new starts.
- **RAM bounds:** the last 24 h of starts are kept for at most 2,000 starts. Beyond that the count is a lower bound, already far past every limit. Day medians use the first 1,500 cycles of a day. Every cycle is still written to the flash log.

## Checks (CHECK)

| Finding | Rule | Source |
|---------|------|--------|
| `short_cycle_starts` | Starts in the last 24 h are above the limit for the motor. The count includes starts before a data gap, so it is a lower bound. | [Franklin] "Frequency of Starts", p. 4, encapsulated motors: up to 0.75 hp 300/24 h (both phases); 1-5.5 hp 100 single-phase, 300 three-phase; 7.5-30 hp 50 single-phase, 100 three-phase. **Motor not set → 50, the strictest single-phase value.** Custom: the owner enters their pump maker's numbers. |
| `short_run` | Median pump run in the last 24 h is under 60 s (needs at least 3 runs). | [Franklin] p. 4: "Run motors a minimum of one minute to dissipate heat build up from starting current." |
| `long_run` | A run longer than 30 min without a normal cut-out in the last 24 h, or one in progress now. | [Franklin] "System Troubleshooting", p. 26, "Motor runs continuously": low water level, leak, worn pump, loose coupling, blocked screen, check valve stuck closed, pressure switch. The 30 min threshold is a Tank Pulse heuristic. |
| `low_pressure` | Pressure below (baseline cut-in − 5 psi) for 2 min. Before a baseline the learned cut-in is used, and before that 20 psi, the lowest common switch cut-in. | Heuristic; causes per [Franklin] p. 26 |
| `high_pressure` | Pressure above (baseline cut-out + 10 psi) for 30 s. Before a baseline the learned cut-out is used, and before that 85 psi. Anchored to the baseline so a failing switch cannot "teach" itself a new normal. | Heuristic; [Franklin] p. 26 lists welded switch contacts under "Motor runs continuously" |
| `above_cut_out` | A working pressure switch stops the pump at its cut-out, so pressure should never sit above it. Flags pressure held more than 3 psi above the baseline cut-out for 3 min, or any pump run in the last 24 h whose cut-out was more than 3 psi above it. Before a baseline the learned cut-out is used; before any cut-out is learned, this check is off. This catches a stuck switch whose pressure levels off under the `high_pressure` line: capped by a relief valve, or a pump dead-heading a few psi past cut-out. It also fires if the switch was raised on purpose, until a new baseline is started. | Heuristic (3 psi = the setpoint tolerance); [Franklin] p. 26, "Motor runs continuously" |
| `no_cycles` | 24 h of valid data with no pump start (and no constant-pressure pattern). With a baseline, it fires earlier: once no pump has started for 1.5 × the longest time between starts seen while learning (at least 6 h; the 24 h rule covers anything longer). In the simulated well that window is 11.2 h. A blocked gauge port or a valved-off sensor looks like a quiet house until then. | Heuristic |
| `setpoints_moved` | The median cut-in or cut-out of the last 24 h (every complete cycle, clean or not), or of the last 3 days' clean refills, is more than 3 psi from the baseline. While this is shown, trend checks are paused. | Heuristic |
| `waterlogged` | Median clean run time ≤ 0.6 × baseline **and** median clean refill rate ≥ 1.5 × baseline, with setpoints unchanged. | Heuristic signature. The message follows [AMTROL]: PDF p. 2, do not adjust or add pressure after a reduction of the pump cycle time (possible internal corrosion, rupture risk); PDF p. 3, precharge 2 psig below the switch cut-in (38 psig for 40/60); PDF p. 6, "Adjusting Precharge After Installation", drain the tank of all water first. [Franklin] p. 26 lists "waterlogged tank: check air charge" under "Motor starts too often". |
| `refill_decline` | Median clean refill rate (last 3 days) is more than 20 % below the baseline. The 20 % is adjustable on the page (5-60 %). | Heuristic. A worn pump or a falling water level lowers the pump's flow at a given pressure, so the tank refills more slowly. |
| `sawtooth_lost` | A well that had a baseline now shows the constant-pressure pattern: the pump may be running without stopping. | Heuristic; [Franklin] p. 26 |

## Constant-pressure (VFD) detection

Over the last 6 h:

- at least 6 micro rises (1 to 10 psi);
- at least 4 times as many micro rises as switch cycles.

Once seen, it stays latched until switch cycles dominate again (at least 3 cycles, and fewer than twice as many micro rises). That way a quiet night does not turn it into "no cycles".

## Baseline

- **Starts:** at install, after "Start new baseline", or after any calibration change.
- **Needs:** at least 7 stored day summaries and at least 30 clean refills since the start.
- **Values:** the medians of the clean refills (refill psi/s, run s, cut-in, cut-out), using up to the first 400.
- **Retries:** if the cycle records cannot be read back when the conditions are met, the next attempt waits 10 minutes, so a failing flash is not re-read at every 2 Hz point (`test_storage: test_failed_baseline_attempt_is_not_retried_every_point`).

The baseline is whatever your well was doing when it was learned. If the tank was already waterlogged then, only the absolute Franklin checks (starts, run time) can flag it.

## Reassuring outputs and how each one is guarded

The factory's red-team step listed every output that could reassure an owner. For each one it listed the inputs that could produce it wrongly, and each case has a test.

| Output | Could be produced wrongly by | Guard | Test |
|--------|------------------------------|-------|------|
| `NO_CHANGE_SEEN` | No samples ever | `UNKNOWN` (no data) | `test_redteam: test_no_samples_ever_is_unknown` |
| | Logger frozen | `UNKNOWN` after 3 s; the page also turns `UNKNOWN` after 15 s without a reply | `test_logger_frozen_is_stale_unknown`; `web/test: fetch error, stale reply` |
| | Unplugged or unpowered sensor, ADC fault, bad supply, below range | `UNKNOWN` per sample | `test_adc_not_answering_is_unknown` … `test_supply_high_is_unknown`, `test_unplugged_sensor_reads_unknown_then_needs_24h` |
| | Shorted signal, over range, or real over-pressure past the sensor's range | `CHECK` per sample, with "look at the tank gauge" | `test_signal_shorted_to_supply_is_check`, `test_over_range_is_check`, `test_faults: test_over_pressure_past_sensor_range_stays_check` |
| | Stuck ADC value | Flatline after 120 s | `test_stuck_value_flatline_unknown` |
| | Restart or data gap | 24 h of unbroken data needed again | `test_reboot_needs_fresh_24h_before_best_state`, `test_short_glitch_keeps_coverage_long_gap_resets_it` |
| | Still learning | `LEARNING` (never best) | `test_learning_is_never_reported_as_best_even_when_quiet` |
| | Pump dead (no starts, pressure falling) | `low_pressure` | `test_dead_pump_low_pressure_check`, `test_dead_pump_on_fresh_install_low_pressure_check` |
| | Pump cannot reach cut-out | `long_run`, then `setpoints_moved` or `sawtooth_lost` | `test_pump_that_cannot_reach_cut_out_long_run` |
| | Pressure switch stuck closed, pressure climbing | `high_pressure` anchored to the baseline | `test_pressure_switch_stuck_closed_high_pressure` |
| | Pressure switch stuck closed, pressure capped a few psi past cut-out by the relief valve or the pump's shut-off head | `above_cut_out` (held 3 min, or one run ending past cut-out) | `test_faults: test_stuck_switch_50_70_relief_75` (and 40/60, 30/50), `test_stuck_switch_dead_head_66`, `_68` |
| | Nobody using water, sensor valved off or gauge port blocked | `no_cycles` after the no-start window or 24 h. Install guide: mount the transducer vertical, port down (Honeywell's caution), and do the monthly tap test | `test_no_water_use_is_check_not_best`, `test_faults: test_clogged_port_flagged_before_24h`; `tools/check_docs.py` |
| | Water in the transducer connector | A short to ground reads `UNKNOWN`. A leak that pulls the reading 4-5 psi low reads `CHECK` within 2 h in the simulation (`long_run`, then `setpoints_moved`). A shift of about 1.3 psi is not caught, so the BOM has the sealed connector set and the guide has the monthly tap test | `test_faults: test_wet_connector_short_is_unknown`, `test_wet_connector_leak_pulling_signal_low_reaches_check`; `tools/check_docs.py` |
| | Flash writes stalling the sampling loop | Raw-flash ring: at most one sector erase per record | `test_storage: test_device_storage_never_opens_a_data_gap`, `test_each_record_costs_at_most_one_erase` |
| | Flash that stops taking writes | `storage_error` (each record is read back) | `test_storage: test_failed_writes_show_storage_error` |
| | Flash that never opens because of the board's start-up order | Storage checks the flash on every call; `storage_error` if the partition is missing or too small | `test_boot_storage` (all four tests) |
| | Switch re-set or sensor drift | `setpoints_moved` | `test_setpoint_change_is_check_not_best` |
| | Constant-pressure system | `UNSUPPORTED` | `test_constant_pressure_system_unsupported` |
| A pressure shown as current | Stale or invalid reading | JSON `pressure_psi: null`; the page shows `-` unless the sample is under 5 s old and usable | `test_unplugged…`, `web/test: pressure is hidden…` |
| A count of 0 problems | Empty or partial window | The starts limit is only cleared with 24 h coverage; `no_cycles` and trend checks need data or show `incomplete` | scenario tests |
| The word "OK" | Anywhere | No output contains it; the page rejects a reply whose state is "OK" | `test_outputs_never_say_ok`; `web/test: unexpected payloads` |
| Calibration "accepted" | Zeroing a pressurised system | Refused unless the reading looks like 0 psi and is steady | `test_zero_calibration_refuses_pressurized_system` |

## Not covered yet

- **Two failures at once.** For example, a waterlogged tank (faster refill) together with a weakening pump (slower refill) can cancel in the refill-rate trend. The absolute checks (starts, run time) still apply.
- **Slow leaks with no use.** The pressure-drift leak test from the Home Assistant guide is not implemented.
- **Jet pumps.** The Franklin table is for submersible motors. Use "Custom" with your jet pump maker's numbers.
- **Systems with unusual tanks.** Galvanized tanks with air volume controls, multiple tanks, or a pressure switch differential under 10 psi.
- **A stuck switch on a pump that cannot push more than about 3 psi past cut-out.** Pressure then sits at cut-out, which looks like a quiet house. Only `sawtooth_lost` (after several draws) or `no_cycles` flags it, hours later.
- **Franklin's minimum time between starts for larger motors.** Not implemented; check your motor's manual.
- **Validation on real wells.** Nothing here has been tested on real well data. Every threshold above may need tuning: please report.
