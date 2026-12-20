#!/usr/bin/env python3
"""Phase 1b: encode extracted PNG frames as QOI (RGB, colorspace 0) and verify round-trip."""

from __future__ import annotations

import argparse
import hashlib
import json
import sys
import time
import zlib
from pathlib import Path

from PIL import Image, ImageDraw

sys.path.insert(0, str(Path(__file__).resolve().parent))
from qoi_codec import QoiError, decode_qoi, encode_rgb  # noqa: E402


def encode_frames(args: argparse.Namespace) -> dict:
    frames_dir = Path(args.frames_dir).resolve()
    out_dir = Path(args.out_dir).resolve()
    meta_dir = Path(args.meta_dir).resolve()
    out_dir.mkdir(parents=True, exist_ok=True)
    meta_dir.mkdir(parents=True, exist_ok=True)

    frames = sorted(frames_dir.glob("frame_*.png"))
    if not frames:
        raise RuntimeError(f"no PNG frames in {frames_dir}; run extract_video.py first")

    for old in out_dir.glob("frame_*.qoi"):
        old.unlink()

    records = []
    t_all = time.time()
    total_decoded_pixels = 0
    active_counts = []
    # The supplied source has a short cut-to-black tail after the completed logo.
    # Hold detection ignores the top-right watermark region and finds the last
    # frame that still contains the actual animation content.
    for expected_idx, p in enumerate(frames):
        expected_name = f"frame_{expected_idx:04d}.png"
        if p.name != expected_name:
            raise RuntimeError(f"frame sequence gap: expected {expected_name}, got {p.name}")

        with Image.open(p) as im:
            if im.mode != "RGB":
                im = im.convert("RGB")
            width, height = im.size
            if args.width and args.height and (width, height) != (args.width, args.height):
                raise RuntimeError(f"{p.name}: {width}x{height} != requested {args.width}x{args.height}")
            rgb = im.tobytes()
            gray = im.convert("L")
            mx = int(width * 0.68)
            my = int(height * 0.14)
            # Ignore the top-right watermark region during hold-frame analysis
            # (extract_video.py has already cleaned that region to pure black).
            ImageDraw.Draw(gray).rectangle((mx, 0, width - 1, my - 1), fill=0)
            gray = gray.crop((0, my, width, height))
            hist = gray.histogram()
            active_counts.append(sum(hist[49:]))

        t0 = time.time()
        qoi = encode_rgb(width, height, rgb)
        enc_time = time.time() - t0

        # Round-trip check at encode time: catches encoder bugs immediately.
        if args.verify:
            dw, dh, ch, cs, rgba = decode_qoi(qoi)
            if (dw, dh, ch, cs) != (width, height, 3, 0):
                raise QoiError(f"{p.name}: QOI header mismatch after encode")
            rgb_back = bytearray(width * height * 3)
            rgb_back[0::3] = rgba[0::4]
            rgb_back[1::3] = rgba[1::4]
            rgb_back[2::3] = rgba[2::4]
            if bytes(rgb_back) != rgb:
                raise QoiError(f"{p.name}: QOI round-trip pixel mismatch")
            total_decoded_pixels += width * height

        out_path = out_dir / f"frame_{expected_idx:04d}.qoi"
        out_path.write_bytes(qoi)
        records.append(
            {
                "index": expected_idx,
                "source_png": p.name,
                "qoi_file": out_path.name,
                "width": width,
                "height": height,
                "channels": 3,
                "colorspace": 0,
                "compressed_bytes": len(qoi),
                "crc32": f"{zlib.crc32(qoi) & 0xFFFFFFFF:08x}",
                "sha256": hashlib.sha256(qoi).hexdigest(),
                "encode_seconds": round(enc_time, 4),
            }
        )

    total_bytes = sum(r["compressed_bytes"] for r in records)
    active_threshold = max(32, (width * height) // 1000)
    detected_hold = max((i for i, a in enumerate(active_counts) if a >= active_threshold), default=len(records) - 1)
    if args.hold_frame is not None:
        hold_frame = args.hold_frame
    elif args.auto_hold:
        hold_frame = detected_hold
    else:
        hold_frame = len(records) - 1
    if hold_frame < 0 or hold_frame >= len(records):
        raise RuntimeError(f"hold frame index {hold_frame} out of range 0..{len(records) - 1}")
    report = {
        "phase": "encode_qoi",
        "frame_count": len(records),
        "width": records[0]["width"],
        "height": records[0]["height"],
        "format": "QOI (qoif), channels=3, colorspace=0 (sRGB)",
        "hold_frame_index": hold_frame,
        "auto_detected_hold_frame": detected_hold,
        "trailing_blank_frames": len(records) - 1 - hold_frame,
        "active_pixel_threshold": active_threshold,
        "active_pixels_last_12": active_counts[-12:],
        "round_trip_verified": bool(args.verify),
        "round_trip_pixels": total_decoded_pixels,
        "total_qoi_bytes": total_bytes,
        "min_frame_bytes": min(r["compressed_bytes"] for r in records),
        "max_frame_bytes": max(r["compressed_bytes"] for r in records),
        "elapsed_seconds": round(time.time() - t_all, 3),
        "frames": records,
    }
    (meta_dir / "qoi_encode_report.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    print(
        f"[encode_qoi] {len(records)} frames -> {total_bytes} bytes "
        f"(min={report['min_frame_bytes']}, max={report['max_frame_bytes']}), "
        f"hold_frame={hold_frame} (auto={detected_hold}, trailing_blank={report['trailing_blank_frames']}), "
        f"round_trip={'ok' if args.verify else 'skipped'}, {report['elapsed_seconds']}s"
    )
    return report


def build_parser() -> argparse.ArgumentParser:
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--frames-dir", default="Input/Extracted")
    p.add_argument("--out-dir", default="Input/QOI")
    p.add_argument("--meta-dir", default="Input/Meta")
    p.add_argument("--width", type=int, default=1920)
    p.add_argument("--height", type=int, default=1080)
    p.add_argument("--no-verify", dest="verify", action="store_false", help="skip round-trip decode check")
    p.add_argument("--hold-frame", type=int, default=None, help="explicit final hold frame index")
    p.add_argument("--no-auto-hold", dest="auto_hold", action="store_false",
                   help="do not auto-detect the last non-blank frame; use the last frame")
    p.set_defaults(verify=True, auto_hold=True)
    return p


if __name__ == "__main__":
    try:
        encode_frames(build_parser().parse_args())
    except Exception as exc:  # noqa: BLE001
        print(f"[encode_qoi] ERROR: {exc}", file=sys.stderr)
        sys.exit(1)