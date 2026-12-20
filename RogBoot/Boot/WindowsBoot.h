/** @file
  UEFI chain-loading of the existing Windows Boot Manager via BootOrder/Boot####.
**/

#ifndef ROG_WINDOWS_BOOT_H_
#define ROG_WINDOWS_BOOT_H_

#include "../RogCommon.h"
#include "../Config/RogConfig.h"

typedef struct {
  BOOLEAN       AutoDetected;
  BOOLEAN       UsedManualSelector;
  UINT32        BootOrderCount;
  UINT32        NameMatchCount;
  UINT32        PathOnlyMatchCount;
  BOOLEAN       EntryChosen;
  UINT16        BootNumber;
  CHAR16        VariableName[12];
  CHAR16        Description[128];
  CHAR16        FilePath[260];
  UINT64        TargetFileSize;
  BOOLEAN       LoadImageCalled;
  BOOLEAN       StartImageCalled;
  BOOLEAN       ChildExitedNormally;
  EFI_STATUS    FinalStatus;
  CHAR8         Diagnostic[320];
} ROG_WINDOWS_BOOT_RESULT;

EFI_STATUS
RogWindowsBootChainload (
  IN  CONST ROG_CONFIG            *Config,
  OUT ROG_WINDOWS_BOOT_RESULT     *Result
  );

VOID
RogWindowsBootLogResult (
  IN CONST ROG_WINDOWS_BOOT_RESULT  *Result
  );

#endif // ROG_WINDOWS_BOOT_H_