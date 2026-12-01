#!/usr/bin/env python3
# Compare emulator PPM/PNG captures with a hardware video at requested times.
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Example:
#   hw_compare.py --video capture.mkv --emu-dir emu_frames \
#       --times 10,20,30,40 --out cmp --scan 0.5
#
# The emulator side is a directory of frame_NNNNNN.ppm files produced by
# tools/video/capture.cpp.  Frame times use the core's 59.9227434 Hz clock.
# Timestamps are selected from the hardware video with ffmpeg and cropped to
# the console's 4:3 aperture before scaling to the emulator frame size.
#
# This tool is descriptive: it writes a CSV and side-by-side images; it does
# not decide that a difference is a bug.  Analogue colour, chroma
# subsampling, capture deinterlacing and dropped frames all affect the
# numbers.  Invalid timestamps, missing emulator frames and extraction
# failures are reported as errors instead of silently comparing an unrelated
# boundary frame.
import argparse
import bisect
import csv
import hashlib
import json
import os
import re
import subprocess
import sys

import numpy as np
from PIL import Image, ImageDraw

FRAME_RATE = 59.9227434


class CompareError(Exception):
    pass


def run_ffmpeg(args, what):
    try:
        return subprocess.run(args, check=True, stdout=subprocess.PIPE,
                              stderr=subprocess.PIPE, text=True)
    except FileNotFoundError as exc:
        raise CompareError(f"{what}: ffmpeg not found") from exc
    except subprocess.CalledProcessError as exc:
        detail = (exc.stderr or "").strip().splitlines()[-1:] or ["unknown error"]
        raise CompareError(f"{what}: ffmpeg failed: {detail[-1]}") from exc


def probe_video(path):
    if not os.path.isfile(path):
        raise CompareError(f"video not found: {path}")
    out = run_ffmpeg(
        ["ffprobe", "-v", "error", "-select_streams", "v:0",
         "-show_entries", "stream=width,height,r_frame_rate",
         "-show_entries", "format=duration", "-of", "json", path],
        "video probe").stdout
    data = json.loads(out)
    streams = data.get("streams") or []
    if not streams:
        raise CompareError(f"no video stream in {path}")
    stream = streams[0]
    width = int(stream.get("width", 0))
    height = int(stream.get("height", 0))
    if width <= 0 or height <= 0:
        raise CompareError(f"invalid video dimensions in {path}")
    duration = float((data.get("format") or {}).get("duration", 0.0))
    if duration <= 0:
        raise CompareError(f"invalid video duration in {path}")
    rate = stream.get("r_frame_rate", "0/1")
    try:
        num, den = (int(x) for x in rate.split("/"))
        fps = num / den if den else 0.0
    except (ValueError, ZeroDivisionError):
        fps = 0.0
    return width, height, duration, fps


def parse_size(text):
    m = re.fullmatch(r"\s*(\d+)\s*[xX:,]\s*(\d+)\s*", text)
    if not m:
        raise CompareError(f"invalid size '{text}' (expected WxH)")
    w, h = int(m.group(1)), int(m.group(2))
    if w <= 0 or h <= 0:
        raise CompareError(f"invalid size '{text}'")
    return w, h


def parse_crop(text):
    parts = [p.strip() for p in text.split(":")]
    if len(parts) != 4:
        raise CompareError(f"invalid crop '{text}' (expected W:H:X:Y)")
    try:
        w, h, x, y = (int(p) for p in parts)
    except ValueError as exc:
        raise CompareError(f"invalid crop '{text}'") from exc
    if w <= 0 or h <= 0 or x < 0 or y < 0:
        raise CompareError(f"invalid crop '{text}'")
    return w, h, x, y


def auto_crop(video_w, video_h, output_h):
    # The captures are a 3:2 frame with the console's active aperture
    # letterboxed horizontally.  224-line output uses the centred 224/240
    # vertical aperture; 240-line output uses the full raster height.  The
    # console's native 320x224 pixel aspect is preserved.
    if output_h == 224:
        crop_h = max(1, int(round(video_h * 224.0 / 240.0)))
        crop_w = min(video_w, int(round(crop_h * 320.0 / 224.0)))
        y = (video_h - crop_h) // 2
    else:
        crop_h = video_h
        crop_w = min(video_w, int(round(video_h * 4.0 / 3.0)))
        y = 0
    x = (video_w - crop_w) // 2
    return crop_w, crop_h, x, y


def crop_string(crop):
    return f"{crop[0]}:{crop[1]}:{crop[2]}:{crop[3]}"


