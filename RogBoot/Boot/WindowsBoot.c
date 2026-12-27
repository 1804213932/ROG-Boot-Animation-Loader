/** @file
  Boot-entry chain-loading (Windows Boot Manager, HackBGRT, etc.) through
  UEFI BootOrder / Boot####.

  No Windows file, BCD store, NVRAM variable or firmware setting is modified.
  The module only reads boot variables, validates the selected entry's device
  path and target EFI image on its own SimpleFileSystem volume, then calls
  LoadImage() + StartImage().  It never calls ExitBootServices().

  SPDX-License-Identifier: LicenseRef-MITNC-1.1
  Rights-Reserved: TDM reserved under EU 2019/790 Art. 4(3), subject to LICENSE
**/

#include "WindowsBoot.h"
#include "../Common/RogFile.h"
#include "../Debug/RogDebug.h"

#define ROG_MAX_CANDIDATES  16U

typedef struct {
  UINT16    BootNumber;
  CHAR16    VariableName[12];
  UINT32    Attributes;
  BOOLEAN   Active;
  CHAR16    Description[128];
  UINT8     *DevicePath;
  UINTN     DevicePathSize;
  CHAR16    FilePath[260];
  UINT8     *OptionalData;
  UINTN     OptionalDataSize;
  BOOLEAN   NameMatches;
  BOOLEAN   PathMatchesWindows;
} ROG_BOOT_CANDIDATE;

STATIC
CHAR16
RogToLower (
  IN CHAR16  Ch
  )
{
  if ((Ch >= L'A') && (Ch <= L'Z')) {
    return (CHAR16)(Ch + (L'a' - L'A'));
  }

  if (Ch == L'/') {
    return L'\\';
  }

  return Ch;
}

STATIC
BOOLEAN
RogStrEqCI (
  IN CONST CHAR16  *Left,
  IN CONST CHAR16  *Right
  )
{
  if ((Left == NULL) || (Right == NULL)) {
    return FALSE;
  }

  while ((*Left != L'\0') && (*Right != L'\0')) {
    if (RogToLower (*Left) != RogToLower (*Right)) {
      return FALSE;
    }

    Left++;
    Right++;
  }

  return (BOOLEAN)((*Left == L'\0') && (*Right == L'\0'));
}

STATIC
VOID
RogCandidateFree (
  IN OUT ROG_BOOT_CANDIDATE  *Candidate
  )
{
  if (Candidate->DevicePath != NULL) {
    FreePool (Candidate->DevicePath);
  }

  if (Candidate->OptionalData != NULL) {
    FreePool (Candidate->OptionalData);
  }

  ZeroMem (Candidate, sizeof (*Candidate));
}

STATIC
BOOLEAN
RogParseManualBootNumber (
  IN  CONST CHAR16  *Text,
  OUT UINT16        *BootNumber
  )
{
  CONST CHAR16  *P;
  UINT32        Value;
  UINT32        Digits;

  if ((Text == NULL) || (Text[0] == L'\0')) {
    return FALSE;
  }

  P = Text;
  if ((RogToLower (P[0]) == L'b') && (RogToLower (P[1]) == L'o') &&
      (RogToLower (P[2]) == L'o') && (RogToLower (P[3]) == L't'))
  {
    P += 4;
  }

  Value  = 0;
  Digits = 0;
  while (*P != L'\0') {
    UINT32  Nibble;
    if ((*P >= L'0') && (*P <= L'9')) {
      Nibble = (UINT32)(*P - L'0');
    } else if ((*P >= L'a') && (*P <= L'f')) {
      Nibble = (UINT32)(*P - L'a' + 10);
    } else if ((*P >= L'A') && (*P <= L'F')) {
      Nibble = (UINT32)(*P - L'A' + 10);
    } else {
      return FALSE;
    }

    if (Digits >= 4) {
      return FALSE;
    }

    Value = (Value << 4) | Nibble;
    Digits++;
    P++;
  }

  if ((Digits == 0) || (Value > 0xFFFF)) {
    return FALSE;
  }

  *BootNumber = (UINT16)Value;
  return TRUE;
}

