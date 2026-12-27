/** @file
  ROG Boot Animation Loader - logging, serial trace, console and TSC timing.

  Log lines are buffered in memory and the complete session log is rewritten to
  \EFI\ROG\ROGBOOT.LOG on each flush.  This avoids relying on append semantics
  of EFI_FILE_PROTOCOL.Write() at EOF, which vary between firmware FAT drivers.

  SPDX-License-Identifier: LicenseRef-MITNC-1.1
  Rights-Reserved: TDM reserved under EU 2019/790 Art. 4(3), subject to LICENSE
**/

#include "RogDebug.h"

#include <Guid/FileInfo.h>

STATIC EFI_SIMPLE_FILE_SYSTEM_PROTOCOL  *mLogFileSystem = NULL;
STATIC EFI_SERIAL_IO_PROTOCOL           *mSerialIo      = NULL;
STATIC CHAR8                            *mLogBuffer     = NULL;
STATIC UINTN                            mLogCapacity    = 0;
STATIC UINTN                            mLogLength      = 0;
STATIC BOOLEAN                          mLogTruncated   = FALSE;
STATIC BOOLEAN                          mDebugEnabled   = FALSE;
STATIC BOOLEAN                          mWriteLog       = FALSE;
STATIC BOOLEAN                          mDebugInited    = FALSE;
STATIC UINT64                           mTscPerUs       = 0;

STATIC
VOID
RogSerialWrite (
  IN CONST CHAR8  *Data,
  IN UINTN        Length
  )
{
  EFI_STATUS  Status;
  UINTN       Remaining;
  UINTN       Chunk;

  if ((mSerialIo == NULL) || (Data == NULL) || (Length == 0)) {
    return;
  }

  Remaining = Length;
  while (Remaining > 0) {
    Chunk  = Remaining;
    Status = mSerialIo->Write (mSerialIo, &Chunk, (VOID *)Data);
    if (EFI_ERROR (Status) || (Chunk == 0)) {
      break;
    }

    Data      += Chunk;
    Remaining -= Chunk;
  }
}

VOID
RogDebugInit (
  IN EFI_SIMPLE_FILE_SYSTEM_PROTOCOL  *FileSystem OPTIONAL
  )
{
  EFI_STATUS  Status;

  if (mDebugInited) {
    RogDebugSetFileSystem (FileSystem);
    return;
  }

  mDebugInited  = TRUE;
  mLogFileSystem = FileSystem;
  mDebugEnabled = FALSE;
  mWriteLog     = FALSE;
  mLogCapacity  = ROG_DEBUG_LOG_SIZE;
  mLogLength    = 0;
  mLogTruncated = FALSE;

  mLogBuffer = AllocatePool (mLogCapacity);
  if (mLogBuffer == NULL) {
    mLogCapacity = 0;
  }

  Status = gBS->LocateProtocol (&gEfiSerialIoProtocolGuid, NULL, (VOID **)&mSerialIo);
  if (EFI_ERROR (Status)) {
    mSerialIo = NULL;
  }
}

VOID
RogDebugConfigure (
  IN BOOLEAN  DebugEnabled,
  IN BOOLEAN  WriteLog
  )
{
  mDebugEnabled = DebugEnabled;
  mWriteLog     = WriteLog;
}

VOID
RogDebugSetFileSystem (
  IN EFI_SIMPLE_FILE_SYSTEM_PROTOCOL  *FileSystem OPTIONAL
  )
{
  mLogFileSystem = FileSystem;
}

