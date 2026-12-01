#!/usr/bin/env python3
# Compare an emulator WAV with a hardware recording.
# SPDX-License-Identifier: GPL-3.0-or-later
#
# The recordings are analogue and lossy, so this tool reports timing and
# envelope evidence rather than sample-exact equality.  It keeps the left and
# right channels separate (panning errors must not be averaged away), aligns
# overlapping intervals instead of rolling audio around the file boundary,
# and uses FFT correlation so long recordings stay practical.
#
# usage: audio_compare.py --hardware hw.wav --emulator emu.wav \
#          [--start 5] [--duration 30] [--hop 0.01] [--out DIR] \
#          [--spectrum] [--onsets] [--tempo]
import argparse
import json
import math
import os
import struct
import sys

import numpy as np

try:
    from scipy import signal as scipy_signal
except ImportError:  # pragma: no cover
    scipy_signal = None


class AudioError(Exception):
    pass


def _read_ixml(text):
    import xml.etree.ElementTree as ET

    if len(text) > 1024 * 1024:
        raise AudioError("unsupported iXML document")
    try:
        text = text.decode("utf-8-sig")
        if "<!DOCTYPE" in text:
            raise AudioError("unsupported iXML document type")
        root = ET.fromstring(text)
    except (ET.ParseError, ValueError, LookupError) as exc:
        raise AudioError(f"malformed iXML: {exc}") from exc
    values = {}
    for key in ("SAMPLE_RATE", "SAMPLE_RATE_NUM", "SAMPLE_RATE_DEN",
                "TOTAL_SAMPLES", "TOTAL_SAMPLES_EXACT", "BIT_DEPTH",
                "NUM_CHANNELS"):
        nodes = list(root.iter(key))
        if nodes:
            if len(nodes) != 1 or len(nodes[0]) or not nodes[0].text:
                raise AudioError(f"invalid or duplicate iXML {key}")
            values[key] = nodes[0].text.strip()
    return values


