# SPDX-License-Identifier: MIT
"""Checks for period_extend.py. Run: python -m unittest -v test_period_extend"""

import contextlib
import io
import math
import os
import tempfile
import unittest

import numpy as np
from obspy import Stream, Trace, UTCDateTime, read
from scipy import signal

import period_extend as pe

FS = 100.0


def analog_geophone(f, fn, h):
    """Velocity response of a geophone at f (complex)."""
    s = 2j * math.pi * f
    w = 2 * math.pi * fn
    return s * s / (s * s + 2 * h * w * s + w * w)


def steady_amplitude(x, start):
    seg = x[start:]
    return math.sqrt(2) * np.sqrt(np.mean(seg * seg))


class Design(unittest.TestCase):
    def test_boost_at_dc_is_corner_ratio_squared(self):
        sos = pe.design(4.5, 0.707, 2.0, 0.707, FS)
        expect = 20 * math.log10((4.5 / 2.0) ** 2)
        self.assertAlmostEqual(pe.gain_db(sos, FS, 0.01), expect, delta=0.2)
        self.assertLess(pe.max_boost_db(sos, FS), expect + 0.5)

    def test_flat_far_above_corners(self):
        sos = pe.design(4.5, 0.6, 2.0, 0.707, FS)
        self.assertAlmostEqual(pe.gain_db(sos, FS, 30.0), 0.0, delta=0.3)

    def test_recovers_target_response(self):
        """A 2 Hz ground velocity seen through the geophone comes out at the
        target geophone's amplitude, within 2 %."""
        fn, h, ft, ht = 4.5, 0.6, 1.0, 0.707
        f = 2.0
        t = np.arange(int(120 * FS)) / FS
        g = analog_geophone(f, fn, h)
        x = abs(g) * np.sin(2 * math.pi * f * t + np.angle(g))
        y = signal.sosfilt(pe.design(fn, h, ft, ht, FS), x)
        want = abs(analog_geophone(f, ft, ht))
        self.assertAlmostEqual(steady_amplitude(y, int(60 * FS)) / want, 1.0, delta=0.02)


class Guards(unittest.TestCase):
    def test_low_target_needs_flag(self):
        with self.assertRaises(pe.Refused):
            pe.check_target(4.5, 1.0, allow_low=False)
        pe.check_target(4.5, 1.0, allow_low=True)

    def test_target_must_be_below_natural(self):
        with self.assertRaises(pe.Refused):
            pe.check_target(4.5, 5.0, allow_low=True)

    def test_floor(self):
        with self.assertRaises(pe.Refused):
            pe.check_target(4.5, 0.1, allow_low=True)

    def test_site_per_channel_values(self):
        site = {"sensor": {"natural_hz": 4.5, "damping": 0.6},
                "channels": [{"code": "EH1", "sensor": {"damping": 0.35}}]}
        self.assertEqual(pe.channel_sensor(site, "EHZ"), (4.5, 0.6))
        self.assertEqual(pe.channel_sensor(site, "EH1"), (4.5, 0.35))


class Cli(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        t = np.arange(int(60 * FS)) / FS
        data = (1000 * np.sin(2 * math.pi * 3.0 * t)).astype(np.int32)
        tr = Trace(data=data, header={"network": "XX", "station": "VSEIS", "location": "00",
                                      "channel": "EHZ", "sampling_rate": FS,
                                      "starttime": UTCDateTime("2026-11-29T00:00:00")})
        self.inp = os.path.join(self.dir.name, "in.mseed")
        Stream([tr]).write(self.inp, format="MSEED", encoding="STEIM2")

    def tearDown(self):
        self.dir.cleanup()

    def run_main(self, *args):
        buf = io.StringIO()
        with contextlib.redirect_stdout(buf):
            pe.main(list(args))
        return buf.getvalue()

    def test_writes_copy_with_own_location(self):
        out = os.path.join(self.dir.name, "out.mseed")
        msg = self.run_main(self.inp, "-o", out, "--natural", "4.5", "--damping", "0.6")
        self.assertIn("boost up to", msg)
        st = read(out)
        self.assertEqual(st[0].stats.location, "PE")
        self.assertEqual(st[0].stats.npts, int(60 * FS))
        self.assertEqual(read(self.inp)[0].stats.location, "00")

    def test_refuses_to_overwrite_input(self):
        with self.assertRaises(SystemExit):
            self.run_main(self.inp, "-o", self.inp, "--natural", "4.5", "--damping", "0.6")

    def test_refuses_low_target_without_flag(self):
        out = os.path.join(self.dir.name, "low.mseed")
        with self.assertRaises(SystemExit):
            self.run_main(self.inp, "-o", out, "--natural", "4.5", "--damping", "0.6", "--target-hz", "1")
        self.assertFalse(os.path.exists(out))


if __name__ == "__main__":
    unittest.main()
