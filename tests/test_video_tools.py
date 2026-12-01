#!/usr/bin/env python3
# Regression tests for the hardware video/audio comparison helpers.
# SPDX-License-Identifier: GPL-3.0-or-later
import math
import os
import struct
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

import json

import numpy as np

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools" / "video"))

import audio_compare  # noqa: E402
import hw_compare  # noqa: E402
import tone_probe  # noqa: E402

FPS = 59.9227434


class ToneProbeTests(unittest.TestCase):
    def test_reference_and_spur_per_channel(self):
        rate = 44744.3125
        t = np.arange(8000) / rate
        ref = 0.25 * np.cos(2 * np.pi * 523 * t)
        spur = 0.0025 * np.sin(2 * np.pi * 4875 * t)
        stereo = np.column_stack((ref + spur, -ref / 2 + spur / 20))
        dbfs, dbc = tone_probe.measure(stereo, rate, 0.035, 0.11, 523, [4875])
        np.testing.assert_allclose(dbfs, [-12.0412, -18.0618], atol=0.01)
        np.testing.assert_allclose(dbc, [[-40, -60]], atol=0.01)

    def test_reject_invalid_frequencies_and_truncated_windows(self):
        x = np.zeros((100, 1))
        for args in ((0.01, 0.1, 50, [70]), (0, 0.1, 50, [500]),
                     (0, 0.1, 0, [70]), (0, 0.001, 50, [70])):
            with self.assertRaises(audio_compare.AudioError):
                tone_probe.measure(x, 1000, *args)

    def test_band_power_includes_both_sides_of_a_real_signal(self):
        rate = 1000
        for n in (1000, 1001):
            t = np.arange(n) / rate
            ref = 0.25 * np.cos(2 * np.pi * 80 * t)
            other = 0.025 * np.sin(2 * np.pi * 300 * t)
            stereo = np.column_stack((ref + other, -ref / 2 + other))
            dbfs, db = tone_probe.measure_bands(stereo, rate, 0, n / rate,
                                                (72, 88), [(292, 308)])
            np.testing.assert_allclose(dbfs, 20 * np.log10([0.25 / np.sqrt(2),
                                                            0.125 / np.sqrt(2)]), atol=0.001)
            np.testing.assert_allclose(db, [[-20, -13.9794]], atol=0.001)
            # DC and (even n) Nyquist are not doubled.
            fixed = np.column_stack((np.full(n, 0.25), 0.5 * (-1.0) ** np.arange(n)))
            total, _ = tone_probe.measure_bands(fixed, rate, 0, n / rate, (0, 500), [])
            np.testing.assert_allclose(total, 20 * np.log10([0.25, 0.5]), atol=1e-10)

    def test_band_validation_and_silent_reference(self):
        samples = np.zeros((100, 2))
        for band in ((20, 21), (-1, 25), (50, 501), (80, 40)):
            with self.assertRaises(audio_compare.AudioError):
                tone_probe.measure_bands(samples, 1000, 0, .1, (30, 60), [band])
        wav = {"samples": samples, "exact_rate": 1000}
        with patch.object(tone_probe, "read_wav", return_value=wav), \
                patch("sys.stderr"):
            self.assertEqual(tone_probe.main(["test.wav", "--start", "0", "--duration", ".1",
                                              "--reference-band", "30:60", "--band", "80:120"]), 1)

    def test_cli_bounds_and_reference_floor_apply_to_both_channels(self):
        rate = 2000
        t = np.arange(rate) / rate
        ref = 0.25 * np.cos(2 * np.pi * 80 * t)
        spur = 0.0025 * np.cos(2 * np.pi * 300 * t)
        samples = np.column_stack((ref, ref + spur))
        args = ["test.wav", "--start", "0", "--duration", "1", "--reference", "80",
                "--tone"]
        wav = {"samples": samples, "exact_rate": rate}
        with patch.object(tone_probe, "read_wav", return_value=wav), \
                patch("sys.stdout"), patch("sys.stderr"):
            self.assertEqual(tone_probe.main(args + ["300:-inf:-38"]), 0)
            self.assertEqual(tone_probe.main(args + ["300:-inf:-45"]), 1)
            samples[:, 1] = 0
            self.assertEqual(tone_probe.main(args + ["300:-inf:-38"]), 1)