def read_wav(path):
    """Read a RIFF/WAVE file and preserve its exact rate metadata.

    The fmt chunk only stores an integer sample rate, so a capture of the
    native 44,744.3125 Hz stream is rounded there.  The reader also accepts an
    iXML chunk written by tools/video/capture.cpp's exact-rate metadata.
    """
    try:
        with open(path, "rb") as f:
            data = f.read()
    except OSError as exc:
        raise AudioError(f"cannot read {path}: {exc}") from exc
    if len(data) < 12 or data[:4] != b"RIFF" or data[8:12] != b"WAVE":
        raise AudioError(f"{path}: not a RIFF/WAVE file")
    riff_size = struct.unpack_from("<I", data, 4)[0]
    riff_end = riff_size + 8
    if riff_end != len(data):
        raise AudioError(f"{path}: RIFF size does not match the file")
    pos = 12
    fmt = None
    data_off = data_size = None
    ix = None
    fact_samples = None
    while pos + 8 <= len(data):
        cid = data[pos:pos + 4]
        csize = struct.unpack_from("<I", data, pos + 4)[0]
        start = pos + 8
        end = start + csize
        if end + (csize & 1) > riff_end:
            raise AudioError(f"{path}: truncated {cid.decode(errors='replace')} chunk")
        if cid == b"fmt ":
            if csize < 16 or fmt is not None:
                raise AudioError(f"{path}: short or duplicate fmt chunk")
            tag, channels, rate, byte_rate, block_align, bits = \
                struct.unpack_from("<HHIIHH", data, start)
            if tag == 0xFFFE:
                pcm_guid = bytes.fromhex("0100000000001000800000aa00389b71")
                if (csize < 40 or not 22 <= struct.unpack_from("<H", data, start + 16)[0] <= csize - 18
                        or struct.unpack_from("<H", data, start + 18)[0] != 16
                        or data[start + 24:start + 40] != pcm_guid):
                    raise AudioError(f"{path}: unsupported WAVE_FORMAT_EXTENSIBLE format")
                tag = 1
            fmt = (tag, channels, rate, byte_rate, block_align, bits)
        elif cid == b"data":
            if data_off is not None:
                raise AudioError(f"{path}: duplicate data chunk")
            data_off, data_size = start, csize
        elif cid == b"iXML":
            if ix is not None:
                raise AudioError(f"{path}: duplicate iXML chunk")
            ix = _read_ixml(data[start:end])
        elif cid == b"fact":
            if csize < 4 or fact_samples is not None:
                raise AudioError(f"{path}: short or duplicate fact chunk")
            fact_samples = struct.unpack_from("<I", data, start)[0]
        pos = end + (csize & 1)
    if pos != riff_end:
        raise AudioError(f"{path}: trailing partial chunk header")
    if fmt is None or data_off is None:
        raise AudioError(f"{path}: missing fmt or data chunk")
    tag, channels, rate, byte_rate, block_align, bits = fmt
    if channels not in (1, 2):
        raise AudioError(f"{path}: unsupported channel count {channels}")
    if bits != 16:
        raise AudioError(f"{path}: only 16-bit PCM is supported (got {bits})")
    if tag != 1:
        raise AudioError(f"{path}: only integer PCM is supported (tag {tag})")
    if not 1 <= rate <= 768000 or block_align != channels * 2 or byte_rate != rate * block_align:
        raise AudioError(f"{path}: invalid PCM rate or frame stride")
    if data_size % block_align:
        raise AudioError(f"{path}: data chunk is not a whole number of frames")
    frames = data_size // block_align
    if fact_samples is not None and fact_samples != frames:
        raise AudioError(
            f"{path}: fact chunk says {fact_samples} frames but data has {frames}")
    exact_rate = float(rate)
    exact_num = exact_den = None
    ix = ix or {}
    try:
        exact_rate = float(ix.get("SAMPLE_RATE", rate))
        if not math.isfinite(exact_rate) or abs(exact_rate - rate) > 0.5:
            raise ValueError("invalid exact sample rate")
        if "SAMPLE_RATE_NUM" in ix or "SAMPLE_RATE_DEN" in ix:
            exact_num = int(ix["SAMPLE_RATE_NUM"])
            exact_den = int(ix["SAMPLE_RATE_DEN"])
            if exact_num <= 0 or exact_den <= 0:
                raise ValueError("nonpositive rate ratio")
            rational = exact_num / exact_den
            if (abs(rational - rate) > 0.5
                    or ("SAMPLE_RATE" in ix and abs(rational - exact_rate) > 1e-7)):
                raise ValueError("inconsistent rate ratio")
            exact_rate = rational
        for key, expected in (("BIT_DEPTH", bits), ("NUM_CHANNELS", channels),
                              ("TOTAL_SAMPLES", frames)):
            if key in ix and int(ix[key]) != expected:
                raise ValueError(f"inconsistent {key}")
        # The capture tool's historical private field is the duration, not
        # a second sample count. Keep reading existing captures.
        if "TOTAL_SAMPLES_EXACT" in ix and not math.isclose(
                float(ix["TOTAL_SAMPLES_EXACT"]), frames / exact_rate,
                rel_tol=1e-9, abs_tol=1e-9):
            raise ValueError("inconsistent TOTAL_SAMPLES_EXACT duration")
    except (ValueError, KeyError, OverflowError) as exc:
        raise AudioError(f"{path}: invalid iXML metadata ({exc})") from exc
    raw = np.frombuffer(data, dtype="<i2", count=frames * channels, offset=data_off)
    samples = raw.reshape(-1, channels).astype(np.float32) / 32768.0
    return {
        "path": path,
        "samples": samples,
        "channels": channels,
        "rate": rate,
        "exact_rate": exact_rate,
        "exact_num": exact_num,
        "exact_den": exact_den,
        "frames": frames,
        "metadata": ix,
    }


def envelope(samples, rate, hop):
    n = max(1, int(round(rate * hop)))
    count = len(samples) // n
    if count == 0:
        return np.zeros(0, dtype=np.float64)
    trimmed = samples[:count * n].reshape(count, n)
    return np.sqrt(np.mean(trimmed * trimmed, axis=1)).astype(np.float64)