STATIC
BOOLEAN
RogExtractFirstDevicePath (
  IN  CONST UINT8  *DpBytes,
  IN  UINTN        DpLength,
  OUT UINT8        **OutPath,
  OUT UINTN        *OutLength,
  OUT CHAR16       *OutFilePath,
  IN  UINTN        OutFilePathChars
  )
{
  UINTN       Offset;
  UINTN       NodeLen;
  UINT8       Type;
  UINT8       SubType;
  UINTN       EndOffset;
  UINT8       *Copy;
  CONST UINT8 *Node;
  CONST CHAR16 *PathName;
  UINTN       I;
  UINTN       CopyLen;

  if ((DpBytes == NULL) || (DpLength < 4) || (OutPath == NULL) || (OutLength == NULL)) {
    return FALSE;
  }

  OutFilePath[0] = L'\0';
  Offset         = 0;
  EndOffset      = 0;

  while (Offset + 4 <= DpLength) {
    Node    = DpBytes + Offset;
    Type    = Node[0];
    SubType = Node[1];
    NodeLen = (UINTN)Node[2] | ((UINTN)Node[3] << 8);
    if ((NodeLen < 4) || ((Offset + NodeLen) > DpLength)) {
      return FALSE;
    }

    if ((Type == MEDIA_DEVICE_PATH) && (SubType == MEDIA_FILEPATH_DP)) {
      PathName = (CONST CHAR16 *)(Node + 4);
      CopyLen  = (NodeLen - 4) / sizeof (CHAR16);
      if ((CopyLen == 0) || (PathName[CopyLen - 1] != L'\0')) {
        return FALSE;
      }

      if (CopyLen > OutFilePathChars) {
        return FALSE;
      }

      for (I = 0; I < CopyLen; I++) {
        OutFilePath[I] = PathName[I];
      }

      OutFilePath[OutFilePathChars - 1] = L'\0';
    }

    Offset += NodeLen;
    if ((Type == END_DEVICE_PATH_TYPE) && (SubType == END_ENTIRE_DEVICE_PATH_SUBTYPE)) {
      EndOffset = Offset;
      break;
    }
  }

  if (EndOffset == 0) {
    return FALSE;
  }

  Copy = AllocatePool (EndOffset);
  if (Copy == NULL) {
    return FALSE;
  }

  CopyMem (Copy, DpBytes, EndOffset);
  *OutPath   = Copy;
  *OutLength = EndOffset;
  return TRUE;
}

STATIC
EFI_STATUS
RogParseBootOption (
  IN  UINT16                BootNumber,
  OUT ROG_BOOT_CANDIDATE    *Candidate
  )
{
  EFI_STATUS    Status;
  CHAR16        VarName[12];
  UINT8         *Raw;
  UINTN         RawSize;
  UINTN         ProbeSize;
  UINT32        Attributes;
  UINT16        FilePathListLength;
  UINTN         DescChars;
  UINTN         DpOffset;
  UINTN         OptionalOffset;
  CONST CHAR16  *Desc;
  BOOLEAN       DpOk;
  UINTN         I;

  ZeroMem (Candidate, sizeof (*Candidate));
  Candidate->BootNumber = BootNumber;
  UnicodeSPrint (VarName, sizeof (VarName), L"Boot%04X", (UINT32)BootNumber);
  for (I = 0; I < ROG_ARRAY_SIZE (Candidate->VariableName); I++) {
    Candidate->VariableName[I] = VarName[I];
    if (VarName[I] == L'\0') {
      break;
    }
  }

  ProbeSize = 0;
  Raw       = NULL;
  Status    = gRT->GetVariable (VarName, &gEfiGlobalVariableGuid, NULL, &ProbeSize, NULL);
  if (Status != EFI_BUFFER_TOO_SMALL) {
    // Some firmware returns EFI_SUCCESS or INVALID_PARAMETER for zero-size probe;
    // use a bounded fixed probe buffer as fallback.
    UINT8  Probe[64];
    UINTN  ProbeLen = sizeof (Probe);
    Status = gRT->GetVariable (VarName, &gEfiGlobalVariableGuid, NULL, &ProbeLen, Probe);
    if (EFI_ERROR (Status) && (Status != EFI_BUFFER_TOO_SMALL)) {
      return Status;
    }

    ProbeSize = ProbeLen;
  }

  if ((ProbeSize < 6) || (ProbeSize > 65536)) {
    return EFI_VOLUME_CORRUPTED;
  }

  Raw = AllocatePool (ProbeSize);
  if (Raw == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }

  RawSize = ProbeSize;
  Status  = gRT->GetVariable (VarName, &gEfiGlobalVariableGuid, NULL, &RawSize, Raw);
  if (EFI_ERROR (Status)) {
    FreePool (Raw);
    return Status;
  }

  Attributes         = ReadUnaligned32 ((UINT32 *)Raw);
  FilePathListLength = ReadUnaligned16 ((UINT16 *)(Raw + 4));
  Candidate->Attributes = Attributes;
  Candidate->Active     = (BOOLEAN)((Attributes & LOAD_OPTION_ACTIVE) != 0);

  Desc     = (CONST CHAR16 *)(Raw + 6);
  DescChars = 0;
  while (((6 + (DescChars + 1) * sizeof (CHAR16)) <= RawSize) && (Desc[DescChars] != L'\0')) {
    DescChars++;
    if (DescChars >= ROG_ARRAY_SIZE (Candidate->Description)) {
      // Keep scanning only up to the option's bounded size; reject absurd names.
      FreePool (Raw);
      return EFI_VOLUME_CORRUPTED;
    }
  }

  if ((6 + (DescChars + 1) * sizeof (CHAR16)) > RawSize) {
    FreePool (Raw);
    return EFI_VOLUME_CORRUPTED;
  }

  for (I = 0; I <= DescChars; I++) {
    Candidate->Description[I] = Desc[I];
  }

  DpOffset = 6 + (DescChars + 1) * sizeof (CHAR16);
  if ((FilePathListLength < 4) || ((DpOffset + FilePathListLength) > RawSize)) {
    FreePool (Raw);
    return EFI_VOLUME_CORRUPTED;
  }

  DpOk = RogExtractFirstDevicePath (
           Raw + DpOffset,
           FilePathListLength,
           &Candidate->DevicePath,
           &Candidate->DevicePathSize,
           Candidate->FilePath,
           ROG_ARRAY_SIZE (Candidate->FilePath)
           );
  if (!DpOk) {
    FreePool (Raw);
    return EFI_VOLUME_CORRUPTED;
  }

  OptionalOffset = DpOffset + FilePathListLength;
  if (OptionalOffset < RawSize) {
    Candidate->OptionalDataSize = RawSize - OptionalOffset;
    Candidate->OptionalData     = AllocatePool (Candidate->OptionalDataSize);
    if (Candidate->OptionalData == NULL) {
      FreePool (Raw);
      RogCandidateFree (Candidate);
      return EFI_OUT_OF_RESOURCES;
    }

    CopyMem (Candidate->OptionalData, Raw + OptionalOffset, Candidate->OptionalDataSize);
  }

  FreePool (Raw);
  Candidate->PathMatchesWindows = RogStrEqCI (Candidate->FilePath, ROG_WINDOWS_BOOTMGR_PATH);
  return EFI_SUCCESS;
}

