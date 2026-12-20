# esp32seismo

**Two geophones, one instant: a Webtronics seismic amplifier digitized by an ADS131M02 on the ESP32-C5**

    ╔═══════════════════════════════════════════════════════════════════════╗
    ║                                                                       ║
    ║   ██╗   ██╗███████╗███████╗██╗███████╗███╗   ███╗ ██████╗             ║
    ║   ██║   ██║██╔════╝██╔════╝██║██╔════╝████╗ ████║██╔═══██╗  ADS131M02 ║
    ║   ██║   ██║███████╗█████╗  ██║███████╗██╔████╔██║██║   ██║  ESP32-C5  ║
    ║   ╚██╗ ██╔╝╚════██║██╔══╝  ██║╚════██║██║╚██╔╝██║██║   ██║  IDF v6.1  ║
    ║    ╚████╔╝ ███████║███████╗██║███████║██║ ╚═╝ ██║╚██████╔╝  2 x 4.5Hz ║
    ║     ╚═══╝  ╚══════╝╚══════╝╚═╝╚══════╝╚═╝     ╚═╝ ╚═════╝             ║
    ║                                                                       ║
    ║                    ││ │ │          ││ │││  │ │    │                   ║
    ║   Z  ──────────────┼┴┬┼─┴─┬────────┼┼┬┼┴┼─┬┼─┴─┬──┴──┬────────────    ║
    ║                    │ ││   │        ││││ │ ││   │     │                ║
    ║                    │   │           ││││ ││││ │ │   │     │            ║
    ║   H  ──────────────┴─┬─┴───────────┼┼┼┼┬┼┼┴┼┬┼─┼─┬─┴──┬──┴────────    ║
    ║                      │             │││││││ │││ │ │    │               ║
    ║                    P               S                                  ║
    ╠═══════════════════════════════════════════════════════════════════════╣
    ║    4.5 Hz ──►  EQAMP  ──►  ADS131M02  ──►  ESP32-C5  ──►  web, OTA    ║
    ║                            de VE3VPT - Vlad                           ║
    ╚═══════════════════════════════════════════════════════════════════════╝

## Table of Contents

