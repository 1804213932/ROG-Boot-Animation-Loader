#!/usr/bin/env bash
# Build a FAT32 USB test image from Release/EFI (Linux, no root, no physical USB write).
#
# Usage: Scripts/create_usb.sh [--image Release/ROG_USB_TEST.img] [--size-mb 72] [--release-dir Release]
# Write the resulting .img to a USB stick with your usual tool (Win32DiskImager/Rufus/balenaEtcher/dd).
set -euo pipefail
SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
PROJECT_ROOT=$(CDPATH= cd -- "$SCRIPT_DIR/.." && pwd)
IMAGE="$PROJECT_ROOT/Release/ROG_USB_TEST.img"
SIZE_MB=72
RELEASE="$PROJECT_ROOT/Release"
while [ $# -gt 0 ]; do
  case "$1" in
    --image) IMAGE=$2; shift 2 ;;
    --size-mb) SIZE_MB=$2; shift 2 ;;
    --release-dir) RELEASE=$2; shift 2 ;;
    -h|--help) sed -n '2,5p' "$0"; exit 0 ;;
    *) echo "Unknown option: $1" >&2; exit 2 ;;
  esac
done
for f in "EFI/BOOT/BOOTX64.EFI" "EFI/ROG/RogBoot.efi" "EFI/ROG/ROG_ANIMATION.ROGPAK" "EFI/ROG/config.ini"; do
  [ -f "$RELEASE/$f" ] || { echo "ERROR: missing $RELEASE/$f (run release staging first)" >&2; exit 1; }
done
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
mkdir -p "$TMP/root/EFI/ROG" "$TMP/root/EFI/BOOT"
cp "$RELEASE/EFI/BOOT/BOOTX64.EFI" "$TMP/root/EFI/BOOT/BOOTX64.EFI"
cp "$RELEASE/EFI/ROG/RogBoot.efi" "$TMP/root/EFI/ROG/RogBoot.efi"
cp "$RELEASE/EFI/ROG/ROG_ANIMATION.ROGPAK" "$TMP/root/EFI/ROG/ROG_ANIMATION.ROGPAK"
cp "$RELEASE/EFI/ROG/config.ini" "$TMP/root/EFI/ROG/config.ini"
[ -f "$RELEASE/EFI/ROG/config.chainload.sample.ini" ] && cp "$RELEASE/EFI/ROG/config.chainload.sample.ini" "$TMP/root/EFI/ROG/config.chainload.sample.ini" || true
[ -f "$RELEASE/README_INSTALL.txt" ] && cp "$RELEASE/README_INSTALL.txt" "$TMP/root/README_INSTALL.txt" || true
mkdir -p "$(dirname "$IMAGE")"
rm -f "$IMAGE"
truncate -s "${SIZE_MB}M" "$IMAGE"
mkfs.vfat -F 32 -n ROGTEST "$IMAGE" >/dev/null
mcopy -s -i "$IMAGE" "$TMP/root/EFI" ::/
[ -f "$TMP/root/README_INSTALL.txt" ] && mcopy -i "$IMAGE" "$TMP/root/README_INSTALL.txt" ::/README_INSTALL.txt
echo "[create_usb] FAT32 image: $IMAGE ($(stat -c%s "$IMAGE") bytes)"
mdir -i "$IMAGE" ::/EFI/BOOT ::/EFI/ROG | sed -n '1,35p'