def _sinc_resample(x, ratio, n):
    """Bounded Kaiser-windowed sinc bank at the exact output time base.

    Shrink the cutoff (and widen the kernel) when decimating. Interpolate
    between fractional-phase filters rather than quantizing sample times.
    """
    scale = min(1.0, ratio)
    radius = math.ceil(32 / scale)
    offsets = np.arange(1 - radius, radius + 1)
    phases = 256
    d = offsets[None, :] - np.linspace(0, 1, phases + 1)[:, None]
    window = np.i0(8.6 * np.sqrt(np.maximum(0.0, 1.0 - (d / radius) ** 2)))
    kernel = np.sinc(d * (0.94 * scale)) * window
    kernel /= kernel.sum(axis=1, keepdims=True)
    out = np.empty(n, dtype=np.float32)
    block = max(1, 262144 // len(offsets))
    for start in range(0, n, block):
        stop = min(n, start + block)
        pos = np.arange(start, stop, dtype=np.float64) / ratio
        idx = pos.astype(np.int64)
        phase = (pos - idx) * phases
        p = phase.astype(np.int64)
        frac = (phase - p)[:, None]
        w = kernel[p] + frac * (kernel[p + 1] - kernel[p])
        indices = np.clip(idx[:, None] + offsets, 0, len(x) - 1)
        out[start:stop] = np.einsum("ij,ij->i", x[indices], w)
    return out


def _resample_ratio(source_rate, target_rate):
    from fractions import Fraction
    src = Fraction(source_rate).limit_denominator(10_000_000)
    dst = Fraction(target_rate).limit_denominator(10_000_000)
    ratio = dst / src
    return ratio.numerator, ratio.denominator


def resample_channel(x, source_rate, target_rate):
    """Convert one channel, returning (samples, method description)."""
    if not (math.isfinite(source_rate) and math.isfinite(target_rate)
            and source_rate > 0 and 1 / 64 <= target_rate / source_rate <= 64):
        raise AudioError("unsupported sample-rate conversion")
    x = np.asarray(x, dtype=np.float32)
    if source_rate == target_rate:
        return x, "none"
    ratio = target_rate / source_rate
    n = round(len(x) * ratio)
    if not n or len(x) == 1:
        return np.full(n, x[0] if len(x) else 0, dtype=np.float32), "short input"
    up, down = _resample_ratio(source_rate, target_rate)
    # Exact rational polyphase is useful when its filter is small. The
    # native-rate ratio would require millions of coefficients in SciPy.
    if scipy_signal is not None and max(up, down) <= 4096:
        out = scipy_signal.resample_poly(x, up, down, window=("kaiser", 8.6), padtype="edge")
        return out[:n].astype(np.float32), f"polyphase {up}/{down}"
    return _sinc_resample(x, ratio, n), "windowed-sinc exact-ratio"


def fft_convolve(a, b):
    n = len(a) + len(b) - 1
    size = 1 << (n - 1).bit_length()
    fa = np.fft.rfft(a, size)
    fb = np.fft.rfft(b, size)
    return np.fft.irfft(fa * fb, size)[:n]


def prefix(x):
    p = np.empty(len(x) + 1, dtype=np.float64)
    p[0] = 0.0
    np.cumsum(x, out=p[1:])
    return p


def _clamp_corr(corr):
    return float(max(-1.0, min(1.0, corr)))


def correlation_at_lag(hw_env, em_env, lag):
    h0, h1, e0, e1 = overlap_bounds(lag, len(hw_env), len(em_env))
    if h1 <= h0 or e1 <= e0:
        return 0.0, 0
    x = np.asarray(hw_env[h0:h1], dtype=np.float64)
    y = np.asarray(em_env[e0:e1], dtype=np.float64)
    x = x - x.mean()
    y = y - y.mean()
    var_x = float(np.dot(x, x))
    var_y = float(np.dot(y, y))
    if var_x <= 1e-24 or var_y <= 1e-24:
        return 0.0, h1 - h0
    return _clamp_corr(float(np.dot(x, y) / math.sqrt(var_x * var_y))), h1 - h0


def best_overlap_lag(hw_env, em_env, max_lag, min_overlap=1,
                     min_overlap_fraction=0.0):
    """Return (lag, correlation, overlap_samples, valid).

    Correlation is normalized on the actual overlap for every candidate lag,
    so a long quiet tail cannot dominate a short loud passage.  Lags whose
    overlap is shorter than min_overlap (or the requested fraction of the
    shorter envelope) are rejected, as are constant windows.  This prevents
    the two-sample overlap false positives that unrelated signals produce.
    """
    n, m = len(hw_env), len(em_env)
    if min_overlap < 0 or not 0 <= min_overlap_fraction <= 1:
        raise AudioError("invalid overlap requirement")
    hw_env = np.asarray(hw_env, dtype=np.float64)
    em_env = np.asarray(em_env, dtype=np.float64)
    max_lag = int(max(0, min(max_lag, max(n, m))))
    need = max(2, math.ceil(min_overlap),
               int(math.ceil(min_overlap_fraction * min(n, m))))
    if min(n, m) < need:
        return 0, 0.0, 0, False
    cross = fft_convolve(hw_env, em_env[::-1])
    ph = prefix(hw_env)
    ph2 = prefix(hw_env * hw_env)
    pe = prefix(em_env)
    pe2 = prefix(em_env * em_env)

    def sums(lo, hi, p):
        return p[hi] - p[lo]

    best = (-2.0, 0, 0)
    for lag in range(-max_lag, max_lag + 1):
        h0, h1, e0, e1 = overlap_bounds(lag, n, m)
        count = h1 - h0
        if count < need:
            continue
        # cross[k] = sum_j hw[j] * em_rev[k-j], and em_rev[m-1-j] = em[j],
        # so the term for em[i+lag] is at k = m-1-lag.
        idx = (m - 1) - lag
        if idx < 0 or idx >= len(cross):
            continue
        num = cross[idx] - (sums(h0, h1, ph) * sums(e0, e1, pe) / count)
        var_h = sums(h0, h1, ph2) - sums(h0, h1, ph) ** 2 / count
        var_e = sums(e0, e1, pe2) - sums(e0, e1, pe) ** 2 / count
        if var_h <= 1e-18 or var_e <= 1e-18:
            continue
        den = math.sqrt(max(var_h, 0.0) * max(var_e, 0.0))
        corr = _clamp_corr(num / den) if den > 1e-30 else 0.0
        if corr > best[0]:
            best = (corr, lag, count)
    corr, lag, count = best
    if count == 0:
        return 0, 0.0, 0, False
    return lag, corr, count, True


def alignment_significance(corr, x, y, lag_count):
    """Conservative alignment heuristic, not a p-value.

    Use a Bartlett-style variance inflation estimate on the actual aligned
    windows. Absolute ACF products prevent oscillating or nonstationary
    envelopes from cancelling their apparent serial dependence. Search
    multiplicity counts all scanned lags (even though neighboring lags are
    correlated); periodic matches still need independent scene anchors.
    """
    n = len(x)
    if n < 3 or n != len(y):
        return 1.0, 0.0, 1.0
    k = n // 4

    def acf(a):
        a = a - np.mean(a)
        c = fft_convolve(a, a[::-1])[n - 1:n + k]
        return c[1:] / c[0] if c[0] > 1e-24 else np.ones(k)

    inflation = 1 + 2 * np.dot(1 - np.arange(1, k + 1) / n,
                                np.abs(acf(x) * acf(y)))
    effective = max(1.0, n / float(inflation))
    m = max(2, int(lag_count))
    chance = min(1.0, math.sqrt(2.0 * math.log(m) / effective))
    return chance, corr / chance, effective


def overlap_bounds(lag, n_hw, n_em):
    """Indices of hw[i] and em[i+lag] in their common overlapping interval."""
    h0 = max(0, -lag)
    h1 = min(n_hw, n_em - lag)
    if h1 <= h0:
        return h0, h0, h0 + lag, h0 + lag
    return h0, h1, h0 + lag, h1 + lag


def rms(x):
    return float(np.sqrt(np.mean(np.asarray(x, dtype=np.float64) ** 2))) if len(x) else 0.0


def stereo_correlation(a, b):
    n = min(len(a), len(b))
    if n < 2:
        return 0.0
    x = np.asarray(a[:n], dtype=np.float64)
    y = np.asarray(b[:n], dtype=np.float64)
    x = x - x.mean()
    y = y - y.mean()
    den = math.sqrt(float(np.dot(x, x) * np.dot(y, y)))
    return float(np.dot(x, y) / den) if den > 1e-30 else 0.0


def spectral_peaks(x, rate, count=5):
    if len(x) < 256:
        return []
    window = np.hanning(len(x))
    spec = np.abs(np.fft.rfft(x * window))
    freqs = np.fft.rfftfreq(len(x), 1.0 / rate)
    spec[0] = 0.0
    peaks = []
    for _ in range(count):
        i = int(np.argmax(spec))
        if spec[i] <= 0:
            break
        lo = max(0, i - 2)
        hi = min(len(spec), i + 3)
        weight = float(np.sum(spec[lo:hi]))
        freq = float(np.sum(freqs[lo:hi] * spec[lo:hi]) / weight) if weight else float(freqs[i])
        peaks.append((freq, float(spec[i])))
        spec[lo:hi] = 0.0
    return peaks


def detect_onsets(env, hop, threshold=0.25, min_gap=0.05):
    if len(env) < 3:
        return []
    diff = np.diff(env, prepend=env[0])
    positive = np.maximum(diff, 0.0)
    if positive.max() <= 0:
        return []
    level = threshold * positive.max()
    onsets = []
    last = -1e9
    for i, v in enumerate(positive):
        if v < level:
            continue
        t = i * hop
        if t - last >= min_gap:
            onsets.append(float(t))
            last = t
    return onsets


def tempo_bpm(env, hop, min_bpm=40.0, max_bpm=240.0):
    if len(env) < 16:
        return 0.0, 0.0
    x = env - env.mean()
    if np.max(np.abs(x)) < 1e-12:
        return 0.0, 0.0
    corr = np.correlate(x, x, mode="full")[len(x) - 1:]
    corr /= corr[0] if corr[0] else 1.0
    lo = max(1, int(round(60.0 / (max_bpm * hop))))
    hi = min(len(corr) - 1, int(round(60.0 / (min_bpm * hop))))
    if hi <= lo:
        return 0.0, 0.0
    idx = int(np.argmax(corr[lo:hi + 1])) + lo
    return 60.0 / (idx * hop), float(corr[idx])


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--hardware", required=True)
    ap.add_argument("--emulator", required=True)
    ap.add_argument("--start", type=float, default=0.0,
                    help="start of the hardware segment in seconds")
    ap.add_argument("--emulator-start", type=float, default=0.0,
                    help="start of the emulator search window in seconds")
    ap.add_argument("--emulator-duration", type=float, default=0.0,
                    help="emulator search window length; 0 searches to the end")
    ap.add_argument("--duration", type=float, default=0.0,
                    help="hardware segment length; 0 compares to the shorter file")
    ap.add_argument("--hop", type=float, default=0.01,
                    help="envelope hop in seconds")
    ap.add_argument("--max-lag", type=float, default=5.0,
                    help="maximum alignment lag in seconds")
    ap.add_argument("--silence-db", type=float, default=-60.0,
                    help="RMS below this dBFS makes an alignment invalid")
    ap.add_argument("--min-overlap", type=float, default=0.75,
                    help="minimum aligned overlap in seconds (default 0.75)")
    ap.add_argument("--min-overlap-fraction", type=float, default=0.1,
                    help="minimum overlap as a fraction of the shorter envelope")
    ap.add_argument("--min-correlation", type=float, default=0.1,
                    help="absolute correlation floor in addition to the "
                         "overlap/significance test")
    ap.add_argument("--allow-low-correlation", action="store_true",
                    help="report a low-correlation alignment instead of failing")
    ap.add_argument("--allow-silence", action="store_true")
    ap.add_argument("--spectrum", action="store_true",
                    help="report dominant spectral peaks")
    ap.add_argument("--onsets", action="store_true",
                    help="compare detected onset times")
    ap.add_argument("--tempo", action="store_true",
                    help="report onset-envelope tempo estimates")
    ap.add_argument("--out", default="")
    ap.add_argument("--json", default="")
    args = ap.parse_args()

    try:
        if not all(math.isfinite(v) for v in (args.hop, args.max_lag, args.silence_db,
                   args.min_overlap, args.min_overlap_fraction, args.min_correlation,
                   args.start, args.duration, args.emulator_start, args.emulator_duration)):
            raise AudioError("timing and threshold parameters must be finite")
        if args.hop <= 0 or args.max_lag < 0 or args.silence_db > 0:
            raise AudioError("invalid hop, lag or silence threshold")
        if args.min_overlap < 0 or not (0.0 <= args.min_overlap_fraction <= 1.0):
            raise AudioError("invalid minimum overlap")
        if not (-1.0 <= args.min_correlation <= 1.0):
            raise AudioError("--min-correlation must be between -1 and 1")
        hw = read_wav(args.hardware)
        em = read_wav(args.emulator)
        if hw["channels"] != em["channels"]:
            raise AudioError(
                f"channel mismatch: hardware {hw['channels']}, emulator {em['channels']}")

        # Use the hardware rate as the analysis rate.  Preserve and report the
        # exact emulator rate even though the WAV fmt field rounds it.
        target_rate = hw["exact_rate"]
        em_channels = []
        em_resample = []
        for ch in range(em["channels"]):
            data, method = resample_channel(
                em["samples"][:, ch], em["exact_rate"], target_rate)
            em_channels.append(data)
            em_resample.append(method)
        hw_channels = [hw["samples"][:, ch].astype(np.float32)
                       for ch in range(hw["channels"])]

        a = max(0, int(round(args.start * target_rate)))
        if args.duration > 0:
            b = a + int(round(args.duration * target_rate))
            b = min(b, len(hw_channels[0]))
        else:
            b = len(hw_channels[0])
        if b <= a:
            raise AudioError("hardware comparison segment is empty")
        hw_seg = [x[a:b] for x in hw_channels]
        # Search a configurable emulator window for the matching interval.
        # Using the same wall-clock start on both sides would miss recordings
        # whose intro runs at a different speed or was started earlier.
        es = max(0, int(round(args.emulator_start * target_rate)))
        if args.emulator_duration > 0:
            ee = min(len(em_channels[0]), es + int(round(args.emulator_duration * target_rate)))
        else:
            ee = len(em_channels[0])
        if ee <= es:
            raise AudioError("emulator search window is empty")
        em_seg = [x[es:ee] for x in em_channels]

        hop_samples = max(1, round(target_rate * args.hop))
        hop = hop_samples / target_rate
        max_lag_frames = min(int(args.max_lag / hop),
                             max(b - a, ee - es) // hop_samples)
        min_overlap_frames = math.ceil(args.min_overlap / hop)
        hw_envs = [envelope(x, target_rate, hop) for x in hw_seg]
        em_envs = [envelope(x, target_rate, hop) for x in em_seg]
        # Use channel power, not L+R: an inverted or silent channel must not
        # destroy an otherwise useful alignment anchor.
        hw_combined = np.sqrt(np.mean(np.square(hw_envs), axis=0))
        em_combined = np.sqrt(np.mean(np.square(em_envs), axis=0))
        common_lag, common_corr, common_frames, valid = best_overlap_lag(
            hw_combined, em_combined, max_lag_frames, min_overlap_frames,
            args.min_overlap_fraction)
        if not valid:
            raise AudioError(
                "no alignment with a meaningful overlap "
                f"(need >= {args.min_overlap:.3f}s and "
                f"{args.min_overlap_fraction:.0%} of the shorter envelope)")
        h0, h1, e0, e1 = overlap_bounds(common_lag, len(hw_combined), len(em_combined))
        chance, significance, effective = alignment_significance(
            common_corr, hw_combined[h0:h1], em_combined[e0:e1], 2 * max_lag_frames + 1)
        required = max(args.min_correlation, chance * 1.5)
        if common_corr < required and not args.allow_low_correlation:
            raise AudioError(
                f"weak common alignment: correlation {common_corr:.3f}, "
                f"heuristic threshold {required:.3f}, effective overlap {effective:.1f}; "
                "use an independent timing anchor or --allow-low-correlation to inspect")
        threshold = 10.0 ** (args.silence_db / 20.0)
        common_seconds = common_frames * hop
        if not args.allow_silence and min(rms(hw_combined[h0:h1]),
                                           rms(em_combined[e0:e1])) <= threshold:
            raise AudioError("silent common overlap")

        results = []
        for ch, (hw_env, em_env) in enumerate(zip(hw_envs, em_envs)):
            lag, corr, overlap_frames, valid = best_overlap_lag(
                hw_env, em_env, max_lag_frames, min_overlap_frames,
                args.min_overlap_fraction)
            hw_ov = hw_seg[ch][h0 * hop_samples:h1 * hop_samples]
            em_ov = em_seg[ch][e0 * hop_samples:e1 * hop_samples]
            hw_rms, em_rms = rms(hw_ov), rms(em_ov)
            results.append({
                "channel": ch,
                "lag": lag * hop if valid else None,
                "absolute_lag": (es - a) / target_rate + lag * hop if valid else None,
                "corr": corr if valid else None,
                "common_lag": common_lag * hop,
                "common_corr": correlation_at_lag(hw_env, em_env, common_lag)[0],
                "common_overlap_seconds": common_seconds,
                "hw_env": hw_env,
                "em_env": em_env,
                "h0": h0, "h1": h1, "e0": e0, "e1": e1,
                "hw_overlap": hw_ov,
                "em_overlap": em_ov,
                "hw_rms": hw_rms,
                "em_rms": em_rms,
                "silent": min(hw_rms, em_rms) <= threshold,
                "overlap_seconds": common_seconds,
                "overlap_fraction": common_frames / min(len(hw_env), len(em_env)),
            })

        print(f"hardware {args.hardware}")
        print(f"  {len(hw['samples'])/hw['exact_rate']:.3f}s, "
              f"fmt rate {hw['rate']} Hz, exact {hw['exact_rate']:.6f} Hz")
        print(f"emulator {args.emulator}")
        print(f"  {len(em['samples'])/em['exact_rate']:.3f}s, "
              f"fmt rate {em['rate']} Hz, exact {em['exact_rate']:.6f} Hz")
        if abs(em["exact_rate"] - em["rate"]) > 1e-6:
            print(f"  WAV fmt rounded the native rate by "
                  f"{em['exact_rate'] - em['rate']:+.6f} Hz; exact metadata used")
        print(f"segment {args.start:.3f}s + {args.duration:.3f}s; "
              f"emulator search {args.emulator_start:.3f}s + "
              f"{(ee - es) / target_rate:.3f}s; hop {hop:.3f}s")
        for r in results:
            name = "left" if r["channel"] == 0 else "right"
            peak = f"best lag {r['lag']:+.3f}s corr {r['corr']:.4f}" \
                if r["lag"] is not None else "no channel-local alignment"
            print(f"  {name:5s} {peak}; common RMS hw/em {r['hw_rms']:.3f}/{r['em_rms']:.3f}"
                  + (" (silent channel)" if r["silent"] else ""))
        print(f"  common lag {common_lag * hop:+.3f}s corr {common_corr:+.4f} "
              f"overlap {common_seconds:.2f}s (heuristic ratio {significance:.2f}, "
              f"effective windows {effective:.1f})")

        if len(results) == 2:
            hw_l, hw_r = (r["hw_overlap"] for r in results)
            em_l, em_r = (r["em_overlap"] for r in results)
            print(f"  stereo L/R correlation hardware "
                  f"{stereo_correlation(hw_l, hw_r):+.4f} "
                  f"emulator {stereo_correlation(em_l, em_r):+.4f}")
            print(f"  balance L/R RMS hardware "
                  f"{rms(hw_l):.3f}/{rms(hw_r):.3f} emulator "
                  f"{rms(em_l):.3f}/{rms(em_r):.3f}")

        # Per-window envelope correlation on the overlap, without wrapping.
        for r in results:
            hw_env = r["hw_env"][r["h0"]:r["h1"]]
            em_env = r["em_env"][r["e0"]:r["e1"]]
            window = max(1, int(round(5.0 / hop)))
            vals = []
            for start in range(0, min(len(hw_env), len(em_env)) - window + 1, window):
                x = hw_env[start:start + window]
                y = em_env[start:start + window]
                x = x - x.mean()
                y = y - y.mean()
                d = math.sqrt(float(np.dot(x, x) * np.dot(y, y)))
                vals.append(float(np.dot(x, y) / d) if d else 0.0)
            if vals:
                name = "left" if r["channel"] == 0 else "right"
                print(f"  {name:5s} 5s-window corr " +
                      " ".join(f"{v:+.2f}" for v in vals))

        report = {
            "hardware": {
                "path": hw["path"], "rate": hw["rate"],
                "exact_rate": hw["exact_rate"], "frames": hw["frames"],
            },
            "emulator": {
                "path": em["path"], "rate": em["rate"],
                "exact_rate": em["exact_rate"], "frames": em["frames"],
            },
            "segment": {"start": args.start, "duration": args.duration,
                        "emulator_start": args.emulator_start,
                        "emulator_duration": args.emulator_duration,
                        "hop": hop},
            "alignment": {"min_overlap": args.min_overlap,
                          "min_overlap_fraction": args.min_overlap_fraction,
                          "min_correlation": args.min_correlation,
                          "common_lag": common_lag * hop,
                          "common_corr": common_corr,
                          "common_overlap": common_seconds,
                          "effective_windows": effective,
                          "heuristic_floor": chance,
                          "heuristic_ratio": significance,
                          "heuristic_pass": bool(common_corr >= required)},
            "resample": em_resample,
            "channels": [{k: v for k, v in r.items()
                          if k not in ("hw_env", "em_env", "hw_overlap",
                                       "em_overlap")}
                         for r in results],
        }

        if args.spectrum:
            # Compare the first 8 seconds of the overlapping segment, or the
            # whole overlap when shorter.  Use each channel independently.
            for r in results:
                n = min(len(r["hw_overlap"]), len(r["em_overlap"]),
                        int(8 * target_rate))
                if n < 256:
                    continue
                hp = spectral_peaks(r["hw_overlap"][:n], target_rate)
                ep = spectral_peaks(r["em_overlap"][:n], target_rate)
                name = "left" if r["channel"] == 0 else "right"
                print(f"  {name} spectrum peaks (Hz):")
                print("    hardware " + " ".join(f"{f:.1f}" for f, _ in hp))
                print("    emulator " + " ".join(f"{f:.1f}" for f, _ in ep))
                report.setdefault("spectrum", []).append({
                    "channel": r["channel"],
                    "hardware": [{"hz": f, "magnitude": m} for f, m in hp],
                    "emulator": [{"hz": f, "magnitude": m} for f, m in ep],
                })

        if args.onsets:
            for r in results:
                he = envelope(r["hw_overlap"], target_rate, hop)
                ee = envelope(r["em_overlap"], target_rate, hop)
                ho = detect_onsets(he, hop)
                eo = detect_onsets(ee, hop)
                matched = []
                used = [False] * len(eo)
                for t in ho:
                    best = None
                    for i, u in enumerate(eo):
                        if used[i]:
                            continue
                        d = abs(u - t)
                        if d <= 0.1 and (best is None or d < best[0]):
                            best = (d, i, u)
                    if best is not None:
                        used[best[1]] = True
                        matched.append((t, best[2], best[0]))
                name = "left" if r["channel"] == 0 else "right"
                mean_err = (sum(m[2] for m in matched) / len(matched)) if matched else 0.0
                print(f"  {name:5s} onsets hw={len(ho)} em={len(eo)} "
                      f"matched={len(matched)} mean|dt|={mean_err*1000:.1f}ms")
                report.setdefault("onsets", []).append({
                    "channel": r["channel"], "hardware": ho, "emulator": eo,
                    "matched": len(matched), "mean_error": mean_err,
                })

        if args.tempo:
            for r in results:
                he = envelope(r["hw_overlap"], target_rate, hop)
                ee = envelope(r["em_overlap"], target_rate, hop)
                hb, hc = tempo_bpm(he, hop)
                eb, ec = tempo_bpm(ee, hop)
                name = "left" if r["channel"] == 0 else "right"
                print(f"  {name:5s} tempo hw {hb:.1f} BPM ({hc:.3f}) "
                      f"em {eb:.1f} BPM ({ec:.3f})")
                report.setdefault("tempo", []).append({
                    "channel": r["channel"],
                    "hardware_bpm": hb, "hardware_confidence": hc,
                    "emulator_bpm": eb, "emulator_confidence": ec,
                })

        if args.out:
            os.makedirs(args.out, exist_ok=True)
            try:
                import matplotlib
                matplotlib.use("Agg")
                import matplotlib.pyplot as plt
                fig, axes = plt.subplots(len(results), 1, figsize=(14, 3 * len(results)),
                                         squeeze=False)
                for ax, r in zip(axes[:, 0], results):
                    t = np.arange(len(r["hw_env"])) * hop
                    te = np.arange(len(r["em_env"])) * hop - r["common_lag"]
                    ax.plot(t, r["hw_env"], label="hardware", alpha=0.8)
                    ax.plot(te, r["em_env"], label="emulator", alpha=0.8)
                    ax.set_ylabel("RMS")
                    ax.set_xlabel("seconds")
                    ax.set_title("left" if r["channel"] == 0 else "right")
                    ax.legend()
                fig.tight_layout()
                fig.savefig(os.path.join(args.out, "audio_envelope.png"))
                plt.close(fig)
            except ImportError:
                print("warning: matplotlib unavailable; no plot", file=sys.stderr)
            with open(os.path.join(args.out, "audio_report.json"), "w",
                      encoding="utf-8") as f:
                json.dump(report, f, indent=2)

        if args.json:
            with open(args.json, "w", encoding="utf-8") as f:
                json.dump(report, f, indent=2)
        return 0
    except AudioError as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
