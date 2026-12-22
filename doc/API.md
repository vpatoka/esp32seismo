# vseismo HTTP API

API version 1. Plain HTTP/1.1, no TLS on the device. Reads are `GET` and return JSON. Writes are `POST` with a form-urlencoded body (`curl -d`).

The API is the product. The web page is one client of it, and it gets no private endpoints. Changes are additive only: fields and endpoints are never renamed or removed, and units never change. A breaking change would need `SEISMO_API_VERSION` 2.

- With `login=1`, every endpoint except the portal ones needs HTTP Basic Auth.
- A browser POST must carry an `Origin` that matches `Host`. curl sends no `Origin`, so it passes.

## Endpoints

| Method | Path | Purpose |
|---|---|---|
| GET | `/` | Tuning page |
| GET | `/api/status` | Firmware, time, 1 Hz reference, RTC, WiFi, faults, OTA state |
| GET | `/api/acq` | Acquisition state and per-channel statistics |
| GET | `/api/wave?since=SEQ&max=N&order=newest\|oldest` | Output samples from `SEQ` on (N up to 1000, default 400; order default newest) |
| GET | `/api/mains?since=SEQ&max=N` | Per-second mains records from `SEQ` on, oldest first (N up to 600, default 300); counting build |
| POST | `/api/acq/cmd` | `cmd=sync`, `cmd=restart`, `cmd=mux&ch=N&mode=...`, `cmd=zero&ch=N`, `cmd=led_test` |
| GET / POST | `/api/config` | Read or change settings |
| GET | `/api/config/export` | Settings as `key=value` text |
| POST | `/api/config/import` | Apply a settings file (all or nothing) |
| GET | `/api/logs` | Recent console lines, JSON array |
| GET / POST | `/api/loglevel` | Show levels, or set `tag=ACQ&level=debug` until reboot |
| POST | `/api/reboot` | Reboot after the reply |
| GET | `/api/fw/info` | Running and next OTA slot |
| POST | `/api/fw/upload` | Raw `vseismo.bin` body, written to the inactive slot |
| GET | `/portal`, `/api/wifi/scan`, `/api/wifi/status` | WiFi setup |
| POST | `/api/wifi/connect`, `/api/wifi/forget` | Save or clear WiFi credentials |

## /api/status: time

```
curl -s http://vseismo/api/status | jq .time
{"valid":true,"src":"ntp","ntp_syncs":12,"ntp_age":1834,"ntp_rejected":0,
 "quality":"pps","slew_ms":0.004,"pps_naming_errors":0}
```

| Field | Meaning |
|---|---|
| `valid`, `src` | The system clock has wall-clock time, and from where: `ntp`, `rtc` (DS323x seed, no SNTP yet) or `none` |
| `ntp_syncs`, `ntp_age` | SNTP syncs since boot, seconds since the last one |
| `ntp_rejected` | SNTP samples not applied since boot: outside the plausible window (build date minus a day to 2106), or held because they would move a synced clock by more than 200 ms plus 50 ppm drift since the last sync. A held sample is re-polled after 30 s and applied only when the next one agrees within 100 ms. |
| `quality` | How a sample timestamped now gets its time, best first: `pps`, `ntp`, `rtc`, `none`. See below. |
| `slew_ms` | Sample clock behind (positive) or ahead of its target, in ms, still being slewed in |
| `pps_naming_errors` | Times the UTC second assigned to the PPS edges had to be moved. Expect 1 at a leap second, otherwise 0. |

Sample timestamps come from one of two models.

- `pps`: GPS PPS present and the rate fit valid (`ref.rate_valid`). A sample's time is computed from its position in the ADC sample count, on the line fitted through the PPS edges. The PPS edge defines the second; SNTP only names it, rounded to the nearest second, so SNTP error, SNTP steps and interrupt jitter stay out of the timestamps. It stays `pps` for 30 s after the last good edge (holdover).
- `ntp` and `rtc`: no usable PPS. A sample's time is its DRDY time through a sample clock that follows the system clock but changes rate by at most 500 ppm. SNTP still steps the system clock every hour (log times stay exact), but sample timestamps never step: a 10 ms correction takes 20 s to slew in. A change over 0.5 s (a leap second, a first SNTP sync after a bad RTC seed) is applied at once. Once synced, a single sample that would move the clock by more than 200 ms (plus drift) is not applied until a second one agrees (see `ntp_rejected`), so one late reply can't shift the timestamps. While `pps` holds, the sample clock is steered to PPS time instead, so losing PPS hands over without a jump.

A DS323x SQW reference (`ref.type` `rtc`) improves the rate measurement only. Its edges are not UTC seconds, so it never gives `pps` quality.

`rtc.utc_s` is the latest UTC calendar reading in Unix seconds from the DS323x itself, not the system clock. The timebase task reads it at most once per second for display. It is `null` if there is no valid fresh reading (including a stopped-oscillator flag or an RTC that is not enabled). It is not a sample timestamp.

## /api/status: 1 Hz reference

```
curl -s http://vseismo/api/status | jq .ref
{"type":"gps","edge":"rise","seen":true,"edges":1834,"age_ms":412,
 "rate_valid":true,"fs":1000.0234,"adc_ppm":23.412,"esp_ppm":11.991,
 "rate_sigma_ppm":0.0141,"rate_points":300,"rate_rejects":1}
```

