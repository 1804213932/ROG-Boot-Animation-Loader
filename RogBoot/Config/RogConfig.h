/** @file
  ROG Boot Animation Loader - INI configuration parser.
**/

#ifndef ROG_CONFIG_H_
#define ROG_CONFIG_H_

#include "../RogCommon.h"

typedef enum {
  RogBootModeDemo = 0,
  RogBootModeChainload = 1
} ROG_BOOT_MODE;

typedef enum {
  RogDisplayKeep = 0,
  RogDisplay720p = 1,
  RogDisplay1080p = 2
} ROG_DISPLAY_MODE;

typedef struct {
  ROG_BOOT_MODE       BootMode;
  BOOLEAN             AnimationEnabled;
  UINT32              Fps;
  UINT32              Width;
  UINT32              Height;
  BOOLEAN             Loop;
  BOOLEAN             AutoPlay;
  BOOLEAN             AllowSkip;
  BOOLEAN             DirtyRect;
  ROG_DISPLAY_MODE    DisplayMode;

  BOOLEAN             DebugEnabled;
  BOOLEAN             WriteLog;

  BOOLEAN             WindowsAutoDetect;
  CHAR16              WindowsTarget[64];
  CHAR16              WindowsBootEntry[16];
} ROG_CONFIG;

VOID
RogConfigDefaults (
  OUT ROG_CONFIG  *Config
  );

EFI_STATUS
RogConfigLoad (
  IN  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL  *FileSystem,
  OUT ROG_CONFIG                       *Config
  );

VOID
RogConfigLog (
  IN CONST ROG_CONFIG  *Config
  );

CONST CHAR8 *
RogConfigBootModeName (
  IN ROG_BOOT_MODE  Mode
  );

CONST CHAR8 *
RogConfigDisplayModeName (
  IN ROG_DISPLAY_MODE  Mode
  );

#endif // ROG_CONFIG_H_