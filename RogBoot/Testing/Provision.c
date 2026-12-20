/** @file
  Test-only provisioning UEFI application (QEMU/OVMF chain-load tests).

  Run once as \EFI\BOOT\BOOTX64.EFI on a disposable test FAT image.  It writes
  Boot0010 ("Windows Boot Manager" -> \EFI\Microsoft\Boot\bootmgfw.efi stub),
  Boot0011 ("ROG Boot Test" -> \EFI\ROG\RogBoot.efi) and BootOrder={0011,0010}
  into the VM's disposable OVMF NVRAM, then resets.  Optional marker files add
  Boot0012 (MULTI.TAG, duplicate Windows Boot Manager description) and
  Boot0013 (HACKBGRT.TAG, "HackBGRT" -> \EFI\HackBGRT\loader.efi stub),
  Boot0014 (SHORTFORM.TAG, "HackBGRT" with a short-form HD()+filepath DP, like real firmware).
  Never run on a real PC.
**/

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
#include <Protocol/DevicePath.h>
#include <Guid/GlobalVariable.h>
#include <Guid/FileInfo.h>

#define TEST_WINDOWS_BOOT_NUMBER  0x0010U
#define TEST_ROGBOOT_BOOT_NUMBER  0x0011U


STATIC
VOID
TruncateFile (
  IN EFI_FILE_PROTOCOL  *File,
  IN UINT64             Size
  )
{
  UINT8          Buffer[512];
  UINTN          InfoSize;
  EFI_FILE_INFO  *Info;

  if (File == NULL) {
    return;
  }

  InfoSize = sizeof (Buffer);
  Info     = (EFI_FILE_INFO *)Buffer;
  if (!EFI_ERROR (File->GetInfo (File, &gEfiFileInfoGuid, &InfoSize, Info))) {
    Info->FileSize = Size;
    File->SetInfo (File, &gEfiFileInfoGuid, InfoSize, Info);
  }
}

STATIC
VOID
WriteTextFile (
  IN EFI_SIMPLE_FILE_SYSTEM_PROTOCOL  *Sfs,
  IN CONST CHAR16                     *Path,
  IN CONST CHAR8                      *Text
  )
{
  EFI_STATUS         Status;
  EFI_FILE_PROTOCOL  *Root = NULL;
  EFI_FILE_PROTOCOL  *File = NULL;
  UINTN              Len;

  if (Sfs == NULL) {
    return;
  }

  Status = Sfs->OpenVolume (Sfs, &Root);
  if (EFI_ERROR (Status) || (Root == NULL)) {
    return;
  }

  Status = Root->Open (Root, &File, (CHAR16 *)Path, EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE | EFI_FILE_MODE_CREATE, 0);
  if (!EFI_ERROR (Status) && (File != NULL)) {
    Len = AsciiStrLen (Text);
    File->SetPosition (File, 0);
    File->Write (File, &Len, (VOID *)Text);
    File->Flush (File);
    TruncateFile (File, AsciiStrLen (Text));
    File->Close (File);
  }

  Root->Close (Root);
}

STATIC
EFI_STATUS
CheckFileExists (
  IN EFI_SIMPLE_FILE_SYSTEM_PROTOCOL  *Sfs,
  IN CONST CHAR16                     *Path
  )
{
  EFI_STATUS         Status;
  EFI_FILE_PROTOCOL  *Root = NULL;
  EFI_FILE_PROTOCOL  *File = NULL;

  Status = Sfs->OpenVolume (Sfs, &Root);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Status = Root->Open (Root, &File, (CHAR16 *)Path, EFI_FILE_MODE_READ, 0);
  if (!EFI_ERROR (Status) && (File != NULL)) {
    File->Close (File);
  }

  Root->Close (Root);
  return Status;
}

STATIC
EFI_STATUS
SetBootOption (
  IN UINT16                         BootNumber,
  IN CONST CHAR16                   *Description,
  IN CONST EFI_DEVICE_PATH_PROTOCOL *FilePath
  )
{
  UINT8      *Option;
  UINTN      DescLen;
  UINTN      PathLen;
  UINTN      Total;
  UINT16     PathLen16;
  CHAR16     VarName[12];

  DescLen = StrSize (Description);
  PathLen = GetDevicePathSize ((EFI_DEVICE_PATH_PROTOCOL *)FilePath);
  if ((PathLen == 0) || (PathLen > 0xFFFF)) {
    return EFI_INVALID_PARAMETER;
  }

  PathLen16 = (UINT16)PathLen;
  Total     = sizeof (UINT32) + sizeof (UINT16) + DescLen + PathLen;
  Option    = AllocateZeroPool (Total);
  if (Option == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }

  *(UINT32 *)(Option) = LOAD_OPTION_ACTIVE;
  CopyMem (Option + sizeof (UINT32), &PathLen16, sizeof (UINT16));
  CopyMem (Option + sizeof (UINT32) + sizeof (UINT16), Description, DescLen);
  CopyMem (Option + sizeof (UINT32) + sizeof (UINT16) + DescLen, FilePath, PathLen);

  UnicodeSPrint (VarName, sizeof (VarName), L"Boot%04X", (UINT32)BootNumber);
  return gRT->SetVariable (
                VarName,
                &gEfiGlobalVariableGuid,
                EFI_VARIABLE_NON_VOLATILE | EFI_VARIABLE_BOOTSERVICE_ACCESS | EFI_VARIABLE_RUNTIME_ACCESS,
                Total,
                Option
                );
}

