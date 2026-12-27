/** @file
  Secure Boot state detection.

  Reads the standard UEFI global variables SecureBoot, SetupMode, AuditMode,
  DeployedMode and reports presence/size of PK, KEK, db, dbx.  It never writes,
  deletes or changes any Secure Boot variable.

  Whether the *running* image passed signature verification is only observable
  by firmware before UEFI hands control to it.  Inside the image we can report
  SecureBoot state and whether the PE image carries an Authenticode certificate
  table.  If SecureBoot=1 and this code is executing, the firmware's launch
  policy accepted the image (either embedded certificate/hash or another
  policy decision); rejection happens before our entry point is reached.

  SPDX-License-Identifier: LicenseRef-MITNC-1.1
  Rights-Reserved: TDM reserved under EU 2019/790 Art. 4(3), subject to LICENSE
**/

#include "SecureBoot.h"
#include "../Debug/RogDebug.h"
#include <IndustryStandard/PeImage.h>
#include <Guid/ImageAuthentication.h>

STATIC
VOID
RogReadBoolVariable (
  IN  CONST CHAR16  *Name,
  OUT BOOLEAN       *Present,
  OUT BOOLEAN       *Value
  )
{
  EFI_STATUS  Status;
  UINT8       Byte;
  UINTN       Size;

  *Present = FALSE;
  *Value   = FALSE;
  Byte     = 0;
  Size     = sizeof (Byte);
  Status   = gRT->GetVariable ((CHAR16 *)Name, &gEfiGlobalVariableGuid, NULL, &Size, &Byte);
  if (!EFI_ERROR (Status) && (Size == sizeof (Byte))) {
    *Present = TRUE;
    *Value   = (BOOLEAN)(Byte != 0);
  }
}

STATIC
VOID
RogReadVariableInfo (
  IN  CONST CHAR16  *Name,
  IN  CONST EFI_GUID *VendorGuid,
  OUT BOOLEAN       *Present,
  OUT UINTN         *Size
  )
{
  EFI_STATUS  Status;
  UINT8       Probe[16];
  UINTN       ProbeSize;

  *Present  = FALSE;
  *Size     = 0;
  ProbeSize = sizeof (Probe);
  ZeroMem (Probe, sizeof (Probe));
  Status = gRT->GetVariable ((CHAR16 *)Name, (EFI_GUID *)VendorGuid, NULL, &ProbeSize, Probe);
  if (!EFI_ERROR (Status)) {
    *Present = TRUE;
    *Size    = ProbeSize;
  } else if (Status == EFI_BUFFER_TOO_SMALL) {
    *Present = TRUE;
    *Size    = ProbeSize;
  }
}

// Firmware broadly agrees that db/dbx live in the EFI_IMAGE_SECURITY_DATABASE_GUID
// namespace, while PK/KEK placement differs between implementations (the UEFI
// specification allows the global variable namespace for PK/KEK, and OVMF does
// exactly that).  Probe the image-security namespace first and fall back to the
// global namespace, so the reported presence flags reflect what the firmware
// actually exposes.  Read-only: these variables are never written here.
STATIC
VOID
RogReadSecurityVariableInfo (
  IN  CONST CHAR16  *Name,
  OUT BOOLEAN       *Present,
  OUT UINTN         *Size
  )
{
  RogReadVariableInfo (Name, &gEfiImageSecurityDatabaseGuid, Present, Size);
  if (!*Present) {
    RogReadVariableInfo (Name, &gEfiGlobalVariableGuid, Present, Size);
  }
}

STATIC
VOID
RogDetectPeCertificateTable (
  IN  EFI_LOADED_IMAGE_PROTOCOL  *LoadedImage,
  OUT BOOLEAN                    *HasCertTable,
  OUT UINT32                     *CertTableSize
  )
{
  EFI_IMAGE_DOS_HEADER         Dos;
  EFI_IMAGE_NT_HEADERS64       Nt;
  UINT64                       ImageSize;
  UINT64                       NtOffset;
  EFI_IMAGE_DATA_DIRECTORY     CertDir;
  CONST UINT8                  *Base;

  *HasCertTable  = FALSE;
  *CertTableSize = 0;
  if ((LoadedImage == NULL) || (LoadedImage->ImageBase == NULL)) {
    return;
  }

  Base      = (CONST UINT8 *)LoadedImage->ImageBase;
  ImageSize = LoadedImage->ImageSize;
  if (ImageSize < sizeof (EFI_IMAGE_DOS_HEADER)) {
    return;
  }

  CopyMem (&Dos, Base, sizeof (Dos));
  if (Dos.e_magic != EFI_IMAGE_DOS_SIGNATURE) {
    return;
  }

  NtOffset = (UINT64)(UINT32)Dos.e_lfanew;
  if ((NtOffset > ImageSize) || ((ImageSize - NtOffset) < sizeof (Nt))) {
    return;
  }

  CopyMem (&Nt, Base + NtOffset, sizeof (Nt));
  if ((Nt.Signature != EFI_IMAGE_NT_SIGNATURE) ||
      (Nt.OptionalHeader.Magic != EFI_IMAGE_NT_OPTIONAL_HDR64_MAGIC))
  {
    return;
  }

  CertDir = Nt.OptionalHeader.DataDirectory[EFI_IMAGE_DIRECTORY_ENTRY_SECURITY];
  if ((CertDir.VirtualAddress != 0) && (CertDir.Size >= 8)) {
    // VirtualAddress in the security directory is a file offset, not an RVA;
    // the certificate table is not mapped into memory, so only report it.
    *HasCertTable  = TRUE;
    *CertTableSize = CertDir.Size;
  }
}