def load_config(path):
    if not path:
        return {}
    try:
        with open(path, "r", encoding="utf-8") as f:
            data = json.load(f)
    except OSError as exc:
        raise CompareError(f"cannot read config {path}: {exc}") from exc
    except json.JSONDecodeError as exc:
        raise CompareError(f"invalid JSON in {path}: {exc}") from exc
    if not isinstance(data, dict):
        raise CompareError(f"config {path} must be an object")
    return data


def config_for(cfg, video, video_id):
    keys = [os.path.abspath(video), os.path.basename(video), video_id]
    stem = os.path.splitext(os.path.basename(video))[0]
    keys.append(stem)
    for key in keys:
        value = cfg.get(key)
        if isinstance(value, dict):
            return value
    return {}


def video_identity(path, video_id, content_hash):
    st = os.stat(path)
    ident = {
        "path": os.path.abspath(path),
        "device": st.st_dev,
        "inode": st.st_ino,
        "size": st.st_size,
        "mtime_ns": st.st_mtime_ns,
        "video_id": video_id,
    }
    if content_hash:
        h = hashlib.sha256()
        with open(path, "rb") as f:
            while True:
                block = f.read(1 << 20)
                if not block:
                    break
                h.update(block)
        ident["sha256"] = h.hexdigest()
    return ident


def frame_list(emu_dir):
    if not os.path.isdir(emu_dir):
        raise CompareError(f"emulator frame directory not found: {emu_dir}")
    entries = []
    for name in os.listdir(emu_dir):
        m = re.fullmatch(r"frame_(\d+)\.(?:ppm|png)", name)
        if not m:
            continue
        entries.append((int(m.group(1)), os.path.join(emu_dir, name)))
    entries.sort()
    if not entries:
        raise CompareError(f"no frame_NNNNNN.ppm/png files in {emu_dir}")
    return entries


def nearest_emulator(frames, target_time, fps, max_delta):
    """Return (delta, frame_index, path) for the closest actual frame time.

    The integer frame index is only used to bracket the search; the tolerance
    is compared against idx / fps, never against the rounded target index.
    The old code rounded the requested timestamp first, which could accept a
    frame almost half a frame away regardless of the requested tolerance.
    """
    target = int(round(target_time * fps))
    indices = [f[0] for f in frames]
    pos = bisect.bisect_left(indices, target)
    best = None
    for p in (pos - 1, pos):
        if 0 <= p < len(frames):
            idx, path = frames[p]
            delta = abs(idx / fps - target_time)
            if best is None or delta < best[0]:
                best = (delta, idx, path)
    if best is None or best[0] > max_delta + 1e-9:
        return None
    return best


class HardwareCache:
    def __init__(self, video, identity, cache_dir):
        self.video = video
        self.identity = identity
        self.cache_dir = cache_dir
        os.makedirs(cache_dir, exist_ok=True)

    def path_for(self, t, crop, scale):
        # Include the source identity, crop, scale and extraction settings in
        # the key.  A re-encoded or recropped source cannot reuse stale PNGs.
        key = hashlib.sha256(json.dumps({
            "identity": self.identity,
            "crop": crop_string(crop),
            "scale": f"{scale[0]}x{scale[1]}",
            "time": round(t, 6),
            "vf": "crop,scale,format=rgb24",
        }, sort_keys=True).encode("utf-8")).hexdigest()[:24]
        return os.path.join(self.cache_dir, f"hw_{key}.png")

    def get(self, t, crop, scale):
        path = self.path_for(t, crop, scale)
        if os.path.isfile(path):
            return path
        tmp = path + ".part.png"
        vf = (f"crop={crop_string(crop)},"
              f"scale={scale[0]}:{scale[1]},format=rgb24")
        run_ffmpeg(
            ["ffmpeg", "-v", "error", "-ss", f"{t:.6f}", "-i", self.video,
             "-frames:v", "1", "-vf", vf, "-y", tmp],
            f"extracting {t:.3f}s")
        if not os.path.isfile(tmp) or os.path.getsize(tmp) == 0:
            raise CompareError(f"extraction produced no frame at {t:.3f}s")
        os.replace(tmp, path)
        return path


def luma(path_or_image):
    img = (path_or_image if isinstance(path_or_image, Image.Image)
           else Image.open(path_or_image))
    return np.asarray(img.convert("L"), dtype=np.float32)


def metrics(hw, em):
    a = luma(hw)
    b = luma(em)
    if a.shape != b.shape:
        raise CompareError(f"image size mismatch: {a.shape} vs {b.shape}")
    mae = float(np.mean(np.abs(a - b)))
    mse = float(np.mean((a - b) ** 2))
    psnr = 99.0 if mse == 0 else 10.0 * np.log10(255.0 * 255.0 / mse)
    return mae, psnr


