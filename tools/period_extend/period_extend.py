# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Vlad Patoka (VE3VPT) <https://www.patoka.ca>
"""Offline period extension for 4.5 Hz geophone records (miniSEED in, out).

A moving-coil geophone's velocity response falls 12 dB per octave below its
natural frequency. Period extension divides that response out and puts a
lower-corner one in its place:

    H(s) = (s^2 + 2 h_g w_g s + w_g^2) / (s^2 + 2 h_t w_t s + w_t^2)

g is the real geophone, t the target. The zeros cancel the geophone's poles,
the poles are the target's. H is 1 far above both corners and (w_g / w_t)^2
at DC, so the target corner sets the largest boost: about 14 dB for a 4.5 Hz
geophone extended to 2 Hz, 26 dB to 1 Hz, 38 dB to 0.5 Hz. Noise is boosted
by the same amount, which is why the default target is 2 Hz and anything
below needs --allow-low.

The filter is the analog one through the bilinear transform with its
corners pre-warped, applied causally, as WinQuake and WinSDR do. A band
view (default from the target to 8 Hz, zero phase) follows unless --no-band.

Works on copies only: it never writes over an input, and the output carries
its own location code (default PE) so it can't be mistaken for raw data.
Not for the live recording path.
"""

import argparse
import math
import os
import sys

import numpy as np
import yaml
from obspy import Stream, read
from scipy import signal

TARGET_HZ = 2.0
TARGET_DAMPING = 1 / math.sqrt(2)
LOW_LIMIT_HZ = 2.0          # targets below this need --allow-low
FLOOR_HZ = 0.2              # never below this
BAND_HI_HZ = 8.0            # below the EQAMP 10 Hz build's low-pass


class Refused(Exception):
    pass


def second_order_roots(f_hz, damping):
    w = 2 * math.pi * f_hz
    d = complex(damping * damping - 1) ** 0.5
    return [w * (-damping + d), w * (-damping - d)]


def prewarp(roots, fs):
    """Move each root's magnitude so the bilinear transform puts it back at
    its analog frequency. Below 10 Hz at 100 SPS this is a 1 % effect."""
    out = []
    for r in roots:
        m = abs(r)
        out.append(r if m == 0 else r * (2 * fs * math.tan(m / (2 * fs))) / m)
    return out


def check_target(natural_hz, target_hz, allow_low):
    if target_hz >= natural_hz:
        raise Refused(f"target {target_hz} Hz is not below the geophone's {natural_hz} Hz")
    if target_hz < FLOOR_HZ:
        raise Refused(f"target {target_hz} Hz is below {FLOOR_HZ} Hz")
    if target_hz < LOW_LIMIT_HZ and not allow_low:
        boost = 20 * math.log10((natural_hz / target_hz) ** 2)
        raise Refused(f"target {target_hz} Hz boosts noise by up to {boost:.0f} dB; "
                      f"pass --allow-low to go below {LOW_LIMIT_HZ} Hz")


def design(natural_hz, damping, target_hz, target_damping, fs):
    """Second-order sections of the extension filter, unity gain at Nyquist."""
    z = prewarp(second_order_roots(natural_hz, damping), fs)
    p = prewarp(second_order_roots(target_hz, target_damping), fs)
    zd, pd, kd = signal.bilinear_zpk(z, p, 1.0, fs)
    return signal.zpk2sos(zd, pd, kd)


def gain_db(sos, fs, f_hz):
    _, h = signal.sosfreqz(sos, worN=[f_hz], fs=fs)
    return 20 * math.log10(abs(h[0]))


def max_boost_db(sos, fs):
    _, h = signal.sosfreqz(sos, worN=4096, fs=fs)
    return 20 * math.log10(np.max(np.abs(h)))


def channel_sensor(site, code):
    """natural_hz and damping for a SEED channel from a make_stationxml site
    file: the shared sensor block, with the channel's own values on top."""
    merged = dict(site.get("sensor") or {})
    for ch in site.get("channels") or []:
        if ch.get("code") == code:
            merged.update(ch.get("sensor") or {})
    if "natural_hz" not in merged or "damping" not in merged:
        raise Refused(f"site file has no natural_hz/damping for {code}")
    return float(merged["natural_hz"]), float(merged["damping"])


def extend_trace(tr, natural_hz, damping, target_hz, target_damping, band, location):
    fs = tr.stats.sampling_rate
    sos = design(natural_hz, damping, target_hz, target_damping, fs)
    out = tr.copy()
    out.data = out.data.astype(np.float64)
    out.detrend("linear")
    out.taper(max_percentage=0.05, type="cosine")
    out.data = signal.sosfilt(sos, out.data)
    if band:
        out.filter("bandpass", freqmin=band[0], freqmax=band[1], corners=4, zerophase=True)
    out.data = out.data.astype(np.float32)
    out.stats.location = location
    return out, sos