class NearestEmulatorTests(unittest.TestCase):
    def test_fractional_target_uses_actual_frame_time(self):
        frames = [(0, "a"), (1, "b"), (2, "c")]
        # Seven milliseconds from frame 0 must not pass a 1 ms tolerance.
        self.assertIsNone(hw_compare.nearest_emulator(
            [(0, "a")], 0.007, FPS, 0.001))
        found = hw_compare.nearest_emulator(frames, 0.007, FPS, 0.01)
        self.assertIsNotNone(found)
        delta, idx, path = found
        self.assertEqual(idx, 0)
        self.assertAlmostEqual(delta, 0.007, places=9)

    def test_exact_fractional_frame_and_boundary(self):
        target = 10.0 / FPS + 0.0004
        frames = [(9, "a"), (10, "b"), (11, "c")]
        found = hw_compare.nearest_emulator(frames, target, FPS, 0.001)
        self.assertIsNotNone(found)
        delta, idx, _ = found
        self.assertEqual(idx, 10)
        self.assertAlmostEqual(delta, 0.0004, places=9)

        exact = 10.0 / FPS + 0.001
        found = hw_compare.nearest_emulator(frames, exact, FPS, 0.001)
        self.assertIsNotNone(found)
        self.assertEqual(found[1], 10)

    def test_sparse_and_out_of_range(self):
        frames = [(100, "x"), (500, "y")]
        self.assertEqual(hw_compare.nearest_emulator(
            frames, 100.0 / FPS + 0.0002, FPS, 0.001)[1], 100)
        self.assertIsNone(hw_compare.nearest_emulator(
            frames, 100.0 / FPS + 0.01, FPS, 0.001))
        self.assertIsNone(hw_compare.nearest_emulator(
            frames, 502.0 / FPS, FPS, 1.0 / FPS))