The rate is the slope of a least-squares line through the ADC sample position at each reference edge, over the last 300 edges. It is not an average of second-to-second counts, which would be about 100 times noisier for the same edges.

| Field | Unit | Meaning |
|---|---|---|
| `type`, `edge` | | `none`, `gps` or `rtc`; `rise` or `fall` |
| `seen`, `edges`, `age_ms` | | Any edge since boot, edge count, time since the last one |
| `rate_valid` | | The fit holds at least 10 edges. `false` for 10 s after an acquisition restart, a reference gap over 30 s, or 5 outliers in a row. |
| `fs` | SPS | Measured ADC input rate |
| `adc_ppm` | ppm | Measured rate against nominal: the CLKIN error |
| `esp_ppm` | ppm | ESP32 timer against the reference: the board crystal error |
| `rate_sigma_ppm` | ppm | 1σ uncertainty of `adc_ppm` from the fit residuals. Shrinks as N^-1.5 while the window fills, then holds. Rising with a full window means timing jitter went up (WiFi load, a noisy PPS). |
| `rate_points` | edges | Edges in the fit window, up to 300 |
| `rate_rejects` | edges | Edges since boot that were a whole second apart but far off the fit (over 0.5 samples or 200 µs) and were dropped. An occasional one is a bad timestamp; a steady climb points at the reference or the wiring. |

`fs`, `adc_ppm`, `esp_ppm` and `rate_sigma_ppm` are `null` while `rate_valid` is `false`. Edges that aren't a whole number of seconds apart (within 20 ms) are ignored and not counted as rejects.

## /api/status: hardware

```
curl -s http://vseismo/api/status | jq .hw
{"cpu_mhz":240,"cores":1,"chip_rev":"v1.2","flash":"8MB","mac":"02:00:00:00:00:01","reset":"USB",
 "mem":{"int_free":98304,"int_min":91200,"int_largest":73728,"int_total":214000,
        "psram_free":5242880,"psram_min":5242880,"psram_largest":5177344,"psram_total":8388608},
 "radio":{"up":true,"rssi":-52,"ch":6,"bssid":"02:00:00:00:00:02","phy":"11ax",
          "tx_power_dbm":20.00,"disconnects":0,"last_reason":0},
 "stack_free":{"acq":2100,"timebase":1500,"httpd":4800,"tcpip":1900,"wifi":3000,"mains":0}}
```

The top-level `heap` and `heap_min` add internal RAM and PSRAM together. Use `hw.mem.int_*` to check internal RAM headroom separately; the output ring normally takes 6 MiB or 3 MiB of PSRAM.

| Field | Unit | Meaning |
|---|---|---|
| `cpu_mhz`, `cores`, `chip_rev`, `flash`, `mac` | | CPU clock, core count, silicon revision, flash size, station MAC |
| `reset` | | Why the chip last reset: `power-on`, `USB`, `software`, `panic`, `task watchdog`, `brownout`, ... |
| `mem.int_free`, `mem.int_min` | bytes | Internal RAM free now, and the lowest it has been since boot. WiFi, lwIP, task stacks and the sample path all live here. |
| `mem.int_largest` | bytes | Largest single free block in internal RAM. Far below `int_free` means fragmentation. |
| `mem.int_total` | bytes | Internal RAM the heap manages |
| `mem.psram_*` | bytes | The same for PSRAM. All zero on a board without it. |
| `radio.up` | | Station associated, with an address |
| `radio.rssi`, `radio.ch`, `radio.bssid`, `radio.phy` | dBm, , , | Signal, channel, AP radio and protocol (`11ax`, `11ac`, `11n`, `11g`, `11b`). Empty while not associated. |
| `radio.tx_power_dbm` | dBm | Configured maximum transmit power |
| `radio.disconnects`, `radio.last_reason` | | Station disconnects since boot, and the IDF `wifi_err_reason_t` code of the last one (0 = none yet) |
| `stack_free.*` | bytes | Least free stack each task has had since boot (0 = task not running; `mains` is 0 unless `mains=1`) |
| `led.order`, `led.setting`, `led.flash_mb` | , , MB | Status LED colour order in use (`grb` or `rgb`), the `led_order` setting, and the physical flash size `auto` went by: 32 MB or more means a Waveshare-type board (`rgb`), less a DevKitC-type (`grb`) |

## /api/status: mains

Mains frequency from a zero-cross edge on GPIO3 (carrier P8-2), with `mains=1`. Never in the sample path.

```
curl -s http://vseismo/api/status | jq .mains
{"enabled":true,"capture":"mcpwm","present":true,"freq_hz":60.00123,
 "freq_avg_60s":59.99871,"freq_min_60s":59.99102,"freq_max_60s":60.00611,"corrected":true,
 "time_error_ms":41.6,"anchor_age_s":3600,"clock_utc_ms":1794240527736,
 "cycles":216000,"missed":0,"glitches":0,
 "dips":0,"last_dip_ms":0,"storm_trips":0,"storm_latched":false}
```