EFI_STATUS
EFIAPI
UefiMain (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS                     Status;
  EFI_LOADED_IMAGE_PROTOCOL      *Loaded;
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *Sfs;
  EFI_DEVICE_PATH_PROTOCOL       *WindowsDp;
  EFI_DEVICE_PATH_PROTOCOL       *RogDp;
  UINTN                           OrderCount;
  EFI_DEVICE_PATH_PROTOCOL       *AltDp;
  EFI_DEVICE_PATH_PROTOCOL       *HackDp;
  EFI_DEVICE_PATH_PROTOCOL       *ShortDp;
  EFI_DEVICE_PATH_PROTOCOL       *VolumeDp;
  EFI_DEVICE_PATH_PROTOCOL       *Node;
  EFI_DEVICE_PATH_PROTOCOL       *HdOnly;
  EFI_DEVICE_PATH_PROTOCOL       *FileOnly;
  UINTN                           HdLen;
  BOOLEAN                         FoundHd;
  UINT16                          BootOrder[5];
  CHAR8                           Log[512];
  UINTN                           Pos;

  Loaded = NULL;
  Sfs    = NULL;
  Status = gBS->HandleProtocol (ImageHandle, &gEfiLoadedImageProtocolGuid, (VOID **)&Loaded);
  if (EFI_ERROR (Status) || (Loaded == NULL) || (Loaded->DeviceHandle == NULL)) {
    return EFI_NOT_FOUND;
  }

  Status = gBS->HandleProtocol (Loaded->DeviceHandle, &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Sfs);
  if (EFI_ERROR (Status) || (Sfs == NULL)) {
    return EFI_NOT_FOUND;
  }

  WindowsDp = FileDevicePath (Loaded->DeviceHandle, L"\\EFI\\Microsoft\\Boot\\bootmgfw.efi");
  RogDp     = FileDevicePath (Loaded->DeviceHandle, L"\\EFI\\ROG\\RogBoot.efi");
  if ((WindowsDp == NULL) || (RogDp == NULL)) {
    return EFI_OUT_OF_RESOURCES;
  }

  Pos = AsciiSPrint (Log, sizeof (Log), "TEST PROVISION\r\n");
  Pos += AsciiSPrint (Log + Pos, sizeof (Log) - Pos, "volume dp=%a\r\n", DevicePathFromHandle (Loaded->DeviceHandle) != NULL ? "present" : "MISSING");
  Pos += AsciiSPrint (Log + Pos, sizeof (Log) - Pos, "bootmgfw stub exists=%a\r\n", EFI_ERROR (CheckFileExists (Sfs, L"\\EFI\\Microsoft\\Boot\\bootmgfw.efi")) ? "NO" : "YES");
  Pos += AsciiSPrint (Log + Pos, sizeof (Log) - Pos, "RogBoot.efi exists=%a\r\n", EFI_ERROR (CheckFileExists (Sfs, L"\\EFI\\ROG\\RogBoot.efi")) ? "NO" : "YES");

  Status = SetBootOption (TEST_WINDOWS_BOOT_NUMBER, L"Windows Boot Manager", WindowsDp);
  Pos += AsciiSPrint (Log + Pos, sizeof (Log) - Pos, "Set Boot0010=%a\r\n", EFI_ERROR (Status) ? "FAIL" : "OK");
  Status = SetBootOption (TEST_ROGBOOT_BOOT_NUMBER, L"ROG Boot Test", RogDp);
  Pos += AsciiSPrint (Log + Pos, sizeof (Log) - Pos, "Set Boot0011=%a\r\n", EFI_ERROR (Status) ? "FAIL" : "OK");

  BootOrder[0] = TEST_ROGBOOT_BOOT_NUMBER;
  BootOrder[1] = TEST_WINDOWS_BOOT_NUMBER;
  OrderCount   = 2;

  // Optional ambiguity test: MULTI.TAG adds a second entry with the same
  // Windows Boot Manager description but a different file, so RogBoot must
  // refuse to guess and report multiple candidates.
  if (!EFI_ERROR (CheckFileExists (Sfs, L"\\EFI\\ROG\\MULTI.TAG"))) {
    AltDp = FileDevicePath (Loaded->DeviceHandle, L"\\EFI\\Microsoft\\Boot\\altboot.efi");
    Status = SetBootOption (0x0012U, L"Windows Boot Manager", AltDp);
    Pos += AsciiSPrint (Log + Pos, sizeof (Log) - Pos, "Set Boot0012(alt)=%a\r\n", EFI_ERROR (Status) ? "FAIL" : "OK");
    BootOrder[OrderCount++] = 0x0012U;
  }

  // Optional HackBGRT-style custom target: description "HackBGRT" with a
  // non-bootmgfw.efi path; RogBoot must validate and load the entry's actual file.
  if (!EFI_ERROR (CheckFileExists (Sfs, L"\\EFI\\ROG\\HACKBGRT.TAG"))) {
    HackDp = FileDevicePath (Loaded->DeviceHandle, L"\\EFI\\HackBGRT\\loader.efi");
    Status = SetBootOption (0x0013U, L"HackBGRT", HackDp);
    Pos += AsciiSPrint (Log + Pos, sizeof (Log) - Pos, "Set Boot0013(hackbgrt)=%a\r\n", EFI_ERROR (Status) ? "FAIL" : "OK");
    BootOrder[OrderCount++] = 0x0013U;
  }

  // Optional short-form device path test: Boot0014 stores only HD(partition)
  // + file path (no PCI/controller prefix), reproducing real GIGABYTE/AMI
  // firmware Boot#### variables where LocateDevicePath fails.
  if (!EFI_ERROR (CheckFileExists (Sfs, L"\\EFI\\ROG\\SHORTFORM.TAG"))) {
    ShortDp = NULL;
    VolumeDp = DevicePathFromHandle (Loaded->DeviceHandle);
    FoundHd = FALSE;
    if (VolumeDp != NULL) {
      Node = VolumeDp;
      while (!IsDevicePathEnd (Node)) {
        if ((DevicePathType (Node) == MEDIA_DEVICE_PATH) &&
            (DevicePathSubType (Node) == MEDIA_HARDDRIVE_DP))
        {
          HdLen = DevicePathNodeLength (Node);
          HdOnly = AllocatePool (HdLen + END_DEVICE_PATH_LENGTH);
          if (HdOnly != NULL) {
            CopyMem (HdOnly, Node, HdLen);
            SetDevicePathEndNode ((EFI_DEVICE_PATH_PROTOCOL *)((UINT8 *)HdOnly + HdLen));
            FileOnly = FileDevicePath (NULL, L"\\EFI\\HackBGRT\\loader.efi");
            if (FileOnly != NULL) {
              ShortDp = AppendDevicePath (HdOnly, FileOnly);
              FreePool (FileOnly);
            }
            FreePool (HdOnly);
          }
          FoundHd = TRUE;
          break;
        }
        Node = NextDevicePathNode (Node);
      }
    }
    if (ShortDp == NULL) {
      // OVMF's USB image has no partition HD() node; a file-path-only DP is
      // still a valid short-form path and forces LocateDevicePath to fail.
      ShortDp = FileDevicePath (NULL, L"\\EFI\\HackBGRT\\loader.efi");
    }
    if (ShortDp != NULL) {
      Status = SetBootOption (0x0014U, L"HackBGRT", ShortDp);
      Pos += AsciiSPrint (Log + Pos, sizeof (Log) - Pos, "Set Boot0014(shortform hd=%u)=%a\r\n", (UINT32)FoundHd, EFI_ERROR (Status) ? "FAIL" : "OK");
      BootOrder[OrderCount++] = 0x0014U;
      FreePool (ShortDp);
    } else {
      Pos += AsciiSPrint (Log + Pos, sizeof (Log) - Pos, "Set Boot0014(shortform)=NO_HD_OR_DP\r\n");
    }
  }

  Status = gRT->SetVariable (
                  L"BootOrder",
                  &gEfiGlobalVariableGuid,
                  EFI_VARIABLE_NON_VOLATILE | EFI_VARIABLE_BOOTSERVICE_ACCESS | EFI_VARIABLE_RUNTIME_ACCESS,
                  OrderCount * sizeof (UINT16),
                  BootOrder
                  );
  Pos += AsciiSPrint (Log + Pos, sizeof (Log) - Pos, "Set BootOrder=%a (%u entries)\r\n", EFI_ERROR (Status) ? "FAIL" : "OK", (UINT32)OrderCount);
  WriteTextFile (Sfs, L"\\EFI\\ROG\\PROVISION.LOG", Log);

  Print (L"%a", Log);
  gBS->Stall (500000);
  gRT->ResetSystem (EfiResetWarm, EFI_SUCCESS, 0, NULL);
  for (;;) {
    gBS->Stall (100000);
  }
}