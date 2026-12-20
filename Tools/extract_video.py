#!/usr/bin/env python3
"""Phase 1a: inspect the source video with FFprobe and extract PNG frames with FFmpeg."""

from __future__ import annotations

import argparse
import hashlib
import json
import shutil
import subprocess
import sys
import time
from pathlib import Path

from PIL import Image, ImageChops, ImageDraw

FFPROBE = "ffprobe"
FFMPEG = "ffmpeg"


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1024 * 1024), b""):
            h.update(chunk)
    return h.hexdigest()


def run_json(cmd: list[str]) -> dict:
    proc = subprocess.run(cmd, check=False, capture_output=True, text=True)
    if proc.returncode != 0:
        raise RuntimeError(f"command failed ({proc.returncode}): {' '.join(cmd)}\n{proc.stderr}")
    return json.loads(proc.stdout)


def parse_rect(value: str, width: int, height: int) -> tuple[int, int, int, int] | None:
    """Parse an inclusive pixel rectangle "x0,y0,x1,y1"; empty/none disables cleanup."""
    text = (value or "").strip().lower()
    if text in ("", "none", "off", "0"):
        return None
    try:
        parts = [int(v.strip()) for v in text.split(",")]
    except ValueError as exc:
        raise ValueError(f"--watermark-rect must be x0,y0,x1,y1, got {value!r}") from exc
    if len(parts) != 4:
        raise ValueError(f"--watermark-rect must be x0,y0,x1,y1, got {value!r}")
    x0, y0, x1, y1 = parts
    if not (0 <= x0 <= x1 < width and 0 <= y0 <= y1 < height):
        raise ValueError(
            f"--watermark-rect {x0},{y0},{x1},{y1} is outside frame bounds {width}x{height}"
        )
    return x0, y0, x1, y1


def cleanup_png_frame(
    path: Path,
    near_black: int,
    rect: tuple[int, int, int, int] | None,
) -> tuple[int, int]:
    """Make the black background pure black and erase a rectangle (watermark).

    Returns (near_black_pixels_before_rect, rect_pixels_cleared).  Only pixels
    whose R,G,B are all <= near_black are turned to (0,0,0); brighter logo
    pixels (including anti-aliased edges) are untouched.  The watermark mask is
    then filled with pure black.  The cleaned RGB image replaces the PNG so all
    downstream tools (QOI, ROGPAK verify, test references) see the same pixels.
    """
    with Image.open(path) as im:
        rgb = im.convert("RGB")
    cleared = 0
    if near_black > 0:
        r, g, b = rgb.split()
        brightest = ImageChops.lighter(ImageChops.lighter(r, g), b)
        mask = brightest.point(lambda v: 255 if v <= near_black else 0)
        cleared = mask.histogram()[255]
        black = Image.new("RGB", rgb.size, (0, 0, 0))
        rgb = Image.composite(black, rgb, mask)
    if rect is not None:
        ImageDraw.Draw(rgb).rectangle(rect, fill=(0, 0, 0))
    rgb.save(path, format="PNG", optimize=True)
    return cleared, (0 if rect is None else (rect[2] - rect[0] + 1) * (rect[3] - rect[1] + 1))


