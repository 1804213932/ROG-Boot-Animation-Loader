#!/usr/bin/env python3
"""Small, dependency-free QOI (Quite OK Image) codec used by the ROGPAK tools.

Implements the QOI specification revision of 2021-12-07:
  - Header: "qoif" + big-endian width/height + channels + colorspace
  - Chunks: INDEX, DIFF, LUMA, RUN, RGB, RGBA
  - End marker: 00 00 00 00 00 00 00 01

The encoder accepts packed 8-bit RGB and always emits channels=3, colorspace=0.
The decoder returns packed RGBA so it can validate both RGB and RGBA QOI files.
"""

from __future__ import annotations

import struct
from typing import Tuple


class QoiError(ValueError):
    """Raised when a QOI stream is malformed or truncated."""


def max_encoded_size(width: int, height: int) -> int:
    """Worst-case QOI payload size: header + 5 bytes/pixel + end marker."""
    return 14 + width * height * 5 + 8


def encode_rgb(width: int, height: int, rgb: bytes) -> bytes:
    """Encode packed RGB8 pixels into a QOI stream (channels=3, colorspace=0)."""
    if width <= 0 or height <= 0:
        raise QoiError("QOI dimensions must be positive")
    expected = width * height * 3
    if len(rgb) != expected:
        raise QoiError(f"RGB buffer length {len(rgb)} != expected {expected}")

    out = bytearray(b"qoif")
    out += struct.pack(">IIBB", width, height, 3, 0)

    index = [-1] * 64
    prev_r = prev_g = prev_b = 0
    run = 0
    append = out.append
    i = 0
    total = width * height

    # Local variables + append bound method keep this pure-Python loop fast
    # enough for 720p assets (~0.13 s/frame on a typical x86-64 VM).
    for _ in range(total):
        r = rgb[i]
        g = rgb[i + 1]
        b = rgb[i + 2]
        i += 3

        if r == prev_r and g == prev_g and b == prev_b:
            run += 1
            if run == 62:
                append(0xC0 | 61)
                run = 0
            continue

        if run:
            append(0xC0 | (run - 1))
            run = 0

        key = (r << 16) | (g << 8) | b
        h = (r * 3 + g * 5 + b * 7 + 255 * 11) & 63
        if index[h] == key:
            append(h)
            prev_r, prev_g, prev_b = r, g, b
            continue

        index[h] = key
        dr = r - prev_r
        dg = g - prev_g
        db = b - prev_b
        if -2 <= dr <= 1 and -2 <= dg <= 1 and -2 <= db <= 1:
            append(0x40 | ((dr + 2) << 4) | ((dg + 2) << 2) | (db + 2))
        else:
            dr_dg = dr - dg
            db_dg = db - dg
            if -32 <= dg <= 31 and -8 <= dr_dg <= 7 and -8 <= db_dg <= 7:
                append(0x80 | (dg + 32))
                append(((dr_dg + 8) << 4) | (db_dg + 8))
            else:
                append(0xFE)
                append(r)
                append(g)
                append(b)
        prev_r, prev_g, prev_b = r, g, b

    if run:
        append(0xC0 | (run - 1))
    out += b"\x00\x00\x00\x00\x00\x00\x00\x01"
    return bytes(out)


def inspect_header(data: bytes) -> dict:
    """Validate and return the 14-byte QOI header as a dictionary."""
    if len(data) < 14:
        raise QoiError("QOI stream shorter than 14-byte header")
    if data[:4] != b"qoif":
        raise QoiError("bad QOI magic")
    width, height, channels, colorspace = struct.unpack(">IIBB", data[4:14])
    if width == 0 or height == 0:
        raise QoiError("zero QOI dimension")
    if width > 16384 or height > 16384:
        raise QoiError("QOI dimensions exceed safety limit")
    if channels not in (3, 4):
        raise QoiError(f"invalid QOI channels {channels}")
    if colorspace not in (0, 1):
        raise QoiError(f"invalid QOI colorspace {colorspace}")
    if len(data) > max_encoded_size(width, height):
        raise QoiError("QOI stream exceeds maximum encoded size")
    return {
        "width": width,
        "height": height,
        "channels": channels,
        "colorspace": colorspace,
    }


def decode_qoi(data: bytes, *, strict_end: bool = True) -> Tuple[int, int, int, int, bytes]:
    """Decode a QOI stream and return (width, height, channels, colorspace, rgba)."""
    header = inspect_header(data)
    width = header["width"]
    height = header["height"]
    channels = header["channels"]
    colorspace = header["colorspace"]

    px = [0, 0, 0, 255]
    index = [(0, 0, 0, 0)] * 64
    out = bytearray(width * height * 4)
    pos = 14
    out_pos = 0
    total = width * height
    n = len(data)
    decoded = 0

    while decoded < total:
        if pos >= n:
            raise QoiError("truncated QOI stream before all pixels were decoded")
        b1 = data[pos]
        pos += 1
        if b1 == 0xFE:
            if pos + 3 > n:
                raise QoiError("truncated QOI_OP_RGB")
            px[0], px[1], px[2] = data[pos], data[pos + 1], data[pos + 2]
            pos += 3
            run = 1
        elif b1 == 0xFF:
            if pos + 4 > n:
                raise QoiError("truncated QOI_OP_RGBA")
            px[0], px[1], px[2], px[3] = data[pos], data[pos + 1], data[pos + 2], data[pos + 3]
            pos += 4
            run = 1
        elif (b1 & 0xC0) == 0x00:
            px[0], px[1], px[2], px[3] = index[b1 & 0x3F]
            run = 1
        elif (b1 & 0xC0) == 0x40:
            px[0] = (px[0] + ((b1 >> 4) & 0x03) - 2) & 0xFF
            px[1] = (px[1] + ((b1 >> 2) & 0x03) - 2) & 0xFF
            px[2] = (px[2] + (b1 & 0x03) - 2) & 0xFF
            run = 1
        elif (b1 & 0xC0) == 0x80:
            if pos >= n:
                raise QoiError("truncated QOI_OP_LUMA")
            b2 = data[pos]
            pos += 1
            vg = (b1 & 0x3F) - 32
            px[0] = (px[0] + vg + ((b2 >> 4) & 0x0F) - 8) & 0xFF
            px[1] = (px[1] + vg) & 0xFF
            px[2] = (px[2] + vg + (b2 & 0x0F) - 8) & 0xFF
            run = 1
        else:  # 0xC0..0xFD QOI_OP_RUN
            run = (b1 & 0x3F) + 1
            if decoded + run > total:
                raise QoiError("QOI_OP_RUN overruns pixel count")

        if decoded + run > total:
            raise QoiError("QOI chunk overruns pixel count")

        r, g, b, a = px
        index[(r * 3 + g * 5 + b * 7 + a * 11) & 63] = (r, g, b, a)
        if channels == 3:
            a = 255
        chunk = bytes((r, g, b, a)) * run
        out[out_pos : out_pos + 4 * run] = chunk
        out_pos += 4 * run
        decoded += run

    if strict_end:
        if pos + 8 != n:
            raise QoiError(f"unexpected QOI length: {n - pos} bytes after pixels (expected 8-byte end marker)")
        if data[pos : pos + 8] != b"\x00\x00\x00\x00\x00\x00\x00\x01":
            raise QoiError("missing or corrupt QOI end marker")

    return width, height, channels, colorspace, bytes(out)