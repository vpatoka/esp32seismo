# esp32seismo carrier board, rev A

The carrier for [esp32seismo](../../README.md). Three modules plug into female headers on it:

- the ESP32-C5-DevKitC-1
- the MikroE ADC 15 Click
- a ZS-042 DS3231 module

Everything else is on the carrier: the DC to 5 V converter fed from the Mean Well's second output pair, a separate quiet 3.3 V for the ADC, one analog front-end block per amplifier channel, the 8.192 MHz ADC clock, and the GPS PPS input.

It follows the esp32nixie carrier board pattern: one generator script, hand-placed drawings, and a KiCad netlist for layout. The analog reasoning is in [main README, Hardware](../../README.md#hardware). The firmware pin map it matches is in [main README, Firmware Architecture](../../README.md#firmware-architecture).

> [!WARNING]
> **Rev A is a design reference, not a fab-ready board.**
> The drawings are hand placed. `seismo-carrier.net` comes from the same parts list and is the starting point for layout. Before ordering, take these from the vendor drawings:
> - the DevKit outline and header rows, from Espressif's Dimensions v1.2 DXF
> - the Click outline and mikroBUS row spacing, from MikroE
> - the CB3LV footprint in `seismo.pretty`, drawn from the CTS Rev H land pattern, against the part in hand
> - the ZS-042 header position, from the module in hand

## Files

In this folder:

| File | What |
|---|---|
| `seismo-carrier-schematic.svg` | Schematic, net-label style, sections A to G |
| `seismo-carrier-pcb.svg` | Placement, zones, layout rules (no routing) |
| `seismo-carrier.net` | KiCad netlist (s-expression) for Pcbnew Import Netlist |
| `seismo.pretty/`, `fp-lib-table` | Project footprint library `seismo:` (Y1, the CB3LV), picked up when the KiCad project lives in this folder |
| [Netlist](#netlist) below | Net table, generated |
| [Footprints](#footprints) below | KiCad footprint per part, generated |
| `gen_seismo_carrier.py` | Source of all of the above: `python3 gen_seismo_carrier.py .` |

Connections live in the `PARTS` list at the bottom of the script, and the drawing helpers are copied from the Nixie generator. The KiCad steps are the same as in esp32nixie KiCad workflow. Running the script also writes the net and footprint tables as Markdown next to it.

## System wiring

```mermaid
flowchart LR
    AC[AC mains] --> PSU[DIN Mean Well<br/>18-24 V DC]
    PSU -->|pair 1 to J7| EQ[Webtronics EQAMP]
    PSU -->|pair 2 to P1| CB[Carrier<br/>U1 5 V, U2 3.3 V analog]
    GZ[Lipe 4.5 Hz Z] -->|2-pin in| EQ
    GH[LGT-4.5H H] -->|2-pin in| EQ
    EQ -->|CH1 out, 2-pin| P2[P2]
    EQ -->|CH2 out, 2-pin| P3[P3]
    P2 --> CB
    P3 --> CB
    CB -->|P4 to TB1, P5 to TB2| CLICK[ADC 15 Click]
    CLICK ---|J4 J5 mikroBUS, incl. CLKIN and LTC_CLK| CB
    DK[ESP32-C5-DevKitC-1] ---|J1 J3| CB
    RTC[ZS-042 DS3231] ---|J2| CB
    GPS[GPS with PPS] -->|P7| CB
```

- **One block per channel.** Each EQAMP channel has a 2-pin input from its geophone (into the LT1007) and a 2-pin output (signal and ground). The carrier keeps each output pair intact all the way to the ADC: the signal goes through the divider to AINx+, and that channel's own ground return goes to AINx−. That's a pseudo-differential input per channel.
- **One internal supply, two pairs.** A DIN-rail Mean Well AC/DC supply in the enclosure provides 18 to 24 VDC (normally 24 VDC); ours trims down only to 21.384 V. It has two + and two − output terminals, paralleled inside the supply. One pair feeds EQAMP J7, the other feeds carrier P1 directly. So the carrier's WiFi current steps never pass through the EQAMP's input diode, C90 or its ground copper, and the supply's output node is the star point. The EQAMP J8 is not used. Never J9 or the LM7812 output: that's the amplifier's own regulated ±12 V analog supply. The exact supply model and its datasheet clearances remain to be verified.
- **Ground.** The EQAMP and carrier grounds meet at the Mean Well's −V terminals, through their own return wires. Each channel's ground return is its own net, `AMP_GND_Z` (P2-2 to P4-2) and `AMP_GND_H` (P3-2 to P5-1), and goes only to that channel's AINx−, so the few mV across the power return cancel in the ADC. The two meet at the EQAMP, not on the carrier. The optional links R30 and R34 are DNP by default.
- **Two 3.3 V rails, on purpose:**
  - `+3V3` is the DevKit's own LDO. That regulator also feeds the ESP32 radio, so the rail carries WiFi transmit bursts. On the carrier it only feeds the DS3231, the pull-ups and the spare terminal.
  - `+3V3A` is a dedicated quiet rail: 5 V through FB1 into U2. It feeds only the Click and Y1. The Click ties the ADC's AVDD and DVDD to its mikroBUS 3.3V pin, so whatever sits on that pin reaches the analog front end.
- **Not on mikroBUS.** The Click's analog inputs are its own screw terminals. They come from the carrier on short twisted-pair pigtails (P4, P5).
- **Clock through the socket.** After the Click clock mod ([main README, ADC 15 Click Changes](../../README.md#adc-15-click-changes)), ADS131M02 CLKIN sits on the NC SDA pin (J5-6) and the LTC6903 output on the NC SCL pin (J5-5). JP1 on the carrier picks the source, so going back to the stock clock is a shunt move, not a resolder.

## Schematic

![Carrier schematic](seismo-carrier-schematic.svg)

## PCB placement

![Carrier placement](seismo-carrier-pcb.svg)

## Connectors

Screw terminals are Phoenix MKDS 1,5 at 5.08 mm. Module sockets and jumper headers are 2.54 mm.

| Ref | Pins | Function |
|---|---|---|
| P1 | 1 +VIN, 2 GND | Mean Well second output pair (pin 1 +V, pin 2 −V), 21.4 to 24 V |
| P2 | 1 SIG, 2 GND | EQAMP channel 1 output, vertical (Z), ±10 V |
| P3 | 1 SIG, 2 GND | EQAMP channel 2 output, horizontal (H), ±10 V |
| P4 | 1 AIN0+, 2 AIN0− | To the Click TB1, same order as TB1 |
| P5 | 1 AIN1−, 2 AIN1+ | To the Click TB2, same order as TB2, so the pair doesn't cross |
| P7 | 1 +5V, 2 GND, 3 PPS | GPS module power and PPS |
| P8 | 1 IO2, 2 IO3, 3 +3V3, 4 GND | 2: mains zero-cross in. 1: spare, leave unconnected or give it a signal that idles high (MTMS strap, see the pin table) |
| J1, J3 | 2 × 1x16 female | ESP32-C5-DevKitC-1 v1.2 |
| J4, J5 | 2 × 1x8 female, mikroBUS pattern | ADC 15 Click |
| J2 | 1x6 female | ZS-042: 32K, SQW, SCL, SDA, VCC, GND |
| JP1 | 2x3 + shunt | ADC clock. Even pins 2/4/6 bussed to CLKIN (J5-6). 1-2 Y1, 3-4 GPIO7 LEDC, 5-6 LTC6903 (J5-5) |
| JP2 | 3-pin + shunt | 1 Hz reference: 1-2 DS3231 SQW, 2-3 GPS PPS |

## DevKit pin use (v1.2 headers)

| Header pin | Signal | Net | Goes to |
|---|---|---|---|
| J1-1 | 3V3 | +3V3 | J2 VCC, R40/R41/R44, P8-3 |
| J1-3 | GPIO2 | SPARE_IO2 | P8-1. MTMS strap: crystal select in Joint Download Boot only (0 = 40 MHz, 1 = 48 MHz), so keep it high or high-impedance at reset or flashing can fail |
| J1-4 | GPIO3 | SPARE_IO3 | P8-2, mains zero-cross. MTDI strap: SDIO edge only, free in every boot mode we use |
| J1-5 | GPIO0 | G0_SYNC | R15 → Click RST (SYNC/RESET) |
| J1-6 | GPIO1 | G1_DRDY | R14 ← Click INT (DRDY) |
| J1-7 | GPIO6 | G6_SCK | R10 → Click SCK |
| J1-8 | GPIO7 | G7_LEDC | R32 → JP1-3 (LEDC_CLK) |
| J1-9 | GPIO8 | G8_MOSI | R11 → Click MOSI |
| J1-10 | GPIO9 | G9_MISO | R12 ← Click MISO |
| J1-11 | GPIO10 | G10_CS | R13 → Click CS |
| J1-14 | 5V | DK_5V | from +5V through D2 |
| J1-15, J3-1/12/15 | GND | GND | |
| J3-4 | GPIO24 | G24_CS2 | R16 → Click PWM (LTC6903 SEN) |
| J3-5 | GPIO23 | G23_REF | JP2-2, R44 pull-up (DNP) |
| J3-8 | GPIO4 | I2C_SDA | J2-4 |
| J3-9 | GPIO5 | I2C_SCL | J2-3 |
| J1-2, J1-12/13, J3-2/3, J3-7, J3-11, J3-13/14 | RST, GPIO26/25, UART0, GPIO27, GPIO28, USB | not routed | DevKit's own buttons, LED and USB ports |

**Waveshare ESP32-C5-WIFI6-KIT.** Its two 16-pin headers match the DevKitC-1 v1.2 pin for pin (pin 16 of each is its battery line; the carrier leaves both unconnected), so it runs the same firmware on the carrier, external antenna included. Remove R39 first: it's a 0 Ω link from GPIO6, the carrier's SCLK, to the board's battery-sense circuit. With R39 fitted, the ADC sees one clock edge too many or too few per frame, at any SPI speed: every frame fails its CRC and the probe reads junk IDs. With R39 removed it reads 0x2205 with no CRC errors. On the bench this board gave the quietest terminated-input channel of the two. The app's log doesn't reach its native USB port after the ROM lines (an open issue); OTA and the HTTP API work.

## Click pin use (mikroBUS pattern)

| Socket pad | mikroBUS | Net |
|---|---|---|
| J4-1 | AN | not connected |
| J4-2 | RST | ADC_RST (SYNC/RESET) |
| J4-3 | CS | ADC_CS |
| J4-4 | SCK | ADC_SCK |
| J4-5 | MISO | ADC_MISO |
| J4-6 | MOSI | ADC_MOSI |
| J4-7 | 3.3V | +3V3A from U2 |
| J4-8 | GND | GND |
| J5-1 | PWM | ADC_CS2 (LTC6903 SEN) |
| J5-2 | INT | ADC_DRDY |
| J5-3, J5-4 | RX, TX | not connected |
| J5-5 | SCL | LTC_CLK: LTC6903 pin 6 on a modified Click, to JP1-5 |
| J5-6 | SDA | CLKIN: ADS131M02 pin 17 on a modified Click, to JP1-2/4/6 and TP6 |
| J5-7 | 5V | not connected, the Click runs on 3.3 V |
| J5-8 | GND | GND |

## Netlist

Generated. The same data as `seismo-carrier.net`.

| Net | Members |
|---|---|
| GND | C1-2, C2-2, C3-2, C4-2, C5-2, C6-2, C7-2, C12-2, C13-2, D1-2, J1-15, J2-6, J3-1, J3-12, J3-15, J4-8, J5-8, LED1-1, P1-2, P7-2, P8-4, R30-2, R34-2, R43-2, TP5-1, U1-2, U2-2, Y1-2 |
| +3V3 | C13-1, J1-1, J2-5, P8-3, R40-2, R41-2, R44-2, TP3-1 |
| +3V3A | C5-1, C6-1, C7-1, C12-1, J4-7, R31-2, TP4-1, U2-1, Y1-4 |
| +5V | C2-1, C3-1, D2-2, FB1-1, P7-1, R1-1, TP2-1, U1-3 |
| +5V_A | C4-1, FB1-2, U2-3 |
| +VIN | C1-1, D1-1, D3-1, TP1-1, U1-1 |
| +VIN_F | D3-2, F1-2 |
| +VIN_RAW | F1-1, P1-1 |
| ADC_CS | J4-3, R13-2 |
| ADC_CS2 | J5-1, R16-2 |
| ADC_DRDY | J5-2, R14-1 |
| ADC_MISO | J4-5, R12-1 |
| ADC_MOSI | J4-6, R11-2 |
| ADC_RST | J4-2, R15-2 |
| ADC_SCK | J4-4, R10-2 |
| AIN0P | C10-1, P4-1, R20-2, R21-1 |
| AIN1P | C11-1, P5-2, R22-2, R23-1 |
| AMP_GND_H | C11-2, P3-2, P5-1, R23-2, R34-1 |
| AMP_GND_Z | C10-2, P2-2, P4-2, R21-2, R30-1 |
| AMP_H | P3-1, R22-1 |
| AMP_Z | P2-1, R20-1 |
| CLKIN | J5-6, JP1-2, JP1-4, JP1-6, TP6-1 |
| DK_5V | D2-1, J1-14 |
| G0_SYNC | J1-5, R15-1 |
| G1_DRDY | J1-6, R14-2 |
| G6_SCK | J1-7, R10-1 |
| G7_LEDC | J1-8, R32-1 |
| G8_MOSI | J1-9, R11-1 |
| G9_MISO | J1-10, R12-2 |
| G10_CS | J1-11, R13-1 |
| G23_REF | J3-5, JP2-2, R44-1 |
| G24_CS2 | J3-4, R16-1 |
| GPS_PPS | P7-3, R42-1 |
| I2C_SCL | J2-3, J3-9, R41-1 |
| I2C_SDA | J2-4, J3-8, R40-1 |
| LED1_A | LED1-2, R1-2 |
| LEDC_CLK | JP1-3, R32-2 |
| LTC_CLK | J5-5, JP1-5 |
| PPS_IN | JP2-3, R42-2, R43-1 |
| RTC_SQW | J2-2, JP2-1 |
| SPARE_IO2 | J1-3, P8-1 |
| SPARE_IO3 | J1-4, P8-2 |
| XO_EN | R31-1, Y1-1 |
| XO_OUT | R33-1, Y1-3 |
| XO_R | JP1-1, R33-2 |

## Bill of materials

MPNs carried over from the Nixie carrier BOM are marked "as Nixie". The rest are proposals, and their stock is unchecked.

| Ref | Qty | Part | MPN |
|---|---|---|---|
| PSU (inside enclosure) | 1 | DIN-rail Mean Well AC/DC, 18 to 24 VDC output (normally 24 V), 0.5 A or more, feeds EQAMP J7; exact model and temperature derating to verify | Mean Well, model TBD |
| DK1 | 1 | ESP32-C5-DevKitC-1-N8R8 | Espressif |
| Click | 1 | ADC 15 Click | MIKROE-4890 |
| RTC | 1 | ZS-042 DS3231 module | generic, DS3231SN preferred |
| Y1 | 1 | 8.192 MHz 3.3 V HCMOS oscillator, ±50 ppm, −40 to +85 °C, 7 × 5 mm SMD, tri-state enable | CTS CB3LV-3I-8M192000 (ordering code checked, datasheet Rev H) |
| U1 | 1 | 5 V 1.5 A switching regulator, 7805 pinout | OKI-78SR-5/1.5-W36-C (as Nixie) |
| U2 | 1 | 3.3 V 100 mA LDO, TO-92 (1 OUT, 2 GND, 3 IN) | LP2950ACZ-3.3 (pinout checked against the TI datasheet) |
| F1 | 1 | PTC 0.5 A hold | RXEF050 (as Nixie) |
| D1 | 1 | TVS 600 W unidirectional, 28.2 V standoff | P6KE33A |
| D2 | 1 | Schottky 1 A | 1N5817RLG (as Nixie) |
| D3 | 1 | Schottky 1 A, reverse block | 1N5819RLG (as Nixie) |
| FB1 | 1 | Axial ferrite bead on lead, about 70 Ω at 100 MHz, 3.5 × 4.45 mm body | Fair-Rite 2743001112 (confirmed, active) |
| C1 | 1 | 22 µF 50 V electrolytic | EEU-FR1H220 (verify) |
| C2 | 1 | 100 µF 25 V electrolytic | EEU-FR1E101 (as Nixie) |
| C4, C5 | 2 | 10 µF 16 V electrolytic, 5 mm | to choose |
| C3, C6, C7, C12, C13 | 5 | 100 nF 50 V X7R | C320C104K5R5TA (as Nixie) |
| C10, C11 | 2 (buy 4) | 47 nF C0G/NP0, 25 V, ±10 %, radial 5.08 mm, 5.08 × 3.18 mm body | KEMET GoldMax 300 C0G, base C327C (Digi-Key listing checked, active) |
| R20, R22 | 2 (buy 5+) | 9.1k ±0.1 % ±25 ppm/°C metal film, axial 1/4 W, 6.3 × 2.4 mm | Yageo MFP series (Digi-Key listing checked, active) |
| R21, R23 | 2 (buy 5+) | 1.0k ±0.1 % ±25 ppm/°C metal film, axial 1/4 W, 6.3 × 2.4 mm | Yageo MFP series (Digi-Key listing checked, active) |
| R10, R11, R12, R14, R32, R33 | 6 | 33 Ω 1/4 W (R33 at Y1 pin 3) | to choose |
| R13, R15, R16 | 3 | 330 Ω 1/4 W (CS, SYNC/RESET, CS2: not 0 Ω, see the design notes) | to choose |
| R30, R34 (DNP) | 2 | 10 Ω 1/4 W, fit only if hum | to choose |
| R1 | 1 | 2.2k 1/4 W | CF14JT2K20 (as Nixie) |
| R31 | 1 | 10k 1/4 W | CF14JT10K0 (as Nixie) |
| R44 (DNP) | 1 | 10k 1/4 W, leave empty: the RTC module pulls SQW up | CF14JT10K0 (as Nixie) |
| R42 | 1 | 1k 1/4 W | CF14JT1K00 (as Nixie) |
| R40, R41 (DNP) | 2 | 4.7k 1/4 W | CF14JT4K70 (as Nixie) |
| R43 (DNP) | 1 | 2.2k 1/4 W | CF14JT2K20 (as Nixie) |
| LED1 | 1 | 3 mm green | WP710A10GD (as Nixie) |
| P1-P5 | 5 | 2-pos screw terminal, 5.08 mm | 1715721 (as Nixie) |
| P7 | 1 | 3-pos screw terminal, 5.08 mm | 1715734 (verify, as Nixie) |
| P8 | 1 | 4-pos screw terminal, 5.08 mm | to choose |
| J1, J3, J4, J5, J2 | 1 strip | 1x20 female header, cut to length | PPTC201LFBN-RC (as Nixie) |
| JP2, TP1-TP6 | 1 strip | 1x40 male breakaway header | PREC040SAAN-RC (as Nixie) |
| JP1 | 1 | 2x3 male header, 2.54 mm, vertical | to choose (or cut from a 2x40 strip) |
| JP1, JP2 shunts | 2 | Jumper shunt | QPC02SXGN-RC (as Nixie) |
| Mechanical | 4 | M3 nylon standoffs + screws | any |

PCB: JLCPCB or PCBWay, 2 layers, 130 × 90 mm, 1.6 mm, 1 oz, HASL.

## Design notes

- **Divider.** 9.1k over 1.0k gives 0.099. Both halves come from one series (Yageo MFP), so the ratio tracks with temperature in the shed. The EQAMP's ±10 V becomes ±0.99 V, and even a ±12 V rail clip stays at ±1.19 V, inside the ±1.2 V full scale. The 0.1 % parts keep the two channels matched before any calibration.
- **Pseudo-differential per channel.** AINx− is that channel's own amplifier ground, not the carrier ground. A small voltage between amplifier ground and carrier ground then cancels in the ADC instead of landing in the record.
- **No clamp diodes.** A clamp to GND would conduct at about −0.6 V and clip the negative half of the signal. The divider keeps a rail-to-rail amplifier inside the ADC range. If the Click is unpowered, the 9.1k limits the current into its ESD diodes to about 1 mA.
- **RC.** The C327C body is 3.18 mm wide, a little more than the footprint drawing, so leave about 1 mm around C10/C11. 25 V is plenty: C0G doesn't lose capacitance with voltage, and the worst case (divider open) is the amplifier's ±12 V. 47 nF on the 1.0k (about 0.9k Thevenin) puts a pole near 3.7 kHz. That's plenty of anti-aliasing for a ΔΣ modulator running at MHz rates, and it also feeds the ADC's input sampling charge. C0G only, since X7R distorts.
- **Gain error at PGA 1 (about 0.3 %).** The ADS131M02 turns on its input pre-charge buffer only above gain 4. At gain 1 the inputs are unbuffered switched-capacitor inputs. That has two effects:
  - The ADC's differential input impedance (on the order of 330 kΩ at gain 1 in high-resolution mode; check the datasheet table) loads the divider's 9.1k ∥ 1.0k ≈ 0.9k source. That reads about 0.3 % low.
  - The error is nearly the same on both channels, because the dividers match. Measure it once with the "Positive test level" and a known amplifier signal, and trim it with `chN_gcal`.

  The 47 nF also serves as the charge reservoir for each input sample. Keep C10 and C11 at the point where the pigtails leave the board, and keep P4 and P5 short.
- **Ground link.** The supply's −V already joins the amplifier grounds and `GND`, so R30 (`AMP_GND_Z`) and R34 (`AMP_GND_H`) stay DNP. A second hard link would close a loop through the power cable. Fit 10 Ω in both only if hum shows up. Each channel's ground return is its own net, so the router keeps it as its own trace, P2-2 to P4-2 and P3-2 to P5-1, never through the pour and never joined on the carrier. Run the P1 supply pair bundled with the P2/P3 cables to keep the loop area small.
- **+3V3A.** FB1, C4, U2 (LP2950, 100 mA, needs at least 1 µF on its output), C5 and C6.
  - Load is under 30 mA: the ADC, the LTC6903, the Click LED and Y1.
  - Both 3.3 V rails come from the same 5 V, so they rise together, and the Click's 4.7k pull-ups can't back-feed a DevKit that's off.
  - The reverse case does happen: the DevKit on USB with the adapter off. +3V3A is then 0 V while the firmware drives CS, SYNC/RESET and CS2 high and probes the ADC every 5 s. Those lines carry 330 Ω (below).
- **Series resistors** sit at the driving end of every SPI and control line:
  - 33 Ω on SCK, MOSI, MISO, DRDY and the clock paths (R10, R11, R12, R14, R32, R33). They soften edges and damp ringing on the socket-and-header path, which avoids double-counted clock edges. At 8 MHz on short traces it would very likely work without them, so 0 Ω links are fine there.
  - 330 Ω on CS, SYNC/RESET and CS2 (R13, R15, R16). These idle high. With the DevKit on USB and the carrier unpowered they would otherwise back-power the Click through its input ESD diodes; 330 Ω keeps that under 10 mA per pin. Against the Click's 4.7k pull-ups a driven low still reads 0.22 V, far under the ADS131M02's 0.66 V limit, and the extra RC delay is a few ns on lines that switch once per frame. Don't replace these with 0 Ω.
- **Y1, CTS CB3LV-3I-8M192000.** 8.192 MHz, 3.3 V HCMOS, 7 × 5 mm SMD. Pins: 1 enable (open or high = running, low = high impedance), 2 GND, 3 output, 4 VCC. R31 holds enable high, and C12 (100 nF, the datasheet asks for at least 10 nF) sits at pin 4. It's the only SMD part on the board, with large pads that are easy to hand-solder.
  - Footprint `seismo:Oscillator_CTS_CB3LV_7.0x5.0mm` in `seismo.pretty`, from the CTS 008-0256-0 Rev H recommended pad layout: four 1.8 × 2.0 mm pads, 5.08 mm apart in X and 4.20 mm in Y, pin 1 bottom left, numbered anticlockwise. The generator writes it.
  - It sits on +3V3A with the Click, on purpose: on the DevKit's 3.3 V it could drive CLKIN through 33 Ω into an unpowered ADC.
- **JP1, clock select (2x3).** The even pins are bussed to CLKIN, the odd pins are the sources, and one shunt picks one:
  - 1-2: Y1 through R33, exactly 1000 SPS at OSR 4096 (firmware `clk_src=ext`).
  - 3-4: GPIO7 LEDC through R32, 8.000 MHz (`clk_src=ledc`).
  - 5-6: the Click's own LTC6903, back through J5-5 (`clk_src=ltc6903`).
  - Always fit one shunt. With none, CLKIN floats and the ADC stops.
  - On an unmodified Click, J5-5 and J5-6 go nowhere and JP1 does nothing: the stock trace still feeds CLKIN, so use `clk_src=ltc6903`.
  - Each source has its series resistor at its own driving end. The LTC6903 path has none on the carrier; a 33 Ω in the Click bodge wire at LTC6903 pin 6 is optional.
  - In `ext` and `ledc` the LTC6903 output sits on the pin next to CLKIN. The firmware powers it down (CNF = 11, `ltc6903_power_down()` in `main/ads131m0x.c`) whenever `clk_src` isn't `ltc6903`. Route a GND trace between J5-5 and J5-6 out to JP1.
- **1 Hz reference.** JP2 picks the DS3231 SQW or the GPS PPS. Leave R44 empty, and the firmware keeps GPIO23's internal pull-up off: the RTC module's own 4.7k pulls SQW up, and a GPS PPS is push-pull. On the assembled station, with Larry's board unpowered, the internal pull-up current that SQW switched put a 1 Hz square wave of about 25 to 40 µV p-p (referred to Larry's output) into the channels. A bare DS3231 without module pull-ups would need R44 back. R42 protects GPIO23 from a 5 V PPS, and R43 (DNP) turns it into a 1k/2.2k divider if the GPS drives a 5 V PPS.
- **ZS-042.** It has 4.7k pull-ups on SCL, SDA and SQW, so R40/R41 stay DNP. Its charge circuit (200 Ω and a diode from VCC) is meant for an LIR2032. With a plain CR2032, remove the diode.
- **Power, from the Mean Well's second pair.** P1 sees the supply voltage directly, 21.4 to 24 V, with no diode drop in front. The carrier load is on its own pair, so the amplifier's LM7812 and LM2574 (and the C90 they share) don't see the WiFi load steps at all.
  - Not from the LM7812 output: its WiFi steps and the buck's input ripple would land on the LT1007 rail, it would add about 0.9 W average to U30, and the carrier would draw about 2.1 W from the supply instead of about 1.24 W.
  - D1 is a P6KE33A: 28.2 V standoff, above the 24 V maximum trim, so it stays off across the working range. There's no diode cushion in front of P1, so keep the Mean Well at 24 V or below (21.4 V is best, it also keeps U30 cool). An HDR-style 24 V unit trims up to about 29 V, above D1's standoff and the EQAMP's 28 V limit: measure the trim's top end once and note it. At full surge current any of these clamps in the 40s of volts, above U1's 36 V rating; the PTC and the supply's own output protection make that surge unlikely, but D1 alone doesn't guarantee U1 survives one.
  - C1 is rated 50 V, twice the 24 V trim.
  - U1 takes 7 to 36 V. F1 is rated well above 30 V. D3 (40 V) is the only reverse-polarity block on this path: P1 has no EQAMP diode in front of it.
  - D1 sits after F1, so a sustained overvoltage trips the PTC.
  - Adapter budget: the EQAMP's 150 mA, plus the carrier's about 0.11 A peak at 24 V (0.17 A at 16 V), so 0.5 A or more.
  - 5 V budget: about 180 mA average and 450 mA peak for the DevKit, plus about 30 mA for a GPS module, against U1's 1.5 A.
  - D2 keeps the carrier from fighting the DevKit's USB 5 V.

## Shed installation (unheated)

The station lives in an uninsulated shed, so expect −30 °C winter nights, 40 °C summer afternoons and condensation.

- **Keep the CB3LV.** A quartz oscillator moves only tens of ppm across its rated range. The LTC6903 follows its own die temperature, which is exactly what a shed varies all day.
  - Order the industrial grade (−40 to +85 °C). In CB3LV-3I-8M192000, "3" is ±50 ppm and "I" is −40 to +85 °C (CTS ordering table, Rev H). A "C" part is −20 to +70 °C and out of spec on a cold night.
  - Expect about ±50 ppm over temperature. With GPS PPS or the DS3231 on JP2, the firmware measures and tracks the drift. Without a reference, it's up to about 4 s per day at the extremes.
- **TCXO upgrade.** For long runs without GPS, an 8.192 MHz 3.3 V CMOS TCXO in the same 7 × 5 mm size gives about ±0.5 to 2.5 ppm. Check that its pins are 1 enable, 2 GND, 3 out, 4 VCC before swapping it onto the Y1 footprint.
- **DS3231.** Use a ZS-042 with the DS3231SN (TCXO, ±2 ppm), not the DS3231M. An LIR2032 loses much of its capacity in hard frost, so a plain CR2032 with the charge diode removed is often the better winter choice.
- **Electrolytics.** C1, C2, C4 and C5 lose capacitance in the cold, and the LP2950 needs its output capacitor to stay stable. Use parts rated −40 °C (the Panasonic FR series in the BOM is).
- **Condensation.** A sealed enclosure with a desiccant pack, or a vent membrane, matters more than any part rating. Dew on R20-R23 and C10-C11 shows up as drift and noise. Conformal coating of the analog zone is worth considering.
- **Amplifier and sensors.** Temperature also shifts the geophone damping and the EQAMP offset. The EQAMP's 0.05 Hz high-pass removes slow offset drift before it reaches the ADC.
- **Placement.** Put the geophones on a pier or bedrock away from the shed walls, and run the cables slack. Wind on the shed shows up first in the horizontal channel.

## Enclosure and DIN layout

### Enclosure in hand

The box arrived (2026-11-23): the larger plastic class, nominally 19.7 × 15.7 × about 8 in. Measured:

- mounting plate **470 × 370 mm**
- depth **190 mm** (taken as plate to closed lid; if that is the outside depth, the inside is still about 160 to 170 mm)

That is well over the minimum the populated station needs:

- width: 10 + 198 EQAMP + 15 separation + 132 carrier + 10 = **365 mm**
- height: 10 + 148 EQAMP + 15 separation + 90 DIN-device zone + 10 = **273 mm**
- depth: 100 Mean Well projection + rail/backplate allowance + terminal bend and lid clearance = **about 132 to 150 mm**

So every board mounts flat on the plate. No stacking or mezzanine is needed, and the spare area goes into separation between the EQAMP and the mains end. The air volume is about 33 L against about 18 L for the 400 × 300 × 180 class, so the temperature rise from the LM7812 and the Mean Well is lower too.

Keep it sealed: hydrophobic pressure-equalization membrane vent plus a desiccant pack, no openly vented variant. Opaque is better outdoors, since a clear lid in sun adds solar heating. Check that no lid ribs, hinge hardware or molded bosses reach into the board zones.

### Mounting-plate layout

Layout on the 470 × 370 mm plate, coordinates from its upper-left corner:

- EQAMP, 198 × 148 mm: `x=10, y=10`
- carrier, 132 × 92 mm: `x=228, y=10` (20 mm gap). About 110 mm stays clear to the right wall for the DevKit antenna.
- Huawei WD22UGRC GNSS board, 67.2 × 31.8 mm excluding the protruding SMB connector: below the carrier, in an approximately 90 × 50 mm service envelope
- separate DS3232 development board: beside the GNSS board, in a provisional 60 × 50 mm envelope until the board in hand is measured
- mains zero-cross module (small transformer plus front-end PCB), about 90 × 70 mm: `x≈370, y≈190`, at the mains end above the Mean Well, about 160 mm from the EQAMP.
- spare, about 200 × 110 mm under the EQAMP: EQAMP channel 3 wiring, field-cable service loop, desiccant
- one horizontal TS35 rail at about `y=300` across the lower device zone for the Mean Well supply, fuse/disconnect and terminal blocks

```
┌──────────────────────────── 470 × 370 mm plate ─────────────────────────────┐
│ ┌──────────────────────────┐  ┌────────────────┐                            │
│ │ Webtronics EQAMP         │  │ Seismo carrier │  ← DevKit antenna,         │
│ │ 198 × 148, standoffs     │  │ 132 × 92       │    ~110 mm keep-out        │
│ │ geophone inputs at left  │  └────────────────┘                            │
│ │                          │  [WD22UGRC] [DS3232]                           │
│ └──────────────────────────┘                          ┌──────────────┐      │
│   spare ~200 × 110                                    │ zero-cross   │      │
│   (ch 3 wiring, service loop, desiccant)              │ xfmr + front │      │
│                                                       └──────────────┘      │
│ TS35 ═══════════════════════════════════════════════════════════════════    │
│ [geophone terms] .. [LV terms] ............ [Mean Well] [AC fuse/disconnect]│
│ sensitive end ◄─────────────── separation ──────────────────► mains end     │
│ bottom entries: field cable ...... GNSS coax ......... AC mains .. membrane │
└─────────────────────────────────────────────────────────────────────────────┘
```

- **Zero-cross module:** the transformer sits on the fused mains side at the far right. Only its low-voltage secondary goes to the front end, and only a slowed logic edge leaves it, on a twisted pair to carrier P8-2 (IO3). Route that pair along the bottom, never across the EQAMP or the P2 to P5 zone. It is the first 50/60 Hz transformer in the box (the Mean Well is a switcher), so repeat the shorted-input hum check, inputs shorted at highest sensitivity, with it fitted.

- **Mounting the large boards:** bolt the EQAMP and carrier directly to the insulated plate on nylon or metal M3 standoffs. Do not consume DIN-rail area with PCB carriers. Verify the EQAMP hole pattern and maintain clearance under both boards.
- **Mean Well supply:** the working envelope is presently based on approximately 40 × 90 mm against the plate and 100 mm projection. The exact model drawing controls the rail position, terminal bend space, ventilation and orientation; do not drill the rail until that drawing and the part are checked.
- **GNSS board:** the Huawei WD22UGRC is one assembly carrying the u-blox LEA-M8T-0-10. Do not count the receiver module separately. Face the SMB connector toward the coax entry and allow cable bend radius outside the 67.2 × 31.8 mm PCB outline.
- **DS3232 board:** this is separate from the carrier's documented ZS-042 socket. Confirm its dimensions, hole pattern, I2C connector and SQW level before fixing its position or changing the carrier interface.
- **RF clearance:** keep the ESP32 antenna end away from the steel rail, Mean Well supply and wiring. Nothing crosses the antenna keep-out.
- **Segregation:** put geophone terminals and wiring at the far left and mains equipment at the far right. Do not share wire duct or gland space between mains and sensor wiring. Use finger-safe mains terminals, strain relief, an appropriately rated fuse/disconnect, protective-earth treatment required by the supply and local code, and barriers where required.
- **Low-voltage wiring:** run the Mean Well's second pair (22 AWG is plenty, peak about 0.17 A) to carrier P1, bundled with the two EQAMP output pairs to P2/P3, keep it short, and do not run it through the mains zone.
- **Entries:** use bottom entries for the single shielded field cable described in the main README's site-install documentation, AC mains, and the GNSS coax/bulkhead, plus a hydrophobic membrane vent. Keep the GNSS surge arrester at the building entry and bond it with a short, straight grounding lead.

### Mean Well power wiring checks

Carrier P1 gets its own pair from the Mean Well's second +V/−V terminals. Not the EQAMP J8, never J9 or the LM7812 output. Do these in order, before the first connection:

1. Mains off: continuity +V to +V and −V to −V on the supply. Both pairs must be paralleled inside; if not, it's a dual-output unit and this wiring doesn't apply.
2. Measure the trim's range once (the minimum is 21.384 V) and note the top end. An HDR-style 24 V unit reaches about 29 V, above D1's 28.2 V standoff and the EQAMP's 28 V limit.
3. Set the trim to 21.4 V (24 V at most): there's no diode cushion in front of P1, and the low end keeps U30 coolest.
4. Pair 1 to EQAMP J7: J7 − to EQAMP GND reads 0 V (diode in the + leg), C90 about 20.5 V. About 0.7 V means the diode is in the return leg: sort that out before the carrier goes on.
5. Pair 2 for P1: 22 AWG is plenty (peak about 0.17 A), + to P1-1, − to P1-2, bundled with the P2/P3 signal pairs, never through the mains zone.
6. Carrier unplugged: check polarity and voltage at the P1 wire ends.
7. Keep the Mean Well output floating (V− not tied to PE); R30/R34 stay DNP unless hum shows up.

## Bring-up order

1. **Bare board, no modules.** U1, U2 and Y1 fitted. Apply 24 V from a bench supply on P1, then check:
   - TP1 = 24 V (the Mean Well's trim when it's wired, no diode drop in front of P1), TP2 = 5 V, TP4 = 3.3 V, LED1 on, nothing warm.
   - Read D1's marking before power: it must be a P6KE33A (or P6KE30A), band toward +VIN. The prototype had a P6KE18 fitted by mistake: it sat in breakdown at 21.4 V, and F1 let D1 and D3 run very hot while the board still worked.
   - Reverse the plug once: nothing should happen.
2. **JP1 on 1-2.** Scope TP6 for 8.192 MHz with a clean edge.
3. **DevKit in, USB only, carrier unpowered.**
   - The ESP boots normally (strapping is untouched).
   - TP2 stays near 0 V (no back-feed through D2).
4. **Carrier powered with the DevKit in.** TP3 = 3.3 V.
5. **ZS-042 on J2, JP2 on 1-2, R44 empty.** With `rtc 1` and `ref rtc` set, the console shows the DS3231 and 1 Hz edges. Check the coin cell too: a cell that doesn't hold shows as "SNTP sync #1 (clock was unset)" and fault 0x0200 at every power-up.
6. **Click in.**
   - Click unmodified, `clk_src=ltc6903`: the console shows "ADC ok, ID 0x22xx". JP1 has no effect yet.
   - Then do the Click clock mod: cut the trace, wire LTC6903 pin 6 to SCL and ADS131M02 pin 17 to SDA.
   - JP1 on 5-6, `clk_src=ltc6903`: the ADC must come up exactly as before. That proves both bodge wires.
   - JP1 on 1-2, `clk_src=ext`: scope TP6 for 8.192 MHz, check the rate reads 1000 SPS, and check J5-5 (SCL) is flat.
   - The jumper and `clk_src` must match: JP1 on 5-6 with `clk_src=ext` leaves CLKIN dead, since `ext` powers the LTC6903 down.
   - Count the Click pins from GND before soldering: 9 GND, 10 5V, 11 SDA, 12 SCL. The first bodge on the prototype slipped one pin toward GND (CLKIN on 10, LTC6903 CLK on 11) and left CLKIN floating; J5-7 (5V) is unconnected on the carrier.
   - Probe fails with ID 0x0500: that is STATUS at its power-on value, so the chip answers but didn't execute the ID read. Read the `diag:` lines on the console (`ads_diag()` in `main/ads131m0x.c`). The probe uses the fixed 4-word ADS131M02 frame; padded 6-word frames (before `9149e42`) gave exactly this. With the right frame it points at MOSI or a dead chip, not at the clock: register access works without CLKIN.
   - Probe passes, then `No DRDY` and a restart every 5 s: read the `diag no-DRDY` lines (`nodrdy_diag()` in `main/acq.c`). "no conversions" or "converted earlier, not now" means CLKIN doesn't reach ADS131M02 pin 17, or only now and then. "DRDY does not reach GPIO1" points at INT, J5-2, R14, J1-6. No scope needed.
7. **P4 and P5 pigtails to the Click TB1 and TB2.** Short P2 and P3 (SIG to GND) and read the noise floor on the web page. It should match the "Shorted" mux reading.
8. **Mean Well second pair to P1, channel outputs on P2 and P3.** First, mains off: continuity +V to +V and −V to −V on the supply (paralleled terminals, not a dual output), then with the carrier unplugged check polarity and voltage at the P1 wire ends. Check that the EQAMP's ±12 V stays steady with WiFi busy, and check for hum. If hum shows up, fit R30 and R34 at 10 Ω.

## Footprints

Generated. KiCad footprint per part.

| Ref | Value | Footprint | Note |
|---|---|---|---|
| C1 | 22uF 50V | `Capacitor_THT:CP_Radial_D6.3mm_P2.50mm` |  |
| C2 | 100uF 25V | `Capacitor_THT:CP_Radial_D6.3mm_P2.50mm` |  |
| C3 | 100nF | `Capacitor_THT:C_Disc_D5.0mm_W2.5mm_P5.00mm` |  |
| C4 | 10uF 16V | `Capacitor_THT:CP_Radial_D5.0mm_P2.00mm` |  |
| C5 | 10uF 16V | `Capacitor_THT:CP_Radial_D5.0mm_P2.00mm` | LP2950 needs >= 1 uF |
| C6 | 100nF | `Capacitor_THT:C_Disc_D5.0mm_W2.5mm_P5.00mm` |  |
| C7 | 100nF | `Capacitor_THT:C_Disc_D5.0mm_W2.5mm_P5.00mm` | at J4 pin 7 |
| C10 | 47nF C0G | `Capacitor_THT:C_Disc_D5.0mm_W2.5mm_P5.00mm` | C0G/NP0 only |
| C11 | 47nF C0G | `Capacitor_THT:C_Disc_D5.0mm_W2.5mm_P5.00mm` | C0G/NP0 only |
| C12 | 100nF | `Capacitor_THT:C_Disc_D5.0mm_W2.5mm_P5.00mm` | at Y1 pin 4, datasheet asks >= 10 nF |
| C13 | 100nF | `Capacitor_THT:C_Disc_D5.0mm_W2.5mm_P5.00mm` | at J2 VCC |
| D1 | P6KE33A | `Diode_THT:D_DO-15_P10.16mm_Horizontal` | TVS, unidirectional, 28.2 V standoff (keep the supply trim at 24 V or below), cathode to +VIN |
| D2 | 1N5817 | `Diode_THT:D_DO-41_SOD81_P10.16mm_Horizontal` |  |
| D3 | 1N5819 | `Diode_THT:D_DO-41_SOD81_P10.16mm_Horizontal` | reverse-polarity block |
| F1 | RXEF050 | `Capacitor_THT:C_Disc_D7.5mm_W5.0mm_P5.00mm` | footprint is a stand-in, check the RXEF050 drawing |
| FB1 | ferrite bead | `Resistor_THT:R_Axial_DIN0207_L6.3mm_D2.5mm_P10.16mm_Horizontal` | axial bead; resistor footprint as a stand-in, check the bead drawing |
| J1 | DevKit J1 | `Connector_PinSocket_2.54mm:PinSocket_1x16_P2.54mm_Vertical` |  |
| J2 | DS3231 ZS-042 | `Connector_PinSocket_2.54mm:PinSocket_1x06_P2.54mm_Vertical` | module order 32K SQW SCL SDA VCC GND; 32K not connected |
| J3 | DevKit J3 | `Connector_PinSocket_2.54mm:PinSocket_1x16_P2.54mm_Vertical` |  |
| J4 | Click mikroBUS 1-8 | `Connector_PinSocket_2.54mm:PinSocket_1x08_P2.54mm_Vertical` | 1 AN not connected |
| J5 | Click mikroBUS 16-9 | `Connector_PinSocket_2.54mm:PinSocket_1x08_P2.54mm_Vertical` | pad 1 = PWM (16) .. pad 8 = GND (9); SCL = LTC_CLK and SDA = CLKIN after the Click mod; RX TX 5V not connected |
| JP1 | CLK SEL | `Connector_PinHeader_2.54mm:PinHeader_2x03_P2.54mm_Vertical` | one shunt: 1-2 = Y1, 3-4 = GPIO7 LEDC, 5-6 = Click LTC6903 (via J5-5) |
| JP2 | REF SEL | `Connector_PinHeader_2.54mm:PinHeader_1x03_P2.54mm_Vertical` | 1-2 = DS3231 SQW, 2-3 = GPS PPS |
| LED1 | green | `LED_THT:LED_D3.0mm` |  |
| P1 | DC IN MEAN WELL | `TerminalBlock_Phoenix:TerminalBlock_Phoenix_MKDS-1,5-2-5.08_1x02_P5.08mm_Horizontal` |  |
| P2 | CH1 Z IN | `TerminalBlock_Phoenix:TerminalBlock_Phoenix_MKDS-1,5-2-5.08_1x02_P5.08mm_Horizontal` |  |
| P3 | CH2 H IN | `TerminalBlock_Phoenix:TerminalBlock_Phoenix_MKDS-1,5-2-5.08_1x02_P5.08mm_Horizontal` |  |
| P4 | TO CLICK TB1 | `TerminalBlock_Phoenix:TerminalBlock_Phoenix_MKDS-1,5-2-5.08_1x02_P5.08mm_Horizontal` |  |
| P5 | TO CLICK TB2 | `TerminalBlock_Phoenix:TerminalBlock_Phoenix_MKDS-1,5-2-5.08_1x02_P5.08mm_Horizontal` |  |
| P7 | GPS | `TerminalBlock_Phoenix:TerminalBlock_Phoenix_MKDS-1,5-3-5.08_1x03_P5.08mm_Horizontal` |  |
| P8 | SPARE | `TerminalBlock_Phoenix:TerminalBlock_Phoenix_MKDS-1,5-4-5.08_1x04_P5.08mm_Horizontal` |  |
| R1 | 2.2k | `Resistor_THT:R_Axial_DIN0207_L6.3mm_D2.5mm_P10.16mm_Horizontal` |  |
| R10 | 33R | `Resistor_THT:R_Axial_DIN0207_L6.3mm_D2.5mm_P10.16mm_Horizontal` |  |
| R11 | 33R | `Resistor_THT:R_Axial_DIN0207_L6.3mm_D2.5mm_P10.16mm_Horizontal` |  |
| R12 | 33R | `Resistor_THT:R_Axial_DIN0207_L6.3mm_D2.5mm_P10.16mm_Horizontal` | place at the Click |
| R13 | 330R | `Resistor_THT:R_Axial_DIN0207_L6.3mm_D2.5mm_P10.16mm_Horizontal` | 330R: idles high, limits back-power into an unpowered Click |
| R14 | 33R | `Resistor_THT:R_Axial_DIN0207_L6.3mm_D2.5mm_P10.16mm_Horizontal` | place at the Click |
| R15 | 330R | `Resistor_THT:R_Axial_DIN0207_L6.3mm_D2.5mm_P10.16mm_Horizontal` | 330R: idles high, limits back-power into an unpowered Click |
| R16 | 330R | `Resistor_THT:R_Axial_DIN0207_L6.3mm_D2.5mm_P10.16mm_Horizontal` | 330R: idles high, limits back-power into an unpowered Click |
| R20 | 9.1k 0.1% | `Resistor_THT:R_Axial_DIN0207_L6.3mm_D2.5mm_P10.16mm_Horizontal` | 0.1 %, 25 ppm metal film |
| R21 | 1.0k 0.1% | `Resistor_THT:R_Axial_DIN0207_L6.3mm_D2.5mm_P10.16mm_Horizontal` | 0.1 %, 25 ppm metal film |
| R22 | 9.1k 0.1% | `Resistor_THT:R_Axial_DIN0207_L6.3mm_D2.5mm_P10.16mm_Horizontal` | 0.1 %, 25 ppm metal film |
| R23 | 1.0k 0.1% | `Resistor_THT:R_Axial_DIN0207_L6.3mm_D2.5mm_P10.16mm_Horizontal` | 0.1 %, 25 ppm metal film |
| R30 | 10R | `Resistor_THT:R_Axial_DIN0207_L6.3mm_D2.5mm_P10.16mm_Horizontal` | DNP by default: the supply -V joins the grounds; fit only if hum |
| R31 | 10k | `Resistor_THT:R_Axial_DIN0207_L6.3mm_D2.5mm_P10.16mm_Horizontal` |  |
| R32 | 33R | `Resistor_THT:R_Axial_DIN0207_L6.3mm_D2.5mm_P10.16mm_Horizontal` |  |
| R33 | 33R | `Resistor_THT:R_Axial_DIN0207_L6.3mm_D2.5mm_P10.16mm_Horizontal` | at Y1 pin 3 |
| R34 | 10R | `Resistor_THT:R_Axial_DIN0207_L6.3mm_D2.5mm_P10.16mm_Horizontal` | DNP by default: the supply -V joins the grounds; fit only if hum |
| R40 | 4.7k | `Resistor_THT:R_Axial_DIN0207_L6.3mm_D2.5mm_P10.16mm_Horizontal` | DNP: ZS-042 has its own |
| R41 | 4.7k | `Resistor_THT:R_Axial_DIN0207_L6.3mm_D2.5mm_P10.16mm_Horizontal` | DNP: ZS-042 has its own |
| R42 | 1k | `Resistor_THT:R_Axial_DIN0207_L6.3mm_D2.5mm_P10.16mm_Horizontal` |  |
| R43 | 2.2k | `Resistor_THT:R_Axial_DIN0207_L6.3mm_D2.5mm_P10.16mm_Horizontal` | DNP; fit for a 5 V PPS output |
| R44 | 10k | `Resistor_THT:R_Axial_DIN0207_L6.3mm_D2.5mm_P10.16mm_Horizontal` |  |
| TP1 | +VIN | `Connector_PinHeader_2.54mm:PinHeader_1x01_P2.54mm_Vertical` |  |
| TP2 | +5V | `Connector_PinHeader_2.54mm:PinHeader_1x01_P2.54mm_Vertical` |  |
| TP3 | +3V3 | `Connector_PinHeader_2.54mm:PinHeader_1x01_P2.54mm_Vertical` |  |
| TP4 | +3V3A | `Connector_PinHeader_2.54mm:PinHeader_1x01_P2.54mm_Vertical` |  |
| TP5 | GND | `Connector_PinHeader_2.54mm:PinHeader_1x01_P2.54mm_Vertical` |  |
| TP6 | CLKIN | `Connector_PinHeader_2.54mm:PinHeader_1x01_P2.54mm_Vertical` |  |
| U1 | OKI-78SR-5/1.5-W36-C | `Converter_DCDC:Converter_DCDC_Murata_OKI-78SR_Vertical` | pins IN-GND-OUT; check caps against the Murata datasheet |
| U2 | LP2950ACZ-3.3 | `Package_TO_SOT_THT:TO-92_Inline` | TO-92 1 OUT, 2 GND, 3 IN; verify against the datasheet |
| Y1 | CB3LV-3I-8M192000 | `seismo:Oscillator_CTS_CB3LV_7.0x5.0mm` | CTS 8.192 MHz 3.3 V HCMOS, +-50 ppm, -40..85 C, 1 EN 2 GND 3 OUT 4 VCC; footprint in seismo.pretty, CTS 008-0256-0 Rev H land pattern |

## Firmware impact

None. The carrier matches [`main/io_map.h`](../../main/io_map.h). Settings that depend on jumpers: `clk_src` follows JP1, `ref` follows JP2, and `rtc 1` goes with a fitted ZS-042.

## Open items

- Check the generated CB3LV footprint in the KiCad footprint viewer and against a printed 1:1 part. It follows CTS Rev H (7.0 × 5.0 mm); one older copy of the datasheet is titled 7.5 × 5 mm.
- The OKI-78SR pin order (1 IN, 2 GND, 3 OUT) comes from KiCad's own symbol and footprint pair; check it against the Murata drawing.
- The ADC 15 Click is listed as out of stock at MikroE and retired at SparkFun: buy a spare, or plan an on-board ADS131M02 for rev B.
- The Click outline and the mikroBUS row spacing, from the MikroE drawing.
- DevKit revision (v1.1 or v1.2) and the J1/J3 pinout on the board in hand.
- The ZS-042 header position relative to its mounting hole, for a 1:1 fit.
- KiCad: create the project in this folder so `fp-lib-table` loads `seismo.pretty`, then import, footprint check (F1 and FB1 are stand-ins), routing, DRC.

## Related

- [Main README](../../README.md)
- [HTTP API](../../doc/API.md)

---

Part of [esp32seismo](https://github.com/vpatoka/esp32seismo) by Vlad Patoka, VE3VPT ([www.patoka.ca](https://www.patoka.ca)).