def main():
    ap = argparse.ArgumentParser(
        description="Compare emulator frame captures with a hardware video.")
    ap.add_argument("--video", required=True)
    ap.add_argument("--emu-dir", required=True)
    ap.add_argument("--times", default="10,20,30",
                    help="hardware timestamps in seconds, comma separated")
    ap.add_argument("--crop", default="",
                    help="explicit W:H:X:Y crop; default is mode-aware auto crop")
    ap.add_argument("--scale", default="",
                    help="explicit WxH comparison size; default is the emulator frame size")
    ap.add_argument("--out", default="compare")
    ap.add_argument("--fps", type=float, default=FRAME_RATE,
                    help="emulator frame rate used to name emulator frames")
    ap.add_argument("--offset", type=float, default=0.0,
                    help="emulator time = hardware time + offset")
    ap.add_argument("--scan", type=float, default=0.0,
                    help="search offsets around --offset by +/- this many seconds")
    ap.add_argument("--max-frame-delta", type=float, default=0.05,
                    help="maximum distance to the nearest emulator frame in seconds")
    ap.add_argument("--config", default="",
                    help="JSON with per-video crop/scale/fps/offset/times settings")
    ap.add_argument("--video-id", default="",
                    help="stable source identifier (for example a YouTube ID)")
    ap.add_argument("--content-hash", action="store_true",
                    help="include a full SHA-256 of the video in cache identity")
    ap.add_argument("--cache-dir", default="",
                    help="frame extraction cache (default: OUT/cache)")
    ap.add_argument("--allow-invalid", action="store_true",
                    help="report invalid timestamps instead of failing")
    args = ap.parse_args()

    try:
        if args.fps <= 0:
            raise CompareError("--fps must be positive")
        if args.max_frame_delta < 0:
            raise CompareError("--max-frame-delta must be non-negative")

        video_id = args.video_id or os.path.splitext(os.path.basename(args.video))[0]
        cfg = config_for(load_config(args.config), args.video, video_id)
        if cfg.get("crop") and not args.crop:
            args.crop = cfg["crop"]
        if cfg.get("scale") and not args.scale:
            args.scale = cfg["scale"]
        if cfg.get("fps") and args.fps == FRAME_RATE:
            args.fps = float(cfg["fps"])
        if cfg.get("offset") and args.offset == 0.0:
            args.offset = float(cfg["offset"])
        if cfg.get("max_frame_delta") and args.max_frame_delta == 0.05:
            args.max_frame_delta = float(cfg["max_frame_delta"])

        times_text = cfg.get("times") if (args.times == "10,20,30" and cfg.get("times")) else args.times
        if isinstance(times_text, list):
            times = [float(x) for x in times_text]
        else:
            times = [float(x) for x in str(times_text).split(",") if x.strip()]
        if not times:
            raise CompareError("no timestamps")
        if any(t < 0 for t in times):
            raise CompareError("timestamps must be non-negative")

        vid_w, vid_h, duration, _ = probe_video(args.video)
        frames = frame_list(args.emu_dir)
        explicit_scale = parse_size(args.scale) if args.scale else None
        explicit_crop = None
        if args.crop:
            explicit_crop = parse_crop(args.crop)
            if explicit_crop[0] + explicit_crop[2] > vid_w or explicit_crop[1] + explicit_crop[3] > vid_h:
                raise CompareError(
                    f"crop {args.crop} does not fit video {vid_w}x{vid_h}")

        def mode_for(path):
            with Image.open(path) as im:
                emu_w, emu_h = im.size
            scale = explicit_scale or (emu_w, emu_h)
            crop = explicit_crop or auto_crop(vid_w, vid_h, emu_h)
            return crop, scale

        first_crop, first_scale = mode_for(frames[0][1])
        identity = video_identity(args.video, video_id, args.content_hash)
        cache_dir = args.cache_dir or os.path.join(args.out, "cache")
        cache = HardwareCache(args.video, identity, cache_dir)

        os.makedirs(args.out, exist_ok=True)
        print(f"hardware {vid_w}x{vid_h} duration {duration:.3f}s; "
              f"first emulator mode crop {crop_string(first_crop)} "
              f"scale {first_scale[0]}x{first_scale[1]}")
        if duration <= 0:
            raise CompareError("invalid video duration")

        valid_times = [t for t in times if 0.0 <= t < duration]
        invalid_times = [t for t in times if t not in valid_times]
        if invalid_times and not args.allow_invalid:
            raise CompareError(
                "timestamps outside video duration "
                f"{duration:.3f}s: {', '.join(f'{t:g}' for t in invalid_times)}")

        def frame_for_offset(offset):
            rows = []
            for t in valid_times:
                found = nearest_emulator(frames, t + offset, args.fps,
                                         args.max_frame_delta)
                if found is None:
                    return None
                delta, idx, path = found
                crop, scale = mode_for(path)
                rows.append((t, idx, path, delta, crop, scale))
            return rows

        def mean_mae(rows):
            values = []
            for t, idx, path, delta, crop, scale in rows:
                hw = Image.open(cache.get(t, crop, scale))
                em = Image.open(path)
                if em.size != scale:
                    em = em.resize(scale, Image.Resampling.BILINEAR)
                values.append(metrics(hw, em)[0])
            return float(np.mean(values))

        offset = args.offset
        if args.scan > 0:
            step = max(args.scan / 40.0, 1.0 / args.fps)
            candidates = np.arange(offset - args.scan, offset + args.scan + step * 0.5, step)
            best = None
            for candidate in candidates:
                rows = frame_for_offset(float(candidate))
                if rows is None:
                    continue
                mae = mean_mae(rows)
                if best is None or mae < best[0]:
                    best = (mae, float(candidate))
            if best is None:
                raise CompareError(
                    "no scan offset had an emulator frame within "
                    f"{args.max_frame_delta:.3f}s of every timestamp")
            offset = best[1]
            print(f"best offset {offset:+.6f}s mean MAE {best[0]:.3f}")

        rows = frame_for_offset(offset)
        if rows is None:
            raise CompareError(
                f"no emulator frame within {args.max_frame_delta:.3f}s of every target")
        out_rows = []
        modes = set()
        for t, idx, path, delta, crop, scale in rows:
            hw = Image.open(cache.get(t, crop, scale)).convert("RGB")
            em = Image.open(path).convert("RGB")
            if em.size != scale:
                em = em.resize(scale, Image.Resampling.BILINEAR)
            mae, psnr = metrics(hw, em)
            sheet = Image.new("RGB", (scale[0] * 2, scale[1]))
            sheet.paste(hw, (0, 0))
            sheet.paste(em, (scale[0], 0))
            d = ImageDraw.Draw(sheet)
            d.text((4, 4), f"hardware t={t:.3f}", fill=(255, 255, 0))
            d.text((scale[0] + 4, 4), f"emulator frame {idx}", fill=(255, 255, 0))
            d.text((scale[0] + 4, 16), f"luma MAE {mae:.3f}", fill=(255, 255, 0))
            sheet.save(os.path.join(args.out, f"cmp_{t:08.3f}.png"))
            out_rows.append((t, idx, delta, mae, psnr, crop, scale))
            modes.add((crop_string(crop), f"{scale[0]}x{scale[1]}"))
            print(f"{t:8.3f}s frame {idx:6d} delta {delta:.3f}s "
                  f"mode {crop_string(crop)} {scale[0]}x{scale[1]} "
                  f"luma MAE {mae:6.3f} PSNR {psnr:5.2f}")

        with open(os.path.join(args.out, "report.csv"), "w", newline="") as f:
            w = csv.writer(f)
            w.writerow(["video", "video_id", "width", "height", "crop",
                        "scale", "seconds", "emulator_frame", "frame_delta",
                        "luma_mae", "luma_psnr"])
            for t, idx, delta, mae, psnr, crop, scale in out_rows:
                w.writerow([os.path.abspath(args.video), video_id, vid_w, vid_h,
                            crop_string(crop), f"{scale[0]}x{scale[1]}", f"{t:.6f}",
                            idx, f"{delta:.6f}", f"{mae:.6f}", f"{psnr:.6f}"])
        with open(os.path.join(args.out, "settings.json"), "w", encoding="utf-8") as f:
            json.dump({
                "video": os.path.abspath(args.video),
                "video_id": video_id,
                "video_identity": identity,
                "video_size": [vid_w, vid_h],
                "duration": duration,
                "modes": [{"crop": c, "scale": sc} for c, sc in sorted(modes)],
                "fps": args.fps,
                "offset": offset,
                "max_frame_delta": args.max_frame_delta,
                "times": times,
                "nearest_times": [r[0] for r in out_rows],
                "invalid_times": invalid_times,
            }, f, indent=2)
        if invalid_times and args.allow_invalid:
            print("invalid timestamps skipped: " +
                  ", ".join(f"{t:g}" for t in invalid_times), file=sys.stderr)
        return 0
    except CompareError as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
