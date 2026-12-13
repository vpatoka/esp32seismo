# EQAMP Tuning

How to set the two trimmers on each channel of the Webtronics EQAMP, and how to get the measured gain into the station (`chN_amp`) and from there into StationXML.

Values here are for the 10 Hz build with the gain jumper in on both channels, as fitted on our board. See the [README](../README.md#signal-chain) for the signal chain.

## The two trimmers

Each channel has two 50k trimmers:

| Silkscreen | Ref | Next to | Sets |
|---|---|---|---|
| Gain | R9 | LT1007 (U1) | LF411 (U2) stage gain, 1 + R9 / 5.1k = x1 to x10.8 |
| Offset | R24 | NE5534 (U4) | DC level at the channel output |

Fully counter-clockwise is minimum gain.

### Gain jumpers

Each channel has a two-pin jumper on its first stage: JP1 for channel 1 (Z here), JP2 for channel 2 (H). Check both before tuning.

| Jumper | First stage | Channel gain, 33.5 or 158 x (1 + R9 / 5.1k) x 6.1 | Gain 1000 needs R9 at |
|---|---|---|---|
| In | x33.5 | about 204 to 2208 | about 20k, 40 % of the pot |
| Out | x158 | about 964 to 10400 | about 200 ohm, the very CCW end |

Use jumper in for geophones (Larry's doc says the same). With it out, gain 1000 sits at the end of the pot where the setting is touchy, and most of the travel goes to gains that clip at a few hundredths of a mm/s. A channel that still reads too high with the Gain pot fully CCW has its jumper out. Fit or pull jumpers with the power off.

### Order: gain first, then offset

```
input ── U1 LT1007 ── U2 LF411 (Gain) ── RC + 3 Sallen-Key ── C16/R22 high-pass ── U3D ── RC ── U4 NE5534 (Offset) ── out
          x33.5        x1..x10.8           U3A..U3C              138 s, tau 22 s                    x6.1
```

C16 blocks every DC offset ahead of it. Turning the gain pot can't move the output DC for good, but it does throw a step through the high-pass that takes about 2 minutes (5 tau) to die away. Set the gain, wait, then set the offset. Touching the gain pot again means waiting and checking the offset again.

### Two offset layers

| Layer | Removes | How |
|---|---|---|
| R24, hardware | Amplifier offset (U3D, U4) | Trimmer, inputs quiet |
| `chN_ocal`, firmware | ADC offset only | `cmd=zero` with the channel on `mux=short` |

Run `zero` on the shorted ADC input, not on the amplifier signal. Otherwise OCAL also absorbs the amplifier offset, and its temperature drift stops being visible in the data.

## Tools

- DMM with a DC range good to 1 mV
- Function generator that goes down to 1 Hz (a DDS unit). Phone and sound-card generators are AC coupled and don't reach 1 Hz
- Resistors for an input divider: 100k and 100 ohm, 1 % or better
- A shorting link for the amplifier inputs
- The station running, its web page or `curl`

Disconnect the geophones for all of this. A connected geophone is part of the input network and records the bench being bumped.

## Plain English walkthrough (with a generator)

The short version of Steps B and C. Do Step A (ADC zero) once beforehand. One channel at a time.

### Before you start

- Unplug the geophones from the amplifier.
- Power everything on and let it warm up for 5 minutes.
- Open the station's web page so you can see the numbers.

### 1. Build a small divider

The generator can't make a signal small enough on its own, so two resistors shrink it about 1000 times:

- a 100k resistor from the generator output to the amplifier input
- a 100 ohm resistor from the amplifier input to ground

1 volt from the generator becomes about 1 millivolt at the amplifier, roughly what a geophone produces.

### 2. Set the generator

1. Sine wave, 50 Hz.
2. Multimeter on AC volts across the generator output (before the resistors). Turn the amplitude until it reads 1.000 V.
3. Change the frequency to 1 Hz. Leave the amplitude alone.

A multimeter can't read a 1 Hz signal properly, so set the level where the meter is accurate, then change the frequency. The generator keeps the same level.

### 3. Set the gain

1. Turn the Gain trimmer (near the LT1007) all the way counter-clockwise. That's the lowest gain.
2. Watch "mV at the amplifier" for that channel on the web page.
3. Turn the Gain trimmer slowly clockwise until it reads about 989 mV. That's a gain of 1000.
4. Let it sit for a few seconds and note the average reading.

### 4. Tell the station the gain

Divide the reading by 0.989. If the page settles at 1003 mV, the gain is 1003 / 0.989 = 1014. Enter it as the channel's gain in the settings panel: `ch0_amp` for the vertical, `ch1_amp` for the horizontal.

### 5. Set the offset

1. Disconnect the generator and short the amplifier input to ground with a wire.
2. Wait 2 to 3 minutes. The amplifier needs that long to settle after the gain trimmer moved.
3. Multimeter on DC volts at the channel output. Turn the Offset trimmer (near the NE5534) until it reads close to 0, within 5 millivolts either way.

### 6. Other channel, then write it down

Repeat for the second channel and keep a record: trimmer position, reading, gain, offset, date and temperature.

### Rules to remember

- Gain first, then offset. Moving the gain trimmer upsets the offset for a couple of minutes.
- Touched a trimmer later? Measure again and update the station's gain number.
- Every gain number change means a new StationXML file.

## Step A: ADC zero

Per channel, N = 0 and 1:

```
curl -d cmd=mux -d ch=N -d mode=short http://vseismo/api/acq/cmd
# wait a few seconds, check /api/acq: mux "short", mean steady
curl -d cmd=zero -d ch=N http://vseismo/api/acq/cmd
curl -d cmd=mux -d ch=N -d mode=normal http://vseismo/api/acq/cmd
```

After `zero` the shorted mean should be near 0. If it doubles instead, the OCAL sign is wrong; see [API.md](API.md#bench-commands).

## Step B: gain

The site file defines the amplifier gain at 1 Hz (`passband_hz: 1.0`). At 1 Hz the 10 Hz build is flat to well under 0.1 dB, and one period fills exactly one of the station's 1 s statistics windows.

1. Divider at the channel input: 100k in series from the generator, 100 ohm from the input to ground. With the board's own 10k input in parallel the shunt is 99.0 ohm, so the ratio is 99.0 / 100099 = 1 / 1011.
2. Set the generator to 1.000 V rms. A DMM can't read 1 Hz AC reliably: set the level at 50 Hz on the meter, then switch the generator to 1 Hz. A DDS generator's amplitude doesn't change with frequency. Input is now 0.989 mV rms.
3. Start with the Gain pot fully counter-clockwise (about x204), then turn it until `amp_mv` in `/api/acq` (rms at the EQAMP output, AC) reads the target. For gain 1000 that's 989 mV.
4. Read `amp_mv` over several seconds and average. Gain = `amp_mv` / 0.989.
5. Set it: `curl -d ch0_amp=<gain> http://vseismo/api/config` (scaling only, takes effect immediately).
6. Repeat on the other channel. The same tone into both channels at once also shows their phase match.

`amp_mv` uses `chN_div`, default 1 / 10.1 from the 0.1 % divider resistors. At the levels above the ADC sees about 98 mV rms, far from clipping.

### Generator example: HP 3312A

The 3312A covers 0.1 Hz to 13 MHz and has a step attenuator down to about 1 mV, but keep the divider: at 1 mV nothing on the bench can check the level, and the divider lets the generator run at 1 V where the DMM is accurate.

1. Function: sine.
2. Modulation and sweep: off. The 3312A has a second, modulating generator; make sure nothing reaches the main output.
3. DC offset: off or centred at zero. The EQAMP input is DC coupled and the first two stages multiply DC by up to about 360 before C16 blocks it. A stray offset can saturate them. The divider cuts what's left by 1011.
4. Attenuator: 0 dB. Set the level with the amplitude knob against the DMM.
5. Ignore the amplitude dial: it's calibrated into 50 ohm. Into the 100k divider the output is about twice the dial reading. The DMM reading is what counts.
6. Frequency: about 1 Hz. The dial isn't precise there, and doesn't need to be: the amplifier is flat within 0.1 dB from 0.5 to 2 Hz. The scope shows one cycle per second.
7. Level check: with the scope, compare Vpp at 50 Hz and at 1 Hz on the same range. A relative reading is much better than the scope's absolute 2 to 3 %. Equal readings confirm the amplitude didn't change with frequency.
8. Reading: the frequency isn't exactly 1.000 Hz, so the 1 s `amp_mv` windows don't hold whole cycles and wobble a little. Average 10 or more.

The 50 ohm output impedance adds 0.05 % to the 100k series resistor; ignore it.

### Without a generator: DC step

Rougher, but needs only an AA cell and the same divider. Measure the cell with the DMM (DC is accurate), switch it onto the divider, and read the step height in the output samples (`/api/wave`) 0.5 to 1 s after the edge. The 10 Hz filter has settled by then. The high-pass has drooped by e^(-t / 22 s), 2 to 4 %: multiply the reading by e^(t / 22). Average the on and the off edges. Expect a few percent; use the tone for the final value.

## Step C: offset

1. Wait 2 to 3 minutes after power-on or the last touch of the Gain pot.
2. Short the channel input (generator and divider off).
3. Turn the Offset pot until the output reads 0 within about 5 mV. Either:
   - a DMM on the channel output, or
   - the station: offset at the output in mV = `mean` x `lsb_uv` / `div` / 1000, from `/api/acq`. With PGA 1 one count is 0.143 uV at the ADC, so 5 mV at the output is about 3500 counts.

5 mV out of +-10 V costs nothing in headroom. Don't chase the last millivolt; it drifts with temperature.

## With an oscilloscope

A scope doesn't replace the DMM for the numbers, but it shows what the numbers can't.

1. Generator level at 1 Hz: read it directly, 1.000 V rms = 2.83 Vpp. A scope is typically good to 2 to 3 %, so the DMM at 50 Hz stays the reference for the final level. Use the scope to confirm a clean sine with no DC offset.
2. Output while turning the Gain pot: probe the channel output. Look for a clean sine, flat tops (clipping), distortion, or fast fuzz riding on it (the NE5534 oscillating).
3. Channel match: the same 1 Hz tone into both channels, both outputs on the scope. The sines should overlap. In XY mode matched channels draw a thin diagonal line; an ellipse is a phase difference, a slope other than 45 degrees a gain difference. At 1 Hz XY traces slowly: use persistence or roll mode.
4. Filter check: keep the generator level, step the frequency and compare the output with the 1 Hz amplitude. The 10 Hz build should give:

   | Frequency | Output vs 1 Hz |
   |---|---|
   | 5 Hz | 89 % |
   | 8.7 Hz | 71 % (-3 dB) |
   | 10 Hz | 52 % |
   | 12 Hz | 19 % |
   | 15 Hz | 4 % |

   Far off this means a different build or a wrong part.
5. Power: AC coupled on the supply input and on the EQAMP rails. Look for ripple and DC-DC switching noise, and for bursts in step with WiFi transmit.
6. Hum and interference: inputs shorted, output at the highest sensitivity. 50/60 Hz hum or bursts point at grounding or RF pickup.

Not useful for: the 1 mV signal at the amplifier input (that's at the scope's own noise floor, measure before the divider), and the offset trim (a few mV of DC error; use the DMM).

The scope's ground clip is tied to mains earth. Clip it only to the EQAMP ground, and expect the scope itself to add some hum during item 6. Running the station from a battery, or the scope from its own battery, keeps that loop out.

## Choosing the gain

Clip points for a geophone at 28.8 V/(m/s) (the usual figure for a 375 to 380 Ω, 4.5 Hz element) and +-10 V out, in the passband. Scale by 28.8 / your loaded sensitivity:

| Gain | Input clip, peak | Ground velocity clip, peak |
|---|---|---|
| 204 (min) | 49 mV | 1.7 mm/s |
| 500 | 20 mV | 0.69 mm/s |
| 1000 | 10 mV | 0.35 mm/s |
| 2208 (max) | 4.5 mV | 0.16 mm/s |

Start at 1000. After the noise survey at the site, raise it only if the quiet-night background at the ADC sits less than about 10 dB above the shorted-input floor (Step A, the noise spectrum under Noise diagnostics on the web page). Lower it if local events you care about clip.

Keep `chN_pga` at 1. Any PGA gain makes the ADC clip before the amplifier does: PGA 2 caps the amplifier output at about 6 V.

## Geophone natural frequency and damping: release test

Measures each geophone's natural frequency and damping as wired on the EQAMP, with the geophone left connected and untouched, while the station keeps recording. StationXML needs both (the `sensor` block in [`tools/stationxml`](../tools/stationxml/README.md)).

### What you need

- A 1.5 V cell and a 1 MΩ resistor (brown, black, green). Check the resistor with a DMM: 1 mΩ or no resistor would put the full cell across the coil and slam the mass onto its stop.
- A lead with a crocodile clip, and a DMM probe.

### Doing it

1. Wire one series chain: crocodile clip, cell, 1 MΩ, probe tip. Wrap the resistor's free leg around the probe tip so the resistor sits at the tip; the wire behind it then sits behind 1 MΩ and picks up no hum.
2. Clip the crocodile to the channel's input GND terminal on the EQAMP.
3. Press the tip on the channel's signal terminal, hold it steady for about 5 s (wrist braced), then lift it in one motion. Lifting is the measurement.
4. Wait about 10 s, repeat: 5 presses per channel. Note the UTC time.
5. Pick a quiet time: no HVAC or pumps, nobody walking near the geophones. Cell polarity doesn't matter, keep it the same for all presses.

Through 1 MΩ the cell is a 1.5 µA current source. It moves the mass a few micrometres without loading the coil, so the damping seen is the damping in normal use (coil, damping shunt and the EQAMP's 10k). Nothing can be damaged: even a slip onto the wrong terminal is harmless at 1.5 µA.

### Reading it

Each make and each break is a current step into the geophone terminals. The voltage there is

`V(s) / I = R_dc + K · s / (s² + 2hω0 · s + ω0²)`

with `R_dc` the coil, shunt and 10k in parallel, h the total damping as wired, and `K = S² / m` (S the loaded sensitivity, m the moving mass). The station records that voltage after the EQAMP filter, so fit the model through the filter: for the 10 Hz build, two RC poles at 9.82 Hz, Sallen-Key stages at 9.91 Hz (Q 0.56), 10.36 Hz (Q 0.81) and 10.22 Hz (Q 2.25), and the high-pass (the `amplifier` block in `site.example.yaml` holds the same values). Convert counts to input volts with `chN_div` and `chN_amp`, take 0.6 s before to 2 s after each edge, search f0, h and the edge time on a grid, and solve the two amplitudes and a baseline by linear least squares. A good edge fits within about 1 %. With a damping near 0.5 the ringing is gone in a few tenths of a second, so reading peaks by eye doesn't work; the fit does.

- Releases are the cleaner edges: a press bounces, a lift doesn't. A horizontal geophone also records floor tilt as the person holding the probe shifts weight, so expect more scatter on H than on Z.
- The electrical step gives `R_dc`. With a known coil (datasheet) on one channel it gives the current, which checks that channel's `chN_amp` independently, and then the other geophone's terminal resistance, which tells you the value of any damping shunt without opening anything.
- Sensitivity comes out only as `S² / m`. With the moving mass from a datasheet that gives S; without it, use a comparison with a reference station.

### Results on this station (2026-12-13)

| | Z, vintage Lipe 4.5 Hz element | H, LGT-4.5H |
|---|---|---|
| Natural frequency | 4.55 Hz (four edges, ± 0.05 Hz) | 4.65 Hz (median of the release edges, spread 4.05 to 5.15) |
| Damping as wired | 0.54 | 0.56 (spread 0.56 to 0.68) |
| Terminals ∥ 10k | 320 Ω, so a damping shunt of about 2.5 kΩ across a 380 Ω coil | 361 Ω from the datasheet coil, giving 1.50 µA: exactly 1.5 V / 1 MΩ |
| Sensitivity, loaded | about 22 V/(m/s) if the moving mass is 11.3 g, scaling with √mass; settled by an event comparison | 27 to 31 V/(m/s) with the datasheet mass, against 27.7 from the datasheet |

## When to recheck

- Any touch of a trimmer: new gain measurement, new `chN_amp`, new StationXML (change `site.start`, keep the old file)
- Offset in an unheated enclosure: at the turn of each season. The gain doesn't drift measurably; the offset does
- After replacing an op-amp or any filter part

---

Part of [esp32seismo](https://github.com/vpatoka/esp32seismo) by Vlad Patoka, VE3VPT ([www.patoka.ca](https://www.patoka.ca)).
