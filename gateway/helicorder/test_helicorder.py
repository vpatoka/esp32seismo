# SPDX-License-Identifier: MIT
"""Checks for helicorder.py. Run: python -m unittest -v test_helicorder"""

import gzip
import os
import tempfile
import unittest

import matplotlib.image as mpimg
import numpy as np
from obspy import Stream, Trace, UTCDateTime

import helicorder as hc

FS = 100.0
END = UTCDateTime("2026-11-29T15:30:00")       # mid-afternoon: no day boundary in the data


def write_sds(root, net, sta, loc, cha, traces):
    for tr in traces:
        tr.stats.update({"network": net, "station": sta, "location": loc, "channel": cha})
    st = Stream(traces)
    t = st[0].stats.starttime
    d = os.path.join(root, f"{t.year}", net, sta, f"{cha}.D")
    os.makedirs(d, exist_ok=True)
    st.write(os.path.join(d, f"{net}.{sta}.{loc}.{cha}.D.{t.year}.{t.julday:03d}"), format="MSEED", encoding="STEIM2")


def sine_trace(start, seconds, amp=1000.0, f=2.0, spike_at=None, spike=0.0):
    n = int(seconds * FS)
    t = np.arange(n) / FS
    x = amp * np.sin(2 * np.pi * f * t)
    if spike_at is not None:
        x[int((spike_at - start) * FS)] += spike
    return Trace(data=x.astype(np.int32), header={"sampling_rate": FS, "starttime": start})


