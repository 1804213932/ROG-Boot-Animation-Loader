/** @file
  Secure Boot state detection for ROG Boot Animation Loader.
**/

#ifndef ROG_SECURE_BOOT_H_
#define ROG_SECURE_BOOT_H_

#include "../RogCommon.h"

typedef struct {
  BOOLEAN    SecureBootPresent;
  BOOLEAN    SecureBootEnabled;
  BOOLEAN    SetupModePresent;
  BOOLEAN    SetupMode;
  BOOLEAN    AuditModePresent;
  BOOLEAN    AuditMode;
  BOOLEAN    DeployedModePresent;
  BOOLEAN    DeployedMode;
  BOOLEAN    PkPresent;
  BOOLEAN    KekPresent;
  BOOLEAN    DbPresent;
  BOOLEAN    DbxPresent;
  UINTN      PkSize;
  UINTN      KekSize;
  UINTN      DbSize;
  UINTN      DbxSize;
  BOOLEAN    ImageHasCertTable;
  UINT32     ImageCertTableSize;
  UINT8      LoadedImageCount;
} ROG_SECURE_BOOT_INFO;

VOID
RogSecureBootRead (
  IN  EFI_LOADED_IMAGE_PROTOCOL  *LoadedImage,
  OUT ROG_SECURE_BOOT_INFO       *Info
  );

VOID
RogSecureBootLog (
  IN CONST ROG_SECURE_BOOT_INFO  *Info
  );

CONST CHAR8 *
RogSecureBootStateName (
  IN CONST ROG_SECURE_BOOT_INFO  *Info
  );

#endif // ROG_SECURE_BOOT_H_