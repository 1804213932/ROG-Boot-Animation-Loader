#!/usr/bin/env python3
"""One-command animation asset pipeline: MP4 -> PNG -> QOI -> ROGPAK -> verify.

This is a thin orchestrator around the four separately runnable tools:
  extract_video.py, encode_qoi.py, pack_rogpak.py, verify_rogpak.py

Every step is a real subprocess; a non-zero exit stops the pipeline.  The
resulting ROGPAK is verified structurally and every decoded QOI frame is
compared pixel-for-pixel with the extracted PNG frame.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import subprocess
import sys
import time
from pathlib import Path

PROJECT = Path(__file__).resolve().parents[1]
TOOLS = Path(__file__).resolve().parent


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1024 * 1024), b""):
            h.update(chunk)
    return h.hexdigest()


def run_step(name: str, cmd: list[str], log_path: Path) -> dict:
    t0 = time.time()
    proc = subprocess.run(cmd, cwd=str(PROJECT), capture_output=True, text=True)
    elapsed = round(time.time() - t0, 3)
    log_path.write_text(
        "$ " + " ".join(cmd) + "\n\n--- stdout ---\n" + proc.stdout + "\n--- stderr ---\n" + proc.stderr,
        encoding="utf-8",
    )
    print(f"[build_assets] {name}: exit={proc.returncode} ({elapsed}s)")
    if proc.stdout.strip():
        print(proc.stdout.rstrip())
    if proc.returncode != 0:
        if proc.stderr.strip():
            print(proc.stderr.rstrip(), file=sys.stderr)
        raise SystemExit(f"[build_assets] step '{name}' failed with exit code {proc.returncode}; see {log_path}")
    return {"name": name, "command": cmd, "exit_code": proc.returncode, "elapsed_seconds": elapsed, "log": str(log_path)}


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--input", default=str(PROJECT / "Input" / "2643.mp4"), help="source MP4 (default: Input/2643.mp4)")
    ap.add_argument("--work-dir", default=str(PROJECT / "Input"), help="working directory (Extracted/, QOI/, Meta/)")
    ap.add_argument("--output", default=str(PROJECT / "Assets" / "ROG_ANIMATION.ROGPAK"), help="output ROGPAK path")
    ap.add_argument("--fps", type=int, default=30, help="output frame rate (default 30)")
    ap.add_argument("--width", type=int, default=1920, help="animation width (default 1920)")
    ap.add_argument("--height", type=int, default=1080, help="animation height (default 1080)")
    ap.add_argument("--clean-near-black", type=int, default=8,
                    help="set pixels with max(R,G,B) <= N to pure black (default 8; 0 disables)")
    ap.add_argument("--watermark-rect", default="1280,0,1919,169",
                    help="inclusive top-right rectangle x0,y0,x1,y1 filled with pure black (default for 1080p; 'none' disables)")
    ap.add_argument("--content-scale", type=float, default=0.85,
                    help="scale cleaned content to this fraction of the canvas and center it (default 0.85 = 85%%; 1.0 disables)")
    ap.add_argument("--fps-num", type=int, default=0, help="ROGPAK FPS numerator (default: --fps)")
    ap.add_argument("--fps-den", type=int, default=1, help="ROGPAK FPS denominator (default 1)")
    ap.add_argument("--hold-frame", type=int, default=None,
                    help="explicit final logo hold frame index (default: auto-detect in encode_qoi.py)")
    ap.add_argument("--no-pixel-compare", action="store_true", help="skip decoded-QOI vs PNG pixel comparison in verify")
    ap.add_argument("--from-qoi", action="store_true", help="skip extract+encode and repack existing Input/QOI frames")
    ap.add_argument("--skip-verify", action="store_true", help="skip the final verification step (not recommended)")
    args = ap.parse_args()

    src = Path(args.input).resolve()
    work = Path(args.work_dir).resolve()
    frames_dir = work / "Extracted"
    qoi_dir = work / "QOI"
    meta_dir = work / "Meta"
    out = Path(args.output).resolve()
    report_dir = out.parent
    log_dir = meta_dir / "build_assets_logs"
    log_dir.mkdir(parents=True, exist_ok=True)
    meta_dir.mkdir(parents=True, exist_ok=True)
    report_dir.mkdir(parents=True, exist_ok=True)
    fps_num = args.fps_num or args.fps

    if not args.from_qoi and not src.is_file():
        raise SystemExit(f"[build_assets] source video not found: {src}")

    py = sys.executable
    steps = []
    if not args.from_qoi:
        cmd = [py, str(TOOLS / "extract_video.py"), "--input", str(src), "--frames-dir", str(frames_dir),
               "--meta-dir", str(meta_dir), "--fps", str(args.fps), "--width", str(args.width), "--height", str(args.height),
               "--clean-near-black", str(args.clean_near_black), "--watermark-rect", str(args.watermark_rect),
               "--content-scale", str(args.content_scale)]
        steps.append(run_step("extract_video", cmd, log_dir / "extract_video.log"))

        cmd = [py, str(TOOLS / "encode_qoi.py"), "--frames-dir", str(frames_dir), "--out-dir", str(qoi_dir),
               "--meta-dir", str(meta_dir), "--width", str(args.width), "--height", str(args.height)]
        if args.hold_frame is not None:
            cmd += ["--hold-frame", str(args.hold_frame)]
        steps.append(run_step("encode_qoi", cmd, log_dir / "encode_qoi.log"))

    cmd = [py, str(TOOLS / "pack_rogpak.py"), "--qoi-dir", str(qoi_dir), "--output", str(out),
           "--meta-dir", str(meta_dir), "--width", str(args.width), "--height", str(args.height),
           "--fps-num", str(fps_num), "--fps-den", str(args.fps_den)]
    if args.hold_frame is not None:
        cmd += ["--hold-frame", str(args.hold_frame)]
    steps.append(run_step("pack_rogpak", cmd, log_dir / "pack_rogpak.log"))

    if not args.skip_verify:
        cmd = [py, str(TOOLS / "verify_rogpak.py"), "--input", str(out), "--png-dir", str(frames_dir),
               "--report", str(meta_dir / "rogpak_verify_report.json")]
        if not args.no_pixel_compare:
            cmd += ["--compare-frames"]
        steps.append(run_step("verify_rogpak", cmd, log_dir / "verify_rogpak.log"))

    verify_report_path = meta_dir / "rogpak_verify_report.json"
    build_report_path = meta_dir / "rogpak_build_report.json"
    verify_summary = {}
    if verify_report_path.is_file() and not args.skip_verify:
        v = json.loads(verify_report_path.read_text(encoding="utf-8"))
        verify_summary = {k: v.get(k) for k in
                          ("valid", "errors", "version", "width", "height", "fps_numerator", "fps_denominator",
                           "frame_count", "hold_frame_index", "trailing_hold_frames", "file_size", "file_sha256",
                           "header_crc32", "index_crc32", "data_crc32", "frames_decoded", "frames_pixel_compared")}
    build_summary = {}
    if build_report_path.is_file():
        b = json.loads(build_report_path.read_text(encoding="utf-8"))
        build_summary = {k: b.get(k) for k in
                         ("version", "width", "height", "fps_numerator", "fps_denominator", "frame_count",
                          "hold_frame_index", "trailing_hold_frames", "file_size", "index_crc32", "data_crc32",
                          "header_crc32", "file_crc32", "file_sha256")}

    summary = {
        "pipeline": "build_assets.py",
        "input": str(src) if src.exists() else None,
        "input_sha256": sha256_file(src) if src.exists() else None,
        "output": str(out),
        "output_size_bytes": out.stat().st_size if out.exists() else None,
        "output_sha256": sha256_file(out) if out.exists() else None,
        "parameters": {"fps": args.fps, "fps_num": fps_num, "fps_den": args.fps_den, "width": args.width,
                       "height": args.height, "hold_frame": args.hold_frame, "from_qoi": args.from_qoi,
                       "clean_near_black": args.clean_near_black, "watermark_rect": args.watermark_rect,
                       "content_scale": args.content_scale},
        "timestamps": {"finished_at": time.strftime("%Y-%m-%dT%H:%M:%S%z")},
        "steps": steps,
        "build_report_summary": build_summary,
        "verify_report_summary": verify_summary,
    }
    (meta_dir / "build_assets_summary.json").write_text(json.dumps(summary, indent=2, ensure_ascii=False), encoding="utf-8")
    print(f"[build_assets] output: {out} ({summary['output_size_bytes']} bytes, sha256={summary['output_sha256']})")
    if args.skip_verify:
        print("[build_assets] WARNING: verification skipped")
    elif not verify_summary.get("valid"):
        print("[build_assets] ERROR: verification report is not valid", file=sys.stderr)
        return 1
    else:
        print(f"[build_assets] verified: {verify_summary['frame_count']} frames, hold={verify_summary['hold_frame_index']}, "
              f"decoded={verify_summary['frames_decoded']}, pixel_compared={verify_summary['frames_pixel_compared']}")
    return 0


if __name__ == "__main__":
    sys.exit(main())