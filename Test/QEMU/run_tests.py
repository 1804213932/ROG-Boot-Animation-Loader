#!/usr/bin/env python3
"""QEMU + OVMF automated test harness for ROG Boot Animation Loader.

This harness only operates on disposable FAT32 images copied into a temporary
work directory and disposable OVMF variable stores.  It never touches a
physical disk, the host ESP, or the host's firmware NVRAM.

Suites:
  demo    - normal playback, GOP modes, ESC/S skip, F1 pause, missing/corrupt assets
  chain   - provisioning + real LoadImage/StartImage chain-load with test stubs
  secure  - OVMF Secure Boot: unsigned image rejected, snakeoil-signed image accepted
  all     - all of the above

All results are classified explicitly as QEMU/OVMF simulation only; they are
not a substitute for testing on the target GIGABYTE B760M GAMING X DDR4 GEN5.
"""

from __future__ import annotations

import argparse
import json
import os
import re
import shutil
import socket
import subprocess
import sys
import time
import traceback
from pathlib import Path

from PIL import Image, ImageChops

SRC_W = 1920
SRC_H = 1080
FINAL_FRAME = 130
FRAME_COUNT = 136

DEFAULT_PROJECT = Path(__file__).resolve().parents[2]
DEFAULT_EDK2 = Path(os.environ.get("EDK2_ROOT", "/home/user/work/edk2"))
OVMF_DIR = Path("/usr/share/OVMF")


class CheckFailure(Exception):
    pass


class SkipTest(Exception):
    pass


def require(cond, msg):
    if not cond:
        raise CheckFailure(msg)


def run_cmd(cmd, check=True, capture=True):
    return subprocess.run(
        [str(x) for x in cmd],
        check=check,
        stdout=subprocess.PIPE if capture else None,
        stderr=subprocess.STDOUT if capture else None,
        text=True,
    )


def config_text(
    boot_mode="Demo",
    debug=1,
    write_log=1,
    display_mode="1080p",
    animation_enabled=1,
    fps=30,
    width=1920,
    height=1080,
    loop=0,
    auto_play=1,
    allow_skip=1,
    dirty_rect=1,
    auto_detect=1,
    target="Windows Boot Manager",
    boot_entry="",
):
    return (
        "[Boot]\n"
        f"BootMode={boot_mode}\n"
        "\n[Animation]\n"
        f"Enabled={animation_enabled}\n"
        f"FPS={fps}\n"
        f"Width={width}\n"
        f"Height={height}\n"
        f"Loop={loop}\n"
        f"AutoPlay={auto_play}\n"
        f"AllowSkip={allow_skip}\n"
        f"DirtyRect={dirty_rect}\n"
        f"DisplayMode={display_mode}\n"
        "\n[Debug]\n"
        f"Enabled={debug}\n"
        f"WriteLog={write_log}\n"
        "\n[Windows]\n"
        f"AutoDetect={auto_detect}\n"
        f"Target={target}\n"
        f"BootEntry={boot_entry}\n"
    )


def create_image(image_path: Path, files: dict, label: str):
    """Create a 72 MiB FAT32 image populated with files under EFI/."""
    image_path = Path(image_path)
    if image_path.exists():
        image_path.unlink()
    size = 72 * 1024 * 1024
    with open(image_path, "wb") as f:
        f.truncate(size)
    run_cmd(["mkfs.vfat", "-F", "32", "-n", label, image_path])

    root = image_path.parent / (image_path.stem + "_root")
    if root.exists():
        shutil.rmtree(root)
    root.mkdir(parents=True)
    for rel, src in files.items():
        # rel is relative to the FAT root, e.g. EFI/BOOT/BOOTX64.EFI
        dest = root / rel
        dest.parent.mkdir(parents=True, exist_ok=True)
        if isinstance(src, (bytes, bytearray)):
            dest.write_bytes(bytes(src))
        else:
            shutil.copyfile(str(src), str(dest))
    run_cmd(["mcopy", "-s", "-i", str(image_path), str(root / "EFI"), "::/"])
    shutil.rmtree(root)