VOID
RogSecureBootRead (
  IN  EFI_LOADED_IMAGE_PROTOCOL  *LoadedImage,
  OUT ROG_SECURE_BOOT_INFO       *Info
  )
{
  if (Info == NULL) {
    return;
  }

  ZeroMem (Info, sizeof (*Info));
  RogReadBoolVariable (L"SecureBoot", &Info->SecureBootPresent, &Info->SecureBootEnabled);
  RogReadBoolVariable (L"SetupMode", &Info->SetupModePresent, &Info->SetupMode);
  RogReadBoolVariable (L"AuditMode", &Info->AuditModePresent, &Info->AuditMode);
  RogReadBoolVariable (L"DeployedMode", &Info->DeployedModePresent, &Info->DeployedMode);
  // Presence/size only; these variables are never written by RogBoot.
  RogReadSecurityVariableInfo (L"PK", &Info->PkPresent, &Info->PkSize);
  RogReadSecurityVariableInfo (L"KEK", &Info->KekPresent, &Info->KekSize);
  RogReadSecurityVariableInfo (L"db", &Info->DbPresent, &Info->DbSize);
  RogReadSecurityVariableInfo (L"dbx", &Info->DbxPresent, &Info->DbxSize);
  RogDetectPeCertificateTable (LoadedImage, &Info->ImageHasCertTable, &Info->ImageCertTableSize);
}

CONST CHAR8 *
RogSecureBootStateName (
  IN CONST ROG_SECURE_BOOT_INFO  *Info
  )
{
  if (Info == NULL) {
    return "UNKNOWN";
  }

  if (!Info->SecureBootPresent) {
    return "NOT_PRESENT";
  }

  return Info->SecureBootEnabled ? "ENABLED" : "DISABLED";
}

VOID
RogSecureBootLog (
  IN CONST ROG_SECURE_BOOT_INFO  *Info
  )
{
  if (Info == NULL) {
    return;
  }

  RogLog (RogLogInfo, "SecureBoot: state=%a variable=%a SetupMode=%a(%u) AuditMode=%a(%u) DeployedMode=%a(%u)",
          RogSecureBootStateName (Info),
          Info->SecureBootPresent ? "present" : "absent",
          Info->SetupModePresent ? "present" : "absent",
          (UINT32)Info->SetupMode,
          Info->AuditModePresent ? "present" : "absent",
          (UINT32)Info->AuditMode,
          Info->DeployedModePresent ? "present" : "absent",
          (UINT32)Info->DeployedMode);
  RogLog (RogLogInfo, "SecureBoot: PK=%a(%lu) KEK=%a(%lu) db=%a(%lu) dbx=%a(%lu) [presence only, never modified]",
          Info->PkPresent ? "present" : "absent", (UINT64)Info->PkSize,
          Info->KekPresent ? "present" : "absent", (UINT64)Info->KekSize,
          Info->DbPresent ? "present" : "absent", (UINT64)Info->DbSize,
          Info->DbxPresent ? "present" : "absent", (UINT64)Info->DbxSize);
  RogLog (RogLogInfo, "SecureBoot: PE certificate table=%a (%u bytes)",
          Info->ImageHasCertTable ? "PRESENT" : "ABSENT", Info->ImageCertTableSize);

  if (Info->SecureBootPresent && Info->SecureBootEnabled) {
    RogLog (RogLogInfo, "SecureBoot: launch state=ACCEPTED_BY_FIRMWARE (this image is running with SecureBoot enabled)");
  } else {
    RogLog (RogLogInfo, "SecureBoot: launch state=UNENFORCED (Safe to run unsigned development EFI on this test unit)");
  }
}