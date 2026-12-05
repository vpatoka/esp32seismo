# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Vlad Patoka (VE3VPT) <https://www.patoka.ca>
"""Helicorder images from the gateway's SDS archive, and a mains frequency chart.

Every HELI_INTERVAL_S the last HELI_HOURS of each channel are read from the
SDS tree ringserver writes, high-passed at HELI_HIGHPASS_HZ and drawn one
hour per line, WinSDR style: UTC labels with local time under them, minute
ticks along the top, gaps left blank, and the day's largest value with its
time in the footer. Amplitudes are counts. One PNG per channel and an
index.html go to OUT_DIR, each written to a temporary name and renamed.

With MAINS_DIR set (the bridge's per-second mains CSVs), the same pass also
draws the last HELI_HOURS of mains frequency: deviation from 60 Hz in mHz
(1 s values and their 60 s mean) over the time error, as mains.png.
Hourly it also draws the recorded phase and modified Allan deviation from
up to 30 days of the same archive.

Reads the archive only; no network.
"""

import csv
import gzip
import html
import io
import math
import os
import sys
import tempfile
import time
from datetime import datetime, timezone
from zoneinfo import ZoneInfo

import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt  # noqa: E402
import numpy as np  # noqa: E402
from obspy import UTCDateTime  # noqa: E402
from obspy.clients.filesystem.sds import Client  # noqa: E402

LINE_S = 3600               # one line per hour
SETTLE_S = 300              # extra data read before the window so the filter settles
BINS = 1800                 # min/max bins per line, about two per pixel
WIDTH_PX, HEIGHT_PX, DPI = 900, 800, 100
UTC_COLOR, LOCAL_COLOR = "#8B0000", "#00008B"
SCALE_BIN_S = 2.0           # scale from the typical peak per 2 s, the way the trace is drawn
SCALE_FILL = 0.12           # the median of those peaks reaches this fraction of a line spacing
CLIP_LINES = 2.0            # larger swings are clipped at this many line spacings


def env(name, default):
    v = os.environ.get(name)
    return default if v is None or v == "" else v


def config():
    return {
        "sds": env("SDS_ROOT", "/data/sds"),
        "out": env("OUT_DIR", "/out"),
        "net": env("SEED_NET", "XX"),
        "sta": env("SEED_STA", "VSEIS"),
        "loc": env("SEED_LOC", "00"),
        "chans": [c.strip() for c in env("SEED_CHAN", "EHZ,EH1").split(",") if c.strip()],
        "hours": int(env("HELI_HOURS", "24")),
        "interval": int(env("HELI_INTERVAL_S", "600")),
        "tz": env("HELI_TZ", "UTC"),
        "highpass": float(env("HELI_HIGHPASS_HZ", "0.5")),
        "title": env("HELI_TITLE", ""),
        "mains_dir": env("MAINS_DIR", ""),
    }