class Render(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.sds = os.path.join(self.tmp.name, "sds")
        self.out = os.path.join(self.tmp.name, "out")
        os.makedirs(self.out)
        self.cfg = {"sds": self.sds, "out": self.out, "net": "XX", "sta": "VSEIS", "loc": "00",
                    "chans": ["EHZ", "EH1"], "hours": 24, "interval": 600, "tz": "America/Toronto",
                    "highpass": 0.5, "title": "test"}
        # 3 h of EHZ with a 10 min gap and one spike; nothing for EH1
        a0 = END - 3 * 3600
        self.spike_t = a0 + 3600 + 1234.5
        first = sine_trace(a0, 5400, spike_at=self.spike_t, spike=8000)
        second = sine_trace(a0 + 6000, 3 * 3600 - 6000)
        write_sds(self.sds, "XX", "VSEIS", "00", "EHZ", [first, second])

    def tearDown(self):
        self.tmp.cleanup()

    def test_renders_channel_with_gap_and_peak(self):
        r = hc.render(self.cfg, "EHZ", END)
        self.assertIsNotNone(r)
        self.assertEqual(r["segments"], 2, "the gap must stay a gap")
        self.assertAlmostEqual(r["peak_t"].timestamp, self.spike_t.timestamp, delta=0.05)
        self.assertGreater(r["peak"], 6000)
        img = mpimg.imread(r["path"])
        self.assertEqual(img.shape[:2], (hc.HEIGHT_PX, hc.WIDTH_PX))

    def test_scale_ignores_one_event(self):
        r = hc.render(self.cfg, "EHZ", END)
        self.assertLess(r["scale_amp"], 1500, "the spike must not set the scale")

    def test_window_whole_hours(self):
        start, end = hc.window(END, 24)
        self.assertEqual(start, UTCDateTime("2026-11-28T16:00:00"))
        self.assertEqual(end, END)

    def test_labels_utc_and_local(self):
        self.assertEqual(hc.labels(UTCDateTime("2026-11-29T14:00:00"), "America/Toronto"), ("14:00", "09:00"))
        self.assertEqual(hc.labels(UTCDateTime("2026-07-01T14:00:00"), "America/Toronto"), ("14:00", "10:00"))

    def test_empty_channel_gives_no_image(self):
        self.assertIsNone(hc.render(self.cfg, "EH1", END))
        self.assertFalse(os.path.exists(os.path.join(self.out, "XX.VSEIS.00.EH1.png")))

    def test_run_once_writes_index_atomically(self):
        msgs = []
        res = hc.run_once(self.cfg, END, log=msgs.append)
        self.assertEqual([r["id"] for r in res], ["XX.VSEIS.00.EHZ"])
        self.assertTrue(any("EH1: no data" in m for m in msgs))
        with open(os.path.join(self.out, "index.html"), encoding="utf-8") as f:
            page = f.read()
        self.assertIn("XX.VSEIS.00.EHZ.png", page)
        self.assertNotIn("EH1.png", page)
        self.assertEqual([n for n in os.listdir(self.out) if n.startswith(".tmp-")], [])

    def test_highpass_off_keeps_raw_counts(self):
        cfg = dict(self.cfg, highpass=0.0)
        r = hc.render(cfg, "EHZ", END)
        self.assertGreater(r["peak"], 7000)


HEADER = "utc,freq_hz,fit_points,fit_rms_us,edges,time_error_ms,corrected,time_quality\n"


def mains_rows(t0, seconds, skip=()):
    rows = []
    for k in range(seconds):
        if any(a <= k < b for a, b in skip):
            continue
        t = t0 + k
        f = 60.0 + 0.02 * np.sin(2 * np.pi * k / 1800.0)
        te = "" if k < 60 else f"{(k - 60) * 0.5:.3f}"
        rows.append(f"{t.strftime('%Y-%m-%dT%H:%M:%SZ')},{f:.6f},60,12.50,60,{te},1,ntp\n")
    return rows


class Mains(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.dir = os.path.join(self.tmp.name, "mains")
        self.out = os.path.join(self.tmp.name, "out")
        os.makedirs(self.dir)
        os.makedirs(self.out)
        self.cfg = {"sds": os.path.join(self.tmp.name, "sds"), "out": self.out, "net": "XX", "sta": "VSEIS",
                    "loc": "00", "chans": [], "hours": 24, "interval": 600, "tz": "America/Toronto",
                    "highpass": 0.5, "title": "", "mains_dir": self.dir}
        # 2 h ending at 01:00 UTC on Nov 30: the first hour in yesterday's
        # gzipped file (two members, as after a clock step), the second in
        # today's plain file, with a 10-minute gap in it.
        self.end = UTCDateTime("2026-11-30T01:00:00")
        rows = mains_rows(self.end - 7200, 7200, skip=[(4200, 4800)])
        y, t = [r for r in rows if r.startswith("2026-11-29")], [r for r in rows if r.startswith("2026-11-30")]
        half = len(y) // 2
        with gzip.open(os.path.join(self.dir, "2026-11-29.csv.gz"), "wt", encoding="utf-8") as f:
            f.write(HEADER + "".join(y[:half]))
        with gzip.open(os.path.join(self.dir, "2026-11-29.csv.gz"), "at", encoding="utf-8") as f:
            f.write(HEADER + "".join(y[half:]))
        with open(os.path.join(self.dir, "2026-11-30.csv"), "w", encoding="utf-8") as f:
            f.write(HEADER + "".join(t))
        self.expected = len(rows)

    def tearDown(self):
        self.tmp.cleanup()

    def test_loads_both_files_in_order(self):
        t, f, te = hc.load_mains(self.dir, self.end - 86400, self.end)
        self.assertEqual(len(t), self.expected)
        self.assertTrue(np.all(np.diff(t) > 0))
        self.assertTrue(np.isnan(te[0]) and not np.isnan(te[-1]))

    def test_render_summary_and_image(self):
        r = hc.render_mains(self.cfg, self.end)
        self.assertEqual(r["rows"], self.expected)
        self.assertEqual(r["pieces"], 2, "the 10-minute gap must break the line")
        self.assertAlmostEqual(r["max"], 60.02, places=3)
        self.assertAlmostEqual(r["min"], 59.98, places=3)
        self.assertAlmostEqual(r["covered"], self.expected / 86400, places=4)
        img = mpimg.imread(r["path"])
        self.assertEqual(img.shape[:2], (hc.MAINS_HEIGHT_PX, hc.WIDTH_PX))

    def test_block_mean(self):
        t = np.arange(0, 180, 1.0)
        tm, m = hc.block_mean(t, t, 60)
        self.assertEqual(list(m), [29.5, 89.5, 149.5])

    def test_no_rows_no_image(self):
        cfg = dict(self.cfg, mains_dir=os.path.join(self.tmp.name, "empty"))
        os.makedirs(cfg["mains_dir"])
        self.assertIsNone(hc.render_mains(cfg, self.end))
        self.assertFalse(os.path.exists(os.path.join(self.out, "mains.png")))

    def test_index_lists_mains(self):
        res = hc.run_once(self.cfg, self.end, log=lambda m: None)
        self.assertEqual([r["id"] for r in res], ["Mains frequency"])
        with open(os.path.join(self.out, "index.html"), encoding="utf-8") as f:
            page = f.read()
        self.assertIn('src="mains.png', page)
        self.assertIn(f'height="{hc.MAINS_HEIGHT_PX}"', page)


if __name__ == "__main__":
    unittest.main()