def plot(raw, ext, path, title):
    import matplotlib
    matplotlib.use("Agg")
    import matplotlib.pyplot as plt
    n = len(raw)
    fig, axes = plt.subplots(n, 1, figsize=(11, 3.2 * n), squeeze=False, sharex=False)
    for i, (a, b) in enumerate(zip(raw, ext)):
        ax = axes[i][0]
        ta = a.times()
        ra = a.data - np.mean(a.data)
        ax.plot(ta, ra / (np.max(np.abs(ra)) or 1), lw=0.6, color="0.55", label=f"{a.id} raw (normalised)")
        ax.plot(b.times(), b.data / (np.max(np.abs(b.data)) or 1), lw=0.7, color="C0", label=f"{b.id} extended (normalised)")
        ax.set_xlabel(f"s after {a.stats.starttime}")
        ax.legend(loc="upper right", fontsize=8)
    fig.suptitle(title, fontsize=10)
    fig.tight_layout()
    fig.savefig(path, dpi=110)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("inputs", nargs="+", help="miniSEED files (copies)")
    ap.add_argument("-o", "--output", required=True, help="miniSEED file to write")
    ap.add_argument("--channel", help="only this SEED channel, e.g. EHZ")
    ap.add_argument("--site", help="make_stationxml site file for natural_hz and damping per channel")
    ap.add_argument("--natural", type=float, help="geophone natural frequency, Hz (overrides --site)")
    ap.add_argument("--damping", type=float, help="geophone damping, fraction of critical (overrides --site)")
    ap.add_argument("--target-hz", type=float, default=TARGET_HZ, help=f"target corner, default {TARGET_HZ}")
    ap.add_argument("--target-damping", type=float, default=TARGET_DAMPING, help="target damping, default 0.707")
    ap.add_argument("--allow-low", action="store_true", help=f"allow a target below {LOW_LIMIT_HZ} Hz")
    ap.add_argument("--band", type=float, nargs=2, metavar=("LO", "HI"),
                    help=f"band view after extension, default target to {BAND_HI_HZ} Hz")
    ap.add_argument("--no-band", action="store_true", help="no band view")
    ap.add_argument("--location", default="PE", help="location code of the output, default PE")
    ap.add_argument("--plot", help="PNG comparing raw and extended traces")
    ap.add_argument("--force", action="store_true", help="overwrite an existing output")
    args = ap.parse_args(argv)

    out_path = os.path.realpath(args.output)
    if any(os.path.realpath(p) == out_path for p in args.inputs):
        sys.exit("refusing to write over an input file")
    if os.path.exists(out_path) and not args.force:
        sys.exit(f"{args.output} exists; pass --force to overwrite")
    if len(args.location) > 2:
        sys.exit("location code is at most 2 characters")

    site = None
    if args.site:
        try:
            with open(args.site) as f:
                site = yaml.safe_load(f)
        except OSError as e:
            sys.exit(f"site file: {e}")

    st = Stream()
    for p in args.inputs:
        try:
            st += read(p)
        except Exception as e:  # obspy raises several types for bad files
            sys.exit(f"{p}: {e}")
    if args.channel:
        st = st.select(channel=args.channel)
    if not st:
        sys.exit("no traces to process")
    st.merge(method=0)   # gaps stay gaps: masked traces are split below
    st = st.split()

    raw, ext = Stream(), Stream()
    try:
        for tr in st:
            if args.natural is not None and args.damping is not None:
                fn, h = args.natural, args.damping
            elif site:
                fn, h = channel_sensor(site, tr.stats.channel)
                fn = args.natural if args.natural is not None else fn
                h = args.damping if args.damping is not None else h
            else:
                raise Refused("give --site or both --natural and --damping")
            check_target(fn, args.target_hz, args.allow_low)
            band = None if args.no_band else tuple(args.band or (args.target_hz, BAND_HI_HZ))
            if band and band[1] >= tr.stats.sampling_rate / 2:
                raise Refused(f"band top {band[1]} Hz is not below Nyquist")
            out, sos = extend_trace(tr, fn, h, args.target_hz, args.target_damping, band, args.location)
            fs = tr.stats.sampling_rate
            print(f"{tr.id}: {fn} Hz h={h} -> {args.target_hz} Hz h={args.target_damping:.3f}, "
                  f"boost up to {max_boost_db(sos, fs):.1f} dB, "
                  f"{gain_db(sos, fs, args.target_hz):+.1f} dB at {args.target_hz} Hz, "
                  f"band {'none' if not band else f'{band[0]}-{band[1]} Hz'}")
            raw += tr
            ext += out
    except Refused as e:
        sys.exit(str(e))

    ext.write(args.output, format="MSEED", encoding="FLOAT32")
    print(f"wrote {args.output} ({len(ext)} traces, location {args.location})")
    if args.plot:
        plot(raw, ext, args.plot, f"Period extension to {args.target_hz} Hz (experimental, not calibrated)")
        print(f"wrote {args.plot}")


if __name__ == "__main__":
    main()
