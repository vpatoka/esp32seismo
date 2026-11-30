# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Vlad Patoka (VE3VPT) <https://www.patoka.ca>
"""Helicorder images from the gateway's SDS archive.

Every HELI_INTERVAL_S the last HELI_HOURS of each channel are read from the
SDS tree ringserver writes, high-passed at HELI_HIGHPASS_HZ and drawn one
hour per line, WinSDR style: UTC labels with local time under them, minute
ticks along the top, gaps left blank, and the day's largest value with its
time in the footer. Amplitudes are counts. One PNG per channel and an
index.html go to OUT_DIR, each written to a temporary name and renamed.

Reads the archive only; no network.
"""

import html
import os
import sys
import tempfile
import time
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
        f'<figure><img src="{html.escape(os.path.basename(r["path"]))}?t={int(now.timestamp)}" '
        f'alt="Helicorder {html.escape(r["id"])}" width="{WIDTH_PX}" height="{HEIGHT_PX}">'
        f'<figcaption>{html.escape(r["id"])}</figcaption></figure>'
        for r in results)
    title = html.escape(f"{cfg['net']}.{cfg['sta']} helicorder" + (f", {cfg['title']}" if cfg["title"] else ""))
    page = f"""<!doctype html>
<html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<meta http-equiv="refresh" content="300"><title>{title}</title>
<style>body{{font:15px system-ui,sans-serif;margin:16px;color:#1d2a26;background:#fafaf7}}
img{{max-width:100%;height:auto;border:1px solid #ccc}}figure{{margin:0 0 20px}}figcaption{{color:#5b6b66}}</style>
</head><body><h1>{title}</h1>
<p>Last {cfg['hours']} h, one line per hour, high-pass {cfg['highpass']:g} Hz, counts.
Updated {now.strftime('%Y-%m-%d %H:%M:%S')} UTC; this page reloads every 5 minutes.</p>
{imgs if imgs else '<p>No data in the archive for this window yet.</p>'}
</body></html>
"""
    atomic_write(os.path.join(cfg["out"], "index.html"), page)


def run_once(cfg, end=None, log=print):
    end = end or UTCDateTime()
    client = Client(cfg["sds"])
    results = []
    for chan in cfg["chans"]:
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
    while True:
        t0 = time.monotonic()
        run_once(cfg, log=lambda m: print(m, flush=True))
        if once:
            return
        time.sleep(max(30.0, cfg["interval"] - (time.monotonic() - t0)))


if __name__ == "__main__":
    main()
