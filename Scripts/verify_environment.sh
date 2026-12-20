#!/usr/bin/env bash
# Read-only environment check for building and testing on Linux (Ubuntu 22.04 reference).
# Usage: Scripts/verify_environment.sh [--edk2 DIR] [--json OUT.json]
set -o pipefail
SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
PROJECT_ROOT=$(CDPATH= cd -- "$SCRIPT_DIR/.." && pwd)
EDK2_ROOT=${EDK2_ROOT:-/home/user/work/edk2}
JSON=""
while [ $# -gt 0 ]; do
  case "$1" in
    --edk2) EDK2_ROOT=$2; shift 2 ;;
    --json) JSON=$2; shift 2 ;;
    -h|--help) sed -n '2,4p' "$0"; exit 0 ;;
    *) echo "Unknown option: $1" >&2; exit 2 ;;
  esac
done
FAIL=0; WARN=0
declare -a LINES
record() { # status name detail
  local st=$1 name=$2 detail=$3
  printf '%-4s %-26s %s\n' "$st" "$name" "$detail"
  LINES+=("$st|$name|$detail")
  if [ "$st" = "FAIL" ]; then FAIL=$((FAIL+1)); fi
  if [ "$st" = "WARN" ]; then WARN=$((WARN+1)); fi
}
check_cmd() { # name command required(FAIL/WARN) detail
  local name=$1 cmd=$2 level=$3 detail=${4:-}
  local p
  if p=$(command -v "$cmd" 2>/dev/null); then
    record PASS "$name" "$p${detail:+ ($detail)}"
  else
    record "$level" "$name" "not found${detail:+ ($detail)}"
  fi
}
echo "ROG Boot Animation Loader - environment check (project: $PROJECT_ROOT)"
check_cmd "python3" python3 FAIL
if command -v python3 >/dev/null 2>&1; then
  PYV=$(python3 -c 'import sys; print(".".join(map(str,sys.version_info[:3])))' 2>/dev/null)
  record PASS "python version" "$PYV"
  if python3 -c 'import PIL; print(PIL.__version__)' >/tmp/rog_pil_ver 2>/dev/null; then
    record PASS "Pillow" "$(cat /tmp/rog_pil_ver)"
  else
    record FAIL "Pillow" "python3 -c 'import PIL' failed (apt install python3-pil)"
  fi
fi
check_cmd "ffmpeg" ffmpeg FAIL
check_cmd "ffprobe" ffprobe FAIL
check_cmd "gcc" gcc FAIL
check_cmd "make" make FAIL
check_cmd "iasl" iasl WARN "ACPI compiler required by some EDK II modules"
check_cmd "git" git WARN
if [ -f "$EDK2_ROOT/edksetup.sh" ]; then
  record PASS "EDK II tree" "$EDK2_ROOT"
  if [ -f "$EDK2_ROOT/BaseTools/Source/C/bin/GenFw" ] || [ -f "$EDK2_ROOT/BaseTools/Source/C/bin/GenFw.exe" ]; then
    record PASS "EDK II BaseTools" "built"
  else
    record FAIL "EDK II BaseTools" "not built: make -C $EDK2_ROOT/BaseTools/Source/C"
  fi
  if [ -d "$EDK2_ROOT/MdePkg/Library/MipiSysTLib/mipisyst" ] && [ -n "$(ls -A "$EDK2_ROOT/MdePkg/Library/MipiSysTLib/mipisyst" 2>/dev/null)" ]; then
    record PASS "MipiSysTLib submodule" "present"
  else
    record FAIL "MipiSysTLib submodule" "missing: git -C $EDK2_ROOT submodule update --init --recursive MdePkg/Library/MipiSysTLib/mipisyst"
  fi
else
  record FAIL "EDK II tree" "edksetup.sh not found at $EDK2_ROOT (set EDK2_ROOT or --edk2)"
fi
for f in Assets/ROG_ANIMATION.ROGPAK Input/2643.mp4 RogBoot/RogBoot.dsc Tools/pack_rogpak.py Test/QEMU/run_tests.py; do
  if [ -f "$PROJECT_ROOT/$f" ]; then record PASS "project:$f" "$(stat -c%s "$PROJECT_ROOT/$f") bytes"; else record FAIL "project:$f" "missing"; fi
done
# QEMU/OVMF are needed for simulation tests, not for building.
check_cmd "qemu-system-x86_64" qemu-system-x86_64 WARN "QEMU simulation tests"
check_cmd "sbsign" sbsign WARN "Secure Boot signed-image test"
check_cmd "mkfs.vfat" mkfs.vfat WARN "USB FAT32 image creation"
check_cmd "mcopy" mcopy WARN "mtools for FAT32 image population"
if [ -f /usr/share/OVMF/OVMF_CODE_4M.fd ] && [ -f /usr/share/OVMF/OVMF_VARS_4M.fd ]; then
  record PASS "OVMF 4M firmware" "/usr/share/OVMF"
else
  record WARN "OVMF 4M firmware" "not found (apt install ovmf)"
fi
if [ -f /usr/share/OVMF/OVMF_CODE_4M.secboot.fd ] && [ -f /usr/share/OVMF/OVMF_VARS_4M.ms.fd ]; then
  record PASS "OVMF Secure Boot vars" "ms.fd present"
else
  record WARN "OVMF Secure Boot vars" "not found"
fi
echo "SUMMARY: FAIL=$FAIL WARN=$WARN"
if [ -n "$JSON" ]; then
  python3 - "$JSON" "${LINES[@]}" <<'PY'
import json, sys, time
out = sys.argv[1]
rows = []
for item in sys.argv[2:]:
    st, name, detail = (item.split("|", 2) + ["", ""])[:3]
    rows.append({"status": st, "name": name, "detail": detail})
json.dump({"generated_at": time.strftime("%Y-%m-%dT%H:%M:%S%z"), "checks": rows}, open(out, "w"), indent=2)
PY
fi
[ "$FAIL" -eq 0 ]