class AudioAlignmentTests(unittest.TestCase):
    def test_unrelated_random_sequences_reject_tiny_overlap(self):
        rng = np.random.default_rng(1234)
        a = rng.random(200)
        b = rng.random(200)
        lag, corr, count, valid = audio_compare.best_overlap_lag(
            a, b, 199, min_overlap=150)
        self.assertTrue(valid)
        self.assertGreaterEqual(count, 150)
        self.assertLessEqual(abs(corr), 1.0)
        # The old two-sample overlap could return lag 198 and corr ~1.0.
        self.assertFalse(lag > 50 and abs(corr) > 0.99)

    def test_known_offset_positive(self):
        rng = np.random.default_rng(99)
        hw = rng.normal(size=400)
        em = np.concatenate([np.zeros(37), hw])[:400]
        lag, corr, count, valid = audio_compare.best_overlap_lag(
            hw, em, 100, min_overlap=100)
        self.assertTrue(valid)
        self.assertEqual(lag, 37)
        self.assertGreater(corr, 0.999)
        self.assertGreaterEqual(count, 100)

    def test_constant_and_silent_windows_are_invalid(self):
        a = np.zeros(100)
        b = np.zeros(100)
        self.assertFalse(audio_compare.best_overlap_lag(a, b, 20, 10)[3])
        a = np.ones(100)
        b = np.ones(100)
        self.assertFalse(audio_compare.best_overlap_lag(a, b, 20, 10)[3])

    def test_absolute_and_fractional_overlap_are_strict(self):
        x = np.arange(20, dtype=float)
        self.assertEqual(audio_compare.best_overlap_lag(x, x, 0, 75),
                         (0, 0.0, 0, False))
        rng = np.random.default_rng(123)
        x = rng.normal(size=100)
        y = np.concatenate([np.zeros(25), x])[:100]
        self.assertEqual(audio_compare.best_overlap_lag(x, y, 30, 75, 0.75)[0], 25)
        lag, _, count, valid = audio_compare.best_overlap_lag(x, y, 30, 75, 0.76)
        self.assertTrue(valid)
        self.assertNotEqual(lag, 25)
        self.assertGreaterEqual(count, 76)

    def test_random_noise_is_not_significant(self):
        rng = np.random.default_rng(9)
        x, y = rng.normal(size=(2, 103))
        chance, ratio, _ = audio_compare.alignment_significance(0.319, x, y, 201)
        self.assertGreater(chance, 0.3)
        self.assertLess(ratio, 1.5)
        x, y = rng.normal(size=(2, 2000))
        chance, ratio, _ = audio_compare.alignment_significance(0.85, x, y, 601)
        self.assertLess(chance, 0.1)
        self.assertGreater(ratio, 5.0)

    def test_unrelated_random_walks_are_not_significant(self):
        rng = np.random.default_rng(1)
        x, y = np.cumsum(rng.normal(size=(2, 800)), axis=1)
        lag, corr, n, valid = audio_compare.best_overlap_lag(x, y, 200, 600)
        self.assertTrue(valid)
        self.assertGreater(corr / math.sqrt(2 * math.log(401) / n), 1.5)
        a, b, c, d = audio_compare.overlap_bounds(lag, len(x), len(y))
        _, ratio, effective = audio_compare.alignment_significance(corr, x[a:b], y[c:d], 401)
        self.assertLess(effective, 20)
        self.assertLess(ratio, 1.5)

    def test_correlation_and_overlap_helpers(self):
        a = np.sin(np.linspace(0, 20, 500))
        b = np.sin(np.linspace(0, 20, 500) + 0.2)
        lag, corr, count, valid = audio_compare.best_overlap_lag(a, b, 10, 100)
        self.assertTrue(valid)
        self.assertLessEqual(abs(corr), 1.0)
        corr2, count2 = audio_compare.correlation_at_lag(a, b, lag)
        self.assertAlmostEqual(corr, corr2, places=9)
        self.assertGreaterEqual(count2, 100)

    def test_tempo_fft(self):
        hop = 0.01
        t = np.arange(1000) * hop
        env = 0.5 + 0.5 * np.sin(2 * np.pi * 2.0 * t)  # 120 BPM
        bpm, conf = audio_compare.tempo_bpm(env, hop, 40, 240)
        self.assertAlmostEqual(bpm, 120.0, delta=2.0)
        self.assertGreater(conf, 0.5)

    def test_exact_rate_conversion_is_bounded(self):
        x = np.sin(2 * np.pi * 440 * np.arange(1000) / 44744.3125)
        out, method = audio_compare.resample_channel(x, 44744.3125, 48000.0)
        self.assertIn("windowed-sinc", method)
        self.assertAlmostEqual(len(out), round(1000 * 48000.0 / 44744.3125), delta=1)
        self.assertTrue(np.all(np.isfinite(out)))

    def test_fallback_spectral_reference_and_rejection(self):
        with patch.object(audio_compare, "scipy_signal", None):
            for src, dst, tone in ((44744.3125, 48000, 17000),
                                   (48000, 16000, 5000)):
                x = np.sin(2 * np.pi * tone * np.arange(4800) / src)
                y, _ = audio_compare.resample_channel(x, src, dst)
                ref = np.sin(2 * np.pi * tone * np.arange(len(y)) / dst)
                self.assertLess(audio_compare.rms((y - ref)[150:-150]), 0.002)
            x = np.sin(2 * np.pi * 13000 * np.arange(6000) / 48000)
            y, _ = audio_compare.resample_channel(x, 48000, 16000)
            self.assertLess(audio_compare.rms(y[150:-150]), 0.0001)
            y, _ = audio_compare.resample_channel([0.75], 32000, 48000)
            np.testing.assert_array_equal(y, [0.75, 0.75])
            self.assertEqual(len(audio_compare.resample_channel([], 32000, 48000)[0]), 0)

    @staticmethod
    def wav(frames, rate=8000, stride=4, ixml=b""):
        def chunk(kind, value):
            return kind + struct.pack("<I", len(value)) + value + bytes(len(value) % 2)
        fmt = struct.pack("<HHIIHH", 1, 2, rate, rate * stride, stride, 16)
        body = b"WAVE" + chunk(b"fmt ", fmt) + chunk(b"data", frames)
        if ixml:
            body += chunk(b"iXML", ixml)
        return b"RIFF" + struct.pack("<I", len(body)) + body

    def test_wav_semantics_and_metadata(self):
        frames = bytes(32)
        xml = (b"<RIFF><SAMPLE_RATE>44744.3125</SAMPLE_RATE>"
               b"<SAMPLE_RATE_NUM>715909</SAMPLE_RATE_NUM><SAMPLE_RATE_DEN>16</SAMPLE_RATE_DEN>"
               b"<TOTAL_SAMPLES>8</TOTAL_SAMPLES>"
               + f"<TOTAL_SAMPLES_EXACT>{8 / 44744.3125:.9f}</TOTAL_SAMPLES_EXACT></RIFF>".encode())
        with tempfile.TemporaryDirectory() as directory:
            wav = Path(directory) / "input.wav"
            good = self.wav(frames, rate=44744, ixml=xml)
            wav.write_bytes(good)
            self.assertEqual(audio_compare.read_wav(wav)["exact_rate"], 44744.3125)
            for bad in (good[:-1], good + bytes(4), self.wav(frames, stride=0),
                        self.wav(frames + bytes(2)), self.wav(frames, rate=0),
                        self.wav(frames, ixml=b"<RIFF>"),
                        self.wav(frames, ixml="<!DOCTYPE RIFF><RIFF/>".encode("utf-16")),
                        self.wav(frames, ixml=b"<RIFF><SAMPLE_RATE>NaN</SAMPLE_RATE></RIFF>"),
                        self.wav(frames, rate=44744,
                                 ixml=xml.replace(b"<TOTAL_SAMPLES_EXACT>",
                                                  b"<TOTAL_SAMPLES_EXACT>-")),
                        self.wav(frames, rate=44744, ixml=xml.replace(b">16<", b">0<")),
                        self.wav(frames, rate=44744, ixml=xml.replace(b">8<", b">9<"))):
                wav.write_bytes(bad)
                with self.assertRaises(audio_compare.AudioError):
                    audio_compare.read_wav(wav)

    def test_common_lag_with_silent_channel_and_insufficient_overlap(self):
        rng = np.random.default_rng(557)
        x = np.tile(np.arange(80) % 2 * 2 - 1, 400) * rng.integers(
            8000, 22000, 400).repeat(80)
        y = np.concatenate([np.zeros(7 * 80), x])[:len(x)]

        def pcm(signal):
            return np.column_stack((signal, np.zeros_like(signal))).astype("<i2").tobytes()

        with tempfile.TemporaryDirectory() as directory:
            hw, em, report = (Path(directory) / s for s in ("hw.wav", "em.wav", "report.json"))
            hw.write_bytes(self.wav(pcm(x)))
            em.write_bytes(self.wav(pcm(y)))
            args = ["audio_compare", "--hardware", str(hw), "--emulator", str(em),
                    "--max-lag", "0.2", "--json", str(report)]
            with patch.object(sys, "argv", args):
                self.assertEqual(audio_compare.main(), 0)
            data = json.loads(report.read_text())
            self.assertAlmostEqual(data["alignment"]["common_lag"], 0.07)
            self.assertTrue(data["alignment"]["heuristic_pass"])
            self.assertTrue(data["channels"][1]["silent"])
            self.assertIsNone(data["channels"][1]["lag"])
            with patch.object(sys, "argv", args + ["--min-overlap", "4.01",
                                                   "--allow-low-correlation"]):
                self.assertEqual(audio_compare.main(), 2)


if __name__ == "__main__":
    unittest.main(verbosity=2)