| Field | Unit | Meaning |
|---|---|---|
| `enabled` | | The module runs (`mains=1` at boot and the edge path came up). Everything below is zero or null when `false`. |
| `capture` | | `mcpwm`: rising edge latched on the acquisition capture timer's third channel, same counter as DRDY. `isr`: GPIO interrupt reading esp_timer. Follows the `capture` setting, with a fallback to `isr` if the channel can't be added. |
| `present` | | An edge in the last second and the input not switched off by the storm breaker |
| `freq_hz` | Hz | Last 1 s least-squares fit of edge time on cycle number. `null` with fewer than 20 edges in the second or outside 45 to 75 Hz. |
| `freq_avg_60s`, `freq_min_60s`, `freq_max_60s` | Hz | Over the valid 1 s values of the last 60 s |
| `corrected` | | `freq_hz` corrected for the ESP crystal with `ref.esp_ppm` (needs `ref.rate_valid`). Without it, the crystal's own error (tens of ppm) stays in. Against `ref=rtc` the correction is as good as the DS3231, about 1 ppm. |
| `time_error_ms` | ms | Grid time minus UTC since the anchor: cycles / 60 less elapsed UTC. Positive means the grid is ahead. It starts at 0 at the anchor and resets after a dip, a storm trip, loss of edges or a reboot, so it is the drift since then, not the operator's absolute time error. `null` before the first anchor (needs wall-clock time). |
| `anchor_age_s` | s | Since the time-error anchor, -1 = none |
| `clock_utc_ms` | Unix ms | Display clock: station UTC at the anchor edge, plus one second per 60 observed TLV3501 cycles. Unlike `time_error_ms`, it does not infer missed cycles inside short gaps. UTC corrections do not steer it after the anchor. `null` while waiting for the anchor or without a recent edge; it starts a new run after a dip, lost continuity, storm trip or reboot. Never used to timestamp geophone data. |
| `cycles` | | Counted since boot. A gap of k periods (k up to 6, under 100 ms) counts k. |
| `missed` | | Edges inferred inside such gaps |
| `glitches` | | Edges less than 12 ms after the previous one, ignored |
| `dips`, `last_dip_ms` | , ms | Gaps of 100 ms up to about 1 s, and the length of the last one. A gap that reaches a once-a-second check shows as `present: false` and a log line instead. The station runs off the mains it measures, so only dips shorter than the supply's hold-up time can show here; a longer outage is a reboot with reset reason `power-on` or `brownout`. |
| `storm_trips`, `storm_latched` | | Storm breaker: more than 30 edges in 100 ms (6 is normal) switches the GPIO3 input off from inside the ISR, so a noisy input can't starve acquisition. It comes back on after 30 s; after 3 trips it stays off until reboot (`storm_latched`). Each trip raises fault bit 17, a process fault, cleared after 60 s of clean running. |

### Counting build (`capture: "pcnt"`)

The table above describes the default build (`main/mains.c`). The counting build (`-D VSEISMO_MAINS_PCNT_DIAG=ON`, which pulls in `sdkconfig.pcnt_diag`; use a separate build directory and sdkconfig) replaces it with `main/mains_pcnt_diag.c` when `mains=1`. It exists because a TLV3501 input that chatters at the crossing trips the default build's storm breaker, and raising that limit would load the single core next to acquisition.

How it works:

