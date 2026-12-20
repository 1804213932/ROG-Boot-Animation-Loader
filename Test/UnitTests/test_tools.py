#!/usr/bin/env python3
"""Unit tests for the Python ROGPAK/QOI tooling (no QEMU or firmware needed)."""

from __future__ import annotations

import json
import os
import random
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
import zlib
from pathlib import Path

PROJECT = Path(__file__).resolve().parents[2]
TOOLS = PROJECT / "Tools"
sys.path.insert(0, str(TOOLS))

from qoi_codec import QoiError, decode_qoi, encode_rgb, inspect_header  # noqa: E402
from verify_rogpak import verify  # noqa: E402

ASSET = PROJECT / "Assets" / "ROG_ANIMATION.ROGPAK"


class QoiCodecTests(unittest.TestCase):
    def roundtrip(self, w, h, rgb):
        enc = encode_rgb(w, h, rgb)
        self.assertEqual(enc[:4], b"qoif")
        self.assertEqual(struct.unpack(">IIBB", enc[4:14]), (w, h, 3, 0))
        self.assertEqual(enc[-8:], b"\x00\x00\x00\x00\x00\x00\x00\x01")
        dw, dh, ch, cs, rgba = decode_qoi(enc)
        self.assertEqual((dw, dh, ch, cs), (w, h, 3, 0))
        rgb_out = bytearray(w * h * 3)
        rgb_out[0::3] = rgba[0::4]
        rgb_out[1::3] = rgba[1::4]
        rgb_out[2::3] = rgba[2::4]
        self.assertEqual(bytes(rgb_out), rgb)
        return enc

    def test_solid_black_long_run(self):
        enc = self.roundtrip(64, 64, bytes(64 * 64 * 3))
        # QOI RUN chunks cover at most 62 pixels, so 4096 black pixels need
        # ceil(4096/62)=67 RUN bytes + 14-byte header + 8-byte end marker.
        self.assertEqual(len(enc), 14 + 67 + 8)

    def test_gradient_and_index(self):
        w, h = 32, 24
        rgb = bytearray()
        for y in range(h):
            for x in range(w):
                rgb += bytes(((x * 7) & 255, (y * 9) & 255, ((x + y) * 3) & 255))
        self.roundtrip(w, h, bytes(rgb))

    def test_random_pixels_rgb_chunks(self):
        rnd = random.Random(1234)
        w, h = 17, 13
        rgb = bytes(rnd.randrange(256) for _ in range(w * h * 3))
        self.roundtrip(w, h, rgb)

    def test_bad_inputs(self):
        with self.assertRaises(QoiError):
            encode_rgb(0, 4, b"")
        with self.assertRaises(QoiError):
            encode_rgb(2, 2, b"\x00" * 5)
        with self.assertRaises(QoiError):
            decode_qoi(b"notqoi")
        enc = encode_rgb(1, 1, b"\x01\x02\x03")
        with self.assertRaises(QoiError):
            decode_qoi(enc[:-9])  # truncated before end marker


class RogPakVerifyTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = Path(tempfile.mkdtemp(prefix="rogpak_unit_"))
        cls.data = ASSET.read_bytes()

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.tmp, ignore_errors=True)

    def write_variant(self, name, data: bytes) -> Path:
        p = self.tmp / name
        p.write_bytes(data)
        return p

    def test_real_asset_valid(self):
        rep = verify(ASSET, PROJECT / "Input" / "Extracted", compare_frames=False)
        self.assertTrue(rep["valid"], rep["errors"])
        self.assertEqual(rep["version"], "1.0")
        self.assertEqual((rep["width"], rep["height"]), (1920, 1080))
        self.assertEqual((rep["fps_numerator"], rep["fps_denominator"]), (30, 1))
        self.assertEqual(rep["frame_count"], 136)
        self.assertEqual(rep["hold_frame_index"], 130)
        self.assertEqual(rep["trailing_hold_frames"], 5)
        self.assertEqual(rep["file_size"], 8652600)
        self.assertEqual(rep["frames_decoded"], 136)
        self.assertEqual(rep["data_offset"], 2248)

    def test_pixel_compare_sample(self):
        # Full 136-frame pixel compare is done by build_assets; here verify one
        # decoded frame against its source PNG independently.
        from PIL import Image
        rep = verify(ASSET, None, False)
        off = rep["frames"][130]["offset"]
        size = rep["frames"][130]["size"]
        w, h, ch, cs, rgba = decode_qoi(self.data[off : off + size])
        self.assertEqual((w, h, ch, cs), (1920, 1080, 3, 0))
        src = Image.open(PROJECT / "Input" / "Extracted" / "frame_0130.png").convert("RGB")
        ref = src.tobytes()
        got = bytearray(w * h * 3)
        got[0::3] = rgba[0::4]
        got[1::3] = rgba[1::4]
        got[2::3] = rgba[2::4]
        self.assertEqual(bytes(got), ref)

    def test_bad_magic(self):
        b = bytearray(self.data)
        b[0:4] = b"XXXX"
        rep = verify(self.write_variant("bad_magic.rogpak", bytes(b)), None, False)
        self.assertFalse(rep["valid"])
        self.assertTrue(any("bad magic" in e for e in rep["errors"]))
        self.assertTrue(any("HeaderCrc32 mismatch" in e for e in rep["errors"]))

    def test_header_crc(self):
        b = bytearray(self.data)
        b[16] ^= 0x01  # Width field
        rep = verify(self.write_variant("bad_header.rogpak", bytes(b)), None, False)
        self.assertFalse(rep["valid"])
        self.assertTrue(any("HeaderCrc32 mismatch" in e for e in rep["errors"]))

    def test_data_crc_and_frame_crc(self):
        b = bytearray(self.data)
        b[3000] ^= 0x5A
        rep = verify(self.write_variant("bad_data.rogpak", bytes(b)), None, False)
        self.assertFalse(rep["valid"])
        self.assertTrue(any("DataCrc32 mismatch" in e for e in rep["errors"]))
        self.assertTrue(any("FrameCrc32 mismatch" in e for e in rep["errors"]))

    def test_truncated(self):
        rep = verify(self.write_variant("truncated.rogpak", self.data[:-100]), None, False)
        self.assertFalse(rep["valid"])
        self.assertTrue(any("FileSize mismatch" in e for e in rep["errors"]))

    def test_trailing_byte(self):
        rep = verify(self.write_variant("trailing.rogpak", self.data + b"\x00"), None, False)
        self.assertFalse(rep["valid"])
        self.assertTrue(any("FileSize mismatch" in e for e in rep["errors"]))

    def test_hold_frame_out_of_range(self):
        b = bytearray(self.data)
        struct.pack_into("<I", b, 12, 136)
        # recompute header CRC so the hold check itself is exercised
        struct.pack_into("<I", b, 68, zlib.crc32(bytes(b[:68])) & 0xFFFFFFFF)
        rep = verify(self.write_variant("bad_hold.rogpak", bytes(b)), None, False)
        self.assertFalse(rep["valid"])
        self.assertTrue(any("HoldFrameIndex" in e for e in rep["errors"]))


class PackCliTests(unittest.TestCase):
    def test_pack_and_verify_roundtrip(self):
        tmp = Path(tempfile.mkdtemp(prefix="rogpak_pack_"))
        try:
            qoi = tmp / "qoi"
            qoi.mkdir()
            w, h = 24, 16
            for i in range(4):
                buf = bytearray()
                for y in range(h):
                    for x in range(w):
                        buf += bytes(((x + i * 20) % 256, (y + i * 11) % 256, (i * 40) % 256))
                (qoi / f"frame_{i:04d}.qoi").write_bytes(encode_rgb(w, h, bytes(buf)))
            out = tmp / "TEST.ROGPAK"
            r = subprocess.run(
                [sys.executable, str(TOOLS / "pack_rogpak.py"), "--qoi-dir", str(qoi),
                 "--output", str(out), "--meta-dir", str(tmp), "--width", str(w),
                 "--height", str(h), "--fps-num", "30", "--fps-den", "1", "--hold-frame", "3"],
                capture_output=True, text=True,
            )
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
            rep = verify(out, None, False)
            self.assertTrue(rep["valid"], rep["errors"])
            self.assertEqual(rep["frame_count"], 4)
            self.assertEqual(rep["hold_frame_index"], 3)
            self.assertEqual(rep["frames_decoded"], 4)
        finally:
            shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    unittest.main(verbosity=2)