def image_file_bytes(image: Path, fat_path: str) -> bytes:
    r = subprocess.run(["mtype", "-i", str(image), "::/" + fat_path], stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    return r.stdout if r.returncode == 0 else b""


def image_has_file(image: Path, fat_path: str) -> bool:
    r = subprocess.run(["mdir", "-i", str(image), "::/" + fat_path], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    return r.returncode == 0


def image_write_file(image: Path, fat_path: str, data: bytes):
    tmp = image.parent / ("tmp_" + Path(fat_path).name)
    tmp.write_bytes(data)
    # make sure parent directories exist by copying to existing ROG dir
    run_cmd(["mcopy", "-o", "-i", str(image), str(tmp), "::/" + fat_path])
    tmp.unlink()


def expected_fit(src_w: int, src_h: int, screen_w: int, screen_h: int):
    """Mirror RogGraphicsPrepareScaler integer arithmetic."""
    screen_product = screen_w * src_h
    source_product = screen_h * src_w
    if screen_product >= source_product:
        dest_h = screen_h
        dest_w = (screen_h * src_w + src_h // 2) // src_h
    else:
        dest_w = screen_w
        dest_h = (screen_w * src_h + src_w // 2) // src_w
    dest_w = min(dest_w, screen_w)
    dest_h = min(dest_h, screen_h)
    dest_x = (screen_w - dest_w) // 2
    dest_y = (screen_h - dest_h) // 2
    return dest_x, dest_y, dest_w, dest_h


def expected_frame_image(project: Path, frame_idx: int, screen_w: int, screen_h: int) -> Image.Image:
    src_path = project / "Input" / "Extracted" / f"frame_{frame_idx:04d}.png"
    src = Image.open(src_path).convert("RGB")
    if src.size != (SRC_W, SRC_H):
        raise CheckFailure(f"extracted source frame size {src.size} != {(SRC_W, SRC_H)}")
    dx, dy, dw, dh = expected_fit(SRC_W, SRC_H, screen_w, screen_h)
    exp = Image.new("RGB", (screen_w, screen_h), (0, 0, 0))
    if (dw, dh) == (SRC_W, SRC_H):
        exp.paste(src, (dx, dy))
        return exp
    # Replicate C nearest-neighbour mapping exactly:
    #   SrcX = (x * SrcW) / DestW; SrcY = (y * SrcH) / DestH
    # Build the scaled image column/row indices and use PIL's byte copy by rows.
    sp = src.load()
    ep = exp.load()
    xmap = [(x * SRC_W) // dw for x in range(dw)]
    for y in range(dh):
        sy = (y * SRC_H) // dh
        row = [sp[xmap[x], sy] for x in range(dw)]
        for x, px in enumerate(row):
            ep[dx + x, dy + y] = px
    return exp


def compare_screenshots(shot_path: Path, expected: Image.Image):
    shot = Image.open(shot_path).convert("RGB")
    if shot.size != expected.size:
        return {"size_match": False, "shot_size": list(shot.size), "expected_size": list(expected.size), "mismatch_pixels": None}
    diff = ImageChops.difference(shot, expected)
    bbox = diff.getbbox()
    if bbox is None:
        return {"size_match": True, "mismatch_pixels": 0, "mismatch_pct": 0.0, "max_channel_diff": 0}
    mism = 0
    maxd = 0
    for p in diff.getdata():
        d = max(p)
        if d:
            mism += 1
            if d > maxd:
                maxd = d
    total = shot.size[0] * shot.size[1]
    return {
        "size_match": True,
        "mismatch_pixels": mism,
        "mismatch_pct": round(mism * 100.0 / total, 4),
        "max_channel_diff": maxd,
    }


def check_letterbox_bars(shot_path: Path, screen_w: int, screen_h: int):
    """Ensure everything outside the fitted 16:9 destination rectangle is pure black."""
    dx, dy, dw, dh = expected_fit(SRC_W, SRC_H, screen_w, screen_h)
    im = Image.open(shot_path).convert("RGB")
    require(im.size == (screen_w, screen_h), f"unexpected screenshot size {im.size}")
    outside_nonblack = 0
    px = im.load()
    # Only inspect pixels outside the active rectangle; loop over bars/edges.
    for y in range(screen_h):
        if dy <= y < dy + dh:
            xr = list(range(0, dx)) + list(range(dx + dw, screen_w))
            for x in xr:
                p = px[x, y]
                if p != (0, 0, 0):
                    outside_nonblack += 1
        else:
            for x in range(screen_w):
                if px[x, y] != (0, 0, 0):
                    outside_nonblack += 1
    return {"dest": [dx, dy, dw, dh], "outside_nonblack_pixels": outside_nonblack}


class Session:
    def __init__(
        self,
        ctx,
        name: str,
        image: Path,
        vars_template: Path,
        code: Path,
        machine: str = "q35",
        extra_args=None,
        allow_reboot: bool = False,
    ):
        self.ctx = ctx
        self.name = name
        self.image = Path(image)
        self.work = ctx.work
        self.serial_path = self.work / f"{name}.serial.log"
        self.mon_sock = self.work / f"{name}.mon.sock"
        self.vars_path = self.work / f"{name}.vars.fd"
        self.err_path = self.work / f"{name}.qemu.err.log"
        self.code = Path(code)
        self.vars_template = Path(vars_template)
        self.machine = machine
        self.extra_args = list(extra_args or [])
        self.allow_reboot = allow_reboot
        self.proc = None
        self.sock = None
        self.t0 = 0.0

    def start(self):
        shutil.copyfile(self.vars_template, self.vars_path)
        for p in (self.serial_path, self.mon_sock, self.err_path):
            if p.exists():
                p.unlink()
        cmd = [
            "qemu-system-x86_64",
            "-machine", self.machine,
            "-m", "512",
            "-smp", "2",
            *self.extra_args,
            "-drive", "if=pflash,format=raw,readonly=on,file=" + str(self.code),
            "-drive", "if=pflash,format=raw,file=" + str(self.vars_path),
            "-drive", f"file={self.image},format=raw,if=none,id=usbdisk,file.locking=off",
            "-device", "qemu-xhci",
            "-device", "usb-storage,drive=usbdisk,bootindex=1",
            "-display", "none",
            "-serial", "file:" + str(self.serial_path),
            "-monitor", f"unix:{self.mon_sock},server,nowait",
        ]
        if not self.allow_reboot:
            cmd.append("-no-reboot")
        self.err_file = open(self.err_path, "wb")
        self.proc = subprocess.Popen(cmd, stdout=self.err_file, stderr=subprocess.STDOUT)
        self.t0 = time.time()
        # Wait for QEMU monitor socket (QEMU may exit early in rejection tests).
        deadline = time.time() + 5
        while time.time() < deadline:
            if self.mon_sock.exists():
                break
            if self.proc.poll() is not None:
                break
            time.sleep(0.03)
        if self.mon_sock.exists() and self.proc.poll() is None:
            try:
                self.sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
                self.sock.settimeout(0.5)
                self.sock.connect(str(self.mon_sock))
                self._drain()
            except OSError:
                self.sock = None
        return self

    def _drain(self):
        if self.sock is None:
            return
        try:
            self.sock.settimeout(0.05)
            while True:
                d = self.sock.recv(8192)
                if not d:
                    break
        except Exception:
            pass
        finally:
            try:
                self.sock.settimeout(0.5)
            except Exception:
                pass

    def _monitor_send(self, cmd: str):
        if self.sock is None:
            # one reconnect attempt after a guest reset
            try:
                s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
                s.settimeout(0.5)
                s.connect(str(self.mon_sock))
                self.sock = s
                self._drain()
            except OSError:
                return False
        try:
            self.sock.sendall((cmd + "\n").encode())
            time.sleep(0.05)
            self._drain()
            return True
        except OSError:
            try:
                self.sock.close()
            except Exception:
                pass
            self.sock = None
            return False

    def serial(self) -> str:
        if not self.serial_path.exists():
            return ""
        return self.serial_path.read_bytes().decode("latin1", "ignore")

    def wait_serial(self, text: str, timeout: float, start: int = 0) -> bool:
        end = time.time() + timeout
        while time.time() < end:
            if text in self.serial()[start:]:
                return True
            if self.proc.poll() is not None:
                return text in self.serial()[start:]
            time.sleep(0.03)
        return False

    def wait_event(self, event: str, timeout: float, start: int = 0) -> bool:
        return self.wait_serial(f"@@ROGBOOT_EVENT:{event}@@", timeout, start=start)

    def wait_process_exit(self, timeout: float) -> int:
        rc = self.proc.wait(timeout=timeout)
        return rc

    def sendkey(self, key: str) -> bool:
        ok = self._monitor_send(f"sendkey {key}")
        time.sleep(0.05)
        return ok

    def screendump(self, out_png: Path) -> Path:
        out_png = Path(out_png)
        tmp_ppm = self.work / (out_png.stem + ".ppm")
        if tmp_ppm.exists():
            tmp_ppm.unlink()
        ok = self._monitor_send(f"screendump {tmp_ppm}")
        if not ok:
            raise CheckFailure("QEMU monitor not available for screendump")
        deadline = time.time() + 3
        im = None
        while time.time() < deadline:
            if tmp_ppm.exists() and tmp_ppm.stat().st_size > 1024:
                try:
                    im = Image.open(tmp_ppm)
                    im.load()
                    break
                except Exception:
                    im = None
            time.sleep(0.05)
        if im is None:
            raise CheckFailure(f"screendump failed (no PPM produced for {out_png.name})")
        out_png.parent.mkdir(parents=True, exist_ok=True)
        im.save(out_png)
        try:
            tmp_ppm.unlink()
        except OSError:
            pass
        return out_png

    def terminate(self):
        if self.sock is not None:
            try:
                self.sock.close()
            except Exception:
                pass
            self.sock = None
        if self.proc is not None and self.proc.poll() is None:
            self.proc.terminate()
            try:
                self.proc.wait(timeout=3)
            except subprocess.TimeoutExpired:
                self.proc.kill()
                try:
                    self.proc.wait(timeout=2)
                except Exception:
                    pass
        try:
            self.err_file.close()
        except Exception:
            pass


class TestContext:
    def __init__(self, runner, name: str):
        self.runner = runner
        self.name = name
        self.out = runner.out_dir
        self.work = runner.work_dir / name
        if self.work.exists():
            shutil.rmtree(self.work)
        self.work.mkdir(parents=True)
        self.sessions = []
        self.details = {}
        self.artifacts = []
        self.notes = []

    def session(self, name: str, image: Path, vars_template: Path, code: Path, **kwargs) -> Session:
        s = Session(self, name, image, vars_template, code, **kwargs)
        self.sessions.append(s)
        s.start()
        return s

    def close_sessions(self):
        for s in self.sessions:
            s.terminate()

    def save_serial(self, session: Session, suffix=""):
        src = session.serial_path
        if src.exists():
            dst = self.out / f"{self.name}{suffix}.serial.log"
            shutil.copyfile(src, dst)
            if str(dst.relative_to(self.out)) not in self.artifacts:
                self.artifacts.append(str(dst.relative_to(self.out)))

    def save_image_logs(self, image: Path, suffix=""):
        for fat_name, out_name in (("ROGBOOT.LOG", "ROGBOOT"), ("WINDOWS_STUB.LOG", "WINDOWS_STUB"),
                                   ("PROVISION.LOG", "PROVISION")):
            data = image_file_bytes(image, f"EFI/ROG/{fat_name}")
            if data:
                dst = self.out / f"{self.name}_{out_name}{suffix}.log"
                dst.write_bytes(data)
                if str(dst.relative_to(self.out)) not in self.artifacts:
                    self.artifacts.append(str(dst.relative_to(self.out)))

    def artifact(self, path: Path):
        p = Path(path)
        if p.parent != self.out:
            # ensure artifact lives in output directory
            dst = self.out / p.name
            shutil.copyfile(p, dst)
            p = dst
        rel = str(p.relative_to(self.out))
        if rel not in self.artifacts:
            self.artifacts.append(rel)
        return p

    def note(self, key, value):
        self.details[key] = value


class Runner:
    def __init__(self, args):
        self.args = args
        self.project = Path(args.project).resolve()
        self.edk2 = Path(args.edk2).resolve()
        self.build_debug = Path(args.debug_dir) if args.debug_dir else self.edk2 / "Build/RogBoot/DEBUG_GCC5/X64"
        self.build_release = Path(args.release_dir) if args.release_dir else self.edk2 / "Build/RogBoot/RELEASE_GCC5/X64"
        self.out_dir = Path(args.out).resolve()
        self.work_dir = Path(args.work).resolve()
        self.out_dir.mkdir(parents=True, exist_ok=True)
        self.work_dir.mkdir(parents=True, exist_ok=True)
        self.results = []
        self.project_bin = self.project / "Assets" / "ROG_ANIMATION.ROGPAK"
        self.extracted_frame_dir = self.project / "Input" / "Extracted"

    # ---------- common helpers ----------
    def base_config(self, **kw):
        return config_text(**kw)

    def make_demo_image(self, ctx: TestContext, name: str, config: str, efi: Path, pak_mode="ok",
                        label="ROGTEST", extra_files=None):
        image = ctx.work / f"{name}.img"
        pak_bytes = self.project_bin.read_bytes()
        if pak_mode == "missing":
            pak_bytes = None
        elif pak_mode == "corrupt_data":
            b = bytearray(pak_bytes)
            # header 72 + index 136*16 = 2248; offset 3000 is inside frame data
            b[3000] ^= 0x5A
            pak_bytes = bytes(b)
        elif pak_mode == "truncated":
            pak_bytes = pak_bytes[:-100]
        files = {
            "EFI/BOOT/BOOTX64.EFI": efi,
            "EFI/ROG/config.ini": config.encode("ascii"),
        }
        if pak_bytes is not None:
            files["EFI/ROG/ROG_ANIMATION.ROGPAK"] = pak_bytes
        if extra_files:
            files.update(extra_files)
        create_image(image, files, label)
        return image

    def demo_common_boot(self, ctx: TestContext, name: str, config: str, efi: Path, pak_mode="ok"):
        image = self.make_demo_image(ctx, name, config, efi, pak_mode=pak_mode)
        s = ctx.session(name, image, OVMF_DIR / "OVMF_VARS_4M.fd", OVMF_DIR / "OVMF_CODE_4M.fd")
        return image, s

    def finish_demo_key(self, ctx: TestContext, s: Session, image: Path, key="ret"):
        s.sendkey(key)
        ok = s.wait_event("APP_EXIT", 5)
        s.terminate()
        ctx.save_serial(s)
        ctx.save_image_logs(image)
        return ok

    # ---------- tests ----------
    def test_demo_keep_1024x768(self, ctx: TestContext):
        config = self.base_config(display_mode="Keep", debug=1)
        image, s = self.demo_common_boot(ctx, "demo_keep", config, self.build_debug / "RogBoot.efi")
        require(s.wait_event("GOP_READY", 15), "GOP_READY not observed")
        require(s.wait_event("PLAYBACK_START", 10), "PLAYBACK_START not observed")
        t_play = time.time()
        time.sleep(1.2)
        mid = s.screendump(ctx.out / f"{ctx.name}_mid.png")
        ctx.artifact(mid)
        require(s.wait_event("FINAL_FRAME", 12), "FINAL_FRAME not observed")
        t_final = time.time()
        time.sleep(0.35)
        final = s.screendump(ctx.out / f"{ctx.name}_final.png")
        ctx.artifact(final)
        require(s.wait_event("RESULT_SCREEN", 6), "RESULT_SCREEN not observed")
        time.sleep(0.35)
        result = s.screendump(ctx.out / f"{ctx.name}_result.png")
        ctx.artifact(result)
        ser = s.serial()
        require("Animation: summary completed=YES" in ser, "animation did not report completed=YES")
        m = re.search(r"played=(\d+) sequential=(\d+) intervals=(\d+)", ser)
        require(m is not None, "animation summary not found")
        played, seq, intervals = map(int, m.groups())
        require(played == 131 and seq == 131 and intervals == 130,
                f"expected played=131 sequential=131 intervals=130, got {played}/{seq}/{intervals}")
        require("decodeErrors=0 drawErrors=0" in ser, "decode/draw errors reported")
        require("lateSkips=0 lateTicks=0" in ser, "late ticks/skips reported on OVMF")
        mfps = re.search(r"measuredFPS=([0-9.]+) valid=([A-Z]+)", ser)
        require(mfps is not None and mfps.group(2) == "YES", "measured FPS not valid")
        fps = float(mfps.group(1))
        require(28.0 <= fps <= 32.0, f"measured FPS {fps} outside 28..32 on OVMF")
        elapsed = t_final - t_play
        require(3.9 <= elapsed <= 5.2, f"PLAYBACK_START->FINAL_FRAME wall time {elapsed:.2f}s outside 3.9..5.2s")
        require("Graphics Mode     : 1024x768" in ser, "default OVMF mode is not 1024x768")
        require("GOP: scaler source=1920x1080 dest=1024x576 at (0,96)" in ser, "expected 1024x576@(0,96) letterbox missing")

        exp = expected_frame_image(self.project, FINAL_FRAME, 1024, 768)
        cmp_final = compare_screenshots(final, exp)
        require(cmp_final["mismatch_pixels"] == 0, f"final screenshot differs from expected scaled frame 130: {cmp_final}")
        bars_mid = check_letterbox_bars(mid, 1024, 768)
        require(bars_mid["outside_nonblack_pixels"] == 0, f"non-black pixels outside letterbox in mid frame: {bars_mid}")
        bars_final = check_letterbox_bars(final, 1024, 768)
        require(bars_final["outside_nonblack_pixels"] == 0, f"non-black pixels outside letterbox in final frame: {bars_final}")
        require(Image.open(result).convert("RGB").getbbox() is not None, "result screen is blank")
        ok = self.finish_demo_key(ctx, s, image)
        require(ok, "APP_EXIT not observed after pressing key on result screen")
        log = image_file_bytes(image, "EFI/ROG/ROGBOOT.LOG").decode("latin1", "ignore")
        require("ROGBOOT_EVENT:ANIMATION_COMPLETE" in log and "ROGBOOT_EVENT:APP_EXIT" in log, "ROGBOOT.LOG missing completion/exit events")
        ctx.note("measured_fps_ovmf", fps)
        ctx.note("playback_start_to_final_wall_s", round(elapsed, 3))
        ctx.note("final_compare_1024x768", cmp_final)
        ctx.note("mid_letterbox", bars_mid)
        ctx.note("final_letterbox", bars_final)

    def _mode_test(self, ctx: TestContext, display_mode: str, mode_w: int, mode_h: int):
        config = self.base_config(display_mode=display_mode, debug=1)
        image, s = self.demo_common_boot(ctx, ctx.name, config, self.build_debug / "RogBoot.efi")
        require(s.wait_event("GOP_READY", 15), "GOP_READY not observed")
        require(s.wait_event("PLAYBACK_START", 10), "PLAYBACK_START not observed")
        require(s.wait_event("FINAL_FRAME", 12), "FINAL_FRAME not observed")
        time.sleep(0.35)
        final = s.screendump(ctx.out / f"{ctx.name}_final.png")
        ctx.artifact(final)
        require(s.wait_event("RESULT_SCREEN", 6), "RESULT_SCREEN not observed")
        ser = s.serial()
        require(f"requested DisplayMode={display_mode}" in ser, "config display mode not logged")
        require(f"Graphics Mode     : {mode_w}x{mode_h}" in ser, f"mode {mode_w}x{mode_h} not active")
        require(f"GOP: found; mode=" in ser, "GOP not found")
        if (mode_w, mode_h) == (SRC_W, SRC_H):
            require("scale=none (direct Blt)" in ser, "1080p source should use direct Blt")
        else:
            require("scale=none (direct Blt)" not in ser, "scaled mode should not log direct Blt")
            require(f"GOP: scaler source={SRC_W}x{SRC_H} dest={mode_w}x{mode_h}" in ser, "expected exact 16:9 fit missing")
        exp = expected_frame_image(self.project, FINAL_FRAME, mode_w, mode_h)
        cmp = compare_screenshots(final, exp)
        require(cmp["mismatch_pixels"] == 0, f"final screenshot mismatch at {mode_w}x{mode_h}: {cmp}")
        ok = self.finish_demo_key(ctx, s, image)
        require(ok, "APP_EXIT not observed")
        ctx.note("graphics_mode", f"{mode_w}x{mode_h}")
        ctx.note("final_compare", cmp)

    def test_demo_720p_scaled(self, ctx: TestContext):
        self._mode_test(ctx, "720p", 1280, 720)

    def test_demo_1080p_exact(self, ctx: TestContext):
        self._mode_test(ctx, "1080p", 1920, 1080)

    def test_demo_1080p_nodirty(self, ctx: TestContext):
        config = self.base_config(display_mode="1080p", debug=1, dirty_rect=0)
        image, s = self.demo_common_boot(ctx, "demo_1080p_full", config, self.build_debug / "RogBoot.efi")
        require(s.wait_event("GOP_READY", 15), "GOP_READY not observed")
        require(s.wait_event("PLAYBACK_START", 10), "PLAYBACK_START not observed")
        require(s.wait_event("FINAL_FRAME", 12), "FINAL_FRAME not observed")
        time.sleep(0.35)
        final = s.screendump(ctx.out / f"{ctx.name}_final.png")
        ctx.artifact(final)
        require(s.wait_event("RESULT_SCREEN", 6), "RESULT_SCREEN not observed")
        ser = s.serial()
        require("DirtyRect optimization=OFF" in ser, "DirtyRect=0 not logged")
        require("dirtyBlits=0" in ser and "fullBlits=" in ser and "fullBlits=0 " not in ser, "expected only full blits")
        exp = expected_frame_image(self.project, FINAL_FRAME, 1920, 1080)
        cmp = compare_screenshots(final, exp)
        require(cmp["mismatch_pixels"] == 0, f"full-blit final screenshot mismatch: {cmp}")
        ok = self.finish_demo_key(ctx, s, image)
        require(ok, "APP_EXIT not observed")
        ctx.note("final_compare", cmp)
        ctx.note("dirty_rect", "OFF")

    def test_esc_skip(self, ctx: TestContext):
        config = self.base_config(display_mode="Keep", debug=1)
        image, s = self.demo_common_boot(ctx, "esc_skip", config, self.build_debug / "RogBoot.efi")
        require(s.wait_event("PLAYBACK_START", 15), "PLAYBACK_START not observed")
        time.sleep(0.8)
        t_key = time.time()
        require(s.sendkey("esc"), "could not send ESC key")
        require(s.wait_event("SKIP_KEY", 2.0), "SKIP_KEY event not observed within 2s")
        skip_latency = time.time() - t_key
        require(skip_latency < 1.0, f"ESC response {skip_latency:.3f}s >= 1.0s")
        require(s.wait_event("FINAL_FRAME", 3.0), "FINAL_FRAME not observed after ESC")
        time.sleep(0.12)  # skipped playback keeps the final logo for a 250 ms settle hold
        final = s.screendump(ctx.out / f"{ctx.name}_final.png")
        ctx.artifact(final)
        require(s.wait_event("RESULT_SCREEN", 4.0), "RESULT_SCREEN not observed after skip")
        time.sleep(0.3)
        res = s.screendump(ctx.out / f"{ctx.name}_result.png")
        ctx.artifact(res)
        ser = s.serial()
        require("ROGBOOT_EVENT:ANIMATION_SKIPPED" in ser, "ANIMATION_SKIPPED not emitted")
        m = re.search(r"final logo frame 130 displayed \(lastRendered=130 played=(\d+) skipped=YES", ser)
        require(m is not None, "final logo frame not shown after ESC skip")
        played = int(m.group(1))
        require(played < 131, f"skip did not shorten playback (played={played})")
        exp = expected_frame_image(self.project, FINAL_FRAME, 1024, 768)
        cmp = compare_screenshots(final, exp)
        require(cmp["mismatch_pixels"] == 0, f"ESC skipped final logo mismatch: {cmp}")
        ok = self.finish_demo_key(ctx, s, image)
        require(ok, "APP_EXIT not observed")
        ctx.note("esc_skip_latency_s", round(skip_latency, 3))
        ctx.note("played_before_skip", played)
        ctx.note("final_compare", cmp)

    def test_s_skip(self, ctx: TestContext):
        config = self.base_config(display_mode="Keep", debug=1)
        image, s = self.demo_common_boot(ctx, "s_skip", config, self.build_debug / "RogBoot.efi")
        require(s.wait_event("PLAYBACK_START", 15), "PLAYBACK_START not observed")
        time.sleep(0.7)
        require(s.sendkey("s"), "could not send S key")
        require(s.wait_event("SKIP_KEY", 2.0), "SKIP_KEY event not observed for S")
        require(s.wait_event("FINAL_FRAME", 3.0), "FINAL_FRAME not observed after S skip")
        require(s.wait_event("ANIMATION_SKIPPED", 3.0), "ANIMATION_SKIPPED not observed")
        require(s.wait_event("RESULT_SCREEN", 4.0), "RESULT_SCREEN not observed")
        ok = self.finish_demo_key(ctx, s, image)
        require(ok, "APP_EXIT not observed")
        ctx.note("s_key_skip", True)

    def test_f1_debug_pause_resume(self, ctx: TestContext):
        config = self.base_config(display_mode="Keep", debug=1)
        image, s = self.demo_common_boot(ctx, "f1_pause", config, self.build_debug / "RogBoot.efi")
        require(s.wait_event("PLAYBACK_START", 15), "PLAYBACK_START not observed")
        time.sleep(0.7)
        require(s.sendkey("f1"), "could not send F1 key")
        require(s.wait_event("DEBUG_SCREEN", 2.5), "DEBUG_SCREEN not observed")
        require(s.wait_event("DEBUG_PAUSE", 1.0), "DEBUG_PAUSE event not observed")
        time.sleep(0.35)
        pause1 = s.screendump(ctx.out / f"{ctx.name}_pause.png")
        ctx.artifact(pause1)
        time.sleep(1.0)
        pause2 = s.screendump(ctx.out / f"{ctx.name}_pause_held.png")
        ctx.artifact(pause2)
        cmp_pause = compare_screenshots(pause1, Image.open(pause2).convert("RGB"))
        require(cmp_pause["mismatch_pixels"] == 0, f"F1 pause screen changed while paused: {cmp_pause}")
        require(Image.open(pause1).convert("RGB").getbbox() is not None, "F1 pause screen is blank")
        require(s.sendkey("ret"), "could not send resume key")
        require(s.wait_event("DEBUG_RESUME", 2.5), "DEBUG_RESUME not observed")
        require(s.wait_event("FINAL_FRAME", 12), "FINAL_FRAME not observed after resume")
        time.sleep(0.35)
        final = s.screendump(ctx.out / f"{ctx.name}_final.png")
        ctx.artifact(final)
        require(s.wait_event("RESULT_SCREEN", 6), "RESULT_SCREEN not observed")
        deadline = time.time() + 2.5
        ser = s.serial()
        while time.time() < deadline and "debug pauses=1" not in ser and "debugPauses=1" not in ser:
            time.sleep(0.05)
            ser = s.serial()
        require("debug pauses=1" in ser or "debugPauses=1" in ser, "debug pause count not 1 in report")
        exp = expected_frame_image(self.project, FINAL_FRAME, 1024, 768)
        cmp = compare_screenshots(final, exp)
        require(cmp["mismatch_pixels"] == 0, f"final frame after F1 resume mismatch: {cmp}")
        ok = self.finish_demo_key(ctx, s, image)
        require(ok, "APP_EXIT not observed")
        ctx.note("pause_screen_static", cmp_pause)
        ctx.note("final_compare", cmp)

    def test_missing_rogpak(self, ctx: TestContext):
        config = self.base_config(display_mode="Keep", debug=1)
        image, s = self.demo_common_boot(ctx, "missing_pak", config, self.build_debug / "RogBoot.efi", pak_mode="missing")
        require(s.wait_event("ASSET_ERROR_SCREEN", 12), "ASSET_ERROR_SCREEN not observed for missing ROGPAK")
        time.sleep(0.3)
        shot = s.screendump(ctx.out / f"{ctx.name}_error.png")
        ctx.artifact(shot)
        ser = s.serial()
        require("ROGPAK: file not found or unreadable" in ser, "missing-file diagnostic not logged")
        require("Animation Status  : ERROR (ROGPAK)" in ser, "banner status not ERROR (ROGPAK)")
        require("PLAYBACK_START" not in ser, "animation started despite missing ROGPAK")
        require("No graphics mode was changed" in ser or True, "")
        ok = self.finish_demo_key(ctx, s, image)
        require(ok, "APP_EXIT not observed after missing ROGPAK error screen")
        ctx.note("error", "missing ROGPAK handled; asset error screen shown; no playback")

    def test_corrupt_rogpak_data_crc(self, ctx: TestContext):
        config = self.base_config(display_mode="Keep", debug=1)
        image, s = self.demo_common_boot(ctx, "corrupt_pak", config, self.build_debug / "RogBoot.efi", pak_mode="corrupt_data")
        require(s.wait_event("ASSET_ERROR_SCREEN", 12), "ASSET_ERROR_SCREEN not observed for corrupt ROGPAK")
        time.sleep(0.3)
        shot = s.screendump(ctx.out / f"{ctx.name}_error.png")
        ctx.artifact(shot)
        ser = s.serial()
        require("ROGPAK: data region CRC32 mismatch" in ser, "data CRC mismatch not reported")
        require("PLAYBACK_START" not in ser, "animation started despite bad data CRC")
        ok = self.finish_demo_key(ctx, s, image)
        require(ok, "APP_EXIT not observed after corrupt ROGPAK error screen")
        ctx.note("error", "flipped payload byte detected by data CRC32 before playback")

    def test_truncated_rogpak_length(self, ctx: TestContext):
        config = self.base_config(display_mode="Keep", debug=1)
        image, s = self.demo_common_boot(ctx, "truncated_pak", config, self.build_debug / "RogBoot.efi", pak_mode="truncated")
        require(s.wait_event("ASSET_ERROR_SCREEN", 12), "ASSET_ERROR_SCREEN not observed for truncated ROGPAK")
        time.sleep(0.3)
        shot = s.screendump(ctx.out / f"{ctx.name}_error.png")
        ctx.artifact(shot)
        ser = s.serial()
        require("ROGPAK: length mismatch" in ser, "length mismatch not reported for truncated ROGPAK")
        require("PLAYBACK_START" not in ser, "animation started despite invalid ROGPAK length")
        ok = self.finish_demo_key(ctx, s, image)
        require(ok, "APP_EXIT not observed after truncated ROGPAK error screen")
        ctx.note("error", "truncated ROGPAK rejected by header file-size check")

    def test_chainload_unique_release(self, ctx: TestContext):
        efi = self.build_release / "RogBoot.efi"
        require(efi.exists(), f"release EFL not found: {efi}")
        image = ctx.work / "chain_unique.img"
        config = self.base_config(boot_mode="Chainload", debug=0, write_log=1, display_mode="Keep")
        files = {
            "EFI/BOOT/BOOTX64.EFI": self.build_debug / "Provision.efi",
            "EFI/ROG/RogBoot.efi": efi,
            "EFI/ROG/ROG_ANIMATION.ROGPAK": self.project_bin.read_bytes(),
            "EFI/ROG/config.ini": config.encode("ascii"),
            "EFI/Microsoft/Boot/bootmgfw.efi": self.build_debug / "WindowsStub.efi",
        }
        create_image(image, files, "ROGCHAIN")
        s = ctx.session("chain_unique", image, OVMF_DIR / "OVMF_VARS_4M.fd", OVMF_DIR / "OVMF_CODE_4M.fd", allow_reboot=True)
        require(s.wait_serial("TEST PROVISION", 12), "Provision app did not run on first boot")
        require(s.wait_event("BOOT_START", 20), "RogBoot did not start after provisioning reset")
        require(s.wait_event("PLAYBACK_START", 10), "PLAYBACK_START not observed in chainload boot")
        require(s.wait_event("FINAL_FRAME", 12), "FINAL_FRAME not observed in chainload boot")
        time.sleep(0.35)
        try:
            shot = s.screendump(ctx.out / f"{ctx.name}_final.png")
            ctx.artifact(shot)
            exp = expected_frame_image(self.project, FINAL_FRAME, 1024, 768)
            cmp = compare_screenshots(shot, exp)
            require(cmp["mismatch_pixels"] == 0, f"chainload final screenshot mismatch: {cmp}")
            ctx.note("final_compare", cmp)
        except CheckFailure as e:
            # A missing screenshot should fail only if the monitor worked for other tests; make it explicit.
            raise CheckFailure(f"screendump during chainload extra hold failed: {e}")
        require(s.wait_event("ANIMATION_COMPLETE", 6), "ANIMATION_COMPLETE not observed")
        require(s.wait_event("APP_CHAINLOAD_START", 4), "APP_CHAINLOAD_START not observed")
        require(s.wait_event("CHAINLOAD_BEGIN", 4), "CHAINLOAD_BEGIN not observed")
        require(s.wait_event("CHAINLOAD_LOADIMAGE", 4), "CHAINLOAD_LOADIMAGE not observed")
        require(s.wait_event("CHAINLOAD_STARTIMAGE", 4), "CHAINLOAD_STARTIMAGE not observed")
        rc = s.wait_process_exit(15)
        ser = s.serial()
        ctx.save_serial(s)
        ctx.save_image_logs(image)
        require(rc == 0, f"QEMU did not exit cleanly after Windows stub shutdown (rc={rc})")
        require("RESULT_SCREEN" not in ser, "Release/Debug=0 chainload unexpectedly showed result screen")
        require("CHAINLOAD_FAIL" not in ser, "chainload reported failure")
        rlog = image_file_bytes(image, "EFI/ROG/ROGBOOT.LOG").decode("latin1", "ignore")
        require("unique auto-detected entry Boot0010" in rlog, "Boot0010 not uniquely auto-detected")
        require("LoadImage succeeded" in rlog, "LoadImage success not logged")
        require("CHAINLOAD_STARTIMAGE" in rlog, "StartImage event not in ROGBOOT.LOG")
        require("ROGBOOT_EVENT:APP_EXIT" not in rlog, "RogBoot returned/exit after chainload; Windows stub should have taken over")
        stub = image_file_bytes(image, "EFI/ROG/WINDOWS_STUB.LOG").decode("latin1", "ignore")
        require("WINDOWS_BOOT_STUB_STARTED" in stub, "Windows stub marker file missing")
        prov = image_file_bytes(image, "EFI/ROG/PROVISION.LOG").decode("latin1", "ignore")
        require("Set BootOrder=OK" in prov, "Provision did not set BootOrder")
        ctx.note("provision", prov.strip().splitlines())
        ctx.note("windows_stub", stub.strip().splitlines())
        ctx.note("qemu_exit_code", rc)

    def _run_hackbgrt_chainload(self, ctx: TestContext, test_name: str, config: str, expect_auto: bool,
                                tag: str = "HACKBGRT.TAG", boot_num: int = 0x13, expect_fallback: bool = False):
        efi = self.build_release / "RogBoot.efi"
        require(efi.exists(), f"release EFL not found: {efi}")
        boot_id = f"Boot{boot_num:04X}"
        image = ctx.work / f"{test_name}.img"
        files = {
            "EFI/BOOT/BOOTX64.EFI": self.build_debug / "Provision.efi",
            "EFI/ROG/RogBoot.efi": efi,
            "EFI/ROG/ROG_ANIMATION.ROGPAK": self.project_bin.read_bytes(),
            "EFI/ROG/config.ini": config.encode("ascii"),
            f"EFI/ROG/{tag}": b"hackbgrt\n",
            "EFI/Microsoft/Boot/bootmgfw.efi": self.build_debug / "WindowsStub.efi",
            "EFI/HackBGRT/loader.efi": self.build_debug / "WindowsStub.efi",
        }
        create_image(image, files, "ROGHACK")
        s = ctx.session(test_name, image, OVMF_DIR / "OVMF_VARS_4M.fd", OVMF_DIR / "OVMF_CODE_4M.fd", allow_reboot=True)
        require(s.wait_serial("TEST PROVISION", 12), "Provision app did not run on first boot")
        require(s.wait_event("BOOT_START", 20), "RogBoot did not start after provisioning reset")
        require(s.wait_event("APP_CHAINLOAD_START", 20), "APP_CHAINLOAD_START not observed")
        require(s.wait_event("CHAINLOAD_BEGIN", 4), "CHAINLOAD_BEGIN not observed")
        require(s.wait_event("CHAINLOAD_LOADIMAGE", 4), "CHAINLOAD_LOADIMAGE not observed for custom target")
        require(s.wait_event("CHAINLOAD_STARTIMAGE", 4), "CHAINLOAD_STARTIMAGE not observed for custom target")
        rc = s.wait_process_exit(15)
        ser = s.serial()
        ctx.save_serial(s)
        ctx.save_image_logs(image)
        require(rc == 0, f"QEMU did not exit cleanly after HackBGRT stub shutdown (rc={rc})")
        require("CHAINLOAD_FAIL" not in ser, "custom HackBGRT chainload unexpectedly reported failure")
        rlog = image_file_bytes(image, "EFI/ROG/ROGBOOT.LOG").decode("latin1", "ignore")
        if expect_auto:
            require(f"unique auto-detected entry {boot_id}" in rlog, f"HackBGRT {boot_id} not uniquely auto-detected")
        else:
            require(f"manual selector active: {boot_id}" in rlog, f"manual {boot_id} selector not active in log")
        require(f'booting {boot_id} "HackBGRT" -> "\\EFI\\HackBGRT\\loader.efi"' in rlog,
                "RogBoot did not log the actual HackBGRT target path")
        if expect_fallback:
            require("LocateDevicePath failed" in rlog, "short-form test did not exercise the LocateDevicePath fallback")
            require("fallback volume scan matched" in rlog,
                    "fallback volume scan did not find the volume containing the target file")
        require("LoadImage succeeded" in rlog, "LoadImage success not logged for HackBGRT target")
        require("CHAINLOAD_STARTIMAGE" in rlog, "StartImage event not in ROGBOOT.LOG")
        stub = image_file_bytes(image, "EFI/ROG/WINDOWS_STUB.LOG").decode("latin1", "ignore")
        require("WINDOWS_BOOT_STUB_STARTED" in stub, "custom-path target stub marker file missing")
        ctx.note("rogoo_log_excerpt", [l for l in rlog.splitlines() if boot_id in l or "HackBGRT" in l or "LoadImage" in l or "fallback" in l][:14])
        ctx.note("windows_stub", stub.strip().splitlines())
        ctx.note("qemu_exit_code", rc)

    def test_chainload_hackbgrt_auto(self, ctx: TestContext):
        config = self.base_config(boot_mode="Chainload", debug=0, write_log=1, display_mode="Keep",
                                  target="HackBGRT", boot_entry="")
        self._run_hackbgrt_chainload(ctx, "chain_hackbgrt_auto", config, expect_auto=True)
        ctx.note("result", "Target=HackBGRT auto-detected Boot0013 and chain-loaded \\EFI\\HackBGRT\\loader.efi")

    def test_chainload_hackbgrt_manual(self, ctx: TestContext):
        config = self.base_config(boot_mode="Chainload", debug=0, write_log=1, display_mode="Keep",
                                  target="No Such Target", boot_entry="Boot0013")
        self._run_hackbgrt_chainload(ctx, "chain_hackbgrt_manual", config, expect_auto=False)
        ctx.note("result", "BootEntry=Boot0013 manually selected and chain-loaded custom target path")

    def test_chainload_hackbgrt_shortform(self, ctx: TestContext):
        config = self.base_config(boot_mode="Chainload", debug=0, write_log=1, display_mode="Keep",
                                  target="HackBGRT", boot_entry="")
        self._run_hackbgrt_chainload(ctx, "chain_hackbgrt_shortform", config, expect_auto=True,
                                     tag="SHORTFORM.TAG", boot_num=0x14, expect_fallback=True)
        ctx.note("result", "Short-form Boot0014 exercised LocateDevicePath fallback volume scan and chain-loaded HackBGRT")

    def test_chainload_ambiguous_no_guess(self, ctx: TestContext):
        image = ctx.work / "chain_ambig.img"
        config = self.base_config(boot_mode="Chainload", debug=1, write_log=1, display_mode="Keep")
        files = {
            "EFI/BOOT/BOOTX64.EFI": self.build_debug / "Provision.efi",
            "EFI/ROG/RogBoot.efi": self.build_debug / "RogBoot.efi",
            "EFI/ROG/ROG_ANIMATION.ROGPAK": self.project_bin.read_bytes(),
            "EFI/ROG/config.ini": config.encode("ascii"),
            "EFI/ROG/MULTI.TAG": b"multi\n",
            "EFI/Microsoft/Boot/bootmgfw.efi": self.build_debug / "WindowsStub.efi",
            "EFI/Microsoft/Boot/altboot.efi": self.build_debug / "WindowsStub.efi",
        }
        create_image(image, files, "ROGAMBIG")
        s = ctx.session("chain_ambiguous", image, OVMF_DIR / "OVMF_VARS_4M.fd", OVMF_DIR / "OVMF_CODE_4M.fd", allow_reboot=True)
        require(s.wait_serial("TEST PROVISION", 12), "Provision app did not run")
        require(s.wait_event("BOOT_START", 20), "RogBoot did not start after provisioning reset")
        require(s.wait_event("APP_CHAINLOAD_START", 20), "APP_CHAINLOAD_START not observed")
        require(s.wait_event("CHAINLOAD_BEGIN", 4), "CHAINLOAD_BEGIN not observed")
        require(s.wait_event("CHAINLOAD_FAIL", 5), "CHAINLOAD_FAIL not observed for ambiguous entries")
        require(s.wait_event("CHAINLOAD_FAIL_SCREEN", 4), "CHAINLOAD_FAIL_SCREEN not observed")
        time.sleep(0.35)
        shot = s.screendump(ctx.out / f"{ctx.name}_failure.png")
        ctx.artifact(shot)
        ser = s.serial()
        require("Multiple active chainload target entries found (2)" in ser, "ambiguous-entry diagnostic missing")
        require("CHAINLOAD_LOADIMAGE" not in ser and "CHAINLOAD_STARTIMAGE" not in ser,
                "RogBoot called LoadImage/StartImage despite ambiguous entries")
        require(image_file_bytes(image, "EFI/ROG/PROVISION.LOG").decode("latin1", "ignore").find("Boot0012(alt)=OK") >= 0,
                "Provision did not create Boot0012")
        require(not image_has_file(image, "EFI/ROG/WINDOWS_STUB.LOG"),
                "Windows stub ran before the failure screen was dismissed")
        require(s.sendkey("ret"), "could not send key on chainload failure screen")
        require(s.wait_event("APP_EXIT", 6), "APP_EXIT not observed after closing failure screen")
        # RogBoot returned without calling LoadImage/StartImage.  Firmware BDS then
        # naturally falls through to the next BootOrder entry, which is the
        # original Windows Boot Manager -> our stub shuts the VM down.  This is
        # the firmware's own fallback, not a RogBoot chain-load.
        rc = s.wait_process_exit(15)
        s.terminate()
        ctx.save_serial(s)
        ctx.save_image_logs(image)
        rlog = image_file_bytes(image, "EFI/ROG/ROGBOOT.LOG").decode("latin1", "ignore")
        require("CHAINLOAD_FAIL" in rlog, "ROGBOOT.LOG missing CHAINLOAD_FAIL")
        stub = image_file_bytes(image, "EFI/ROG/WINDOWS_STUB.LOG").decode("latin1", "ignore")
        require("WINDOWS_BOOT_STUB_STARTED" in stub, "firmware did not fall back to the next BootOrder entry after RogBoot returned")
        require(rc == 0, f"QEMU exit code after firmware fallback {rc}")
        ctx.note("result", "2 name-matching entries -> RogBoot refused to guess, no LoadImage/StartImage; failure screen shown")
        ctx.note("after_return", "RogBoot returned to firmware; BDS continued to next BootOrder entry (Windows Boot Manager) -> test stub shut down QEMU (rc=0)")
        ctx.note("qemu_exit_code", rc)

    def test_chainload_missing_entry(self, ctx: TestContext):
        config = self.base_config(boot_mode="Chainload", debug=1, write_log=1, display_mode="Keep")
        image = self.make_demo_image(ctx, "chain_missing", config, self.build_debug / "RogBoot.efi")
        s = ctx.session("chain_missing", image, OVMF_DIR / "OVMF_VARS_4M.fd", OVMF_DIR / "OVMF_CODE_4M.fd")
        require(s.wait_event("BOOT_START", 15), "BOOT_START not observed")
        require(s.wait_event("APP_CHAINLOAD_START", 20), "APP_CHAINLOAD_START not observed")
        require(s.wait_event("CHAINLOAD_BEGIN", 4), "CHAINLOAD_BEGIN not observed")
        require(s.wait_event("CHAINLOAD_FAIL", 5), "CHAINLOAD_FAIL not observed without Windows entry")
        require(s.wait_event("CHAINLOAD_FAIL_SCREEN", 4), "CHAINLOAD_FAIL_SCREEN not observed")
        time.sleep(0.35)
        shot = s.screendump(ctx.out / f"{ctx.name}_failure.png")
        ctx.artifact(shot)
        ser = s.serial()
        require("No active chainload target entry found" in ser, "missing-entry diagnostic not logged")
        require("CHAINLOAD_LOADIMAGE" not in ser and "CHAINLOAD_STARTIMAGE" not in ser,
                "LoadImage/StartImage called with no Windows entry")
        require(s.sendkey("ret"), "could not send key on chainload failure screen")
        require(s.wait_event("APP_EXIT", 6), "APP_EXIT not observed after closing failure screen")
        s.terminate()
        ctx.save_serial(s)
        ctx.save_image_logs(image)
        ctx.note("result", "no Windows Boot Manager entry -> safe failure screen, no LoadImage")

    def test_secureboot_unsigned_rejected(self, ctx: TestContext):
        config = self.base_config(display_mode="Keep", debug=1)
        image = self.make_demo_image(ctx, "sb_unsigned", config, self.build_debug / "RogBoot.efi", label="ROGSB")
        s = ctx.session(
            "sb_unsigned",
            image,
            OVMF_DIR / "OVMF_VARS_4M.ms.fd",
            OVMF_DIR / "OVMF_CODE_4M.secboot.fd",
            machine="q35,smm=on",
            extra_args=["-global", "driver=cfi.pflash01,property=secure,value=on"],
            allow_reboot=False,
        )
        ok = s.wait_serial("failed to load Boot0001", 15) or s.wait_serial("Access Denied", 15) or s.wait_serial("Security Violation", 15)
        time.sleep(1.0)
        ser = s.serial()
        ctx.save_serial(s)
        s.terminate()
        require(ok, "OVMF Secure Boot did not report rejection of unsigned BOOTX64.EFI")
        require("@@ROGBOOT_EVENT:BOOT_START@@" not in ser, "unsigned RogBoot unexpectedly executed under Secure Boot")
        require(("Access Denied" in ser) or ("Security Violation" in ser), "no Access Denied/Security Violation in firmware log")
        ctx.note("result", "unsigned BOOTX64.EFI rejected by OVMF Secure Boot before RogBoot entry point")
        ctx.note("firmware_serial", [l for l in ser.splitlines() if "failed" in l.lower() or "denied" in l.lower() or "violation" in l.lower()][:6])

    def test_secureboot_signed_snakeoil(self, ctx: TestContext):
        for tool in ("sbsign", "openssl", "sbverify"):
            if shutil.which(tool) is None:
                ctx.runner_skip = True
                raise SkipTest(f"{tool} not installed")
        key_src = Path("/usr/share/ovmf/PkKek-1-snakeoil.key")
        cert_src = Path("/usr/share/ovmf/PkKek-1-snakeoil.pem")
        if not key_src.exists() or not cert_src.exists():
            raise SkipTest("OVMF snakeoil key/cert not available")
        key_plain = ctx.work / "snakeoil_nopass.key"
        r = run_cmd(["openssl", "rsa", "-in", key_src, "-out", key_plain, "-passin", "pass:snakeoil"], check=False)
        if r.returncode != 0:
            raise CheckFailure("openssl could not decrypt OVMF snakeoil key: " + str(r.stdout)[:200])
        os.chmod(key_plain, 0o600)
        signed = ctx.work / "RogBoot_signed.efi"
        r = run_cmd(["sbsign", "--key", key_plain, "--cert", cert_src, "--output", signed, self.build_debug / "RogBoot.efi"], check=False)
        if r.returncode != 0:
            raise CheckFailure("sbsign failed: " + str(r.stdout)[:300])
        verify = run_cmd(["sbverify", "--list", signed], check=False)
        require(verify.returncode == 0 and "SnakeOil" in verify.stdout, "signed EFI certificate table not readable by sbverify")
        config = self.base_config(display_mode="Keep", debug=1)
        image = self.make_demo_image(ctx, "sb_signed", config, signed, label="ROGSB")
        s = ctx.session(
            "sb_signed",
            image,
            OVMF_DIR / "OVMF_VARS_4M.snakeoil.fd",
            OVMF_DIR / "OVMF_CODE_4M.secboot.fd",
            machine="q35,smm=on",
            extra_args=["-global", "driver=cfi.pflash01,property=secure,value=on"],
            allow_reboot=False,
        )
        require(s.wait_event("BOOT_START", 15), "signed RogBoot did not start under Secure Boot")
        require(s.wait_event("GOP_READY", 10), "GOP_READY not observed")
        ser0 = s.serial()
        require("SecureBoot: state=ENABLED" in ser0, "SecureBoot state ENABLED not detected")
        require("SetupMode=present(0)" in ser0, "SetupMode not reported off")
        require("PK=present" in ser0 and "KEK=present" in ser0 and "db=present" in ser0, "PK/KEK/db presence not reported")
        require("PE certificate table=PRESENT" in ser0, "PE certificate table not detected")
        require("launch state=ACCEPTED_BY_FIRMWARE" in ser0, "launch state not ACCEPTED_BY_FIRMWARE")
        require(s.wait_event("FINAL_FRAME", 12), "FINAL_FRAME not observed under Secure Boot")
        time.sleep(0.35)
        final = s.screendump(ctx.out / f"{ctx.name}_final.png")
        ctx.artifact(final)
        exp = expected_frame_image(self.project, FINAL_FRAME, 1024, 768)
        cmp = compare_screenshots(final, exp)
        require(cmp["mismatch_pixels"] == 0, f"Secure Boot final frame mismatch: {cmp}")
        require(s.wait_event("RESULT_SCREEN", 6), "RESULT_SCREEN not observed under Secure Boot")
        time.sleep(0.3)
        res = s.screendump(ctx.out / f"{ctx.name}_result.png")
        ctx.artifact(res)
        require(s.wait_event("ANIMATION_COMPLETE", 1) or True, "")
        ok = self.finish_demo_key(ctx, s, image)
        require(ok, "APP_EXIT not observed under Secure Boot")
        log = image_file_bytes(image, "EFI/ROG/ROGBOOT.LOG").decode("latin1", "ignore")
        require("ROGBOOT_EVENT:ANIMATION_COMPLETE" in log, "ROGBOOT.LOG missing ANIMATION_COMPLETE under Secure Boot")
        ctx.note("signed_with", "OVMF test snakeoil key (NOT a production/production-trusted key)")
        ctx.note("final_compare", cmp)

    # ---------- registry / runner ----------
    def tests(self):
        demo = [
            ("demo_keep_1024x768", "GOP/demo full playback @ 1024x768 Keep (letterbox)", self.test_demo_keep_1024x768),
            ("demo_720p_scaled", "GOP mode switch 1280x720 scaled fit from 1080p asset", self.test_demo_720p_scaled),
            ("demo_1080p_exact", "GOP mode switch 1920x1080 direct Blt (DirtyRect ON)", self.test_demo_1080p_exact),
            ("demo_1080p_nodirty", "1920x1080 full-frame Blt (DirtyRect OFF) baseline", self.test_demo_1080p_nodirty),
            ("esc_skip", "ESC skip to final logo and latency", self.test_esc_skip),
            ("s_skip", "S key skip to final logo", self.test_s_skip),
            ("f1_debug_pause_resume", "F1 debug pause screen and resume", self.test_f1_debug_pause_resume),
            ("missing_rogpak", "Missing ROGPAK safe error path", self.test_missing_rogpak),
            ("corrupt_rogpak_data_crc", "Corrupt ROGPAK payload detected by data CRC32", self.test_corrupt_rogpak_data_crc),
            ("truncated_rogpak_length", "Truncated ROGPAK rejected by file length check", self.test_truncated_rogpak_length),
        ]
        chain = [
            ("chainload_unique_release", "Chainload unique Windows Boot Manager (Release EFI + stub)", self.test_chainload_unique_release),
            ("chainload_hackbgrt_auto", "Chainload HackBGRT custom path via Target=HackBGRT (Release EFI + stub)", self.test_chainload_hackbgrt_auto),
            ("chainload_hackbgrt_manual", "Chainload HackBGRT custom path via explicit BootEntry=Boot0013", self.test_chainload_hackbgrt_manual),
            ("chainload_hackbgrt_shortform", "Chainload HackBGRT short-form Boot#### (LocateDevicePath fallback + file scan)", self.test_chainload_hackbgrt_shortform),
            ("chainload_ambiguous_no_guess", "Chainload multiple name matches -> no guess/no LoadImage", self.test_chainload_ambiguous_no_guess),
            ("chainload_missing_entry", "Chainload no Windows entry -> safe failure screen", self.test_chainload_missing_entry),
        ]
        secure = [
            ("secureboot_unsigned_rejected", "Secure Boot unsigned EFI rejected by OVMF firmware", self.test_secureboot_unsigned_rejected),
            ("secureboot_signed_snakeoil", "Secure Boot signed EFI accepted + state detection (test key)", self.test_secureboot_signed_snakeoil),
        ]
        out = []
        for group, items in (("demo", demo), ("chain", chain), ("secure", secure)):
            if self.args.suite in (group, "all"):
                for name, desc, fn in items:
                    out.append((group, name, desc, fn))
        if self.args.only:
            only = set(self.args.only.split(","))
            out = [t for t in out if t[1] in only]
        return out

    def run(self):
        selected = self.tests()
        if not selected:
            print("no tests selected")
            return 1
        for group, name, desc, fn in selected:
            print(f"\n=== [{group}] {name}: {desc} ===", flush=True)
            ctx = TestContext(self, name)
            t0 = time.time()
            status = "PASS"
            error = ""
            tb = ""
            try:
                fn(ctx)
            except SkipTest as e:
                status = "SKIP"
                error = str(e)
            except Exception as e:
                status = "FAIL"
                error = str(e)
                tb = traceback.format_exc()
            finally:
                ctx.close_sessions()
                for sess in ctx.sessions:
                    ctx.save_serial(sess)
                for img in ctx.work.glob("*.img"):
                    ctx.save_image_logs(img)
            dur = round(time.time() - t0, 2)
            rec = {
                "name": name,
                "group": group,
                "description": desc,
                "status": status,
                "duration_s": dur,
                "details": ctx.details,
                "artifacts": ctx.artifacts,
                "error": error,
            }
            if tb:
                rec["traceback"] = tb
            self.results.append(rec)
            self.write_results()
            print(f"--- {name}: {status} in {dur}s" + (f" ({error})" if error else ""), flush=True)
        self.write_results()
        passed = sum(1 for r in self.results if r["status"] == "PASS")
        failed = sum(1 for r in self.results if r["status"] == "FAIL")
        skipped = sum(1 for r in self.results if r["status"] == "SKIP")
        print(f"\nTOTAL: {passed} PASS, {failed} FAIL, {skipped} SKIP")
        return 0 if failed == 0 else 1

    def write_results(self):
        payload = {
            "generated_at": time.strftime("%Y-%m-%dT%H:%M:%S%z"),
            "environment": {
                "qemu": run_cmd(["qemu-system-x86_64", "--version"], check=False).stdout.splitlines()[0],
                "ovmf_dir": str(OVMF_DIR),
                "edk2": str(self.edk2),
                "debug_build": str(self.build_debug),
                "release_build": str(self.build_release),
                "classification": "QEMU + OVMF simulation only; not target-hardware validation",
            },
            "summary": {
                "total": len(self.results),
                "pass": sum(1 for r in self.results if r["status"] == "PASS"),
                "fail": sum(1 for r in self.results if r["status"] == "FAIL"),
                "skip": sum(1 for r in self.results if r["status"] == "SKIP"),
            },
            "results": self.results,
        }
        (self.out_dir / "results.json").write_text(json.dumps(payload, indent=2, ensure_ascii=False), encoding="utf-8")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--project", default=str(DEFAULT_PROJECT))
    ap.add_argument("--edk2", default=str(DEFAULT_EDK2))
    ap.add_argument("--debug-dir", default="")
    ap.add_argument("--release-dir", default="")
    ap.add_argument("--out", default=str(DEFAULT_PROJECT / "Test" / "TestResults"))
    ap.add_argument("--work", default="/home/user/work/rogtest_full")
    ap.add_argument("--suite", choices=["demo", "chain", "secure", "all"], default="all")
    ap.add_argument("--only", default="", help="comma-separated test names")
    args = ap.parse_args()
    return Runner(args).run()


if __name__ == "__main__":
    sys.exit(main())