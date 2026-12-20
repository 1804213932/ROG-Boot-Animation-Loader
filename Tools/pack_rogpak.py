#!/usr/bin/env python3
"""Phase 1c: pack QOI frames into the versioned ROGPAK container.

ROGPAK v1.0 layout (all integers little-endian):

Header (72 bytes)
  0  char[4]  Magic = "ROGP"
  4  u16      Major = 1
  6  u16      Minor = 0
  8  u32      HeaderSize = 72
 12  u32      HoldFrameIndex (last complete-logo frame held after playback)
 16  u32      Width
 20  u32      Height
 24  u32      FpsNumerator
 28  u32      FpsDenominator
 32  u32      FrameCount
 36  u32      IndexOffset = 72
 40  u32      IndexEntrySize = 16
 44  u32      DataOffset (8-byte aligned)
 48  u32      IndexCrc32   (CRC-32 of the index table bytes)
 52  u32      DataCrc32    (CRC-32 of data region incl. alignment padding)
 56  u64      FileSize     (exact total file length)
 64  u32      Codec = 1 (QOI)
 68  u32      HeaderCrc32  (CRC-32 of header bytes 0..67)

Frame index entry (16 bytes each)
  0  u32      FrameOffset (absolute, 8-byte aligned, starts at DataOffset)
  4  u32      FrameSize   (compressed QOI payload bytes; excludes padding)
  8  u32      FrameCrc32  (CRC-32 of the compressed payload)
 12  u32      Flags      (bits 0..7 codec id = 1 QOI; other bits must be zero)
"""

from __future__ import annotations

import argparse
import hashlib
import json
import struct
import sys
import zlib
from pathlib import Path

MAGIC = b"ROGP"
MAJOR = 1
MINOR = 0
HEADER_SIZE = 72
INDEX_ENTRY_SIZE = 16
CODEC_QOI = 1
ALIGNMENT = 8
HEADER_FMT = "<4sHHIIIIIIIIIIIIQII"
INDEX_FMT = "<IIII"
HEADER_PREFIX_SIZE = 68  # all header fields before HeaderCrc32


def align_up(value: int, alignment: int = ALIGNMENT) -> int:
    return (value + alignment - 1) & ~(alignment - 1)


def crc32(data: bytes) -> int:
    return zlib.crc32(data) & 0xFFFFFFFF


def resolve_hold_frame(args: argparse.Namespace, frame_count: int, meta_dir: Path) -> int:
    if args.hold_frame is not None:
        hold = args.hold_frame
    else:
        encode_report = meta_dir / "qoi_encode_report.json"
        if encode_report.is_file():
            hold = int(json.loads(encode_report.read_text(encoding="utf-8")).get("hold_frame_index", frame_count - 1))
        else:
            hold = frame_count - 1
    if hold < 0 or hold >= frame_count:
        raise RuntimeError(f"hold frame index {hold} outside 0..{frame_count - 1}")
    return hold


