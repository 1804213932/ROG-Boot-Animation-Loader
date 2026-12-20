#!/usr/bin/env python3
"""Independent ROGPAK validator: header, bounds, CRCs, index continuity and QOI payloads.

Optionally compares every decoded QOI frame pixel-for-pixel against extracted PNGs.
Exit code 0 only if all enabled checks pass.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import struct
import sys
import zlib
from pathlib import Path

from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parent))
from qoi_codec import QoiError, decode_qoi, inspect_header  # noqa: E402

MAGIC = b"ROGP"
HEADER_SIZE = 72
HEADER_FMT = "<4sHHIIIIIIIIIIIIQII"
INDEX_FMT = "<IIII"
INDEX_ENTRY_SIZE = 16
CODEC_QOI = 1


def crc32(data: bytes) -> int:
    return zlib.crc32(data) & 0xFFFFFFFF


def verify(path: Path, png_dir: Path | None, compare_frames: bool) -> dict:
    data = path.read_bytes()
    errors: list[str] = []
    warnings: list[str] = []
    if len(data) < HEADER_SIZE:
        raise RuntimeError(f"file too short for ROGPAK header: {len(data)} bytes")

    fields = struct.unpack(HEADER_FMT, data[:HEADER_SIZE])
    (
        magic,
        major,
        minor,
        header_size,
        hold_frame,
        width,
        height,
        fps_num,
        fps_den,
        frame_count,
        index_offset,
        index_entry_size,
        data_offset,
        index_crc,
        data_crc,
        file_size,
        codec,
        header_crc,
    ) = fields

    if magic != MAGIC:
        errors.append(f"bad magic {magic!r}")
    if (major, minor) != (1, 0):
        errors.append(f"unsupported version {major}.{minor}")
    if header_size != HEADER_SIZE:
        errors.append(f"HeaderSize {header_size} != {HEADER_SIZE}")
    if hold_frame >= frame_count:
        errors.append(f"HoldFrameIndex {hold_frame} >= FrameCount {frame_count}")
    if width == 0 or height == 0 or width > 16384 or height > 16384:
        errors.append(f"invalid dimensions {width}x{height}")
    if fps_num == 0 or fps_den == 0 or fps_num > 1000 or fps_den > 1000:
        errors.append(f"invalid FPS {fps_num}/{fps_den}")
    if frame_count == 0 or frame_count > 1_000_000:
        errors.append(f"invalid FrameCount {frame_count}")
    if index_offset != HEADER_SIZE:
        errors.append(f"IndexOffset {index_offset} != {HEADER_SIZE}")
    if index_entry_size != INDEX_ENTRY_SIZE:
        errors.append(f"IndexEntrySize {index_entry_size} != {INDEX_ENTRY_SIZE}")
    if codec != CODEC_QOI:
        errors.append(f"unsupported Codec {codec}")
    if header_crc != crc32(data[:68]):
        errors.append(f"HeaderCrc32 mismatch: stored {header_crc:08x}, computed {crc32(data[:68]):08x}")
    if file_size != len(data):
        errors.append(f"FileSize mismatch: header {file_size}, actual {len(data)}")

    index_end = index_offset + index_entry_size * frame_count
    if index_end > len(data):
        errors.append("index table extends beyond EOF")
    else:
        index_bytes = data[index_offset:index_end]
        if index_crc != crc32(index_bytes):
            errors.append(
                f"IndexCrc32 mismatch: stored {index_crc:08x}, computed {crc32(index_bytes):08x}"
            )
        if data_offset % 8 != 0:
            errors.append(f"DataOffset {data_offset} is not 8-byte aligned")
        if data_offset < index_end or data_offset > len(data):
            errors.append(f"DataOffset {data_offset} out of range")
        else:
            if any(b != 0 for b in data[index_end:data_offset]):
                errors.append("non-zero bytes in index/data alignment gap")
            data_region = data[data_offset:]
            computed_data_crc = crc32(data_region)
            if data_crc != computed_data_crc:
                errors.append(
                    f"DataCrc32 mismatch: stored {data_crc:08x}, computed {computed_data_crc:08x}"
                )

    frames = []
    max_frame_size = 14 + width * height * 5 + 8
    decoded_ok = 0
    compared_ok = 0
    next_expected_offset = data_offset
    for i in range(frame_count):
        entry_off = index_offset + i * index_entry_size
        if entry_off + index_entry_size > len(data):
            errors.append(f"frame {i}: index entry beyond EOF")
            break
        off, size, frame_crc, eflags = struct.unpack(
            INDEX_FMT, data[entry_off : entry_off + index_entry_size]
        )
        if (eflags & 0xFFFFFF00) != 0 or (eflags & 0xFF) != CODEC_QOI:
            errors.append(f"frame {i}: invalid flags 0x{eflags:08x}")
        if size == 0 or size > max_frame_size:
            errors.append(f"frame {i}: size {size} outside (0, {max_frame_size}]")
        if off != next_expected_offset:
            errors.append(f"frame {i}: offset {off} != expected {next_expected_offset}")
        if off + size > len(data):
            errors.append(f"frame {i}: payload extends beyond EOF")
            break
        payload_start = off
        payload_end = off + size
        if data_offset <= payload_start and payload_end <= len(data):
            payload = data[payload_start:payload_end]
        else:
            payload = b""
        if crc32(payload) != frame_crc:
            errors.append(f"frame {i}: FrameCrc32 mismatch")

        decode_info = None
        if payload:
            try:
                header = inspect_header(payload)
                if (header["width"], header["height"], header["channels"], header["colorspace"]) != (
                    width,
                    height,
                    3,
                    0,
                ):
                    errors.append(f"frame {i}: QOI header does not match container metadata")
                else:
                    dw, dh, ch, cs, rgba = decode_qoi(payload)
                    decoded_ok += 1
                    decode_info = {"decoded": True}
                    if png_dir is not None and compare_frames:
                        png = png_dir / f"frame_{i:04d}.png"
                        if not png.is_file():
                            errors.append(f"frame {i}: reference PNG missing: {png.name}")
                        else:
                            with Image.open(png) as im:
                                im = im.convert("RGB")
                                if im.size != (width, height):
                                    errors.append(f"frame {i}: PNG size {im.size} mismatch")
                                ref_rgb = im.tobytes()
                            got_rgb = bytearray(width * height * 3)
                            got_rgb[0::3] = rgba[0::4]
                            got_rgb[1::3] = rgba[1::4]
                            got_rgb[2::3] = rgba[2::4]
                            if bytes(got_rgb) != ref_rgb:
                                errors.append(f"frame {i}: decoded QOI pixels differ from source PNG")
                            else:
                                compared_ok += 1
            except QoiError as exc:
                errors.append(f"frame {i}: QOI decode failed: {exc}")

        pad = (-size) % 8
        pad_start = payload_end
        pad_end = payload_end + pad
        if pad_end > len(data) or any(b != 0 for b in data[pad_start:pad_end]):
            errors.append(f"frame {i}: invalid alignment padding after payload")
        next_expected_offset = pad_end
        frames.append(
            {
                "index": i,
                "offset": off,
                "size": size,
                "padding": pad,
                "crc32": f"{frame_crc:08x}",
                "decoded": bool(decode_info),
            }
        )

    if next_expected_offset != len(data):
        errors.append(f"trailing bytes after last frame: {len(data) - next_expected_offset}")
    if decoded_ok != frame_count:
        errors.append(f"decoded {decoded_ok}/{frame_count} frames")
    if png_dir is not None and compare_frames and compared_ok != frame_count:
        errors.append(f"pixel-compared {compared_ok}/{frame_count} frames")

    report = {
        "phase": "verify_rogpak",
        "file": str(path),
        "filename": path.name,
        "valid": not errors,
        "errors": errors,
        "warnings": warnings,
        "version": f"{major}.{minor}",
        "width": width,
        "height": height,
        "fps_numerator": fps_num,
        "fps_denominator": fps_den,
        "frame_count": frame_count,
        "hold_frame_index": hold_frame,
        "trailing_hold_frames": frame_count - 1 - hold_frame if frame_count else 0,
        "duration_seconds": frame_count * fps_den / fps_num if fps_den else None,
        "file_size": len(data),
        "file_sha256": hashlib.sha256(data).hexdigest(),
        "header_crc32": f"{header_crc:08x}",
        "index_crc32": f"{index_crc:08x}",
        "data_crc32": f"{data_crc:08x}",
        "frames_decoded": decoded_ok,
        "frames_pixel_compared": compared_ok if png_dir is not None and compare_frames else None,
        "index_entry_size": index_entry_size,
        "data_offset": data_offset,
        "frames": frames,
    }
    return report


def main() -> int:
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--input", default="Assets/ROG_ANIMATION.ROGPAK")
    p.add_argument("--png-dir", default="", help="optional extracted PNG directory for pixel comparison")
    p.add_argument("--compare-frames", action="store_true", help="decode QOI and compare with PNGs")
    p.add_argument("--report", default="Input/Meta/rogpak_verify_report.json")
    args = p.parse_args()

    report = verify(
        Path(args.input).resolve(),
        Path(args.png_dir).resolve() if args.png_dir else None,
        args.compare_frames,
    )
    report_path = Path(args.report).resolve()
    report_path.parent.mkdir(parents=True, exist_ok=True)
    report_path.write_text(json.dumps(report, indent=2), encoding="utf-8")

    if report["valid"]:
        print(
            f"[verify_rogpak] OK: {report['filename']} {report['width']}x{report['height']} "
            f"{report['frame_count']} frames (hold={report['hold_frame_index']}), {report['file_size']} bytes, "
            f"decoded={report['frames_decoded']}, pixel_compared={report['frames_pixel_compared']}"
        )
        return 0
    print(f"[verify_rogpak] FAILED with {len(report['errors'])} error(s):", file=sys.stderr)
    for err in report["errors"][:20]:
        print("  -", err, file=sys.stderr)
    return 1


if __name__ == "__main__":
    sys.exit(main())