STATIC
BOOLEAN
RogBootNumberSeenEarlier (
  IN CONST UINT16  *BootOrder,
  IN UINTN         Count,
  IN UINTN         Index
  )
{
  UINTN  I;

  for (I = 0; I < Index; I++) {
    if (BootOrder[I] == BootOrder[Index]) {
      return TRUE;
    }
  }

  return FALSE;
}

STATIC
VOID
EFIAPI
RogSetDiagnostic (
  IN OUT ROG_WINDOWS_BOOT_RESULT  *Result,
  IN EFI_STATUS                   Status,
  IN CONST CHAR8                  *Format,
  ...
  )
{
  VA_LIST  Marker;

  Result->FinalStatus = Status;
  VA_START (Marker, Format);
  AsciiVSPrint (Result->Diagnostic, sizeof (Result->Diagnostic), Format, Marker);
  VA_END (Marker);
  Result->Diagnostic[sizeof (Result->Diagnostic) - 1] = '\0';
}

STATIC
BOOLEAN
RogDevicePathFindHardDriveNode (
  IN  CONST UINT8              *DevicePath,
  OUT HARDDRIVE_DEVICE_PATH    *HdNode
  )
{
  CONST EFI_DEVICE_PATH_PROTOCOL  *Node;
  UINTN                           NodeLen;

  if ((DevicePath == NULL) || (HdNode == NULL)) {
    return FALSE;
  }

  Node = (CONST EFI_DEVICE_PATH_PROTOCOL *)DevicePath;
  while (!IsDevicePathEnd (Node)) {
    NodeLen = DevicePathNodeLength (Node);
    if (NodeLen < sizeof (EFI_DEVICE_PATH_PROTOCOL)) {
      return FALSE;
    }

    if ((DevicePathType (Node) == MEDIA_DEVICE_PATH) &&
        (DevicePathSubType (Node) == MEDIA_HARDDRIVE_DP) &&
        (NodeLen >= sizeof (HARDDRIVE_DEVICE_PATH)))
    {
      CopyMem (HdNode, Node, sizeof (*HdNode));
      return TRUE;
    }

    Node = NextDevicePathNode (Node);
  }

  return FALSE;
}

STATIC
BOOLEAN
RogHardDriveNodesMatch (
  IN CONST HARDDRIVE_DEVICE_PATH  *Left,
  IN CONST HARDDRIVE_DEVICE_PATH  *Right
  )
{
  if ((Left == NULL) || (Right == NULL)) {
    return FALSE;
  }

  return (BOOLEAN)((Left->PartitionNumber == Right->PartitionNumber) &&
                   (Left->PartitionStart == Right->PartitionStart) &&
                   (Left->PartitionSize == Right->PartitionSize) &&
                   (Left->SignatureType == Right->SignatureType) &&
                   (Left->MBRType == Right->MBRType) &&
                   (CompareMem (Left->Signature, Right->Signature, sizeof (Left->Signature)) == 0));
}