- GPIO3 feeds two rising-edge PCNT units: raw, and through a 12.5 µs glitch filter. The raw unit has no interrupt. The filter removes µs-scale chatter in hardware, and the filtered unit raises one small IRAM interrupt per remaining edge (about 60 a second; `CONFIG_PCNT_ISR_IRAM_SAFE` keeps it running through flash writes).
- Acceptance window: once a phase run gives a period, each filtered edge is judged against the predicted crossing (the last accepted edge plus one period). Inside ±1.5 ms it is a candidate; of the candidates in one window the one closest to the prediction is accepted, published a cycle later when the window has passed, and the next prediction starts from it. Anything else is a spur. A window with no edge is an empty crossing and the prediction still moves on a period, so a missed edge can't pull it off phase. Closest rather than first: a spur late in the cycle can fall inside the next window, but the prediction is good to tens of µs. Interrupt work is 64-bit adds and compares only (`mp_gate_edge()` in `main/mains_phase.h`).
- Lockout, the fallback before the window has a period and after it lets go (more than 3 empty windows in a row): a filtered edge less than 14 ms (`lockout_us`) after the last accepted one is a glitch. It isn't retriggerable, so a glitch can't push the next real crossing out. 14 ms rejects a second switching or a spike inside a half-cycle and still accepts a grid up to 71 Hz. The edge the lockout accepts anchors the window again. The gate, the count average and the clock use the accepted count.
- Edge timing: the interrupt also stores each accepted edge's `esp_timer` time, and the 1 Hz reference interrupt the time of each reference edge. For every pair of consecutive reference edges the `mains` task fits the accepted edges between them: numbered by cycle, then time against cycle number by least squares. Two passes drop outliers: more than 2 ms off the expected grid (a glitch counted in place of a real edge), then more than 300 µs off the first fit (an interrupt latency spike). A fit needs 40 edges spanning 40 cycles and a result within 45 to 75 Hz. The period is on the ESP timer; the timebase's `esp_ppm` converts it to reference seconds, the same seconds the count uses. With about 13 µs of residual per edge, one value is good to about 0.3 mHz. Each reference second is one value, labelled with the UTC second it starts, and goes into the per-second history (`/api/mains`).
- Storm guard: more than 30 filtered edges in 100 ms (6 is normal) stops the filtered unit from inside the interrupt, so a runaway input can't load the core next to acquisition. It restarts after 30 s and stays off after 3 trips until reboot. Each trip raises fault bit 17, cleared after 60 s of clean running.
- The internal pull-up is on and the pad's input hysteresis stays at the eFuse default (off). With pad hysteresis on, a comparator that switched twice at a crossing over-counted (2026-11-29); with the comparator cleaned up (feedback hysteresis, centred threshold) the raw count fell to exactly 60 a second, but the pad then switched at a varying point inside the comparator's burst and the edge timing got six times noisier (2026-12-04, fit residual 15 to 95 µs rms). Off, the filter passes one edge of each burst consistently and the window picks the right one.
- The existing 1 Hz reference interrupt snapshots both counters on each accepted SQW/PPS edge (`ref_edge=fall` for DS323x, `rise` for GPS). The counters are never reset, so successive differences add up exactly: a pulse near a gate boundary moves to the neighbouring gate and is not lost. ADC and reference capture settings are unchanged.
- A gate is usable when it is 1 s ± 5 ms on the ESP timer (real gates read 999 998 to 1 000 004 µs), holds 45 to 75 accepted pulses, and the filtered unit wasn't stopped by the storm guard. The tight window also drops the gate in which a DS3231 rewrite restarts the SQW countdown.
- Reference holdover: when no good reference edge has come for 2.5 s (GPS fix lost), the task lays the seconds out itself, one every 1 s + `esp_ppm` on the ESP timer from the last good edge on, with the crystal error the rate fit measured last. `freq_hz`, `time_error_ms`, `clock_utc_ms` and the `/api/mains` records carry on. Crystal drift since the loss goes into them: 1 ppm is 0.06 mHz, and 3.6 ms an hour in the time error. UTC is counted on from the last good edge; if it and the station clock part by more than 250 ms, the seconds are laid out again from the station clock, which starts a new run. The gate and the pulse-count cross-checks need real edges and stay `null` (`pcnt.gate_valid` is `false`). Real edges take over once they are a second apart and, with GPS, the time quality is `pps` again (about 10 s after the PPS returns); the run and its time error carry on, and up to 3 s of records are lost at the switch. It needs one valid rate since boot, so a station that boots without PPS has no mains values until it gets one. The log says "1 Hz reference stopped" and "1 Hz reference back". Geophone samples and their timestamps have no part in this.

Fields:

- `capture` is `pcnt`. `corrected` is `true` whenever `freq_hz` is set: the phase method below counts cycles per reference second, so the ESP crystal's error cancels.
- `cycles`, `missed`, `dips` and `last_dip_ms` are `null`: this build doesn't measure them.
- `glitches` counts filtered edges rejected since boot, by the window (spurs) or the lockout. `storm_trips` and `storm_latched` belong to the storm guard above.
- `present` is true when the last fresh gate held at least one accepted pulse. During reference holdover (below) there is no gate, and it is true while `freq_hz` has a value.
- `freq_hz` is the cycles in the last complete reference second, `null` without one in the last 3.5 s. It is one second behind: a second closes when the next one has been fitted. `freq_avg_60s`, `freq_min_60s` and `freq_max_60s` are the mean, minimum and maximum of the valid 1 s values of the last 60 s, `null` with fewer than 10.
- Phase method (`main/mains_phase.c`): each reference second's accepted edges are fitted (time against cycle number, two outlier passes), and the fit gives the time of the first crossing after the reference edge, as a phase u in cycles. The whole cycles between two windows come from timing, `llround(ΔE / P)`, not from the count, so a missed or a glitch edge can't change them. Cycles in a reference second = whole cycles + u(previous) − u(this). A timestamp distortion that repeats every second moves both phases alike and cancels, and so does the ESP crystal error. About 0.25 mHz rms a second. Up to 10 s without a fit are bridged; a longer gap starts a new run.
- `pcnt.count_freq_hz` is a cross-check: the accepted count over the last 60 consecutive usable reference seconds, divided by 60, in steps of 1/60 Hz (16.7 mHz). It reads low when the counter misses crossings: on a chattering comparator the filtered unit can miss a crossing whose whole burst is shorter than the filter (about one in 500 s on the reference station), which the phase method doesn't notice. A gate outside the window above, a missed reference edge or a stale gate clears it until 60 new gates have filled it.
- `mains.pcnt` holds `gate_valid`, `gate_us`, `raw_pulses`, `filtered_pulses`, `accepted_pulses`, `filter_ns`, `lockout_us`, `counter_modulus`, `avg_gates`, `avg_target` (60), `count_freq_hz`, `fit_points`, `fit_rms_us`, `count_te_ms`, `slope_hz`, `fit_bias_mhz`, `phase_runs`, `resid_us`, `resid_drop`, `win_on`, `win_hits`, `win_spurs` and `win_empty`. `fit_points` is the number of edges in the last 1 s fit after outlier removal (about 60) and `fit_rms_us` its residual rms; a rising rms means noisier edges. `accepted_pulses` is the count that is used; `filtered_pulses` above it means the window or the lockout rejected edges in that gate. A crossing accepted by the window is published a cycle late, so a gate's count can move by one across a reference edge; the counts telescope. The duration and the counts are `null` until two consecutive reference edges form a fresh gate of about a second, and stay visible for such a gate even when its count is outside 45 to 75. `raw_pulses` far above `filtered_pulses` means the comparator chatters at the crossing.
- Diagnostics of the phase method: `count_te_ms` is the time error from whole accepted pulses against its own anchor (the old method), so it falls behind `time_error_ms` by a cycle per missed crossing. `slope_hz` is the fit's slope as a frequency, corrected with `ref.esp_ppm` (the old 1 s value), and `fit_bias_mhz` the mean of slope minus phase frequency over the last 60 windows: a timestamp distortion locked to the reference second shows there. `resid_us` holds 20 values, the mean residual of the edges in each 50 ms of the reference second against a line of the true mean period, over the same 60 windows, and `resid_drop` the edges the fit dropped as outliers in each. A shape in `resid_us` (a step, a ramp) is the fingerprint of the distortion. Both arrays are `null` until the first 60 windows. `phase_runs` counts runs since boot; each starts the time error at 0.
- The raw and filtered counts are deltas modulo `counter_modulus` (32767). A storm of a full counter range in one gate aliases them to a low count; the accepted count is a 32-bit counter and doesn't alias.
- Window counters: `win_on` is true while the window is anchored and deciding, `win_hits` the crossings it accepted since boot, `win_spurs` the edges it dropped (outside the window, or a candidate that lost), `win_empty` the windows that passed with no edge: crossings that produced no filtered edge at all. Only an empty window costs the count a cycle; the phase method counts it from timing anyway. A spur can be used only when a window had no real edge and the spur fell inside it; it is then 0.7 to 1.5 ms off and the fit drops it.

