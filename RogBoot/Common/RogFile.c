/** @file
  Small SimpleFileSystem helpers.
**/

#include "RogFile.h"

EFI_STATUS
RogFileGetSize (
  IN  EFI_FILE_PROTOCOL  *File,
  OUT UINT64             *Size
  )
{
  EFI_STATUS     Status;
  UINTN          InfoSize;
  EFI_FILE_INFO  *Info;
  UINT8          *Scratch;

  if ((File == NULL) || (Size == NULL)) {
    return EFI_INVALID_PARAMETER;
  }

  InfoSize = 1024;
  Scratch  = AllocatePool (InfoSize);
  if (Scratch == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }

  Info   = (EFI_FILE_INFO *)Scratch;
  Status = File->GetInfo (File, &gEfiFileInfoGuid, &InfoSize, Info);
  if (Status == EFI_BUFFER_TOO_SMALL) {
    FreePool (Scratch);
    Scratch = AllocatePool (InfoSize);
    if (Scratch == NULL) {
      return EFI_OUT_OF_RESOURCES;
    }

    Info   = (EFI_FILE_INFO *)Scratch;
    Status = File->GetInfo (File, &gEfiFileInfoGuid, &InfoSize, Info);
  }

  if (!EFI_ERROR (Status)) {
    *Size = Info->FileSize;
  }

  FreePool (Scratch);
  return Status;
}

EFI_STATUS
RogFileExists (
  IN  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL  *FileSystem,
  IN  CONST CHAR16                     *Path,
  OUT UINT64                           *Size OPTIONAL
  )
{
  EFI_STATUS         Status;
  EFI_FILE_PROTOCOL  *Root = NULL;
  EFI_FILE_PROTOCOL  *File = NULL;
  UINT64             FileSize;

  if ((FileSystem == NULL) || (Path == NULL)) {
    return EFI_INVALID_PARAMETER;
  }

  Status = FileSystem->OpenVolume (FileSystem, &Root);
  if (EFI_ERROR (Status) || (Root == NULL)) {
    return Status;
  }

  Status = Root->Open (Root, &File, (CHAR16 *)Path, EFI_FILE_MODE_READ, 0);
  if (!EFI_ERROR (Status) && (File != NULL)) {
    Status = RogFileGetSize (File, &FileSize);
    File->Close (File);
    if (Size != NULL) {
      *Size = FileSize;
    }
  }

  Root->Close (Root);
  return Status;
}

EFI_STATUS
RogFileReadAll (
  IN  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL  *FileSystem,
  IN  CONST CHAR16                     *Path,
  IN  UINTN                            MaxSize,
  OUT VOID                             **Buffer,
  OUT UINTN                            *BufferSize
  )
{
  EFI_STATUS         Status;
  EFI_FILE_PROTOCOL  *Root = NULL;
  EFI_FILE_PROTOCOL  *File = NULL;
  UINT64             FileSize64;
  UINTN              FileSize;
  VOID               *Data = NULL;
  UINTN              TotalRead;
  UINTN              ReadNow;

  if ((FileSystem == NULL) || (Path == NULL) || (Buffer == NULL) || (BufferSize == NULL)) {
    return EFI_INVALID_PARAMETER;
  }

  *Buffer     = NULL;
  *BufferSize = 0;

  Status = FileSystem->OpenVolume (FileSystem, &Root);
  if (EFI_ERROR (Status) || (Root == NULL)) {
    return Status;
  }

  Status = Root->Open (Root, &File, (CHAR16 *)Path, EFI_FILE_MODE_READ, 0);
  if (EFI_ERROR (Status) || (File == NULL)) {
    Root->Close (Root);
    return Status;
  }

  Status = RogFileGetSize (File, &FileSize64);
  if (EFI_ERROR (Status)) {
    File->Close (File);
    Root->Close (Root);
    return Status;
  }

  if (FileSize64 > (UINT64)MaxSize) {
    File->Close (File);
    Root->Close (Root);
    return EFI_BAD_BUFFER_SIZE;
  }

  FileSize = (UINTN)FileSize64;
  if (FileSize == 0) {
    File->Close (File);
    Root->Close (Root);
    return EFI_END_OF_FILE;
  }

  Data = AllocatePool (FileSize);
  if (Data == NULL) {
    File->Close (File);
    Root->Close (Root);
    return EFI_OUT_OF_RESOURCES;
  }

  TotalRead = 0;
  while (TotalRead < FileSize) {
    ReadNow = FileSize - TotalRead;
    Status  = File->Read (File, &ReadNow, (UINT8 *)Data + TotalRead);
    if (EFI_ERROR (Status) || (ReadNow == 0)) {
      break;
    }

    TotalRead += ReadNow;
  }

  File->Close (File);
  Root->Close (Root);

  if (EFI_ERROR (Status) || (TotalRead != FileSize)) {
    FreePool (Data);
    return EFI_ERROR (Status) ? Status : EFI_END_OF_FILE;
  }

  *Buffer     = Data;
  *BufferSize = FileSize;
  return EFI_SUCCESS;
}

EFI_STATUS
RogFileReadFirstBytes (
  IN  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL  *FileSystem,
  IN  CONST CHAR16                     *Path,
  OUT UINT8                            *Bytes,
  IN  UINTN                            Count
  )
{
  EFI_STATUS         Status;
  EFI_FILE_PROTOCOL  *Root = NULL;
  EFI_FILE_PROTOCOL  *File = NULL;
  UINTN              Want;

  if ((FileSystem == NULL) || (Path == NULL) || (Bytes == NULL) || (Count == 0)) {
    return EFI_INVALID_PARAMETER;
  }

  Status = FileSystem->OpenVolume (FileSystem, &Root);
  if (EFI_ERROR (Status) || (Root == NULL)) {
    return Status;
  }

  Status = Root->Open (Root, &File, (CHAR16 *)Path, EFI_FILE_MODE_READ, 0);
  if (EFI_ERROR (Status) || (File == NULL)) {
    Root->Close (Root);
    return Status;
  }

  Want   = Count;
  Status = File->Read (File, &Want, Bytes);
  File->Close (File);
  Root->Close (Root);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  return (Want == Count) ? EFI_SUCCESS : EFI_END_OF_FILE;
}