/**
  Fallback for firmware whose Boot#### device path uses a short-form HD() node
  (or otherwise does not prefix-match the SimpleFileSystem handle path, which
  makes LocateDevicePath fail on real GIGABYTE/AMI firmware).  Match the HD
  partition node against every SimpleFileSystem handle; if no HD match is
  available, accept the unique handle that actually contains the target file.
**/
STATIC
EFI_STATUS
RogFindVolumeFallback (
  IN  CONST ROG_BOOT_CANDIDATE  *Candidate,
  OUT EFI_HANDLE                *OutHandle,
  OUT BOOLEAN                   *OutHdMatched
  )
{
  EFI_STATUS                    Status;
  EFI_HANDLE                    *Handles;
  UINTN                         HandleCount;
  UINTN                         Index;
  HARDDRIVE_DEVICE_PATH         CandidateHd;
  BOOLEAN                       HasCandidateHd;
  EFI_HANDLE                    FileFallback;
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL  *Sfs;
  EFI_DEVICE_PATH_PROTOCOL      *VolumeDp;
  HARDDRIVE_DEVICE_PATH         VolumeHd;

  *OutHandle    = NULL;
  *OutHdMatched = FALSE;
  Handles       = NULL;
  HandleCount   = 0;
  FileFallback  = NULL;
  HasCandidateHd = RogDevicePathFindHardDriveNode (Candidate->DevicePath, &CandidateHd);

  Status = gBS->LocateHandleBuffer (
                  ByProtocol,
                  &gEfiSimpleFileSystemProtocolGuid,
                  NULL,
                  &HandleCount,
                  &Handles
                  );
  if (EFI_ERROR (Status) || (Handles == NULL)) {
    return EFI_NOT_FOUND;
  }

  for (Index = 0; Index < HandleCount; Index++) {
    if (HasCandidateHd) {
      VolumeDp = NULL;
      if (!EFI_ERROR (gBS->HandleProtocol (Handles[Index], &gEfiDevicePathProtocolGuid, (VOID **)&VolumeDp)) &&
          (VolumeDp != NULL) &&
          RogDevicePathFindHardDriveNode ((CONST UINT8 *)VolumeDp, &VolumeHd) &&
          RogHardDriveNodesMatch (&CandidateHd, &VolumeHd))
      {
        *OutHandle    = Handles[Index];
        *OutHdMatched = TRUE;
        break;
      }
    }

    if (FileFallback == NULL) {
      Sfs = NULL;
      if (!EFI_ERROR (gBS->HandleProtocol (Handles[Index], &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Sfs)) &&
          (Sfs != NULL) &&
          !EFI_ERROR (RogFileExists (Sfs, Candidate->FilePath, NULL)))
      {
        FileFallback = Handles[Index];
      }
    }
  }

  if ((*OutHandle == NULL) && (FileFallback != NULL)) {
    *OutHandle    = FileFallback;
    *OutHdMatched = FALSE;
  }

  FreePool (Handles);
  return (*OutHandle != NULL) ? EFI_SUCCESS : EFI_NOT_FOUND;
}