CONST CHAR8 *
RogDebugStatusName (
  IN EFI_STATUS  Status
  )
{
  switch (Status) {
    case EFI_SUCCESS:
      return "SUCCESS";
    case EFI_LOAD_ERROR:
      return "LOAD_ERROR";
    case EFI_INVALID_PARAMETER:
      return "INVALID_PARAMETER";
    case EFI_UNSUPPORTED:
      return "UNSUPPORTED";
    case EFI_BAD_BUFFER_SIZE:
      return "BAD_BUFFER_SIZE";
    case EFI_BUFFER_TOO_SMALL:
      return "BUFFER_TOO_SMALL";
    case EFI_NOT_READY:
      return "NOT_READY";
    case EFI_DEVICE_ERROR:
      return "DEVICE_ERROR";
    case EFI_WRITE_PROTECTED:
      return "WRITE_PROTECTED";
    case EFI_OUT_OF_RESOURCES:
      return "OUT_OF_RESOURCES";
    case EFI_VOLUME_CORRUPTED:
      return "VOLUME_CORRUPTED";
    case EFI_VOLUME_FULL:
      return "VOLUME_FULL";
    case EFI_NO_MEDIA:
      return "NO_MEDIA";
    case EFI_MEDIA_CHANGED:
      return "MEDIA_CHANGED";
    case EFI_NOT_FOUND:
      return "NOT_FOUND";
    case EFI_ACCESS_DENIED:
      return "ACCESS_DENIED";
    case EFI_ABORTED:
      return "ABORTED";
    case EFI_SECURITY_VIOLATION:
      return "SECURITY_VIOLATION";
    case EFI_TIMEOUT:
      return "TIMEOUT";
    case EFI_CRC_ERROR:
      return "CRC_ERROR";
    case EFI_COMPROMISED_DATA:
      return "COMPROMISED_DATA";
    default:
      return "OTHER_ERROR";
  }
}

STATIC
VOID
RogLogAppendRaw (
  IN CONST CHAR8  *Data,
  IN UINTN        Length
  )
{
  if ((mLogBuffer == NULL) || (mLogCapacity == 0)) {
    return;
  }

  if (mLogTruncated) {
    return;
  }

  if ((mLogLength + Length) > mLogCapacity) {
    // Reserve room for a truncation marker.
    if (mLogCapacity > 24) {
      CONST CHAR8  *Marker = "\r\n[LOG TRUNCATED]\r\n";
      UINTN        MarkerLen = AsciiStrLen (Marker);
      if ((mLogLength + MarkerLen) <= mLogCapacity) {
        CopyMem (mLogBuffer + mLogLength, Marker, MarkerLen);
        mLogLength += MarkerLen;
      }
    }

    mLogTruncated = TRUE;
    return;
  }

  CopyMem (mLogBuffer + mLogLength, Data, Length);
  mLogLength += Length;
}

VOID
RogConsoleClear (
  VOID
  )
{
  if ((gST != NULL) && (gST->ConOut != NULL)) {
    gST->ConOut->ClearScreen (gST->ConOut);
  }
}

VOID
EFIAPI
RogConsolePrint (
  IN CONST CHAR8  *Format,
  ...
  )
{
  CHAR8    Buffer[1024];
  VA_LIST  Marker;
  UINTN    Len;

  if ((gST == NULL) || (gST->ConOut == NULL) || (Format == NULL)) {
    return;
  }

  VA_START (Marker, Format);
  Len = AsciiVSPrint (Buffer, sizeof (Buffer), Format, Marker);
  VA_END (Marker);
  if (Len >= sizeof (Buffer)) {
    Buffer[sizeof (Buffer) - 1] = '\0';
  }

  Print (L"%a", Buffer);
}

VOID
EFIAPI
RogLog (
  IN ROG_LOG_LEVEL  Level,
  IN CONST CHAR8    *Format,
  ...
  )
{
  CHAR8    Line[1024];
  CHAR8    Prefix[12];
  VA_LIST  Marker;
  UINTN    PrefixLen;
  UINTN    BodyLen;
  UINTN    TotalLen;
  CONST CHAR8  *LevelText;

  if (Format == NULL) {
    return;
  }

  switch (Level) {
    case RogLogWarn:
      LevelText = "[WARN]  ";
      break;
    case RogLogError:
      LevelText = "[ERROR] ";
      break;
    case RogLogInfo:
    default:
      LevelText = "[INFO]  ";
      break;
  }

  PrefixLen = AsciiStrLen (LevelText);
  if (PrefixLen >= sizeof (Prefix)) {
    PrefixLen = 0;
  }

  CopyMem (Prefix, LevelText, PrefixLen);
  Prefix[PrefixLen] = '\0';

  VA_START (Marker, Format);
  BodyLen = AsciiVSPrint (Line, sizeof (Line) - 3, Format, Marker);
  VA_END (Marker);
  if (BodyLen >= (sizeof (Line) - 3)) {
    BodyLen = sizeof (Line) - 4;
  }

  Line[BodyLen]     = '\r';
  Line[BodyLen + 1] = '\n';
  Line[BodyLen + 2] = '\0';
  TotalLen          = BodyLen + 2;

  RogLogAppendRaw (Prefix, PrefixLen);
  RogLogAppendRaw (Line, TotalLen);

  // Log records go to the session log buffer and serial port only.  They are
  // never mirrored to ConOut during animation, so firmware text output cannot
  // scribble over the logo.  Full-screen diagnostic pages are printed
  // explicitly with RogConsolePrint().
  if (mDebugEnabled || mWriteLog) {
    RogSerialWrite (Prefix, PrefixLen);
    RogSerialWrite (Line, TotalLen);
  }
}

