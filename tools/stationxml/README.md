# StationXML generator

Builds the FDSN StationXML file for a vseismo station: where it is, what its channels are, and the full instrument response from ground velocity to counts. Receiving networks and tools such as ObsPy and SeisComP need it to turn counts into m/s.

The script reads the station's live settings (`/api/config`, `/api/acq`), so the gains match the tuning page. A site file supplies the rest: coordinates, channel orientation, and the component values of the analog filters.

## Response chain

| Stage | Model | From |
|---|---|---|
| 1. Geophone | 2 zeros at 0, 2 poles from natural frequency and damping | site file (`sensor`), gain from the station's `chN_sens` |
| 2. Amplifier | EQAMP, 10 Hz build: 1-pole high-pass at 0.0072 Hz, 8-pole low-pass (2 RC poles at 9.82 Hz, 3 Sallen-Key pairs near 10 Hz), -3 dB at about 8.7 Hz | site file (`amplifier`, from the schematic), gain from `chN_amp` |
| 3. Divider | 9.1k/1.0k with 47 nF: one pole at about 3.8 kHz | site file (`divider`), ratio from `chN_div` |
| 4. ADC | 2^23 / (1.2 V / PGA) x gcal counts per volt | `chN_pga`, `chN_gcal` |
| 5. sinc3 | modulator rate / OSR, unity gain (droop under 0.1 dB below 40 Hz) | `clk_hz`, `osr` |
| 6. FIR | the firmware's 201-tap Blackman windowed sinc, decimate by 10 | same formula as `fir_design()` in `main/acq.c`, Q30-rounded |

The firmware already subtracts the filter group delay from every timestamp (100.750 ms at 100 SPS and OSR 4096: 0.750 ms of ADC filter plus 100 ms of FIR), so each decimation stage carries `correction = delay`. Readers then leave the times alone.

Coordinates are always rounded to 0.01 degree (about 1 km).

## Run

Build once (the tests run during the build):

```sh
docker build -t vseismo/stationxml tools/stationxml
```

Copy `site.example.yaml` somewhere outside the repo, fill it in, then:

```sh
docker run --rm --network host -v "$PWD":/work vseismo/stationxml \
    --station-url http://192.168.1.50 --site site.yaml -o XX.VSEIS.xml --plot XX.VSEIS.png
```

```
EHZ: 1.69e+10 counts/(m/s) at 6.0 Hz, 100 SPS, filter delay 100.75 ms (already removed from the timestamps)
EH1: 1.69e+10 counts/(m/s) at 6.0 Hz, 100 SPS, filter delay 100.75 ms (already removed from the timestamps)
wrote XX.VSEIS.xml
wrote XX.VSEIS.png
```

The script refuses to run while `chN_amp` or `chN_sens` is 0 on the station, because the file would claim a sensitivity nobody measured. `--draft` uses the site file's `gain_nominal` and `sensitivity_nominal` instead and marks the station "DRAFT" in the file. That's fine for checking the shape, but don't publish it. How to measure the amplifier gain for `chN_amp`: [`doc/Tuning.md`](../../doc/Tuning.md).

Offline, `--config-json` takes a saved `{"config": <GET /api/config>, "acq": <GET /api/acq>}` in place of a live station.

The output is validated against the FDSN StationXML schema before it is written. Check the plot: a band from about 4 to 9 Hz peaking near 6 Hz, falling 12 dB per octave below the 4.5 Hz geophone corner, and steeply above 9 Hz (-5 dB at 10 Hz, about -29 dB at 15 Hz).

## Per-channel sensor and polarity

The shared `sensor` block covers both channels unless a channel has its own. Z and H here are different elements (a Lipe on Z, an LGT-4.5H on H), so each channel gets its own values. These are this station's, measured by the release test in [`doc/Tuning.md`](../../doc/Tuning.md#geophone-natural-frequency-and-damping-release-test):

```yaml
channels:
  - {code: EHZ, adc_channel: 0, azimuth: 0, dip: -90,
     sensor: {description: "Lipe 4.5 Hz vertical", natural_hz: 4.55, damping: 0.54, measured: true}}
  - {code: EH1, adc_channel: 1, azimuth: null, dip: 0,
     sensor: {description: "LGT-4.5H", natural_hz: 4.65, damping: 0.56, measured: true}}
```

- A channel's `sensor` values override the shared ones; anything it leaves out comes from the shared block.
- `measured: false` adds a comment that the natural frequency and damping are nominal.
- `polarity` is `normal` (default) or `reversed`, and should only be set once measured (a tap test or a known event). SEED readers expect a reversed output as orientation, so a reversed vertical is written with dip +90 and a reversed horizontal with its azimuth turned by 180 degrees, each with a comment. A reversed horizontal without a measured azimuth gets only the comment.
- A site file without these keys gives the same file as before.

This documents the instrument as it is: gain, amplitude and phase response, and polarity per channel. Until the values are measured, generate with `--draft` and keep the file for experiments, not for calibrated velocity.

## When to make a new file

StationXML is versioned by date. Change `site.start` and regenerate when anything in the chain changes: amplifier gain, geophone, orientation, location, sample rate. Keep the old file: data recorded before the change still needs it.

## Files

| File | |
|---|---|
| `make_stationxml.py` | The generator |
| `site.example.yaml` | Site file template, EQAMP values from the "Chan1-10Hz" schematic (the fitted build), with the 18 Hz values in a comment |
| `test_make_stationxml.py` | FIR matches the firmware, EQAMP model matches the schematic, sensitivity equals the chain product, corrections equal delays, coordinates rounded, schema-valid output, per-channel sensor values, polarity as orientation, unchanged output without the new keys |
| `Dockerfile`, `requirements.txt` | ObsPy 1.4.2 image |

---

Part of [esp32seismo](https://github.com/vpatoka/esp32seismo) by Vlad Patoka, VE3VPT ([www.patoka.ca](https://www.patoka.ca)).