def scale_png_on_canvas(path: Path, scale: float) -> tuple[int, int]:
    """Scale the cleaned frame content to `scale` and center it on the original canvas.

    The output PNG keeps the original 1920x1080 dimensions (pure black border),
    so ROGPAK layout, decoder and GOP paths stay unchanged.  Returns the scaled
    content size (width, height).
    """
    if scale <= 0 or scale > 1.0:
        raise ValueError(f"content scale must be in (0.0, 1.0], got {scale}")
    with Image.open(path) as im:
        rgb = im.convert("RGB")
    width, height = rgb.size
    if abs(scale - 1.0) < 1e-9:
        rgb.save(path, format="PNG", optimize=True)
        return width, height
    new_w = max(1, int(round(width * scale)))
    new_h = max(1, int(round(height * scale)))
    resample = getattr(Image, "Resampling", Image).LANCZOS
    scaled = rgb.resize((new_w, new_h), resample)
    canvas = Image.new("RGB", (width, height), (0, 0, 0))
    canvas.paste(scaled, ((width - new_w) // 2, (height - new_h) // 2))
    canvas.save(path, format="PNG", optimize=True)
    return new_w, new_h


def extract(args: argparse.Namespace) -> dict:
    src = Path(args.input).resolve()
    frames_dir = Path(args.frames_dir).resolve()
    meta_dir = Path(args.meta_dir).resolve()
    ffmpeg = args.ffmpeg or shutil.which(FFMPEG) or FFMPEG
    ffprobe = args.ffprobe or shutil.which(FFPROBE) or FFPROBE

    if not src.is_file():
        raise FileNotFoundError(f"source video not found: {src}")
    meta_dir.mkdir(parents=True, exist_ok=True)
    frames_dir.mkdir(parents=True, exist_ok=True)

    metadata = run_json(
        [ffprobe, "-v", "error", "-show_format", "-show_streams", "-of", "json", str(src)]
    )
    video_streams = [s for s in metadata.get("streams", []) if s.get("codec_type") == "video"]
    audio_streams = [s for s in metadata.get("streams", []) if s.get("codec_type") == "audio"]
    if not video_streams:
        raise RuntimeError("no video stream found in source file")
    v = video_streams[0]

    duration = float(metadata["format"].get("duration") or v.get("duration") or 0.0)
    if duration <= 0:
        raise RuntimeError("cannot determine source duration")

    # Clear only the generated frame outputs to make repeated builds deterministic.
    for old in frames_dir.glob("frame_*.png"):
        old.unlink()

    fps = args.fps
    width = args.width
    height = args.height
    start_number = args.start_number
    watermark_rect = parse_rect(args.watermark_rect, width, height)
    if args.clean_near_black < 0 or args.clean_near_black > 64:
        raise ValueError("--clean-near-black must be 0..64")
    if args.content_scale <= 0 or args.content_scale > 1.0:
        raise ValueError("--content-scale must be in (0.0, 1.0]")
    vf = f"fps={fps},scale={width}:{height}:flags=lanczos"
    cmd = [
        ffmpeg,
        "-hide_banner",
        "-y",
        "-i",
        str(src),
        "-map",
        "0:v:0",
        "-vf",
        vf,
        "-an",
        "-start_number",
        str(start_number),
        str(frames_dir / "frame_%04d.png"),
    ]

    t0 = time.time()
    proc = subprocess.run(cmd, check=False, capture_output=True, text=True)
    elapsed = time.time() - t0
    (meta_dir / "ffmpeg_extract.log").write_text(proc.stdout + "\n" + proc.stderr, encoding="utf-8")
    if proc.returncode != 0:
        raise RuntimeError(f"ffmpeg extraction failed ({proc.returncode}); see ffmpeg_extract.log")

    frames = sorted(frames_dir.glob("frame_*.png"))
    if not frames:
        raise RuntimeError("ffmpeg produced no frames")

    frame_records = []
    problems = []
    cleaned_near_black_total = 0
    cleaned_watermark_total = 0
    for expected_idx, p in enumerate(frames):
        expected_name = f"frame_{start_number + expected_idx:04d}.png"
        if p.name != expected_name:
            problems.append(f"sequence gap: expected {expected_name}, got {p.name}")
            break
        nb_count, wm_count = cleanup_png_frame(p, args.clean_near_black, watermark_rect)
        scaled_size = scale_png_on_canvas(p, args.content_scale)
        cleaned_near_black_total += nb_count
        cleaned_watermark_total += wm_count
        with Image.open(p) as im:
            im.load()
            if im.size != (width, height):
                problems.append(f"{p.name}: size {im.size} != {(width, height)}")
            if im.mode not in ("RGB", "RGBA"):
                problems.append(f"{p.name}: unexpected PNG mode {im.mode}")
        frame_records.append(
            {
                "index": start_number + expected_idx,
                "file": p.name,
                "size_bytes": p.stat().st_size,
                "sha256": sha256_file(p),
            }
        )

    # Check pixel-uniqueness / duplicates conservatively (identical adjacent hashes).
    duplicate_adjacent = [
        frame_records[i]["file"]
        for i in range(1, len(frame_records))
        if frame_records[i]["sha256"] == frame_records[i - 1]["sha256"]
    ]

    expected_count = int(duration * fps + 1e-6)
    report = {
        "phase": "extract",
        "source": {
            "path": str(src),
            "filename": src.name,
            "size_bytes": src.stat().st_size,
            "sha256": sha256_file(src),
        },
        "ffprobe": metadata,
        "video_stream": {
            "codec_name": v.get("codec_name"),
            "profile": v.get("profile"),
            "width": v.get("width"),
            "height": v.get("height"),
            "pix_fmt": v.get("pix_fmt"),
            "r_frame_rate": v.get("r_frame_rate"),
            "avg_frame_rate": v.get("avg_frame_rate"),
            "duration": v.get("duration"),
            "nb_frames": v.get("nb_frames"),
        },
        "audio_stream": next(
            (
                {
                    "codec_name": a.get("codec_name"),
                    "sample_rate": a.get("sample_rate"),
                    "channels": a.get("channels"),
                }
                for a in audio_streams
            ),
            None,
        ),
        "container": {
            "format_name": metadata["format"].get("format_name"),
            "duration": metadata["format"].get("duration"),
            "size": metadata["format"].get("size"),
        },
        "extraction": {
            "ffmpeg_command": cmd,
            "filter": vf,
            "requested_fps": fps,
            "requested_width": width,
            "requested_height": height,
            "start_number": start_number,
            "duration_seconds": duration,
            "theoretical_frames_floor": expected_count,
            "actual_frames": len(frame_records),
            "elapsed_seconds": round(elapsed, 3),
            "total_png_bytes": sum(r["size_bytes"] for r in frame_records),
            "sequence_contiguous": not problems,
            "problems": problems,
            "duplicate_adjacent_frames": duplicate_adjacent,
            "content_scale": args.content_scale,
            "scaled_content_size": list(scaled_size),
            "canvas_size": [width, height],
            "cleanup": {
                "near_black_threshold": args.clean_near_black,
                "watermark_rect_inclusive": list(watermark_rect) if watermark_rect else None,
                "near_black_pixels_cleared_total": cleaned_near_black_total,
                "watermark_rect_pixels_cleared_total": cleaned_watermark_total,
                "note": "background near-black noise set to pure black; top-right watermark rectangle filled with pure black",
            },
        },
        "frames": frame_records,
    }
    (meta_dir / "source_metadata.json").write_text(json.dumps(metadata, indent=2), encoding="utf-8")
    (meta_dir / "extract_report.json").write_text(json.dumps(report, indent=2), encoding="utf-8")

    print(
        f"[extract] {v.get('codec_name')} {v.get('width')}x{v.get('height')} "
        f"{v.get('r_frame_rate')} fps, duration={duration:.6f}s -> "
        f"{len(frame_records)} PNG frames at {width}x{height}@{fps}"
    )
    if problems:
        raise RuntimeError("frame validation failed: " + "; ".join(problems))
    return report


def build_parser() -> argparse.ArgumentParser:
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--input", required=True, help="source MP4")
    p.add_argument("--frames-dir", default="Input/Extracted", help="output directory for PNG frames")
    p.add_argument("--meta-dir", default="Input/Meta", help="output directory for metadata/reports")
    p.add_argument("--fps", type=int, default=30)
    p.add_argument("--width", type=int, default=1920)
    p.add_argument("--height", type=int, default=1080)
    p.add_argument("--clean-near-black", type=int, default=8,
                   help="set pixels with max(R,G,B) <= N to pure black (default 8; 0 disables)")
    p.add_argument("--watermark-rect", default="1280,0,1919,169",
                   help="inclusive rectangle x0,y0,x1,y1 to paint pure black (default top-right watermark at 1080p; 'none' disables)")
    p.add_argument("--content-scale", type=float, default=0.85,
                   help="scale cleaned frame content to this fraction of the canvas and center it (default 0.85 = 85%%; 1.0 disables)")
    p.add_argument("--start-number", type=int, default=0)
    p.add_argument("--ffmpeg", default="")
    p.add_argument("--ffprobe", default="")
    return p


if __name__ == "__main__":
    try:
        extract(build_parser().parse_args())
    except Exception as exc:  # noqa: BLE001 - CLI boundary
        print(f"[extract] ERROR: {exc}", file=sys.stderr)
        sys.exit(1)