STATIC
EFI_STATUS
RogValidateWindowsImage (
  IN  ROG_BOOT_CANDIDATE         *Candidate,
  OUT EFI_HANDLE                 *OutVolumeHandle,
  OUT UINT64                     *FileSize
  )
{
  EFI_STATUS         Status;
  EFI_DEVICE_PATH_PROTOCOL  *DpCopy;
  EFI_DEVICE_PATH_PROTOCOL  *DpRemain;
  EFI_HANDLE         VolumeHandle;
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL  *Sfs;
  UINT8              Magic[2];
  CHAR8              PathAscii[300];
  BOOLEAN            LocateFailed;
  BOOLEAN            HdMatched;
  EFI_STATUS         LocateStatus;

  *FileSize        = 0;
  *OutVolumeHandle = NULL;
  UnicodeStrToAsciiStrS (Candidate->FilePath, PathAscii, sizeof (PathAscii));
  if ((Candidate->FilePath[0] != L'\\') || (Candidate->FilePath[1] == L'\0')) {
    RogLog (RogLogError, "WindowsBoot: Boot%04X has an invalid or empty file path '%a'",
            (UINT32)Candidate->BootNumber, PathAscii);
    return EFI_NOT_FOUND;
  }

  DpCopy = DuplicateDevicePath ((EFI_DEVICE_PATH_PROTOCOL *)Candidate->DevicePath);
  if (DpCopy == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }

  DpRemain     = DpCopy;
  VolumeHandle = NULL;
  LocateStatus = gBS->LocateDevicePath (&gEfiSimpleFileSystemProtocolGuid, &DpRemain, &VolumeHandle);
  FreePool (DpCopy);
  LocateFailed = (BOOLEAN)(EFI_ERROR (LocateStatus) || (VolumeHandle == NULL));

  if (LocateFailed) {
    // Real firmware (observed on GIGABYTE B760M) can expose a Boot#### device
    // path whose HD() node does not prefix-match the SFS handle path, so
    // LocateDevicePath returns NOT_FOUND even though the file is on the ESP.
    HdMatched = FALSE;
    Status = RogFindVolumeFallback (Candidate, &VolumeHandle, &HdMatched);
    if (EFI_ERROR (Status) || (VolumeHandle == NULL)) {
      RogLog (RogLogError,
              "WindowsBoot: SimpleFileSystem volume for boot entry not found (%a; fallback scan also found no volume with %a)",
              RogDebugStatusName (LocateStatus), PathAscii);
      return EFI_NOT_FOUND;
    }
    RogLog (RogLogInfo,
            "WindowsBoot: LocateDevicePath failed (%a); fallback volume scan matched handle=%p hdMatch=%u for %a",
            RogDebugStatusName (LocateStatus), VolumeHandle, (UINT32)HdMatched, PathAscii);
  } else {
    RogLog (RogLogInfo, "WindowsBoot: LocateDevicePath found SimpleFileSystem handle=%p for Boot%04X",
            VolumeHandle, (UINT32)Candidate->BootNumber);
  }

  Sfs = NULL;
  Status = gBS->HandleProtocol (VolumeHandle, &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Sfs);
  if (EFI_ERROR (Status) || (Sfs == NULL)) {
    return EFI_NOT_FOUND;
  }

  Status = RogFileExists (Sfs, Candidate->FilePath, FileSize);
  if (EFI_ERROR (Status)) {
    RogLog (RogLogError, "WindowsBoot: target %a does not exist or is unreadable on the selected volume (%a)",
            PathAscii, RogDebugStatusName (Status));
    return EFI_NOT_FOUND;
  }

  Status = RogFileReadFirstBytes (Sfs, Candidate->FilePath, Magic, sizeof (Magic));
  if (EFI_ERROR (Status)) {
    RogLog (RogLogError, "WindowsBoot: cannot read first bytes of target %a (%a)",
            PathAscii, RogDebugStatusName (Status));
    return Status;
  }

  if ((Magic[0] != 'M') || (Magic[1] != 'Z')) {
    RogLog (RogLogError, "WindowsBoot: target %a is not a PE/COFF image (magic %02x %02x)",
            PathAscii, Magic[0], Magic[1]);
    return EFI_LOAD_ERROR;
  }

  *OutVolumeHandle = VolumeHandle;
  RogLog (RogLogInfo, "WindowsBoot: volume found, target %a readable, PE magic OK, size=%lu bytes",
          PathAscii, *FileSize);
  return EFI_SUCCESS;
}

