/** @file
  ROG Boot Animation Loader - shared includes, constants and helper types.

  SPDX-License-Identifier: LicenseRef-MITNC-1.1
  Rights-Reserved: TDM reserved under EU 2019/790 Art. 4(3), subject to LICENSE
**/

#ifndef ROG_COMMON_H_
#define ROG_COMMON_H_

#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Library/PrintLib.h>
#include <Library/DevicePathLib.h>
#include <Protocol/LoadedImage.h>
#include <Protocol/SimpleFileSystem.h>
#include <Protocol/GraphicsOutput.h>
#include <Protocol/SimpleTextIn.h>
#include <Protocol/SimpleTextInEx.h>
#include <Protocol/DevicePath.h>
#include <Protocol/SerialIo.h>
#include <Guid/GlobalVariable.h>
#include <Guid/FileInfo.h>
#include <Guid/FileSystemInfo.h>

#define ROG_APP_NAME                 "ROG Boot Animation Loader"
#define ROG_APP_VERSION              "27.0.1"

#define ROG_CONFIG_PATH              L"\\EFI\\ROG\\config.ini"
#define ROG_PAK_PATH                 L"\\EFI\\ROG\\ROG_ANIMATION.ROGPAK"
#define ROG_LOG_PATH                 L"\\EFI\\ROG\\ROGBOOT.LOG"
#define ROG_WINDOWS_BOOTMGR_PATH     L"\\EFI\\Microsoft\\Boot\\bootmgfw.efi"
#define ROG_WINDOWS_BOOTMGR_PATH_A   "\\EFI\\Microsoft\\Boot\\bootmgfw.efi"

#define ROG_PAK_MAX_DIMENSION        4096U
#define ROG_PAK_MAX_FRAMES           100000U
#define ROG_PAK_MAX_FILE_BYTES       (512ULL * 1024ULL * 1024ULL)
#define ROG_QOI_MAX_FRAME_BYTES      (32U * 1024U * 1024U)
#define ROG_FINAL_HOLD_MS            1200U
#define ROG_SKIP_SETTLE_MS            250U
#define ROG_ADAPTIVE_MIN_FPS         24U

#define ROG_ARRAY_SIZE(a)            (sizeof(a) / sizeof((a)[0]))

#define ROG_DEBUG_LOG_SIZE           (64U * 1024U)
#define ROG_PAK_CACHE_BYTES          (256U * 1024U)

typedef struct {
  UINT32    X;
  UINT32    Y;
  UINT32    Width;
  UINT32    Height;
} ROG_RECT;

typedef enum {
  RogLogInfo = 0,
  RogLogWarn,
  RogLogError
} ROG_LOG_LEVEL;

#endif // ROG_COMMON_H_