def window(end, hours):
    """Start of the first line and the end of the window: whole hours, the
    last line holding the current, partial hour."""
    last = UTCDateTime(int(end.timestamp) // LINE_S * LINE_S)
    return last - (hours - 1) * LINE_S, end


def labels(hour_utc, tz):
    """('HH:MM' UTC, 'HH:MM' local) for the start of a line."""
    dt = hour_utc.datetime.replace(tzinfo=ZoneInfo("UTC"))
    return dt.strftime("%H:%M"), dt.astimezone(ZoneInfo(tz)).strftime("%H:%M")


def tz_abbrev(t, tz):
    return t.datetime.replace(tzinfo=ZoneInfo("UTC")).astimezone(ZoneInfo(tz)).strftime("%Z")


def load(client, cfg, chan, start, end, highpass):
    """Contiguous, filtered traces covering [start, end). Gaps stay gaps."""
    st = client.get_waveforms(cfg["net"], cfg["sta"], cfg["loc"], chan, start - SETTLE_S, end)
    if not st:
        return []
    for tr in st:
        tr.data = tr.data.astype(np.float64)
    st.merge(method=0)
    st = st.split()
    out = []
    for tr in st:
        if tr.stats.npts < 2:
            continue
        tr.detrend("demean")
        if highpass > 0 and tr.stats.endtime - tr.stats.starttime > 4.0 / highpass:
            tr.filter("highpass", freq=highpass, corners=2, zerophase=False)
        tr.trim(start, end)
        if tr.stats.npts >= 2:
            out.append(tr)
    return out


def typical_peak(traces):
    """Median over the window of the largest |x| in each SCALE_BIN_S bin. The
    trace is drawn as a min/max envelope, so this is how tall a quiet line
    looks; one event moves the median hardly at all."""
    peaks = []
    for tr in traces:
        n = max(1, int(SCALE_BIN_S / tr.stats.delta))
        m = len(tr.data) // n * n
        if m:
            peaks.append(np.abs(tr.data[:m]).reshape(-1, n).max(axis=1))
    return float(np.median(np.concatenate(peaks))) if peaks else 0.0


def envelope(t, x, bins_per_s):
    """Min/max envelope for drawing: alternate min and max per bin."""
    n = max(1, int(round(len(x) / max(1.0, (t[-1] - t[0]) * bins_per_s))))
    m = len(x) // n * n
    if m < 2 * n:
        return t, x
    xb = x[:m].reshape(-1, n)
    tb = t[:m].reshape(-1, n)[:, 0]
    lo, hi = xb.min(axis=1), xb.max(axis=1)
    tt = np.repeat(tb, 2)
    xx = np.empty(2 * len(lo))
    xx[0::2], xx[1::2] = lo, hi
    return tt, xx


def render(cfg, chan, end, client=None):
    """Draw one channel. Returns a summary dict, or None without data."""
    client = client or Client(cfg["sds"])
    start, end = window(end, cfg["hours"])
    traces = load(client, cfg, chan, start, end, cfg["highpass"])
    if not traces:
        return None
    scale_amp = typical_peak(traces) or 1.0
    k = SCALE_FILL / scale_amp
    best = max(traces, key=lambda tr: np.max(np.abs(tr.data)))
    i = int(np.argmax(np.abs(best.data)))
    peak, peak_t = float(best.data[i]), best.stats.starttime + i * best.stats.delta

    fig = plt.figure(figsize=(WIDTH_PX / DPI, HEIGHT_PX / DPI), dpi=DPI, facecolor="#D4D0C8")
    ax = fig.add_axes([0.075, 0.075, 0.91, 0.885], facecolor="#F0F0F0")
    nlines = cfg["hours"]
    bins_per_s = BINS / LINE_S
    for tr in traces:
        t_abs = tr.stats.starttime.timestamp + np.arange(tr.stats.npts) * tr.stats.delta
        line_idx = np.floor((t_abs - start.timestamp) / LINE_S).astype(int)
        for li in np.unique(line_idx):
            sel = line_idx == li
            x_min = (t_abs[sel] - start.timestamp - li * LINE_S) / 60.0
            y = np.clip(tr.data[sel] * k, -CLIP_LINES, CLIP_LINES)
            tt, yy = envelope(x_min, y, bins_per_s * 60.0)
            ax.plot(tt, (nlines - 1 - li) - yy, color="black", lw=0.5, solid_joinstyle="round")

    ax.set_xlim(0, 60)
    ax.set_ylim(-0.8, nlines - 0.2)
    for m in range(10, 60, 10):
        ax.axvline(m, color="black", lw=0.6, ls=(0, (4, 4)))
    ax.set_xticks([])
    ax.set_yticks([])
    for m in range(10, 60, 10):
        ax.text(m, nlines - 0.05, f"{m} Min", ha="center", va="bottom", fontsize=9, color=UTC_COLOR, fontweight="bold")
    ax.text(-0.5, nlines - 0.05, "UTC", ha="right", va="bottom", fontsize=9, color=UTC_COLOR, fontweight="bold")
    ax.text(0.2, nlines - 0.05, "/ " + tz_abbrev(start, cfg["tz"]), ha="left", va="bottom", fontsize=9,
            color=LOCAL_COLOR, fontweight="bold")
    step = 2 if nlines > 12 else 1
    for li in range(0, nlines, step):
        u, loc = labels(start + li * LINE_S, cfg["tz"])
        y = nlines - 1 - li
        ax.text(-0.8, y + 0.18, u, ha="right", va="center", fontsize=8.5, color=UTC_COLOR)
        ax.text(-0.8, y - 0.32, loc, ha="right", va="center", fontsize=8.5, color=LOCAL_COLOR)

    sid = f"{cfg['net']}.{cfg['sta']}.{cfg['loc']}.{chan}"
    fig.text(0.5, 0.045, f"Maximum: {abs(peak):.0f} counts at {peak_t.strftime('%m/%d %H:%M:%S')} UTC"
             + (f"   (high-pass {cfg['highpass']:g} Hz)" if cfg["highpass"] > 0 else ""),
             ha="center", fontsize=9, color=LOCAL_COLOR)
    fig.text(0.5, 0.018, f"Start: {start.strftime('%Y-%m-%d %H:%M')} UTC   Channel: {sid}"
             + (f"   {cfg['title']}" if cfg["title"] else ""), ha="center", fontsize=9, color=LOCAL_COLOR)

    path = os.path.join(cfg["out"], f"{sid}.png")
    atomic_save(fig, path)
    plt.close(fig)
    return {"id": sid, "path": path, "peak": abs(peak), "peak_t": peak_t, "start": start,
            "segments": len(traces), "scale_amp": scale_amp}


MAINS_HEIGHT_PX = 640
MAINS_GAP_S = 5            # a longer step between rows breaks the line
MAINS_MEAN_S = 60


def load_mains(path, start, end):
    """(t, freq_hz, te_ms) arrays from the bridge's daily CSVs (plain or
    gzipped, a gzipped day may hold several members) for [start, end)."""
    t, f, te = [], [], []
    d = UTCDateTime(start.year, start.month, start.day)
    while d < end:
        day = d.strftime("%Y-%m-%d")
        for name, opener in ((f"{day}.csv.gz", gzip.open), (f"{day}.csv", open)):
            full = os.path.join(path, name)
            if not os.path.exists(full):
                continue
            with opener(full, "rt", encoding="utf-8", newline="") as fh:
                for row in csv.DictReader(fh):
                    # A day that came back after a clock step is another
                    # gzip member with its own header line: skip those.
                    try:
                        ts = datetime.strptime(row["utc"], "%Y-%m-%dT%H:%M:%SZ").replace(
                            tzinfo=timezone.utc).timestamp()
                        fr = float(row["freq_hz"])
                    except (KeyError, TypeError, ValueError):
                        continue
                    if start.timestamp <= ts < end.timestamp:
                        t.append(ts)
                        f.append(fr)
                        v = row.get("time_error_ms", "")
                        te.append(float(v) if v not in ("", None) else np.nan)
        d += 86400
    if not t:
        return None
    order = np.argsort(t)
    return np.asarray(t)[order], np.asarray(f)[order], np.asarray(te)[order]


def with_gaps(t, y, gap_s):
    """Insert NaN where consecutive times are more than gap_s apart, so a
    line plot leaves the gap blank. Returns (t, y, number of pieces)."""
    if len(t) < 2:
        return t, y, len(t)
    brk = np.where(np.diff(t) > gap_s)[0]
    if not len(brk):
        return t, y, 1
    t2 = np.insert(t.astype(float), brk + 1, np.nan)
    y2 = np.insert(y.astype(float), brk + 1, np.nan)
    return t2, y2, len(brk) + 1


def block_mean(t, y, width_s):
    """Means of y over consecutive width_s blocks that hold any data."""
    k = np.floor(t / width_s)
    keys, idx = np.unique(k, return_inverse=True)
    sums = np.bincount(idx, weights=y)
    cnt = np.bincount(idx)
    return (keys + 0.5) * width_s, sums / cnt


def render_mains(cfg, end):
    """Draw the mains chart. Returns a summary dict, or None without data."""
    start = end - cfg["hours"] * LINE_S
    data = load_mains(cfg["mains_dir"], start, end)
    if data is None:
        return None
    t, f, te = data
    dev = (f - 60.0) * 1000.0
    tz = ZoneInfo(cfg["tz"])

    fig = plt.figure(figsize=(WIDTH_PX / DPI, MAINS_HEIGHT_PX / DPI), dpi=DPI, facecolor="#D4D0C8")
    ax1 = fig.add_axes([0.085, 0.42, 0.895, 0.50], facecolor="#F0F0F0")
    ax2 = fig.add_axes([0.085, 0.14, 0.895, 0.22], facecolor="#F0F0F0", sharex=ax1)
    x = (t - start.timestamp) / 3600.0
    xg, dg, pieces = with_gaps(x, dev, MAINS_GAP_S / 3600.0)
    ax1.plot(xg, dg, color="#9AA5A0", lw=0.4)
    tm, mm = block_mean(t, dev, MAINS_MEAN_S)
    xm, mmg, _ = with_gaps((tm - start.timestamp) / 3600.0, mm, 1.5 * MAINS_MEAN_S / 3600.0)
    ax1.plot(xm, mmg, color=LOCAL_COLOR, lw=1.1)
    ax1.axhline(0, color="black", lw=0.7)
    lo, hi = np.percentile(dev, [0.2, 99.8])
    span = max(10.0, hi - lo)
    ax1.set_ylim(lo - 0.1 * span, hi + 0.1 * span)
    ax1.set_ylabel("mHz from 60 Hz", fontsize=9)
    ok = ~np.isnan(te)
    if ok.any():
        xt, tg, _ = with_gaps(x[ok], te[ok], MAINS_GAP_S / 3600.0)
        ax2.plot(xt, tg, color=UTC_COLOR, lw=0.9)
    ax2.axhline(0, color="black", lw=0.5)
    ax2.set_ylabel("time error, ms", fontsize=9)
    ax1.set_xlim(0, cfg["hours"])
    first_hour = int(np.ceil(start.timestamp / LINE_S)) * LINE_S
    ticks, labs = [], []
    for h in range(first_hour, int(end.timestamp) + 1, 2 * LINE_S):
        u = UTCDateTime(h)
        ticks.append((h - start.timestamp) / 3600.0)
        utc_l, loc_l = labels(u, cfg["tz"])
        labs.append(f"{utc_l}\n{loc_l}")
    ax2.set_xticks(ticks)
    ax2.set_xticklabels(labs, fontsize=8)
    plt.setp(ax1.get_xticklabels(), visible=False)
    for a in (ax1, ax2):
        a.tick_params(labelsize=8)
        a.grid(True, color="#BFBFBF", lw=0.5, ls=(0, (3, 3)))
    ax2.text(-0.06, -0.38, f"UTC\n{tz_abbrev(start, cfg['tz'])}", transform=ax2.transAxes, fontsize=8,
             ha="left", va="top", color=LOCAL_COLOR)
    fig.text(0.5, 0.955, "Mains frequency, 1 s values (grey) and 60 s mean (blue)"
             + (f"   {cfg['title']}" if cfg["title"] else ""), ha="center", fontsize=10, color=LOCAL_COLOR,
             fontweight="bold")
    covered = len(t) / (cfg["hours"] * 3600.0)
    fig.text(0.5, 0.035, f"Mean {f.mean():.4f} Hz, min {f.min():.4f}, max {f.max():.4f} (1 s values)   "
             f"{len(t)} s, {covered:.1%} of {cfg['hours']} h   from {start.strftime('%Y-%m-%d %H:%M')} UTC",
             ha="center", fontsize=9, color=LOCAL_COLOR)
    path = os.path.join(cfg["out"], "mains.png")
    atomic_save(fig, path)
    plt.close(fig)
    return {"id": "Mains frequency", "path": path, "height": MAINS_HEIGHT_PX, "rows": len(t),
            "pieces": pieces, "mean": float(f.mean()), "min": float(f.min()), "max": float(f.max()),
            "covered": covered}


DAY_S = 86400
MAINS_HISTORY_DAYS = 30
MAINS_HISTORY_REFRESH_S = 3600
MAINS_HISTORY_HEIGHT_PX = 540
MAINS_MDEV_MIN_TERMS = 10   # overlapping terms, not independent estimates
MAINS_PHASE_STEP_S = 0.025  # tolerate the old whole-cycle (16.7 ms) time error
MJD_UNIX_EPOCH = 40587
MAINS_QUALITY = {"rtc": 1, "ntp": 2, "pps": 3}


def summarize_mains_day(day, files):
    """Reduce one UTC day's CSVs to minute arrays for the long-window plots.

    Use complete UTC minutes only. Keep the first recorded phase and the
    last phase advanced one second, to check for breaks at minute boundaries.
    The stability input is the mean fractional frequency of corrected PPS
    rows, independent of changes to the phase anchor.
    """
    if not files:
        empty = np.full(DAY_S // MAINS_MEAN_S, np.nan)
        return empty, empty, empty, np.zeros(len(empty), dtype=np.uint8)
    day_prefix = day + "T"
    y = np.full(DAY_S, np.nan)
    phase = np.full(DAY_S, np.nan)
    quality = np.zeros(DAY_S, dtype=np.uint8)
    corrected = np.zeros(DAY_S, dtype=bool)
    seen = np.zeros(DAY_S, dtype=bool)
    for path, opener in files:
        # Read the whole file before using any row. At the day rollover the
        # bridge appends a gzip member and then removes the plain file, so a
        # .csv.gz can be cut short mid-member. Skip it rather than take a
        # truncated last row; once the file changes, so does the cache key.
        try:
            with opener(path, "rt", encoding="utf-8", newline="") as fh:
                text = fh.read()
        except (EOFError, OSError, UnicodeDecodeError):
            continue
        for row in csv.DictReader(io.StringIO(text, newline="")):
            utc = row.get("utc") or ""
            # Reject repeat headers, truncated UTC strings and rows whose
            # date is not the filename's date.
            if len(utc) != 20 or not utc.startswith(day_prefix) or not utc.endswith("Z"):
                continue
            try:
                dt = datetime.fromisoformat(utc)
            except ValueError:
                continue
            i = dt.hour * 3600 + dt.minute * 60 + dt.second
            if seen[i]:
                # The CSV has no per-row boot ID: don't guess which
                # value belongs to a second written more than once.
                y[i] = phase[i] = np.nan
                continue
            seen[i] = True
            try:
                freq = float(row["freq_hz"])
            except (KeyError, TypeError, ValueError):
                continue
            y[i] = (freq - 60.0) / 60.0 if math.isfinite(freq) else np.nan
            try:
                te = float(row.get("time_error_ms")) / 1000.0
                phase[i] = te if math.isfinite(te) else np.nan
            except (TypeError, ValueError):
                pass
            quality[i] = MAINS_QUALITY.get(row.get("time_quality"), 0)
            corrected[i] = row.get("corrected") == "1"

    y, phase, quality, corrected = (a.reshape(-1, MAINS_MEAN_S) for a in (y, phase, quality, corrected))
    valid_y = (np.isfinite(y) & corrected & (quality == MAINS_QUALITY["pps"])).all(axis=1)
    minute_y = np.where(valid_y, y.mean(axis=1), np.nan)
    # The frequency at t describes [t, t+1). If the recorded phase change
    # disagrees with it by much more than one cycle, don't join the samples.
    steps = np.abs(np.diff(phase, axis=1) - y[:, :-1])
    valid_phase = (np.isfinite(phase) & np.isfinite(y)).all(axis=1) & (
        (steps <= MAINS_PHASE_STEP_S) & (np.diff(quality.astype(int), axis=1) == 0)).all(axis=1)
    return (minute_y, np.where(valid_phase, phase[:, 0], np.nan),
            np.where(valid_phase, phase[:, -1] + y[:, -1], np.nan), quality[:, 0].copy())


class MainsHistory:
    """Cache minute summaries of completed days, not second-by-second data."""

    def __init__(self):
        self.days = {}
        self.last_refresh = None
        self.results = []

    def load(self, path, end):
        finish = int(end.timestamp) // MAINS_MEAN_S * MAINS_MEAN_S
        start = finish - MAINS_HISTORY_DAYS * DAY_S
        combined, cache = [], {}
        # The current file may still be growing. Always reread that UTC day.
        today = int(end.timestamp) // DAY_S * DAY_S
        for day_s in range(start // DAY_S * DAY_S, finish, DAY_S):
            day = datetime.fromtimestamp(day_s, timezone.utc).date().isoformat()
            files, signature = [], []
            for suffix, opener in ((".csv.gz", gzip.open), (".csv", open)):
                full = os.path.join(path, day + suffix)
                try:
                    st = os.stat(full)
                except FileNotFoundError:
                    continue
                files.append((full, opener))
                signature.append((full, st.st_ino, st.st_size, st.st_mtime_ns))
            key = (day, tuple(signature))
            summary = self.days.get(key)
            if summary is None:
                summary = summarize_mains_day(day, files)
            if day_s < today:
                cache[key] = summary
            lo = max(0, (start - day_s) // MAINS_MEAN_S)
            hi = min(DAY_S, finish - day_s) // MAINS_MEAN_S
            combined.append(tuple(a[lo:hi] for a in summary))
        self.days = cache
        return np.arange(start, finish, MAINS_MEAN_S), *(np.concatenate(a) for a in zip(*combined))

    def plots(self, cfg, end, log):
        now = end.timestamp
        if self.last_refresh is not None and 0 <= now - self.last_refresh < MAINS_HISTORY_REFRESH_S:
            return self.results
        t0 = time.monotonic()
        try:
            t, y, phase, after, quality = self.load(cfg["mains_dir"], end)
        except Exception as e:
            # Leave last_refresh alone so the next pass tries again.
            log(f"mains history: load failed: {e}")
            return self.results
        self.last_refresh = now
        results = []
        for render_plot, args in ((render_mains_phase, (t, phase, after, quality)),
                                  (render_mains_mdev, (y,))):
            try:
                r = render_plot(cfg, *args)
            except Exception as e:
                log(f"{render_plot.__name__}: render failed: {e}")
                continue
            if r is not None:
                r["updated"] = int(now)
                results.append(r)
        self.results = results
        log(f"mains history: {time.monotonic() - t0:.1f} s, {len(results)} plot(s)")
        return results


def phase_trace(t, phase, after, quality):
    """Minute snapshots, with a line break at gaps and detectable resets."""
    ok = np.isfinite(phase)
    t, phase, after, quality = t[ok], phase[ok], after[ok], quality[ok]
    breaks = np.flatnonzero((np.diff(t) != MAINS_MEAN_S) | (quality[1:] != quality[:-1]) |
                            (np.abs(phase[1:] - after[:-1]) > MAINS_PHASE_STEP_S)) + 1
    return np.insert(t.astype(float), breaks, np.nan), np.insert(phase, breaks, np.nan)


def modified_allan(y):
    """(tau seconds, MDEV, term count) from non-overlapping 60 s y means.

    At tau=m samples, take the difference of adjacent m-sample sums of y,
    then sum m consecutive differences. Each result divided by m**2 is
    one overlapping MDEV term, with variance equal to half its mean square.
    Repeat on each continuous run; do not let a window cross missing data.
    """
    valid = np.isfinite(y)
    edges = np.flatnonzero(np.diff(np.r_[False, valid, False]))
    runs = [np.r_[0.0, np.cumsum(y[lo:hi])] for lo, hi in edges.reshape(-1, 2) if hi - lo >= 2]
    longest = max((len(s) - 1 for s in runs), default=0)
    rows = []
    m = 1
    while 3 * m - 1 <= longest:
        squares, terms = 0.0, 0
        for s in runs:
            if len(s) < 3 * m:
                continue
            d = s[2*m:] - 2 * s[m:-m] + s[:-2*m]
            cs = np.r_[0.0, np.cumsum(d)]
            v = (cs[m:] - cs[:-m]) / (m * m)
            squares += np.dot(v, v)
            terms += len(v)
        if terms >= MAINS_MDEV_MIN_TERMS:
            rows.append((m * MAINS_MEAN_S, float(np.sqrt(squares / (2 * terms))), terms))
        m *= 2
    return rows


def mains_history_figure(title):
    fig = plt.figure(figsize=(WIDTH_PX / DPI, MAINS_HISTORY_HEIGHT_PX / DPI), dpi=DPI, facecolor="#FBFCFA")
    fig.suptitle(title, color=LOCAL_COLOR, fontsize=21, y=0.965)
    return fig


def save_mains_history(fig, cfg, filename, caption):
    path = os.path.join(cfg["out"], filename)
    atomic_save(fig, path)
    return {"id": caption, "path": path, "height": MAINS_HISTORY_HEIGHT_PX}


def render_mains_phase(cfg, t, phase, after, quality):
    x, p = phase_trace(t, phase, after, quality)
    if not len(x):
        return None
    day_offset = int(x[0]) // DAY_S
    fig = mains_history_figure("PHASE DATA")
    try:
        ax = fig.add_axes([0.10, 0.20, 0.87, 0.68])
        ax.plot(x / DAY_S - day_offset, p, color=UTC_COLOR, lw=0.65, marker=".", markersize=1)
        ax.ticklabel_format(axis="x", useOffset=False)
        ax.set_xlabel(f"MJD − {day_offset + MJD_UNIX_EPOCH} (UTC)", color=LOCAL_COLOR)
        ax.set_ylabel("Phase (seconds)", color=LOCAL_COLOR)
        ax.grid(True, linestyle=":", color="#BFBFBF")
        fig.text(0.5, 0.045, f"Mains clock minus reference, one recorded point per complete minute, "
                 f"up to {MAINS_HISTORY_DAYS} days.\nPhase is relative to the station anchor; "
                 "older cycle-count records may drift.", ha="center", fontsize=9, color=LOCAL_COLOR)
        return save_mains_history(fig, cfg, "mains_phase.png", "Mains phase (time error)")
    finally:
        plt.close(fig)


def render_mains_mdev(cfg, y):
    rows = modified_allan(y)
    if not rows:
        return None
    fig = mains_history_figure("FREQUENCY STABILITY")
    try:
        ax = fig.add_axes([0.105, 0.17, 0.60, 0.71])
        ax.set_xscale("log")
        ax.set_yscale("log")
        tau, sigma, _ = np.asarray(rows).T
        if (sigma > 0).any():
            ax.plot(tau, np.where(sigma > 0, sigma, np.nan), color=UTC_COLOR, lw=0.8, marker="o", markersize=3)
        else:
            ax.text(0.5, 0.5, "MDEV is zero for these data", ha="center", transform=ax.transAxes)
            ax.set_ylim(1e-8, 1e-3)
        ax.set_xlim(tau[0] / 1.5, tau[-1] * 1.5)
        ax.set_xlabel("Averaging time, τ (seconds)", color=LOCAL_COLOR)
        ax.set_ylabel("Modified Allan deviation, σᵧ(τ)", color=LOCAL_COLOR)
        ax.grid(True, which="both", linestyle=":", color="#BFBFBF")
        inset = fig.add_axes([0.735, 0.20, 0.24, 0.67])
        inset.axis("off")
        table = inset.table(colLabels=["τ (s)", "σᵧ(τ)", "Terms"],
                            cellText=[[f"{s:g}", f"{v:.2e}", f"{n}"] for s, v, n in rows], loc="upper center")
        table.auto_set_font_size(False)
        table.set_fontsize(8)
        fig.text(0.5, 0.035, f"Complete 60 s means of corrected PPS records, up to {MAINS_HISTORY_DAYS} days.\n"
                 "Terms overlap; counts are not confidence intervals.", ha="center", fontsize=9, color=LOCAL_COLOR)
        return save_mains_history(fig, cfg, "mains_mdev.png", "Mains frequency stability (modified Allan deviation)")
    finally:
        plt.close(fig)


def atomic_save(fig, path):
    d = os.path.dirname(path)
    fd, tmp = tempfile.mkstemp(dir=d, prefix=".tmp-", suffix=".png")
    os.close(fd)
    try:
        fig.savefig(tmp, dpi=DPI, facecolor=fig.get_facecolor())
        os.chmod(tmp, 0o644)
        os.replace(tmp, path)
    finally:
        if os.path.exists(tmp):
            os.unlink(tmp)


def atomic_write(path, text):
    d = os.path.dirname(path)
    fd, tmp = tempfile.mkstemp(dir=d, prefix=".tmp-")
    with os.fdopen(fd, "w", encoding="utf-8") as f:
        f.write(text)
    os.chmod(tmp, 0o644)
    os.replace(tmp, path)


def write_index(cfg, results, now):
    imgs = "\n".join(
        f'<figure><img src="{html.escape(os.path.basename(r["path"]))}?t={r.get("updated", int(now.timestamp))}" '
        f'alt="{html.escape(r["id"])}" width="{WIDTH_PX}" height="{r.get("height", HEIGHT_PX)}">'
        f'<figcaption>{html.escape(r["id"])}</figcaption></figure>'
        for r in results)
    title = html.escape(f"{cfg['net']}.{cfg['sta']} helicorder" + (f", {cfg['title']}" if cfg["title"] else ""))
    page = f"""<!doctype html>
<html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<meta http-equiv="refresh" content="300"><title>{title}</title>
<style>body{{font:15px system-ui,sans-serif;margin:16px;color:#1d2a26;background:#fafaf7}}
img{{max-width:100%;height:auto;border:1px solid #ccc}}figure{{margin:0 0 20px}}figcaption{{color:#5b6b66}}</style>
</head><body><h1>{title}</h1>
<p>Last {cfg['hours']} h: seismic channels (one line per hour, high-pass {cfg['highpass']:g} Hz, counts) and mains frequency.
When available, mains phase and stability use up to {MAINS_HISTORY_DAYS} days and update hourly.
Updated {now.strftime('%Y-%m-%d %H:%M:%S')} UTC; this page reloads every 5 minutes.</p>
{imgs if imgs else '<p>No data in the archive for this window yet.</p>'}
</body></html>
"""
    atomic_write(os.path.join(cfg["out"], "index.html"), page)


def run_once(cfg, end=None, log=print, mains_history=None):
    end = end or UTCDateTime()
    results = []
    client = None
    if cfg["chans"]:
        try:
            client = Client(cfg["sds"])
        except OSError as e:
            log(f"SDS archive: {e}")
    for chan in cfg["chans"] if client else []:
        t0 = time.monotonic()
        try:
            r = render(cfg, chan, end, client)
        except Exception as e:  # one bad channel mustn't stop the others
            log(f"{chan}: render failed: {e}")
            continue
        if r is None:
            log(f"{chan}: no data in the last {cfg['hours']} h")
            continue
        log(f"{r['id']}: {time.monotonic() - t0:.1f} s, {r['segments']} segment(s), "
            f"max {r['peak']:.0f} counts at {r['peak_t'].strftime('%H:%M:%S')} UTC")
        results.append(r)
    if cfg.get("mains_dir"):
        t0 = time.monotonic()
        try:
            m = render_mains(cfg, end)
        except Exception as e:
            log(f"mains: render failed: {e}")
            m = None
        else:
            if m is None:
                log(f"mains: no rows in the last {cfg['hours']} h")
            else:
                log(f"mains: {time.monotonic() - t0:.1f} s, {m['rows']} rows, {m['covered']:.1%} covered, "
                    f"mean {m['mean']:.4f} Hz")
        if m:
            results.append(m)
        results.extend((mains_history or MainsHistory()).plots(cfg, end, log))
    write_index(cfg, results, end)
    return results


def main():
    cfg = config()
    os.makedirs(cfg["out"], exist_ok=True)
    try:
        os.nice(10)              # stay out of the way of the bridge and ringserver
    except OSError:
        pass
    once = "--once" in sys.argv[1:]
    mains_history = MainsHistory()
    while True:
        t0 = time.monotonic()
        run_once(cfg, log=lambda m: print(m, flush=True), mains_history=mains_history)
        if once:
            return
        time.sleep(max(30.0, cfg["interval"] - (time.monotonic() - t0)))


if __name__ == "__main__":
    main()