- [Introduction](#introduction)
- [The Station](#the-station)
  - [On the Station's Own Page](#on-the-stations-own-page)
  - [On the Gateway](#on-the-gateway)
  - [Geophone Enclosure (3D)](#geophone-enclosure-3d)
- [Project Status](#project-status)
- [Features](#features)
- [Hardware](#hardware)
  - [Signal Chain](#signal-chain)
  - [Board and Pin Map](#board-and-pin-map)
  - [ADC 15 Click Changes](#adc-15-click-changes)
  - [Power](#power)
- [Timing](#timing)
  - [ADC Clock](#adc-clock)
  - [Wall Clock](#wall-clock)
  - [Rate Measurement](#rate-measurement)
  - [Sample Timestamps](#sample-timestamps)
  - [Edge Timing](#edge-timing)
  - [Bench Checks for Timing](#bench-checks-for-timing)
- [Firmware Architecture](#firmware-architecture)
- [Talking to the Station](#talking-to-the-station)
  - [First Boot](#first-boot)
  - [Web Page](#web-page)
  - [HTTP API and curl](#http-api-and-curl)
  - [USB Console](#usb-console)
  - [BOOT Button](#boot-button)
- [Faults](#faults)
- [Building and Flashing](#building-and-flashing)
- [Over-the-Air Updates](#over-the-air-updates)
- [Configuration](#configuration)
  - [Site Defaults](#site-defaults)
- [Repository Layout](#repository-layout)
- [Roadmap](#roadmap)
- [License and Author](#license-and-author)

---

## Introduction

A home seismic station built around Larry Cochrane's Webtronics 3-channel seismic amplifier, the board many Public Seismic Network stations ran with WinSDR and WinQuake. Two 4.5 Hz geophones, one vertical and one horizontal, feed two amplifier channels. Here that's a vintage Lipe Resistance Products element on Z and an LGT-4.5H on H; any 4.5 Hz moving-coil pair works, with its sensitivity set per channel.

The original plan used an AD7177. Its channels share one converter behind a mux, so they're never sampled at the same instant. esp32seismo replaces it with a TI **ADS131M02** on a MikroE ADC 15 Click: one modulator per channel, both clocked together. An **ESP32-C5-DevKitC-1-N8R8** on **ESP-IDF v6.1** reads it, filters it down to 100 SPS, timestamps every sample in UTC and serves a tuning page over WiFi. The **Waveshare ESP32-C5-WIFI6-KIT** runs on the same carrier once its R39 is removed (a 0 Ω link from GPIO6, the SPI clock, to its battery-sense circuit), and the station runs on it now.

The infrastructure (WiFi on 2.4 and 5 GHz, captive portal, OTA with rollback, USB console, event log) comes from the esp32nixie project. The signal chain and the input network follow Larry's PSN-ADC24 digitizer.

## The Station

| | |
|---|---|
| ![The assembled station on the bench: enclosure, geophone housing and cables](doc/images/station-overview.jpg) | ![Inside the enclosure](doc/images/station-enclosure.jpg) |
| The assembled station before installation: the enclosure, the geophone housing (front left) and its cable | Inside: the carrier with the ESP32-C5 and the ADC 15 Click (top left), the mains zero-cross comparator and transformer, the DIN-rail supply, and Larry's EQAMP (bottom) |
| ![8.192 MHz ADC clock on the scope](doc/images/adc-clock-8192khz.jpg) | ![60 Hz mains zero-cross on the scope](doc/images/mains-zero-cross-60hz.jpg) |
| The 8.192 MHz ADC clock at CLKIN. The station measures it against the GPS PPS to a few parts per billion | The mains zero-cross output into GPIO3, 60 Hz, that drives the mains frequency and mains clock |

Since 2026-12-20 the geophones are sealed and buried about half a metre down, the horizontal one pointing at true north, on shielded Cat5e. The photos and screenshots on this page are from before that, with the sensors indoors. Below 3 Hz the buried pair is already far quieter than the house floor was; the night-time comparison and the rename of `EH1` to `EHN` come next.

### On the Station's Own Page

Everything below is served by the ESP32 itself, with nothing else on the network. Screenshots from 2026-12-13, sensors indoors on the bench.

![Live drum and channel readouts](doc/images/web-drum.png)

The live drum: the last 60 seconds of both geophones at 100 SPS, Z (vertical, blue) and H (horizontal, red). This window caught a vehicle passing about 20 m away: a short, sharp burst on Z and longer ringing on H. Each lane scales to its own peak, so compare amplitudes with the readouts underneath, not by eye. The status line says what the samples rest on: ADC running at 100.00 SPS output, timestamps from the GPS PPS (NTP only names the second), the ADC's 8.192 MHz clock measured at +2.88 ppm against GPS, and no faults. Per channel the readouts walk the chain back to the ground: counts, µV at the ADC pin, mV at the amplifier output, and ground velocity in µm/s from the measured amplifier gain and the geophone sensitivity.

![Mains frequency panel](doc/images/web-mains.png)

The mains panel compares two clocks at the same reference edge. The reference is the station's system clock, disciplined to the GPS PPS. The clock under test counts 60 mains cycles as one second, from the TLV3501 zero crossings. The upper chart is the grid frequency over the last 10 minutes in mHz from 60 Hz (here within ±25 mHz), estimated from the phase of the zero crossings once a second and cross-checked against a 60 s pulse count. The lower chart is the mains clock's drift against GPS since the anchor: the grid ran 597 ms ahead after 2 hours. Grid operators correct this time error over the day, so it wanders back and forth rather than growing without limit.

![Noise spectrum](doc/images/web-spectrum.png)

The noise spectrum under "Noise diagnostics": a Welch power spectral density of the last few minutes, skipping any segment with a flagged sample. Its shape is the instrument: the 4.5 Hz geophones roll off below their corner, the EQAMP's 8-pole low-pass cuts in above 10 Hz, so ground motion shows as the hump from about 4 to 10 Hz. Past 20 Hz the curves flatten into the electronics floor. Indoors the hump is mostly the house itself.

### On the Gateway

The gateway (a small Debian box, see [`gateway/`](gateway/README.md)) turns the station's stream into miniSEED, keeps the archive and serves SeedLink. It also draws a helicorder page on the LAN, updated every few minutes, with the last 24 hours of both channels and the mains charts below.

![Mains phase over 13 days](doc/images/gw-mains-phase.png)

Mains phase: the mains clock minus the GPS reference, one point per complete minute, over about 13 days. This is the grid's time error as a clock would see it: it drifts a second or two either way and gets pulled back by the operator's time-error correction. The long slide near day 5 sits in the older cycle-count records, which the chart itself flags as possibly drifting; gaps are restarts and bench work.

![Mains frequency stability](doc/images/gw-mains-mdev.png)

Mains frequency stability, as modified Allan deviation against averaging time. At one minute the grid frequency wanders by about 1.5 parts in 10⁴; averaging longer helps until about two hours (about 6 parts in 10⁵), and past that the curve turns up again as the slow time-error corrections take over. The table on the right lists each point and how many overlapping terms it rests on.

The 24-hour helicorders for EHZ and EH1 will join these once a clean day has been recorded.

### Geophone Enclosure (3D)

The 3D model of the geophone enclosure part is in [`doc/3D/vseismo3d.step`](doc/3D/vseismo3d.step): STEP AP242, one solid body, dimensions in millimetres, exported from Onshape. It opens in FreeCAD, Fusion, Onshape and most other CAD tools. Shared under the same licence as the rest of the repository.

## Project Status

| Phase | Content | State |
|---|---|---|
| 1 | ADS131M02 driver, acquisition, FIR decimation, timing, tuning page, portal, OTA, console | running on the assembled station: 1000 SPS in, 100 SPS out, 0 CRC errors |
| 1b | Timing: 1 Hz rate fit, slewed SNTP clock, DS3231 discipline, MCPWM edge capture, PSRAM ring | running with GPS PPS as the reference (sample-count timestamps) and MCPWM capture; the DS3231 SQW reference stays selectable (`ref=rtc`) |
| Bench | Pins, ADC ID and clock, CRC, shorted-input floor, offset trim, test levels, [timing checks](#bench-checks-for-timing) | done: pins, ADC, CRC, shorted-input floor, offset trim, test levels, MCPWM capture, EQAMP gain and filter on both channels ([generator](doc/Tuning.md)), geophone natural frequency and damping ([release test](doc/Tuning.md#geophone-natural-frequency-and-damping-release-test)). Open: the vertical geophone's sensitivity (comparison with a reference station on a regional event), the remaining timing checks |
| 2 | Gateway: `/api/wave` into miniSEED, SDS archive and SeedLink on a small Debian box ([`gateway/`](gateway/README.md)), with helicorder images on the LAN; relay variants in [`examples/`](examples/README.md) | running: records into the SDS archive, catch-up after outages verified; helicorder ready to deploy |
| Mains | 60 Hz on GPIO3: PCNT counting with a 14 ms lockout, frequency from edge timing, mains clock | running on the station |
| 3 | Minimum-phase FIR, GPS NMEA if needed, channel phase match, enclosure | |

## Features

- **Simultaneous sampling** of both channels on one ADS131M02, at 1000 SPS from an 8.192 MHz clock
- **Decimating FIR** down to 100 SPS: 201 taps, linear phase, integer math on the sample path
- **UTC timestamps** on every output sample, corrected for the ADC and FIR delay: from the sample count against GPS PPS (µs-grade), or from an SNTP clock that is slewed, never stepped. Each sample says which.
- **Every sample period counted**: a sample read late or failing its CRC is held at the last good value and flagged, so the time grid never slips
- **Three ADC clock paths**: external oscillator, crystal-derived LEDC, or the stock LTC6903
- **Rate measurement** against a GPS PPS or DS3231 1 Hz edge: a least-squares fit over 300 edges, to about 0.01 ppm, with its own uncertainty
- **Hardware edge capture** (opt-in): DRDY and the 1 Hz edge latched by an MCPWM timer, free of interrupt jitter
- **Mains frequency** (opt-in, `mains=1`): 60 Hz zero-cross on GPIO3, in one of two builds. The default build times each edge on the same capture timer, with grid time error, dip counting and a storm breaker that keeps a noisy input away from acquisition. The counting build (`-D VSEISMO_MAINS_PCNT_DIAG=ON`) counts pulses in hardware (PCNT) between 1 Hz reference edges: a hardware glitch filter removes the chatter, a 14 ms lockout drops extra edges inside a cycle, and a storm guard stops the counter if the input runs away. The accepted edges are also timed: a least-squares fit once a second gives the frequency to about 0.3 mHz, with 60 s mean, minimum and maximum, and the exact cycle count drives the mains clock and cross-checks the frequency. See `doc/API.md`, "/api/status: mains"
- **Up to 44 minutes of history** at 100 SPS in PSRAM, with catch-up reads for a recorder that fell behind
- **Tuning page**: live drum-recorder trace, per-channel readouts in counts, µV, mV and µm/s, a noise spectrum (under Noise diagnostics: Welch PSD of clean segments, with band RMS), settings, bench tests
- **Bench tests** without a soldering iron: shorted inputs, test levels, offset zero, filter sync
- **WiFi** on 2.4 and 5 GHz, IPv4 and IPv6, open setup AP with a captive portal
- **OTA**: upload a `.bin` from the browser or curl, header checks before erase, rollback if the new image fails its self-test
- **Four ways in**: web page, HTTP API, USB console, BOOT button

## Hardware

### Signal Chain

```
Z 4.5Hz ─┐                                    9.1k / 1.0k 0.1 %    ADC 15 Click        ESP32-C5-DevKitC-1
H 4.5Hz ─┴─ Webtronics EQAMP (±10 V out) ──── 47 nF C0G ────────── ADS131M02 ── SPI ── N8R8
                                                                   CLKIN 8.192 MHz     web, OTA, console
```

- **Amplifier:** LT1007 input stage, LF411 gain trim, LF444 8-pole low-pass (the 10 Hz build, -3 dB near 8.7 Hz; Larry's schematics show a TL074 and an 18 Hz build too), 1-pole high-pass, NE5534 driver, ±10 V out. At gain ×1000 the analog chain lands near 105 to 110 dB, which sets the bar for the ADC.
- **Trimmers:** Gain and Offset on each channel. Setting them and measuring the gain for `chN_amp`: [`doc/Tuning.md`](doc/Tuning.md).
- **Divider:** 9.1k over 1.0k gives 0.099, so ±10 V becomes ±0.99 V. A ±12 V rail clip still stays inside the ±1.2 V full scale.
- **RC:** 47 nF across the 1.0k puts a pole near 3.7 kHz. That's ample anti-aliasing for the ΔΣ modulator.

### Board and Pin Map

ESP32-C5-DevKitC-1-N8R8: single-core RISC-V, 8 MB flash, 8 MB PSRAM.

| Signal | GPIO | Click pin |
|---|---|---|
| SPI SCK / MOSI / MISO | 6 / 8 / 9 | SCK / SDI / SDO |
| ADC chip select | 10 | CS |
| DRDY | 1 | INT |
| SYNC/RESET | 0 | RST |
| LTC6903 select (programmed in `ltc6903`, powered down otherwise) | 24 | PWM |
| LEDC clock to CLKIN (optional) | 7 | SDA (CLKIN after the clock mod), through carrier JP1 3-4 |
| 1 Hz reference (GPS PPS or DS3231 SQW) | 23 | |
| I2C SDA / SCL (DS3231, optional) | 4 / 5 | |
| RGB LED / BOOT button | 27 / 28 | on board (colour order per board, see "Status LED") |

- Never touched: 13/14 (USB JTAG), 15 (PSRAM CS) and 16 to 22 (flash and PSRAM).
- GPIO 11/12 (UART0, the DevKit's second USB port) are left free. Data leaves over WiFi through `/api/wave`.
- DS3231 SQW: on the common breakout modules SQW sits right next to 32K. Wired to the wrong pin, the log says `No SQW edge on GPIO23 5 s after start`. `ref=rtc` drives the DS3231 even with `rtc=0`, since its SQW only runs once configured. The DS3231's seconds roll over on the falling SQW edge; the rate fit works on either edge, so `ref_edge` only matters when comparing phases on a scope.
- The map follows the esp32nixie pin audit. Check it against the DevKitC-1 pinout before the first power-up.

### ADC 15 Click Changes

The stock Click wires its screw terminals straight to the ADC pins and clocks the ADC from an LTC6903 that's only good to about 1 %. For seismic use:

1. **Inputs:** fit the divider and RC above on each channel. 0.1 % resistors keep the two channels matched.
2. **Clock:** cut the LTC6903 to CLKIN trace, then wire LTC6903 pin 6 (CLK) to the unused SCL header pin and ADS131M02 pin 17 (CLKIN) to the unused SDA header pin. Both clocks then pass through the mikroBUS socket, and the 2x3 JP1 on the carrier picks the source:

   | JP1 shunt | Source | `clk_src` |
   |---|---|---|
   | 1-2 | 8.192 MHz CTS CB3LV oscillator (Y1 on the carrier), or a TCXO on the same footprint | `ext` |
   | 3-4 | GPIO7 LEDC, 8.000 MHz | `ledc` |
   | 5-6 | The Click's own LTC6903, back through SCL | `ltc6903` |

   Going back to the stock clock is a shunt move, not a resolder. Always fit one shunt: with none, CLKIN floats and the ADC stops. On an unmodified Click JP1 does nothing and only `ltc6903` works. Use SCL and SDA, not AN (next to RST) and never the 5V pin. Count from GND on that row (9 GND, 10 5V, 11 SDA, 12 SCL): a wire one pin off toward GND lands CLKIN on 5V, which goes nowhere on the carrier. After the mod the Click carries clocks on SCL and SDA, so keep it off any other host's I2C bus.
3. **Supply:** feed the Click from its own low-noise 3.3 V LDO with a ferrite, not from the DevKit 3V3 pin. The Click ties AVDD and DVDD together.

### Power

The [carrier board](hardware/carrier/README.md) holds the DevKit, the ADC 15 Click and a ZS-042 DS3231 on headers, plus the power, the analog front end and the ADC clock.

- **One DIN-rail Mean Well, 21.4 to 24 V DC, 0.5 A or more.** Its two paralleled output pairs feed the EQAMP (J7) and the carrier (P1) separately, so the carrier's WiFi current steps stay off the amplifier's input diode and reservoir capacitor. On the carrier it goes through a fuse, a reverse diode and a TVS. Keep the trim at 24 V or below.
- **Not the EQAMP's J8, never its J9.** J9 is the amplifier's own regulated ±12 V analog supply, and WiFi transmit bursts would land in its gain-1700 chain.
- Check the supply terminals, trim and polarity before wiring: see [Mean Well power wiring checks](hardware/carrier/README.md#mean-well-power-wiring-checks).
- A Murata switching module makes 5 V for the DevKit. A separate ferrite and LDO make a quiet 3.3 V just for the Click.
- Each EQAMP channel arrives as a signal and ground pair, and stays a pair down to its ADC input (pseudo-differential). That cancels the few mV across the power return wires, so the extra ground link R30 stays unfitted unless hum shows up.

## Timing

### ADC Clock

| Source | Accuracy | Rate at OSR 4096 | `clk_src` |
|---|---|---|---|
| 8.192 MHz oscillator or TCXO | ±20 to 50 ppm, or ±0.5 to 2.5 ppm | 1000 SPS exactly | `ext` |
| ESP32 LEDC, 48 MHz XTAL ÷ 6 | ±10 to 20 ppm | 976.5625 SPS | `ledc` |
| On-board LTC6903 | about ±1.1 % plus drift | about 1000 SPS | `ltc6903` |

`clk_src` must match the carrier's JP1; the firmware can't see the shunt. A mismatch shows as a wrong measured rate against the 1 Hz reference, or as no DRDY at all.

In `ext` and `ledc` the firmware powers the LTC6903 down (CNF 11). After the clock mod its output sits on SCL, right next to CLKIN on SDA. Left alone it would run at about 1.04 kHz from power-up, or near 8 MHz after a switch away from `ltc6903`. `ltc6903` mode wakes it again (about 100 µs).

### Wall Clock

SNTP sets the system clock hourly, in immediate mode, so log times are exact. An optional DS3231 seeds it at boot and holds it between syncs. Sample timestamps don't follow the system clock's steps; see below.

The first server comes from DHCP option 42, so a LAN time server is used when the network offers one; the four pool servers stay behind it as fallback. lwIP is built with round-trip compensation and reply checking. On pfSense: serve NTP on LAN (Services > NTP), then set NTP Server 1 to the router's LAN address (Services > DHCP Server > LAN). The boot log then shows `SNTP started: DHCP 10.10.10.1, then 0.pool.ntp.org, ...`; without option 42 it says `DHCP none` and the first sync comes about 15 s later. After a reconnect the clock polls right away.

Every SNTP reply is checked before it touches the clock. Times outside build date minus a day to 2106 are rejected. Once synced, a reply that would move the clock by more than 200 ms plus 50 ppm drift since the last sync is held, re-polled after 30 s, and applied only if the next one agrees within 100 ms. On a congested uplink one reply can sit in a queue for most of a second; without the check it would shift the timestamps and rename the PPS seconds. `time.ntp_rejected` in `/api/status` counts what was held or rejected.

The DS3231 is written at a second boundary only when it needs it: the first SNTP sync after boot, after its oscillator-stop flag, and once a day. Each write restarts its countdown and moves the SQW phase, so with the SQW as the rate reference the fit restarts once after a write.

### Rate Measurement

A 1 Hz edge on GPIO23 (GPS PPS or DS3231 SQW) is compared against the ADC sample count. At each edge the firmware interpolates the fractional sample position, then fits a straight line through the last 300 positions. The slope is the true sample rate, whatever drives CLKIN; the same fit gives the ESP32 crystal error.

- **Why a fit:** averaging second-to-second counts turns timing jitter straight into rate noise (about 1.4 ppm at 10 µs of interrupt jitter). The fitted slope has error σ·√(12/N³), about 0.01 ppm from the same edges.
- **Robust:** edges at the wrong spacing are ignored, edges far off the line are dropped as outliers, and the fit restarts after a gap over 30 s, five outliers in a row, or an acquisition restart.
- **Reported:** `/api/status` `ref` gives the rate, its ppm error, the fit's own 1σ, the edge count and the rejects.

### Sample Timestamps

An output sample stands for an input-sample position: the count at its newest input, minus the ADC filter delay (0.75 periods at OSR 4096: sinc³ at 1024 then sinc¹ at 4) and the FIR delay ((taps − 1) / 2). That position is turned into UTC by one of two models. Every sample records which one, as its time quality.

| Quality | When | How | Grade |
|---|---|---|---|
| `pps` | GPS PPS and a valid rate fit | Position on the fitted line through the PPS edges. The PPS edge defines the second, SNTP only names it (to the nearest second). | µs |
| `ntp` | SNTP, no usable PPS | DRDY time through a sample clock that follows the system clock but changes rate by at most 500 ppm | ms, never steps |
| `rtc` | DS3231 seed, no SNTP yet | Same, from the RTC-seeded clock, set at the RTC's seconds rollover | within 3 ms at boot (the boot log gives the figure), then RTC drift (2 ppm, 0.17 s a day) |
| `none` | No wall-clock time | Samples carry no UTC | |

- **No steps:** an SNTP correction of 10 ms is slewed into the sample clock over 20 s. Only a change over 0.5 s (a leap second, a bad RTC seed) is applied at once.
- **Holdover:** the `pps` model holds for 30 s after the last good edge. Meanwhile the sample clock is steered to PPS time, with the crystal drift fed forward, so losing PPS hands over to `ntp` without a jump.
- **DS3231 SQW** improves the rate only. Its edges aren't UTC seconds, so it never gives `pps`.
- **No NMEA needed:** with GPS, SNTP names the second the PPS edge starts.

Host simulation, with the real timing code, a 23.4 ppm fast ADC clock, a 12 ppm fast ESP crystal, 10 µs of interrupt jitter and ±3 ms SNTP steps:

| Case | Result |
|---|---|
| GPS PPS | 1.7 µs rms from true time |
| PPS lost, 30 s holdover | within 1.3 µs |
| Handover to SNTP after holdover | no jump: 525 ppm worst between neighbouring samples |
| No PPS, an hour of SNTP steps | SNTP-grade (ms), never a step |

### Edge Timing

`capture` chooses how DRDY and the 1 Hz edge get their time. It takes a reboot.

| `capture` | How | Timing noise |
|---|---|---|
| `isr` (default) | A GPIO interrupt reads esp_timer | about 10 µs under WiFi load |
| `mcpwm` | One MCPWM capture timer latches both edges in hardware at 6.25 ns, kept as µs | 0.3 µs rms (the µs rounding) |

- With `mcpwm`, simulated rate-fit error drops from 0.014 to 0.0003 ppm. Interrupt latency spikes under WiFi load no longer reach the timestamps.
- **Self-checking:** each latched edge must land just before its interrupt. One that doesn't is counted in `/api/acq` `cap_bad` and timed from the interrupt instead, so a faulty capture path falls back to `isr` accuracy instead of giving wrong times. `drdy_rate` checks the edge count against the nominal rate once a second, on both paths.
- If the capture timer can't be set up, the station falls back to `isr` and says so in `/api/acq` `capture`.
- `mcpwm` stays opt-in until it has passed the bench checks below.

### 1 Hz Interference

SQW (or PPS) switching on the 1 Hz reference input can put a small 1 Hz line, with harmonics, into the channels. The firmware keeps GPIO23's internal pull-up off, which removed the part that came from its current. It doesn't subtract what is left: a station-side template can't tell interference from repeatable ground motion, and it can replay what it learned. The counts stay as the ADC produced them; any such correction belongs offline, on a copy, with provenance. The `refsub` settings of earlier builds are accepted and ignored.

### Bench Checks for Timing

1. Boot log: PSRAM found and tested, `Output ring: 262144 samples (6144 KB) in PSRAM` or `Output ring: 131072 samples (3072 KB) in PSRAM`. Verify the selected capacity in `/api/acq` (`ring_len`).
2. ADC: STATUS DRDY bits set on new data, `stale_frames` and `overruns` at 0 in steady state, `drdy_rate` within a few tenths of a percent of `fs_in`.
3. With GPS PPS and `capture=isr`: `time.quality` reaches `pps` after 10 edges. Note `ref.rate_sigma_ppm`.
4. With `capture=mcpwm`: the boot log confirms both capture channels, `cap_bad` and `drdy_rate_bad` stay at 0, `overruns` stays flat across a settings save, and `rate_sigma_ppm` drops by more than ten times. Then `mcpwm` can become the default.
5. Settings saves: most write a few hundred bytes with no effect on the stream. About one in six fills an NVS page, and the page erase stalls the stream for about 17 ms (16 to 20 held samples in `overruns`). That stall must not move the sample grid: `edge_fixes` may step, `ref.rate_rejects` must not. Bench, 40 saves with a changed value: 7 erase stalls, 5 edge fixes, 0 rejects. Writing an unchanged value doesn't touch flash at all (NVS skips identical blobs).

## Firmware Architecture

C only, native IDF APIs, no Arduino, no managed components.

| Context | Priority | Job |
|---|---|---|
| Acquisition | 24 | DRDY accounting, SPI frames, FIR, output ring, statistics |
| WiFi driver | 23 | IDF |
| lwIP tcpip | 18 | IDF, SNTP callback |
| Timebase | 10 | 1 Hz rate fit, PPS timestamp model, sample-clock slew, DS3231 (owns I2C), prints the acquisition log lines |
| httpd | default | API and page |
| Captive DNS, button | 5, 4 | Housekeeping |
| Mains (with `mains=1`) | 3 | Default build: zero-cross period fit, grid time error, dips, storm breaker service. Counting build: 1 s edge-timing fit, anchors the mains clock to UTC |
| LED | 2 | Housekeeping |

- **One owner per peripheral:** acquisition owns SPI, timebase owns I2C.
- **ISRs only timestamp, count and notify,** from IRAM, and keep running through flash writes. Every DRDY edge is counted, so a sample read late or failing its CRC is held and flagged rather than dropped, and the sample count stays on the true grid.
- **Lock-free output ring:** the acquisition task never waits on an HTTP reader. At boot, try 262144 samples (6 MiB) when there is a contiguous PSRAM block and at least 1 MiB of PSRAM to spare. Fall back to 131072 samples (3 MiB, about 22 minutes at 100 SPS), then 4096 samples in internal RAM. History is lost on reboot.
- **Acquisition above WiFi, and no console I/O on the sample path.** The ADC FIFO holds two conversions (2 ms at 1000 SPS). The task runs above the WiFi driver, and its log lines go through a small ring that the timebase task prints.
- **No flash writes while sampling, except on request.** A flash write turns the cache off and stops every task, so conversions past the FIFO's two are lost. WiFi keeps its config in RAM (credentials come from our own config blob), and lwIP doesn't store the DHCP lease. Config saves and OTA still write flash, and the samples they cost show up as gap-flagged output. PHY calibration is written only when the stored copy is missing or stale.
- **Settings changes** restart acquisition in place, with no reboot.

## Talking to the Station

### First Boot

1. Flash over USB.
2. With no WiFi saved, the board opens the open network `VSEISMO-xxxx`, and the setup page pops up.
3. Pick a network. Both bands are fine, and on a dual-band AP the station takes the stronger radio.
4. Open `http://<ip>/`. The trace starts as soon as the ADC answers.

### Web Page

- A drum-recorder trace of both channels, plus readouts in counts, µV at the ADC, mV at the amplifier and µm/s of ground velocity. The trace is drawn on a time axis from each reply's `t0_us`: a gap keeps its real width (a light band, with its length when there's room), whether samples were lost or acquisition restarted with the sequence running on, and the UTC grid and flag bands stay on the same axis. Before the station has wall-clock time the axis runs on the sample count.
- A mains panel with the DS3231 and TLV3501 clocks and a 10-minute deviation chart.
- The noise spectrum sits in the collapsed Noise diagnostics panel and is computed only while open. It is a Welch PSD of the last 2 minutes: 10 s Hann segments with 50 % overlap, and only segments without a gap or a sample flagged gap, CRC, unsettled or clip (bench-input flags are kept, so a shorted-input floor still works). The caption gives the number of segments used and skipped, and the RMS and median ASD over 1 to 10 Hz and 5 to 35 Hz per channel, in counts or µV at the ADC. A channel with a resistor or short on its input is the electronics floor to compare the sensor channel with.
- Panels for settings, bench tests, firmware updates and the log.
- The page is one file with no external resources, and it shows the curl hints even with scripts off.

### HTTP API and curl

The API is the contract; the page is one client of it. Full reference: [`doc/API.md`](doc/API.md).

```
curl http://vseismo/api/status
curl http://vseismo/api/acq
curl 'http://vseismo/api/wave?since=0&max=100'
curl 'http://vseismo/api/wave?since=118000&max=1000&order=oldest'   # catch up, see "pending"
curl -d osr=4096 -d decim=10 http://vseismo/api/config
curl -d cmd=mux -d ch=0 -d mode=short http://vseismo/api/acq/cmd
```

### USB Console

Open the USB Serial/JTAG port in any terminal and type `help`.

```
vseismo> status
vseismo> set ch0_amp 1000
vseismo> set ch1_name N
vseismo> sync
```

`status` shows the ADC, rates, per-channel statistics, time, WiFi and faults. Settings follow the same rules as the HTTP API.

### BOOT Button

| Hold | Action |
|---|---|
| 3 s | Reboot |
| 6 s | Forget WiFi, reboot into the setup portal |
| 10 s | Factory reset |

## Faults

| Class | Bits | Behaviour |
|---|---|---|
| A | Abnormal reset, I2C init, task init | Latched until reboot, solid red LED, blocks the OTA self-test |
| Process | ADC missing, RTC missing or lost power, I2C recovered, 1 Hz reference lost, CRC errors, overruns, clipping, no wall-clock time, ADC reset or resynced on its own, mains input switched off by the storm breaker | Web page and log, clear when the cause clears |

### Status LED

Green means every peripheral is fine; red means something needs attention. One pattern at a time, the first that applies:

| State | LED |
|---|---|
| Firmware upload in progress | magenta, fast blink |
| Class A fault | red, steady |
| WiFi setup portal | blue, blink |
| ADC missing | red, double blip |
| Degraded: 1 Hz reference lost, RTC missing or lost power, I2C recovered, ADC CRC errors, overruns or self-reset, mains storm | amber, double blip |
| WiFi down | amber, slow blink |
| Waiting for the first SNTP sync | cyan, double blip |
| All good | green, double blip (heartbeat) |

Clipping doesn't change the LED: it's the signal, not the hardware. Boards fit different pixels: the DevKitC-1's WS2812 takes G, R, B, the Waveshare ESP32-C5-WIFI6-KIT's takes R, G, B. `led_order=auto` (the default) picks by the flash size (32 MB or more is the Waveshare); `grb` or `rgb` sets it by hand. `cmd=led_test` (the LED colour test button under Bench tests) shows red, green and blue for 1 s each to check.

A missing ADC is deliberately a process fault, so a bare DevKit can still take firmware updates.

## Building and Flashing

```
idf61                         # source ~/esp/esp-idf-v6.1.0/export.sh
idf.py set-target esp32c5     # once, or after deleting sdkconfig
idf.py build
idf.py -p /dev/ttyACM0 flash monitor
```

`sdkconfig.local` is layered over `sdkconfig.defaults`. After editing either one: `rm sdkconfig && idf.py build`.

## Over-the-Air Updates

```
curl --data-binary @build/vseismo.bin http://vseismo/api/fw/upload
```

The page has the same upload under "Network and firmware".

- **Checks before erasing:** the chip ID, the app descriptor and the project name.
- **Probation:** the new image boots on probation and must reach the network with the web server up within 300 s, or the bootloader rolls back.
- **USB once:** the partition table (two 3 MB slots on 8 MB flash) only changes over USB.

## Configuration

Settings live in one versioned NVS blob and can be exported and imported as plain text:

```
curl http://vseismo/api/config/export > vseismo.cfg
curl --data-binary @vseismo.cfg http://vseismo/api/config/import
```

| Group | Keys |
|---|---|
| Acquisition | `clk_src`, `clk_hz`, `osr`, `decim`, `taps` |
| Per channel (N = 0, 1) | `chN_name`, `chN_pga`, `chN_phase`, `chN_gcal`, `chN_ocal`, `chN_div`, `chN_amp`, `chN_sens` |
| Timing | `ref`, `ref_edge`, `rtc`, `capture` |
| Mains | `mains` (own NVS key, outside the blob, so an OTA rollback keeps the config) |
| Station | `station`, `network` |
| Network | `hostname`, `port`, `login`, `user`, `pass`, `wifi_band` (`auto`, `2g`, `5g`) |

### Site Defaults

A new board, a factory reset or an erased flash starts from generic defaults: no reference, `isr` capture, mains off, and zero offset trim, gain and sensitivity. To have a station come back with its own calibration instead, copy `main/site_defaults.example.h` to `main/site_defaults.h` (git-ignored), fill in the values and rebuild with `idf.py fullclean build`.

- Covered: `ref`, `capture`, `mains`, and per channel `chN_ocal`, `chN_amp`, `chN_sens`. A macro left out keeps the generic default.
- Used only when NVS holds no usable settings. Stored settings always win, so the same build on a configured station changes nothing.
- The values describe one station's ADC, amplifier and geophones. The boot log says when they're in use, so another board flashed with the build shows it.
- No WiFi credentials or passwords: join WiFi through the portal after a wipe. Keeping an exported settings file is still the full backup.

## Repository Layout

| Path | Role |
|---|---|
| `main/vseismo.c` | Boot order, WiFi STA/AP, status LED, BOOT button, OTA self-test |
| `main/ads131m0x.c` | ADS131M0x driver, CRC check, LTC6903 programming and power-down |
| `main/acq.c` | DRDY interrupt and MCPWM capture, acquisition task, clock paths, FIR, output ring, statistics |
| `main/timebase.c` | SNTP, DS3231 holdover, 1 Hz rate fit, PPS timestamp model, slewed sample clock |
| `main/mains.c` | Optional mains zero-cross on GPIO3: edge capture, storm breaker, 60 Hz period fit, grid time error |
| `main/mains_pcnt_diag.c` | Replaces `mains.c` with `-D VSEISMO_MAINS_PCNT_DIAG=ON` (and `sdkconfig.pcnt_diag`): PCNT pulse counts gated by the 1 Hz reference, 14 ms lockout, storm guard, 1 s edge-timing fit, count cross-check, mains clock |
| `main/web_server.c` | Config, HTTP API, OTA writer, captive portal routes |
| `main/site_defaults.example.h` | Template for per-station factory defaults (`main/site_defaults.h`, git-ignored) |
| `main/console.c` | USB console |
| `main/captive_dns.c`, `event_log.c`, `ds323x.c` | Shared with esp32nixie |
| `main/io_map.h` | Pins, priorities, constants |
| `main/www/` | Tuning page and portal page |
| `doc/API.md` | HTTP API contract |
| `doc/images/` | Station photos and scope shots (metadata stripped) |
| `doc/3D/` | 3D model of the geophone enclosure part (STEP) |
| `gateway/` | Gateway: bridge from `/api/wave` to miniSEED, ringserver, SDS archive, SeedLink (Docker Compose) |
| `examples/` | Other setups: the gateway on a QNAP NAS in relay mode, and the public relay on an OpenBSD VPS |
| `tools/stationxml/` | StationXML generator: full response from geophone to counts, read from the station's settings, per-channel sensor values and polarity (ObsPy, Docker) |
| `tools/period_extend/` | Offline, experimental period extension of 4.5 Hz geophone records: miniSEED copies in, a new file with its own location code out, boost capped by the target corner (ObsPy, Docker) |
| `partitions.csv` | Dual-slot OTA layout |
| `hardware/carrier/` | Carrier board rev A: generator, schematic and placement drawings, KiCad netlist |

## Roadmap

- **Bench bring-up:** pins, CLKIN modification, noise floor with shorted inputs, offset trim sign, CRC coverage, the [timing checks](#bench-checks-for-timing)
- **Edge capture:** make `capture=mcpwm` the default once it passes the bench
- **Gateway:** deploy [`gateway/`](gateway/README.md), open the SeedLink port forward, and join a public network that takes the feed
- **GPS PPS:** a module on GPIO23, for `pps` time quality and "clock locked" in the miniSEED headers
- **Filters:** a minimum-phase FIR option for sharper P-wave onsets
- **Phase match:** between the two amplifier channels, measured with one test tone into both
- **Timing:** GPS NMEA, only if PPS plus SNTP proves not enough

## License and Author

MIT. See the SPDX headers in the sources.

**Author:** Vlad Patoka, VE3VPT, [www.patoka.ca](https://www.patoka.ca)

Designed and built by Vlad Patoka, VE3VPT, who builds measurement projects like this one for fun and cares about the details: sample timing to the microsecond, clocks disciplined against references, and the math behind every filter and fit. More projects and contact: [www.patoka.ca](https://www.patoka.ca).

The amplifier and the PSN-ADC24 design are Larry Cochrane's (Webtronics). Their schematics and firmware are on his GitHub.

    ╔═══════════════════════════════════════════════════════════════════════╗
    ║                                                                       ║
    ║                              73 de VE3VPT                             ║
    ║                             www.patoka.ca                             ║
    ║                                                                       ║
    ║                  "Larry's amplifier, TI's converter,                  ║
    ║                             a 2026 brain"                             ║
    ║                                                                       ║
    ╚═══════════════════════════════════════════════════════════════════════╝
