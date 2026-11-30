# Period extension (offline, experimental)

Makes a 4.5 Hz geophone record look like one from a lower-corner sensor, for looking at events. It works on copies of miniSEED, such as files cut from the gateway's SDS archive, and writes a new file. It never touches the archive or the station, and it isn't for the live recording path or for despiking.

## What it does

A geophone's velocity response falls 12 dB per octave below its natural frequency. The filter divides that response out and puts a lower-corner one in its place (the WinQuake / WinSDR / Bob McClure form):

```
H(s) = (s² + 2 h_g ω_g s + ω_g²) / (s² + 2 h_t ω_t s + ω_t²)
```

`g` is the real geophone and `t` the target. H is 1 far above both corners and (f_g / f_t)² at DC, so the target corner is also the cap on the boost. Noise is boosted by exactly that much where the geophone is weak:

| Target, from a 4.5 Hz geophone | Largest boost |
|---|---|
| 2 Hz (default) | 14 dB |
| 1 Hz | 26 dB |
| 0.5 Hz | 38 dB |

Targets below 2 Hz need `--allow-low`, and the tool prints the boost it applies. The analog filter goes through the bilinear transform with pre-warped corners and runs causally. A band view follows, by default from the target to 8 Hz (zero phase, below the EQAMP's 10 Hz low-pass); `--no-band` skips it.

The output keeps the input's network, station and channel codes but gets its own location code (`PE` by default), so it can't be mistaken for raw data. Amplitudes stay in counts: this is a shape correction, not a calibration.

## Run

```sh
docker build -t vseismo/period-extend tools/period_extend
docker run --rm -u "$(id -u):$(id -g)" -v "$PWD":/work vseismo/period-extend \
    event.mseed -o event_pe.mseed --site site.yaml --channel EHZ --plot event_pe.png
```

```
XX.VSEIS.00.EHZ: 4.5 Hz h=0.6 -> 2.0 Hz h=0.707, boost up to 14.2 dB, +10.8 dB at 2.0 Hz, band 2.0-8.0 Hz
wrote event_pe.mseed (1 traces, location PE)
```

- `--site` reads `natural_hz` and `damping` per channel from the `tools/stationxml` site file: the shared `sensor` block, with a channel's own `sensor` values on top. `--natural` and `--damping` override it.
- `--target-hz`, `--target-damping` (default 0.707), `--band LO HI`, `--location`, `--force` to overwrite an existing output. Gaps stay gaps: each continuous piece is filtered on its own.

## Before trusting a result

- Use measured natural frequency and damping. A wrong corner reshapes the record near and below it.
- Compare with the same event on a nearby reference station (a broadband or 1 Hz sensor, fetched with ObsPy's FDSN client), deconvolved to a common response, in the band where both are above their noise. Start at 2 to 8 Hz and only go lower once that agrees.
- Check the noise before the event in the output: if it rises as much as the event, the extension has reached the sensor's noise.

## Files

| File | |
|---|---|
| `period_extend.py` | The tool |
| `test_period_extend.py` | Boost equals (f_g / f_t)² at DC and stays under it, flat far above the corners, a 2 Hz signal comes back at the target response within 2 %, low targets refused without the flag, per-channel site values, CLI writes a copy and never over an input |
| `Dockerfile`, `requirements.txt` | ObsPy 1.4.2 image; the tests run during the build |

---

Part of [esp32seismo](https://github.com/vpatoka/esp32seismo) by Vlad Patoka, VE3VPT ([www.patoka.ca](https://www.patoka.ca)).
