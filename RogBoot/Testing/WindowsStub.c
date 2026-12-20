/** @file
  Test-only Windows Boot Manager stub for QEMU/OVMF chain-load testing.

  This is NOT a Windows component and must never be placed on a real machine's
  EFI System Partition.  It proves that RogBoot's LoadImage + StartImage path
  handed control to the boot entry's bootmgfw.efi by writing a marker file and
  requesting an ACPI shutdown of the disposable VM.
**/

#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Library/PrintLib.h>
#include <Protocol/LoadedImage.h>
#include <Protocol/SimpleFileSystem.h>
#include <Guid/FileInfo.h>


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

EFI_STATUS
EFIAPI
UefiMain (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS                     Status;
  EFI_LOADED_IMAGE_PROTOCOL      *Loaded = NULL;
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *Sfs = NULL;
  EFI_FILE_PROTOCOL              *Root = NULL;
  EFI_FILE_PROTOCOL              *File = NULL;
  CHAR8                          Marker[512];
  UINTN                          Pos;
  UINTN                          Len;

  Pos = AsciiSPrint (Marker, sizeof (Marker), "WINDOWS_BOOT_STUB_STARTED\r\n");
  Pos += AsciiSPrint (Marker + Pos, sizeof (Marker) - Pos, "This is the QEMU test stub, not Microsoft bootmgfw.efi.\r\n");
  Pos += AsciiSPrint (Marker + Pos, sizeof (Marker) - Pos, "RogBoot LoadImage + StartImage handoff reached this image successfully.\r\n");

  Status = gBS->HandleProtocol (ImageHandle, &gEfiLoadedImageProtocolGuid, (VOID **)&Loaded);
  if (!EFI_ERROR (Status) && (Loaded != NULL)) {
    Pos += AsciiSPrint (Marker + Pos, sizeof (Marker) - Pos, "LoadedImage LoadOptionsSize=%u\r\n", Loaded->LoadOptionsSize);
    if (Loaded->DeviceHandle != NULL) {
      Status = gBS->HandleProtocol (Loaded->DeviceHandle, &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Sfs);
    }
  }

  if (!EFI_ERROR (Status) && (Sfs != NULL)) {
    Status = Sfs->OpenVolume (Sfs, &Root);
    if (!EFI_ERROR (Status) && (Root != NULL)) {
      Status = Root->Open (
                      Root,
                      &File,
                      L"\\EFI\\ROG\\WINDOWS_STUB.LOG",
                      EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE | EFI_FILE_MODE_CREATE,
                      0
                      );
      if (!EFI_ERROR (Status) && (File != NULL)) {
        Len = Pos;
        File->SetPosition (File, 0);
        File->Write (File, &Len, Marker);
        File->Flush (File);
        TruncateFile (File, Pos);
        File->Close (File);
      }

      Root->Close (Root);
    }
  }

  Print (L"WINDOWS BOOT MANAGER TEST STUB: handoff OK, shutting down QEMU test VM.\r\n");
  gBS->Stall (300000);
  gRT->ResetSystem (EfiResetShutdown, EFI_SUCCESS, 0, NULL);
  gBS->Stall (1000000);
  return EFI_SUCCESS;
}