VOID
RogLogEvent (
  IN CONST CHAR8  *Name
  )
{
  CHAR8  EventLine[160];
  UINTN  Len;

  if (Name == NULL) {
    return;
  }

  Len = AsciiSPrint (EventLine, sizeof (EventLine), "@@ROGBOOT_EVENT:%a@@\r\n", Name);
  if (Len >= sizeof (EventLine)) {
    return;
  }

  RogSerialWrite (EventLine, Len);
  RogLogAppendRaw (EventLine, Len);
}

VOID
RogLogFlush (
  VOID
  )
{
  EFI_STATUS         Status;
  EFI_FILE_PROTOCOL  *Root = NULL;
  EFI_FILE_PROTOCOL  *File = NULL;
  UINTN              WriteSize;

  if ((!mWriteLog) || (mLogFileSystem == NULL) || (mLogBuffer == NULL) || (mLogLength == 0)) {
    return;
  }

  Status = mLogFileSystem->OpenVolume (mLogFileSystem, &Root);
  if (EFI_ERROR (Status) || (Root == NULL)) {
    return;
  }

  Status = Root->Open (
                  Root,
                  &File,
                  (CHAR16 *)ROG_LOG_PATH,
                  EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE | EFI_FILE_MODE_CREATE,
                  0
                  );
  if (!EFI_ERROR (Status) && (File != NULL)) {
    // Rewrite from offset zero, then trim to the exact new length.
    Status = File->SetPosition (File, 0);
    if (!EFI_ERROR (Status)) {
      WriteSize = mLogLength;
      Status    = File->Write (File, &WriteSize, mLogBuffer);
    }

    if (!EFI_ERROR (Status)) {
      UINT8          InfoBuffer[512];
      UINTN          InfoSize;
      EFI_FILE_INFO  *FileInfo;

      InfoSize = sizeof (InfoBuffer);
      FileInfo = (EFI_FILE_INFO *)InfoBuffer;
      if (!EFI_ERROR (File->GetInfo (File, &gEfiFileInfoGuid, &InfoSize, FileInfo))) {
        FileInfo->FileSize = mLogLength;
        File->SetInfo (File, &gEfiFileInfoGuid, InfoSize, FileInfo);
      }
    }

    File->Flush (File);
    File->Close (File);
  }

  Root->Close (Root);
}

VOID
RogLogClose (
  VOID
  )
{
  RogLogFlush ();
  if (mLogBuffer != NULL) {
    FreePool (mLogBuffer);
    mLogBuffer   = NULL;
    mLogCapacity = 0;
    mLogLength   = 0;
  }
}

VOID
RogTimeInit (
  VOID
  )
{
  UINT64  T0;
  UINT64  T1;

  // A 100 ms Stall keeps calibration error small even on virtualized/slow
  // firmware timers (20 ms Stall was observed to overshoot badly in TCG).
  T0 = AsmReadTsc ();
  gBS->Stall (100000);
  T1 = AsmReadTsc ();

  if (T1 > T0) {
    mTscPerUs = (T1 - T0) / 100000ULL;
  } else {
    mTscPerUs = 0;
  }

  if (mTscPerUs == 0) {
    RogLog (RogLogWarn, "TSC calibration failed; timing measurements unavailable");
  } else {
    RogLog (RogLogInfo, "TSC calibrated: %lu ticks/us (100 ms UEFI Stall)", (UINT64)mTscPerUs);
  }
}

BOOLEAN
RogTimeValid (
  VOID
  )
{
  return (BOOLEAN)(mTscPerUs != 0);
}

UINT64
RogTimeNowUs (
  VOID
  )
{
  if (mTscPerUs == 0) {
    return 0;
  }

  return AsmReadTsc () / mTscPerUs;
}