def pack(args: argparse.Namespace) -> dict:
    qoi_dir = Path(args.qoi_dir).resolve()
    out_path = Path(args.output).resolve()
    meta_dir = Path(args.meta_dir).resolve()
    out_path.parent.mkdir(parents=True, exist_ok=True)
    meta_dir.mkdir(parents=True, exist_ok=True)

    files = sorted(qoi_dir.glob("frame_*.qoi"))
    if not files:
        raise RuntimeError(f"no QOI frames in {qoi_dir}")
    if len(files) > 0xFFFFFFFF:
        raise RuntimeError("too many frames")

    width = args.width
    height = args.height
    fps_num = args.fps_num
    fps_den = args.fps_den
    if width <= 0 or height <= 0 or fps_num <= 0 or fps_den <= 0:
        raise RuntimeError("width, height and FPS must be positive")

    frame_count = len(files)
    hold_frame = resolve_hold_frame(args, frame_count, meta_dir)
    index_offset = HEADER_SIZE
    data_offset = align_up(index_offset + frame_count * INDEX_ENTRY_SIZE, ALIGNMENT)

    index_entries = []
    data_region = bytearray()
    payload_records = []
    cur_offset = data_offset
    for expected_idx, path in enumerate(files):
        expected_name = f"frame_{expected_idx:04d}.qoi"
        if path.name != expected_name:
            raise RuntimeError(f"sequence gap: expected {expected_name}, got {path.name}")
        data = path.read_bytes()
        if data[:4] != b"qoif":
            raise RuntimeError(f"{path.name}: not a QOI file")
        if len(data) < 14:
            raise RuntimeError(f"{path.name}: truncated QOI header")
        w, h, channels, colorspace = struct.unpack(">IIBB", data[4:14])
        if (w, h) != (width, height):
            raise RuntimeError(f"{path.name}: QOI size {w}x{h} != declared {width}x{height}")
        if channels != 3 or colorspace != 0:
            raise RuntimeError(f"{path.name}: expected QOI RGB/sRGB (3,0), got ({channels},{colorspace})")
        if len(data) > 14 + w * h * 5 + 8:
            raise RuntimeError(f"{path.name}: QOI payload exceeds spec maximum")

        if cur_offset > 0xFFFFFFFF or len(data) > 0xFFFFFFFF:
            raise RuntimeError("ROGPAK v1 uses 32-bit offsets; file too large")
        frame_crc = crc32(data)
        index_entries.append(struct.pack(INDEX_FMT, cur_offset, len(data), frame_crc, CODEC_QOI))
        data_region += data
        pad = align_up(len(data)) - len(data)
        if pad:
            data_region += b"\x00" * pad
        payload_records.append(
            {
                "index": expected_idx,
                "offset": cur_offset,
                "size": len(data),
                "padding": pad,
                "crc32": f"{frame_crc:08x}",
            }
        )
        cur_offset += len(data) + pad

    index_bytes = b"".join(index_entries)
    data_bytes = bytes(data_region)
    file_size = data_offset + len(data_bytes)
    if file_size > 0xFFFFFFFF:
        raise RuntimeError("ROGPAK v1 file exceeds 4 GiB limit")

    fields_without_crc = struct.pack(
        HEADER_FMT,
        MAGIC,
        MAJOR,
        MINOR,
        HEADER_SIZE,
        hold_frame,
        width,
        height,
        fps_num,
        fps_den,
        frame_count,
        index_offset,
        INDEX_ENTRY_SIZE,
        data_offset,
        crc32(index_bytes),
        crc32(data_bytes),
        file_size,
        CODEC_QOI,
        0,  # HeaderCrc32 placeholder
    )
    assert len(fields_without_crc) == HEADER_SIZE
    header_crc = crc32(fields_without_crc[:HEADER_PREFIX_SIZE])
    header = fields_without_crc[:HEADER_PREFIX_SIZE] + struct.pack("<I", header_crc)

    out_path.write_bytes(header + index_bytes + data_bytes)
    file_bytes = out_path.read_bytes()
    report = {
        "phase": "pack_rogpak",
        "output": str(out_path),
        "filename": out_path.name,
        "format": "ROGPAK",
        "version": f"{MAJOR}.{MINOR}",
        "header_size": HEADER_SIZE,
        "hold_frame_index": hold_frame,
        "trailing_hold_frames": frame_count - 1 - hold_frame,
        "index_entry_size": INDEX_ENTRY_SIZE,
        "width": width,
        "height": height,
        "fps_numerator": fps_num,
        "fps_denominator": fps_den,
        "fps": fps_num / fps_den,
        "frame_count": frame_count,
        "index_offset": index_offset,
        "data_offset": data_offset,
        "index_bytes": len(index_bytes),
        "data_bytes": len(data_bytes),
        "file_size": file_size,
        "duration_seconds": frame_count * fps_den / fps_num,
        "index_crc32": f"{crc32(index_bytes):08x}",
        "data_crc32": f"{crc32(data_bytes):08x}",
        "header_crc32": f"{header_crc:08x}",
        "file_crc32": f"{crc32(file_bytes):08x}",
        "file_sha256": hashlib.sha256(file_bytes).hexdigest(),
        "frames": payload_records,
    }
    (meta_dir / "rogpak_build_report.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    print(
        f"[pack_rogpak] wrote {out_path.name}: {file_size} bytes, {frame_count} frames, "
        f"{width}x{height}@{fps_num}/{fps_den}, sha256={report['file_sha256'][:16]}..."
    )
    return report


def build_parser() -> argparse.ArgumentParser:
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--qoi-dir", default="Input/QOI")
    p.add_argument("--output", default="Assets/ROG_ANIMATION.ROGPAK")
    p.add_argument("--meta-dir", default="Input/Meta")
    p.add_argument("--width", type=int, default=1920)
    p.add_argument("--height", type=int, default=1080)
    p.add_argument("--fps-num", type=int, default=30)
    p.add_argument("--fps-den", type=int, default=1)
    p.add_argument("--hold-frame", type=int, default=None,
                   help="final logo hold frame index (default: read qoi_encode_report.json, else last frame)")
    return p


if __name__ == "__main__":
    try:
        pack(build_parser().parse_args())
    except Exception as exc:  # noqa: BLE001
        print(f"[pack_rogpak] ERROR: {exc}", file=sys.stderr)
        sys.exit(1)