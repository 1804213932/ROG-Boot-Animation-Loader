/** @file
  ROG Boot Animation Loader - logging, console and timing helpers.
**/

#ifndef ROG_DEBUG_H_
#define ROG_DEBUG_H_

#include "../RogCommon.h"

VOID
RogDebugInit (
  IN EFI_SIMPLE_FILE_SYSTEM_PROTOCOL  *FileSystem OPTIONAL
  );

VOID
RogDebugConfigure (
  IN BOOLEAN  DebugEnabled,
  IN BOOLEAN  WriteLog
  );

VOID
RogDebugSetFileSystem (
  IN EFI_SIMPLE_FILE_SYSTEM_PROTOCOL  *FileSystem OPTIONAL
  );

VOID
EFIAPI
RogLog (
  IN ROG_LOG_LEVEL  Level,
  IN CONST CHAR8    *Format,
  ...
  );

VOID
RogLogEvent (
  IN CONST CHAR8  *Name
  );

VOID
RogLogFlush (
  VOID
  );

VOID
RogLogClose (
  VOID
  );

VOID
EFIAPI
RogConsolePrint (
  IN CONST CHAR8  *Format,
  ...
  );

VOID
RogConsoleClear (
  VOID
  );

CONST CHAR8 *
RogDebugStatusName (
  IN EFI_STATUS  Status
  );

VOID
RogTimeInit (
  VOID
  );

BOOLEAN
RogTimeValid (
  VOID
  );

UINT64
RogTimeNowUs (
  VOID
  );

#endif // ROG_DEBUG_H_