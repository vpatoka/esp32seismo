# SPDX-License-Identifier: MIT
"""Checks for helicorder.py. Run: python -m unittest -v test_helicorder"""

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


if __name__ == "__main__":
    unittest.main()
