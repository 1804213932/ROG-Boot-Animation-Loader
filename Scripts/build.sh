#!/usr/bin/env bash
# Build RogBoot.efi (x64 UEFI Application) and the QEMU test helpers with EDK II.
#
# Usage:
#   Scripts/build.sh [--debug-only | --release-only] [--edk2 DIR] [--toolchain GCC5] [--jobs N]
#
# Environment:
#   EDK2_ROOT   EDK II checkout (default: /home/user/work/edk2)
#   TOOLCHAIN   EDK II toolchain tag (default: GCC5)
#
# Outputs:
#   $EDK2_ROOT/Build/RogBoot/RELEASE_GCC5/X64/{RogBoot,Provision,WindowsStub}.efi
#   $EDK2_ROOT/Build/RogBoot/DEBUG_GCC5/X64/{RogBoot,Provision,WindowsStub}.efi
set -eo pipefail

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
PROJECT_ROOT=$(CDPATH= cd -- "$SCRIPT_DIR/.." && pwd)
EDK2_ROOT=${EDK2_ROOT:-/home/user/work/edk2}
TOOLCHAIN=${TOOLCHAIN:-GCC5}
JOBS=$(nproc 2>/dev/null || echo 4)
TARGETS=("RELEASE" "DEBUG")

while [ $# -gt 0 ]; do
  case "$1" in
    --debug-only)   TARGETS=("DEBUG"); shift ;;
    --release-only) TARGETS=("RELEASE"); shift ;;
    --edk2)         EDK2_ROOT=$2; shift 2 ;;
    --toolchain)    TOOLCHAIN=$2; shift 2 ;;
    --jobs)         JOBS=$2; shift 2 ;;
    -h|--help)      sed -n '2,16p' "$0"; exit 0 ;;
    *) echo "Unknown option: $1" >&2; exit 2 ;;
  esac
done

if [ ! -f "$EDK2_ROOT/edksetup.sh" ]; then
  echo "ERROR: EDK II not found at $EDK2_ROOT (missing edksetup.sh). Set EDK2_ROOT or pass --edk2." >&2
  exit 1
fi
if [ ! -f "$EDK2_ROOT/BaseTools/Source/C/bin/GenFw" ] && [ ! -f "$EDK2_ROOT/BaseTools/Source/C/bin/GenFw.exe" ]; then
  echo "ERROR: EDK II BaseTools are not built. Run: make -C \"$EDK2_ROOT/BaseTools/Source/C\"" >&2
  exit 1
fi
if [ ! -f "$PROJECT_ROOT/RogBoot/RogBoot.dsc" ]; then
  echo "ERROR: $PROJECT_ROOT/RogBoot/RogBoot.dsc not found" >&2
  exit 1
fi

echo "[build] project : $PROJECT_ROOT"
echo "[build] EDK2    : $EDK2_ROOT"
echo "[build] targets : ${TARGETS[*]}  toolchain=$TOOLCHAIN  jobs=$JOBS"

cd "$EDK2_ROOT"
export WORKSPACE="$EDK2_ROOT"
export PACKAGES_PATH="$PROJECT_ROOT"
# edksetup.sh is not nounset-clean; keep -u off while sourcing it.
source edksetup.sh >/dev/null

for TARGET in "${TARGETS[@]}"; do
  echo "[build] === $TARGET / $TOOLCHAIN ==="
  build -a X64 -t "$TOOLCHAIN" -b "$TARGET" -p RogBoot/RogBoot.dsc -n "$JOBS"
done

echo "[build] artifacts:"
for TARGET in "${TARGETS[@]}"; do
  for EFI in RogBoot Provision WindowsStub; do
    P="$EDK2_ROOT/Build/RogBoot/${TARGET}_${TOOLCHAIN}/X64/${EFI}.efi"
    if [ -f "$P" ]; then
      ls -l "$P"
    else
      echo "MISSING: $P" >&2
      exit 1
    fi
  done
done