Mains clock:

- A run of the phase method is anchored at the first fitted reference edge with station UTC. `time_error_ms` is the mains clock minus station UTC at the newest fitted reference edge (positive: mains ahead): cycles since the anchor / 60, less UTC elapsed, to a few µs (3 decimals). It starts at 0 and is drift since the anchor, not the operator's absolute time error. Under GPS PPS a reference edge is taken as its whole UTC second; otherwise its station UTC is used, so slewing shows up in it.
- `clock_utc_ms` is that edge's UTC plus `time_error_ms`: the mains clock at the same instant as the reference edge, so the page can show both clocks side by side to the millisecond.
- A run anchored before the PPS model is valid (the first seconds after boot) would keep the few-ms error of its anchor's NTP UTC as a constant offset, so the anchor moves once, to the first reference edge with `pps` quality: the time error restarts at 0 there (counted in `phase_runs`, logged "Time error re-anchored at PPS quality") and the frequency runs on. A run anchored under PPS keeps its anchor through a later lapse. A gap of more than 10 s without a fit, or cycles that disagree with the fitted period, start a new run; both values are `null` while no run is fresh. `anchor_age_s` counts from the anchor. None of this timestamps geophone data.

With the counting build, the station page shows the system clock (reference) and the mains clock (under test) side by side at the latest **fitted** reference edge, not the latest pulse-count gate or the current time. The mains-minus-system-clock plot shows phase-derived drift since the UTC anchor, including fractions of a nominal cycle (about 16.7 ms). Above 60 Hz the mains clock gains time; below 60 Hz it loses time. A falling phase trace is not by itself evidence of missed pulses. The latest gate’s integer pulse count is a separate diagnostic, as is the 60 s pulse-count cross-check shown alongside the phase frequency. The offset is coloured by size (under 1 s, 1 to 5 s, 5 s and more); the DS323x clock is shown only when `rtc` is enabled. The mains chart uses `(freq_hz − 60) × 1000` mHz, with a zero line at nominal and gaps for unavailable readings. Both charts keep 10 minutes of history in the browser tab.

The frequency deviation and time error describe the grid. They are not a measure of electrical pickup or voltage transients inside the station: a mains disturbance that couples into the analog front end need not move the grid frequency at all, and a frequency excursion says nothing about what reached the ADC. Plotted on a common time axis with the seismic trace, the two can be compared for timing, not for cause.

## /api/mains

Per-second mains frequency history, counting build only. One record per reference second: the accepted mains edges between two consecutive 1 Hz reference edges, fitted, its frequency from the phase method (closed by the next second, so records trail by a second), labelled with the UTC second the window starts (the reference edge marks it to within its own offset: milliseconds with the DS3231 SQW, microseconds with GPS PPS). The station keeps the last 2048 records (about 34 minutes; 256 without PSRAM). A second without a good fit, or before the station has wall-clock time, gets no record. While the reference is gone, records come from held seconds (reference holdover, above); their time quality is `ntp` at best, never `pps`.

```
curl 'http://vseismo/api/mains?since=0&max=3'
{"ok":true,"enabled":true,"boot":2840193377,"seq0":0,"n":3,"next":3,"pending":1197,
 "cols":["utc_s","f_uhz","te_us","rms_10ns","points","edges","flags"],
 "rec":[[1796000000,1234,-16667,1280,60,61,33],[1796000001,1180,-16667,1302,60,60,33],...]}
```