EFI_STATUS
RogWindowsBootChainload (
  IN  CONST ROG_CONFIG            *Config,
  OUT ROG_WINDOWS_BOOT_RESULT     *Result
  )
{
  EFI_STATUS         Status;
  UINT16             *BootOrder;
  UINTN              BootOrderSize;
  UINTN              BootOrderCount;
  UINTN              Index;
  ROG_BOOT_CANDIDATE Candidates[ROG_MAX_CANDIDATES];
  UINTN              CandidateCount;
  ROG_BOOT_CANDIDATE *Chosen;
  ROG_BOOT_CANDIDATE Scratch;
  UINT16             ManualNumber;
  BOOLEAN            UseManual;
  ROG_BOOT_CANDIDATE *ManualCandidate;
  UINT64             TargetFileSize;
  EFI_HANDLE         TargetVolumeHandle;
  EFI_DEVICE_PATH_PROTOCOL  *LoadPath;
  EFI_HANDLE         ChildHandle;
  EFI_LOADED_IMAGE_PROTOCOL  *ChildLoadedImage;
  UINTN              ExitDataSize;
  CHAR16             *ExitData;

  if ((Config == NULL) || (Result == NULL)) {
    return EFI_INVALID_PARAMETER;
  }

  ZeroMem (Result, sizeof (*Result));
  Result->FinalStatus = EFI_NOT_FOUND;
  CandidateCount      = 0;
  Chosen              = NULL;
  ManualCandidate     = NULL;
  UseManual           = FALSE;
  ManualNumber        = 0;
  BootOrder           = NULL;
  ChildHandle         = NULL;
  ChildLoadedImage    = NULL;

  RogLogEvent ("CHAINLOAD_BEGIN");

  if (Config->WindowsBootEntry[0] != L'\0') {
    if (!RogParseManualBootNumber (Config->WindowsBootEntry, &ManualNumber)) {
      AsciiSPrint (Result->Diagnostic, sizeof (Result->Diagnostic),
                   "Manual BootEntry value is invalid (use Boot#### or 4 hex digits)");
      RogSetDiagnostic (Result, EFI_INVALID_PARAMETER, "Manual BootEntry value is invalid (use Boot#### or 4 hex digits)");
      RogLog (RogLogError, "WindowsBoot: %a", Result->Diagnostic);
      goto Done;
    }

    UseManual = TRUE;
    RogLog (RogLogInfo, "WindowsBoot: manual selector active: Boot%04X", (UINT32)ManualNumber);
  } else if (!Config->WindowsAutoDetect) {
    RogSetDiagnostic (Result, EFI_NOT_FOUND, "AutoDetect=0 and no manual BootEntry configured; refusing to guess");
    RogLog (RogLogError, "WindowsBoot: %a", Result->Diagnostic);
    goto Done;
  }

  BootOrderSize = 0;
  Status = gRT->GetVariable (L"BootOrder", &gEfiGlobalVariableGuid, NULL, &BootOrderSize, NULL);
  if (Status != EFI_BUFFER_TOO_SMALL) {
    RogSetDiagnostic (Result, EFI_NOT_FOUND, "BootOrder variable is missing or empty (status %a)",
                      RogDebugStatusName (Status));
    RogLog (RogLogError, "WindowsBoot: %a", Result->Diagnostic);
    goto Done;
  }

  BootOrder = AllocatePool (BootOrderSize);
  if (BootOrder == NULL) {
    RogSetDiagnostic (Result, EFI_OUT_OF_RESOURCES, "Out of memory reading BootOrder");
    goto Done;
  }

  Status = gRT->GetVariable (L"BootOrder", &gEfiGlobalVariableGuid, NULL, &BootOrderSize, BootOrder);
  if (EFI_ERROR (Status) || (BootOrderSize < sizeof (UINT16)) || ((BootOrderSize % sizeof (UINT16)) != 0)) {
    RogSetDiagnostic (Result, EFI_VOLUME_CORRUPTED, "BootOrder is unreadable or malformed (status %a, size %lu)",
                      RogDebugStatusName (Status), (UINT64)BootOrderSize);
    RogLog (RogLogError, "WindowsBoot: %a", Result->Diagnostic);
    goto Done;
  }

  BootOrderCount      = BootOrderSize / sizeof (UINT16);
  Result->BootOrderCount = (UINT32)BootOrderCount;
  RogLog (RogLogInfo, "WindowsBoot: BootOrder has %lu entries", (UINT64)BootOrderCount);

  for (Index = 0; Index < BootOrderCount; Index++) {
    UINT16  BootNumber = BootOrder[Index];
    BOOLEAN NameMatch;
    CHAR8   DescAscii[160];
    CHAR8   PathAscii[300];

    if (RogBootNumberSeenEarlier (BootOrder, BootOrderCount, Index)) {
      continue;
    }

    Status = RogParseBootOption (BootNumber, &Scratch);
    if (EFI_ERROR (Status)) {
      RogLog (RogLogWarn, "WindowsBoot: Boot%04X could not be parsed (%a), skipped",
              (UINT32)BootNumber, RogDebugStatusName (Status));
      continue;
    }

    NameMatch               = RogStrEqCI (Scratch.Description, Config->WindowsTarget);
    Scratch.NameMatches     = NameMatch;
    Scratch.PathMatchesWindows = RogStrEqCI (Scratch.FilePath, ROG_WINDOWS_BOOTMGR_PATH);
    if (Scratch.Active) {
      if (NameMatch) {
        Result->NameMatchCount++;
      } else if (Scratch.PathMatchesWindows) {
        Result->PathOnlyMatchCount++;
      }
    }

    UnicodeStrToAsciiStrS (Scratch.Description, DescAscii, sizeof (DescAscii));
    UnicodeStrToAsciiStrS (Scratch.FilePath, PathAscii, sizeof (PathAscii));
    RogLog (RogLogInfo, "WindowsBoot: Boot%04X active=%u desc=\"%a\" path=\"%a\" nameMatch=%u pathMatch=%u",
            (UINT32)BootNumber, (UINT32)Scratch.Active,
            DescAscii, PathAscii, (UINT32)NameMatch, (UINT32)Scratch.PathMatchesWindows);

    if (Scratch.Active && NameMatch && !(UseManual && (BootNumber == ManualNumber))) {
      if (CandidateCount < ROG_MAX_CANDIDATES) {
        Candidates[CandidateCount++] = Scratch;
        ZeroMem (&Scratch, sizeof (Scratch));
        continue;
      }

      RogLog (RogLogWarn, "WindowsBoot: more than %u matching entries; truncating candidate list", ROG_MAX_CANDIDATES);
    }

    if (UseManual && (BootNumber == ManualNumber) && Scratch.Active) {
      // An explicit BootEntry may target any active Boot#### in BootOrder,
      // including custom loaders such as \EFI\HackBGRT\loader.efi.
      if (ManualCandidate == NULL) {
        ManualCandidate = AllocatePool (sizeof (*ManualCandidate));
        if (ManualCandidate != NULL) {
          *ManualCandidate = Scratch;
          ZeroMem (&Scratch, sizeof (Scratch));
        }
      } else {
        RogLog (RogLogWarn, "WindowsBoot: duplicate manual Boot%04X entry ignored", (UINT32)ManualNumber);
      }
    }

    RogCandidateFree (&Scratch);
  }

  if (UseManual) {
    if (ManualCandidate == NULL) {
      RogSetDiagnostic (Result, EFI_NOT_FOUND,
                        "Manual Boot%04X not found in BootOrder or inactive",
                        (UINT32)ManualNumber);
      RogLog (RogLogError, "WindowsBoot: %a", Result->Diagnostic);
      goto Done;
    }

    Chosen = ManualCandidate;
    Result->UsedManualSelector = TRUE;
  } else {
    if (CandidateCount == 0) {
      RogSetDiagnostic (Result, EFI_NOT_FOUND,
                        "No active chainload target entry found (targetMatches=0, pathOnlyMatches=%u); not guessing",
                        Result->PathOnlyMatchCount);
      RogLog (RogLogError, "WindowsBoot: %a", Result->Diagnostic);
      goto Done;
    }

    if (CandidateCount > 1) {
      RogSetDiagnostic (Result, EFI_SECURITY_VIOLATION,
                        "Multiple active chainload target entries found (%u); set [Windows] BootEntry=Boot#### explicitly",
                        (UINT32)CandidateCount);
      RogLog (RogLogError, "WindowsBoot: %a", Result->Diagnostic);
      goto Done;
    }

    Chosen = &Candidates[0];
    Result->AutoDetected = TRUE;
    RogLog (RogLogInfo, "WindowsBoot: unique auto-detected entry Boot%04X", (UINT32)Chosen->BootNumber);
  }

  Result->EntryChosen = TRUE;
  Result->BootNumber  = Chosen->BootNumber;
  CopyMem (Result->VariableName, Chosen->VariableName, sizeof (Result->VariableName));
  CopyMem (Result->Description, Chosen->Description, sizeof (Result->Description));
  CopyMem (Result->FilePath, Chosen->FilePath, sizeof (Result->FilePath));
  Result->VariableName[ROG_ARRAY_SIZE (Result->VariableName) - 1] = L'\0';
  Result->Description[ROG_ARRAY_SIZE (Result->Description) - 1]     = L'\0';
  Result->FilePath[ROG_ARRAY_SIZE (Result->FilePath) - 1]           = L'\0';

  TargetVolumeHandle = NULL;
  LoadPath           = NULL;
  Status = RogValidateWindowsImage (Chosen, &TargetVolumeHandle, &TargetFileSize);
  if (EFI_ERROR (Status)) {
    RogSetDiagnostic (Result, Status,
                      "Selected Boot%04X failed validation: EFI file missing, unreadable, wrong path, or not PE",
                      (UINT32)Chosen->BootNumber);
    RogLog (RogLogError, "WindowsBoot: %a", Result->Diagnostic);
    goto Done;
  }

  Result->TargetFileSize = TargetFileSize;
  {
    CHAR8  ChosenDescAscii[160];
    CHAR8  ChosenPathAscii[300];

    UnicodeStrToAsciiStrS (Chosen->Description, ChosenDescAscii, sizeof (ChosenDescAscii));
    UnicodeStrToAsciiStrS (Chosen->FilePath, ChosenPathAscii, sizeof (ChosenPathAscii));
    RogLog (RogLogInfo, "WindowsBoot: booting Boot%04X \"%a\" -> \"%a\"",
            (UINT32)Chosen->BootNumber, ChosenDescAscii, ChosenPathAscii);
  }

  // Build a full device path from the verified volume handle + file path.
  // This works for both full and short-form Boot#### device paths.
  LoadPath = FileDevicePath (TargetVolumeHandle, Chosen->FilePath);
  if (LoadPath == NULL) {
    RogLog (RogLogWarn, "WindowsBoot: FileDevicePath allocation failed; using original Boot#### device path");
  }

  RogLogEvent ("CHAINLOAD_LOADIMAGE");
  Status = gBS->LoadImage (
                  FALSE,
                  gImageHandle,
                  (LoadPath != NULL) ? LoadPath : (EFI_DEVICE_PATH_PROTOCOL *)Chosen->DevicePath,
                  NULL,
                  0,
                  &ChildHandle
                  );
  if (LoadPath != NULL) {
    FreePool (LoadPath);
  }
  Result->LoadImageCalled = TRUE;
  if (EFI_ERROR (Status) || (ChildHandle == NULL)) {
    RogSetDiagnostic (Result, Status, "LoadImage(target) failed: %a (0x%lx)",
                      RogDebugStatusName (Status), (UINT64)Status);
    RogLog (RogLogError, "WindowsBoot: %a", Result->Diagnostic);
    goto Done;
  }

  if (Chosen->OptionalDataSize > 0) {
    Status = gBS->HandleProtocol (ChildHandle, &gEfiLoadedImageProtocolGuid, (VOID **)&ChildLoadedImage);
    if (!EFI_ERROR (Status) && (ChildLoadedImage != NULL)) {
      ChildLoadedImage->LoadOptions     = Chosen->OptionalData;
      ChildLoadedImage->LoadOptionsSize = (UINT32)Chosen->OptionalDataSize;
      RogLog (RogLogInfo, "WindowsBoot: passing %lu bytes of Boot#### OptionalData to child LoadedImage",
              (UINT64)Chosen->OptionalDataSize);
    } else {
      RogLog (RogLogWarn, "WindowsBoot: child LoadedImage not available; OptionalData not attached");
    }
  }

  RogLog (RogLogInfo, "WindowsBoot: LoadImage succeeded, child handle=%p", ChildHandle);
  RogLogEvent ("CHAINLOAD_STARTIMAGE");
  // Persist the chain-load record before transferring control: a real Windows
  // Boot Manager (or our test stub) normally never returns to RogBoot.
  RogLogFlush ();
  Result->StartImageCalled = TRUE;
  ExitDataSize = 0;
  ExitData     = NULL;
  Status       = gBS->StartImage (ChildHandle, &ExitDataSize, &ExitData);
  if (ExitData != NULL) {
    FreePool (ExitData);
  }

  if (EFI_ERROR (Status)) {
    RogSetDiagnostic (Result, Status, "StartImage(target) failed: %a (0x%lx), exitDataSize=%lu",
                      RogDebugStatusName (Status), (UINT64)Status, (UINT64)ExitDataSize);
    RogLog (RogLogError, "WindowsBoot: %a", Result->Diagnostic);
    gBS->UnloadImage (ChildHandle);
    goto Done;
  }

  Result->ChildExitedNormally = TRUE;
  Result->FinalStatus         = EFI_SUCCESS;
  AsciiSPrint (Result->Diagnostic, sizeof (Result->Diagnostic),
               "StartImage returned normally; chainloaded target exited back to RogBoot");
  RogLog (RogLogWarn, "WindowsBoot: %a", Result->Diagnostic);
  RogLogEvent ("CHAINLOAD_CHILD_RETURNED");

Done:
  if (BootOrder != NULL) {
    FreePool (BootOrder);
  }

  if (ManualCandidate != NULL) {
    RogCandidateFree (ManualCandidate);
    FreePool (ManualCandidate);
  }

  for (Index = 0; Index < CandidateCount; Index++) {
    RogCandidateFree (&Candidates[Index]);
  }

  if (EFI_ERROR (Result->FinalStatus)) {
    RogLogEvent ("CHAINLOAD_FAIL");
  } else {
    RogLogEvent ("CHAINLOAD_DONE");
  }

  RogWindowsBootLogResult (Result);
  return Result->FinalStatus;
}

VOID
RogWindowsBootLogResult (
  IN CONST ROG_WINDOWS_BOOT_RESULT  *Result
  )
{
  if (Result == NULL) {
    return;
  }

  RogLog (RogLogInfo, "WindowsBoot: result status=%a (0x%lx) bootOrder=%u nameMatches=%u pathOnlyMatches=%u chosen=%a bootEntry=%04X loadImage=%u startImage=%u childReturned=%u",
          RogDebugStatusName (Result->FinalStatus), (UINT64)Result->FinalStatus,
          Result->BootOrderCount, Result->NameMatchCount, Result->PathOnlyMatchCount,
          Result->EntryChosen ? "YES" : "NO",
          (UINT32)Result->BootNumber,
          (UINT32)Result->LoadImageCalled, (UINT32)Result->StartImageCalled,
          (UINT32)Result->ChildExitedNormally);
  RogLog (RogLogInfo, "WindowsBoot: diagnostic=\"%a\"", Result->Diagnostic);
}