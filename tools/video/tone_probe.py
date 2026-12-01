#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Measure known tones and spurs, or compare band energy in a WAV segment."""
import argparse
import math
import sys

import numpy as np

from audio_compare import AudioError, read_wav


def segment(samples, rate, start, duration):
    if (not all(map(math.isfinite, (rate, start, duration))) or rate <= 0
            or start < 0 or duration <= 0 or start + duration > len(samples) / rate):
        raise AudioError("measurement window is outside the recording")
    first, end = round(start * rate), round((start + duration) * rate)
    if end - first < 4:
        raise AudioError("measurement window is too short")
    return samples[first:end]


def measure(samples, rate, start, duration, reference, frequencies):
    """For a (frames, channels) array, return per-channel peak dBFS and dBc."""
    x = segment(samples, rate, start, duration)
    if not all(0 < hz < rate / 2 for hz in (reference, *frequencies)):
        raise AudioError("tones must be strictly between DC and Nyquist")
    # A Hann window reduces leakage from other notes. This is a projection
    # at specified frequencies, not a peak search or a fitted noise floor.
    t = np.arange(len(x)) / rate
    window = np.hanning(len(t))
    weighted = x * (2 * window / window.sum())[:, None]

    def amplitude(hz):
        return np.abs(np.exp(-2j * np.pi * hz * t) @ weighted)

    ref = amplitude(reference)
    with np.errstate(divide="ignore", invalid="ignore"):
        return 20 * np.log10(ref), np.array([
            20 * np.log10(amplitude(hz) / ref) for hz in frequencies
        ])


def measure_bands(samples, rate, start, duration, reference, bands):
    """Return Hann-weighted, per-channel RMS dBFS and band/reference dB."""
    x = segment(samples, rate, start, duration)
    n = len(x)
    window = np.hanning(n)
    freqs = np.fft.rfftfreq(n, 1 / rate)

    def bounds(band):
        lo, hi = band
        if not 0 <= lo < hi <= rate / 2:
            raise AudioError("band must be within DC–Nyquist and have positive width")
        if hi - lo < 2 * rate / n:
            raise AudioError("band is narrower than two FFT bins; lengthen the window")
        left = np.searchsorted(freqs, lo)
        right = np.searchsorted(freqs, hi, side="right")
        return slice(left, right)

    ref_slice, *slices = [bounds(band) for band in (reference, *bands)]
    # Parseval normalization. Include negative-frequency power except for
    # DC and (only for even n) Nyquist. Hann weighting reduces edge leakage
    # but preserves the mean-square estimate of a stationary signal.
    power = np.abs(np.fft.rfft(x * window[:, None], axis=0)) ** 2
    power[1:(-1 if n % 2 == 0 else None)] *= 2
    ref = power[ref_slice].sum(axis=0)
    with np.errstate(divide="ignore", invalid="ignore"):
        return 10 * np.log10(ref / (n * (window @ window))), np.array([
            10 * np.log10(power[band].sum(axis=0) / ref) for band in slices
        ])


def tone_arg(arg):
    try:
        parts = [float(x) for x in arg.split(":")]
    except ValueError as exc:
        raise argparse.ArgumentTypeError("expected HZ or HZ:MIN_DBC:MAX_DBC") from exc
    if len(parts) == 1:
        return parts[0], -math.inf, math.inf
    if len(parts) == 3 and parts[1] <= parts[2]:
        return tuple(parts)
    raise argparse.ArgumentTypeError("expected HZ or HZ:MIN_DBC:MAX_DBC")


def band_arg(arg):
    try:
        lo, hi = map(float, arg.split(":"))
    except ValueError as exc:
        raise argparse.ArgumentTypeError("expected LOW:HIGH in Hz") from exc
    if not (0 <= lo < hi and math.isfinite(hi)):
        raise argparse.ArgumentTypeError("expected a finite band with 0 <= LOW < HIGH")
    return lo, hi


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("wav")
    p.add_argument("--start", type=float, required=True)
    p.add_argument("--duration", type=float, required=True)
    reference = p.add_mutually_exclusive_group(required=True)
    reference.add_argument("--reference", type=float, metavar="HZ")
    reference.add_argument("--reference-band", type=band_arg, metavar="LOW:HIGH")
    p.add_argument("--min-reference", type=float, default=-55, metavar="DBFS")
    p.add_argument("--tone", type=tone_arg, action="append",
                   metavar="HZ[:MIN_DBC:MAX_DBC]")
    p.add_argument("--band", type=band_arg, action="append", metavar="LOW:HIGH")
    args = p.parse_args(argv)
    bands = args.reference_band is not None
    if bands and (not args.band or args.tone):
        p.error("--reference-band requires --band, not --tone")
    if not bands and (not args.tone or args.band):
        p.error("--reference requires --tone, not --band")
    if not math.isfinite(args.min_reference):
        p.error("--min-reference must be finite")
    try:
        wav = read_wav(args.wav)
        pars = wav["samples"], wav["exact_rate"], args.start, args.duration
        if bands:
            ref, levels = measure_bands(*pars, args.reference_band, args.band)
        else:
            ref, levels = measure(*pars, args.reference, [t[0] for t in args.tone])
    except AudioError as exc:
        print(f"{args.wav}: {exc}", file=sys.stderr)
        return 2
    if not np.all(ref >= args.min_reference):
        print(f"{args.wav}: reference below {args.min_reference:g} dBFS on at least one channel",
              file=sys.stderr)
        return 1
    if bands:
        lo, hi = args.reference_band
        print(f"{lo:g}–{hi:g} Hz  " + " / ".join(f"{v:7.2f}" for v in ref) + " dBFS RMS")
        for (lo, hi), level in zip(args.band, levels):
            print(f"{lo:g}–{hi:g} Hz  " + " / ".join(f"{v:7.2f}" for v in level) +
                  " dB re reference band")
        return 0
    print(f"{args.reference:10.3f} Hz  " + " / ".join(f"{v:7.2f}" for v in ref) + " dBFS")
    passed = True
    for (hz, lo, hi), level in zip(args.tone, levels):
        ok = bool(np.all((lo <= level) & (level <= hi)))
        passed &= ok
        print(f"{hz:10.3f} Hz  " + " / ".join(f"{v:7.2f}" for v in level) +
              f" dBc{' (out of bounds)' if not ok else ''}")
    return 0 if passed else 1


if __name__ == "__main__":
    sys.exit(main())