| Column | Unit | Meaning |
|---|---|---|
| `utc_s` | Unix s | UTC second the window starts at |
| `f_uhz` | µHz | Frequency minus 60 Hz |
| `te_us` | µs | Mains clock minus station UTC at the window start (the counting build's `time_error_ms`), `null` before an anchor |
| `rms_10ns` | 10 ns | Fit residual rms |
| `points`, `edges` | | Edges in the fit after outlier removal, accepted edges in the window |
| `flags` | | Bit 0: frequency in reference seconds. Bit 1: frequency from the phase method (firmware before it: the fit slope, corrected with `esp_ppm`). Bits 4-5: time quality of the UTC label, 0 none, 1 rtc, 2 ntp, 3 pps |

The cursor works like `/api/wave`: `seq` starts at 0 on every boot, `boot` changes with it, `since` older than the oldest held record returns from the oldest (`seq0` above the `since` you asked for means records left the ring unread), `pending` says how many newer records follow. If records are overwritten while a reply is going out, it stops short and adds `"short": n` with the number of rows actually sent. The default build answers with `"enabled": false` and no records.

## /api/wave

```
curl 'http://vseismo/api/wave?since=0&max=5'
{"ok":true,"next":1234,"seq0":1229,"n":5,"pending":0,"fs":100.0000,"t0":1794240527736,"tq":"pps",
 "t0_us":1794240527736412,"epoch":3,"boot":2840193377,
 "ch0":[12,-3,8,1,-6],"ch1":[40,38,41,44,39],"flags":[0,0,0,1,1]}
```

- Values are ADC counts after the decimating FIR, 24-bit scale.
- `t0` is the UTC time of the first sample in ms, `t0_us` the same in µs. Both are 0 until the station has wall-clock time. A recorder should use `t0_us`: with `pps` the timestamps are µs-grade, and `t0` truncates them.
- `fs` is the output rate of the samples in this reply. After a settings change, a catch-up read of older samples reports their rate, not the current one (for samples from the last 16 restarts; older ones get the current rate).
- `tq` is the time quality of the samples: `pps`, `ntp`, `rtc` or `none` (see /api/status: time). It is the same for every sample in a reply.
- One reply is one unbroken run: every sample is `t0_us + i / fs` to well within a sample period. Exactly so with `pps`; with `ntp` the slewed sample clock and DRDY interrupt jitter (tens of µs) add to that. A reply ends early, rather than span a break, where:
  - `epoch` changes: an acquisition restart (settings change, ADC reset), a SYNC, an ADC resync, or a gap too long to hold. The time grid moved, and `seq` alone doesn't show it.
  - `tq` changes, including the first wall-clock time arriving.
  - two neighbouring samples aren't one period apart to within half a period: a sample-clock step (a leap second, a bad RTC seed corrected).
- `epoch` is 0..65535 and wraps. Compare it for equality only. A recorder starts a new segment (a new miniSEED record) when it changes.
- `boot` is a random nonzero number drawn after each boot. `seq` starts at 0 on every boot, so a changed `boot` means a reboot and the old `next` no longer applies. Resume from `since=0`, which returns the oldest samples held.
- Timestamps are corrected for the full group delay (the ADC filter: sinc3 at up to OSR 1024, followed by a sinc1 of OSR / 1024 from 2048 up, 0.7496 input periods at OSR 4096; plus the FIR, (taps − 1) / 2 input periods), so they mark when the ground moved.
- `flags` has one entry per sample. A bit is set when the FIR window of that sample held an input of that kind. A flagged sample is still on the correct time grid, but its value is not a clean measurement.

| Bit | Value | Meaning |
|---|---|---|
| 0 | 1 | Gap: an input sample was lost (read late) and replaced by the last good one |
| 1 | 2 | CRC: an input frame failed its CRC and was replaced by the last good one |
| 2 | 4 | Unsettled: inputs held while the ADC filter settled after a SYNC |
| 3 | 8 | Clip: an input sample was within 16 counts of full scale |
| 4 | 16 | Bench input on CH0: its mux was on a short or test signal (`/api/acq/cmd` `mux`), or came back from one less than a filter window ago. The CH0 value is not ground motion |
| 5 | 32 | Bench input on CH1, likewise |

- After a restart, output starts only once the FIR history holds settled data (taps + 3 input samples), so there's no ramp up from zero.
- Poll again with `since=<next>`. If `seq0` isn't the `next` you asked for, there's a gap.
- The station keeps the last `ring_len` output samples (see `/api/acq`): 262144 with 8 MiB PSRAM (about 44 minutes at 100 SPS), 131072 when only 3 MiB fits (about 22 minutes), or 4096 (41 s) on a board without PSRAM. Once the ring has wrapped, its oldest 512 samples are not served. The reply is streamed from the ring in small blocks, and this keeps the writer away from the samples being sent.
- If a sample is overwritten while its reply is still going out (only on a connection stalled for seconds), it's sent as the previous value with flag bit 0 set.
- One reply carries at most `max` samples. `order` picks which ones when more are waiting:
  - `order=newest` (the default): the newest `max`, cut back to the run that ends them. The rest are skipped, which suits a live display.
  - `order=oldest`: the oldest `max` the ring still holds, in order, up to the first break. Nothing is skipped. `pending` says how many newer samples follow, so a recorder polls again at once while `pending` is above 0. After an outage it can catch up on the whole ring, up to 44 minutes at 100 SPS with the larger ring, in steps of `max`.
- `pending` is the number of samples newer than the last one returned. With `order=newest` it is normally 0.
- Any other `order` value is an error.

```
curl 'http://vseismo/api/wave?since=118000&max=1000&order=oldest'
{"ok":true,"next":119000,"seq0":118000,"n":1000,"pending":5321,...}
```

## /api/acq counters

| Field | Unit | Meaning |
|---|---|---|
| `delay_ms` | ms | Total group delay subtracted from timestamps: ADC sinc3 plus FIR |
| `n_in` | input samples | Input periods since the last restart, lost ones included |
| `crc_errors` | frames | Frames whose output CRC did not match |
| `overruns` | input samples | Samples lost because the read came too late, held at the last good value |
| `stale_frames` | frames | Frames dropped because they were older than the DRDY count allows (FIFO backlog). Should stay 0. |
| `status_events` | events | The ADC reset itself (brownout) or resynced without a SYNC from the station |
| `restarts` | | Acquisition (re)starts since boot |
| `capture` | | Edge timing in use: `isr` or `mcpwm`. Differs from the `capture` setting only if MCPWM setup failed at boot. |
| `cap_bad` | edges | With `mcpwm`: latched edge times (DRDY or 1 Hz reference) that did not land just before their interrupt, between 100 µs after and 5 ms before it. Each one is timed by the interrupt instead, so a broken capture path degrades to `isr` accuracy rather than wrong times. Should stay 0; a steady climb means a calibration, routing or unwrap fault. Always 0 with `isr`. |
| `cap_bad_us` | µs | How far the last such edge time was from its interrupt time. |
| `drdy_rate` | edges/s | DRDY edges counted per second over the last 1 s check, on either path. Matches `fs_in` to within a few tenths of a percent. |
| `drdy_rate_bad` | checks | 1 s checks where `drdy_rate` was more than 5 % off `fs_in`: edges counted twice (wrong edge, glitches) or missed. Should stay 0. |
| `edge_fixes` | passes | Reads whose DRDY edge count was corrected from the edge times. After a flash stall longer than the ADC's 2-deep FIFO, the first read gives a very narrow extra DRDY pulse (which the capture latches), and an overflowed FIFO pulses DRDY only every other period. The station keeps only edges on the sample grid and counts the periods between them, so the sample grid doesn't slip. A few per NVS page erase or OTA is normal; the held samples show in `overruns`. |
| `ring_len` | output samples | Actual capacity selected at boot for `/api/wave`: 262144 (6 MiB) or 131072 (3 MiB) in PSRAM, or 4096 in internal RAM if neither PSRAM allocation fits. Divide by `fs_out` for the nominal history in seconds (about 44 min, 22 min, or 41 s at 100 SPS). The oldest 512 samples are withheld once the ring is full to give readers time to finish. |

## /api/acq channel fields

| Field | Unit | Meaning |
|---|---|---|
| `mean`, `rms`, `min`, `max` | counts | Last full one-second window of output samples. `rms` is AC (taken about the mean). |
| `clips` | input samples | Samples within 16 counts of full scale in that window |
| `lsb_uv` | µV | One count at the ADC pin: 1.2 V / PGA / 2^23 |
| `rms_uv` | µV | `rms` at the ADC pin |
| `amp_mv` | mV | At the EQAMP output: `rms_uv / div` |
| `vel_ums` | µm/s | Ground velocity in the passband: `amp_mv / amp / sens`. `null` until both `amp` and `sens` are set. |
| `dbfs` | dB | Sine-equivalent level relative to full scale |
| `mux` | | Input in effect: `normal` (amplifier), `short`, `testp` or `testn`. Not saved; any acquisition restart and every reboot return it to `normal` |

## Settings keys

| Key | Values | Effect |
|---|---|---|
| `hostname`, `port` | | Reboot |
| `login`, `user`, `pass` | | Immediate. An empty `user` or `pass` keeps the current value. |
| `station`, `network` | A-Z 0-9, 1-5 and 1-2 characters | Immediate |
| `clk_src` | `ext`, `ledc`, `ltc6903` | Restarts acquisition |
| `clk_hz` | 1000000..8400000 | Restarts acquisition |
| `osr` | 512, 1024, 2048, 4096, 8192, 16256 | Restarts acquisition |
| `decim` | 1..18 | Restarts acquisition |
| `taps` | 0 (auto = 20 x decim + 1) or odd 3..255 | Restarts acquisition |
| `ref` | `none`, `gps`, `rtc` | Reboot |
| `ref_edge` | `rise`, `fall` | Reboot. GPS PPS marks the second on its rising edge. A DS3231 SQW rolls its seconds over on the falling edge, but the rate fit works on either, so for `ref=rtc` the choice only shows in the edge phase. |
| `rtc` | 0, 1 | Reboot. Implied by `ref=rtc`: the SQW only runs once the DS323x is configured, so with `ref=rtc` the RTC is driven (and `/api/status` `rtc.enabled` is `true`) whatever this value says. |
| `capture` | `isr` (default), `mcpwm` | Reboot. How DRDY and 1 Hz reference edges are timed. `isr`: a GPIO interrupt reads esp_timer, about 10 µs of jitter under WiFi load. `mcpwm`: one MCPWM capture timer latches both edges in hardware at 6.25 ns, kept as µs (0.3 µs rms rounding). If the capture timer can't be set up, the station falls back to `isr`; `/api/acq` `capture` shows what is in use. |
| `mains` | 0 (default), 1 | Reboot. Mains zero-cross on GPIO3, see `/api/status: mains`. Stored in its own NVS key, not in the config blob, so firmware without it keeps its whole config on an OTA rollback. Factory reset clears it. |
| `wifi_band` | `auto` (default), `2g`, `5g` | Reboot. Station band: `auto` scans both and joins the strongest AP for the SSID; `5g` keeps the radio off 2.4 GHz (quieter next to the analog front end); `2g` the reverse. With `5g` and no 5 GHz AP the station never connects: hold BOOT 6 s (forget WiFi), which also sets it back to `auto`. The setup portal's own AP always stays on 2.4 GHz. |
| `led_order` | `auto` (default), `grb`, `rgb` | Immediate. Colour byte order of the on-board status LED. The DevKitC-1's WS2812 takes G, R, B; the Waveshare ESP32-C5-WIFI6-KIT's pixel takes R, G, B, so the same bytes look green on one and red on the other. `auto` picks by the flash chip's real size (32 MB or more: Waveshare, `rgb`). Stored in its own NVS key like `mains`. Check with `cmd=led_test`. |
| `refsub`, `refsub_tc`, `refsub_gate` | any | Accepted and ignored. The 1 Hz template subtraction of earlier builds was removed; the keys stay so older exported settings import |
| `chN_name` | 1-7 characters | Immediate |
| `chN_pga` | 1, 2, 4 .. 128 | Restarts acquisition |
| `chN_phase` | -512..511 modulator clocks | Restarts acquisition |
| `chN_gcal` | 0.5..1.5 | Restarts acquisition |
| `chN_ocal` | ±8388607 counts | Restarts acquisition |
| `chN_div` | 0.001..1 | Immediate (scaling only) |
| `chN_amp` | 0 (unknown) .. 100000 | Immediate (scaling only) |
| `chN_sens` | 0 (unknown) .. 10000 V/(m/s) | Immediate (scaling only) |
| `wifi_ssid`, `wifi_pass` | | Import and console only. Reboot. |

`osr` 128 and 256 (16 and 32 kSPS) and `decim` above 18 used to be accepted. Neither worked: one task wake per sample can't keep up above 8 kSPS, and the 255-tap FIR stops rejecting aliases past decimation 18. A stored config with those values falls back to OSR 4096 or decim 10 at boot.

`N` is 0 or 1. A POST to `/api/config` applies every known key in the body. One bad value rejects the whole request and changes nothing. The reply says whether acquisition restarted and whether a reboot is needed.

## Bench commands

```
curl -d cmd=mux -d ch=0 -d mode=short http://vseismo/api/acq/cmd   # ADC noise floor on CH0
curl -d cmd=zero -d ch=0 http://vseismo/api/acq/cmd                # fold the mean into OCAL, save
curl -d cmd=mux -d ch=0 -d mode=normal http://vseismo/api/acq/cmd
curl -d cmd=sync http://vseismo/api/acq/cmd
curl -d cmd=led_test http://vseismo/api/acq/cmd                    # LED red, green, blue, 1 s each
```

`led_test` works at any time. If the LED shows green first, red and green are swapped: set `led_order` the other way.

`sync`, `mux` and `zero` need running acquisition: while the ADC is missing they return `"ok":false` with `acquisition not running`. A `sync` or `mux` still queued when acquisition restarts is dropped. `mux` isn't saved. While a channel is off `normal`, `/api/acq` shows it and every output sample of that channel carries wave flag bit 4 (CH0) or 5 (CH1), so a recorder can mark or drop it. `zero` assumes the chip subtracts OCAL from each result, as the ADS131M02 datasheet describes. Confirm the sign once on the bench: after `zero`, the shorted-input mean should land near 0, not double.

## Backup and restore

```
curl http://vseismo/api/config/export > vseismo.cfg
curl --data-binary @vseismo.cfg http://vseismo/api/config/import
```

Use `--data-binary`, since plain `-d` strips the newlines. Passwords aren't exported.

## Firmware

```
curl --data-binary @build/vseismo.bin http://vseismo/api/fw/upload
```

The image is checked (chip ID, app descriptor, project name `vseismo`) before anything is erased. The new image boots on probation. It must reach the network with the web server up and no Class-A fault within `CONFIG_SEISMO_OTA_VERIFY_S` (300 s), or the bootloader rolls back.

---

Part of [esp32seismo](https://github.com/vpatoka/esp32seismo) by Vlad Patoka, VE3VPT ([www.patoka.ca](https://www.patoka.ca)).
