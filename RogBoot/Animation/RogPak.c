/** @file
  ROGPAK v1.0 container parser.

  Validation performed before playback:
    - exact header size, magic, version, header CRC-32
    - file size matches the 64-bit FileSize field and safety limits
    - frame index table bounds, CRC-32, entry size, codec flags
    - monotonic, 8-byte aligned frame offsets with no overlap/trailing bytes
    - per-frame size limits, overall data-region CRC-32 (streamed in 64 KiB reads)

  SPDX-License-Identifier: LicenseRef-MITNC-1.1
  Rights-Reserved: TDM reserved under EU 2019/790 Art. 4(3), subject to LICENSE
**/

#include "RogPak.h"
#include "RogCrc32.h"
#include "../Common/RogFile.h"
#include "../Debug/RogDebug.h"

STATIC
VOID
RogPakReset (
  OUT ROGPAK_FILE  *Pak
  )
{
  ZeroMem (Pak, sizeof (*Pak));
}

VOID
RogPakClose (
  IN OUT ROGPAK_FILE  *Pak
  )
{
  if (Pak == NULL) {
    return;
  }

  if (Pak->File != NULL) {
    Pak->File->Close (Pak->File);
    Pak->File = NULL;
  }

  if (Pak->CacheBuffer != NULL) {
    FreePool (Pak->CacheBuffer);
    Pak->CacheBuffer = NULL;
  }

  if (Pak->Index != NULL) {
    FreePool (Pak->Index);
    Pak->Index = NULL;
  }

  RogPakReset (Pak);
}

STATIC
EFI_STATUS
RogReadExact (
  IN  EFI_FILE_PROTOCOL  *File,
  OUT VOID               *Buffer,
  IN  UINTN              Length
  )
{
  EFI_STATUS  Status;
  UINTN       Total;
  UINTN       Want;

  Total = 0;
  while (Total < Length) {
    Want   = Length - Total;
    Status = File->Read (File, &Want, (UINT8 *)Buffer + Total);
    if (EFI_ERROR (Status)) {
      return Status;
    }

    if (Want == 0) {
      return EFI_END_OF_FILE;
    }

    Total += Want;
  }

  return EFI_SUCCESS;
}

EFI_STATUS
RogPakOpen (
  IN  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL  *FileSystem,
  IN  CONST CHAR16                     *Path OPTIONAL,
  OUT ROGPAK_FILE                      *Pak
  )
{
  EFI_STATUS         Status;
  EFI_FILE_PROTOCOL  *Root = NULL;
  EFI_FILE_PROTOCOL  *File = NULL;
  CONST CHAR16       *UsePath;
  UINT64             ActualFileSize;
  UINT64             IndexBytes64;
  UINTN              IndexBytes;
  UINT32             IndexCrc;
  UINT64             ExpectedOffset;
  UINT64             MaxFrameSize;
  UINT64             QoiMaxForFrame;
  UINT64             Remaining;
  UINTN              ChunkSize;
  UINT8              *Chunk;
  UINT32             DataCrc;
  UINT32             Computed;
  UINT32             I;
  ROGPAK_FRAME_ENTRY *Entry;

  if ((FileSystem == NULL) || (Pak == NULL)) {
    return EFI_INVALID_PARAMETER;
  }

  UsePath = (Path != NULL) ? Path : ROG_PAK_PATH;
  RogPakReset (Pak);

  Status = FileSystem->OpenVolume (FileSystem, &Root);
  if (EFI_ERROR (Status) || (Root == NULL)) {
    RogLog (RogLogError, "ROGPAK: cannot open file-system root (%a)", RogDebugStatusName (Status));
    return Status;
  }

  Status = Root->Open (Root, &File, (CHAR16 *)UsePath, EFI_FILE_MODE_READ, 0);
  if (EFI_ERROR (Status) || (File == NULL)) {
    RogLog (RogLogError, "ROGPAK: file not found or unreadable: \\EFI\\ROG\\ROG_ANIMATION.ROGPAK (%a)",
            RogDebugStatusName (Status));
    Root->Close (Root);
    return EFI_ERROR (Status) ? Status : EFI_NOT_FOUND;
  }

  Status = RogFileGetSize (File, &ActualFileSize);
  if (EFI_ERROR (Status)) {
    RogLog (RogLogError, "ROGPAK: cannot query file size (%a)", RogDebugStatusName (Status));
    File->Close (File);
    Root->Close (Root);
    return Status;
  }

  if ((ActualFileSize < ROGPAK_HEADER_SIZE) || (ActualFileSize > ROG_PAK_MAX_FILE_BYTES)) {
    RogLog (RogLogError, "ROGPAK: invalid file length %lu bytes (allowed %u..%lu)",
            ActualFileSize, ROGPAK_HEADER_SIZE, (UINT64)ROG_PAK_MAX_FILE_BYTES);
    File->Close (File);
    Root->Close (Root);
    return EFI_VOLUME_CORRUPTED;
  }

  Status = File->SetPosition (File, 0);
  if (!EFI_ERROR (Status)) {
    Status = RogReadExact (File, &Pak->Header, ROGPAK_HEADER_SIZE);
  }

  if (EFI_ERROR (Status)) {
    RogLog (RogLogError, "ROGPAK: cannot read header (%a)", RogDebugStatusName (Status));
    File->Close (File);
    Root->Close (Root);
    return Status;
  }

  if ((Pak->Header.Magic[0] != 'R') || (Pak->Header.Magic[1] != 'O') ||
      (Pak->Header.Magic[2] != 'G') || (Pak->Header.Magic[3] != 'P'))
  {
    RogLog (RogLogError, "ROGPAK: bad magic (not a ROGPAK file)");
    Status = EFI_VOLUME_CORRUPTED;
    goto Fail;
  }

  if ((Pak->Header.Major != ROGPAK_MAJOR_VERSION) || (Pak->Header.Minor != ROGPAK_MINOR_VERSION)) {
    RogLog (RogLogError, "ROGPAK: unsupported version %u.%u (expected 1.0)",
            (UINT32)Pak->Header.Major, (UINT32)Pak->Header.Minor);
    Status = EFI_UNSUPPORTED;
    goto Fail;
  }

  if (Pak->Header.HeaderSize != ROGPAK_HEADER_SIZE) {
    RogLog (RogLogError, "ROGPAK: bad HeaderSize %u (expected %u)", Pak->Header.HeaderSize, ROGPAK_HEADER_SIZE);
    Status = EFI_VOLUME_CORRUPTED;
    goto Fail;
  }

  Computed = RogCrc32 (&Pak->Header, ROGPAK_HEADER_SIZE - sizeof (UINT32));
  if (Computed != Pak->Header.HeaderCrc32) {
    RogLog (RogLogError, "ROGPAK: header CRC32 mismatch (stored %08x, computed %08x)",
            Pak->Header.HeaderCrc32, Computed);
    Status = EFI_CRC_ERROR;
    goto Fail;
  }

  if ((Pak->Header.Width < 16) || (Pak->Header.Height < 16) ||
      (Pak->Header.Width > ROG_PAK_MAX_DIMENSION) || (Pak->Header.Height > ROG_PAK_MAX_DIMENSION))
  {
    RogLog (RogLogError, "ROGPAK: invalid dimensions %ux%u", Pak->Header.Width, Pak->Header.Height);
    Status = EFI_VOLUME_CORRUPTED;
    goto Fail;
  }

  if ((Pak->Header.FpsNumerator == 0) || (Pak->Header.FpsDenominator == 0) ||
      ((UINT64)Pak->Header.FpsNumerator > ((UINT64)240U * Pak->Header.FpsDenominator)))
  {
    RogLog (RogLogError, "ROGPAK: invalid FPS %u/%u", Pak->Header.FpsNumerator, Pak->Header.FpsDenominator);
    Status = EFI_VOLUME_CORRUPTED;
    goto Fail;
  }

  if ((Pak->Header.FrameCount == 0) || (Pak->Header.FrameCount > ROG_PAK_MAX_FRAMES)) {
    RogLog (RogLogError, "ROGPAK: invalid FrameCount %u", Pak->Header.FrameCount);
    Status = EFI_VOLUME_CORRUPTED;
    goto Fail;
  }

  if (Pak->Header.HoldFrameIndex >= Pak->Header.FrameCount) {
    RogLog (RogLogError, "ROGPAK: HoldFrameIndex %u outside FrameCount %u",
            Pak->Header.HoldFrameIndex, Pak->Header.FrameCount);
    Status = EFI_VOLUME_CORRUPTED;
    goto Fail;
  }

  if (Pak->Header.Codec != ROGPAK_CODEC_QOI) {
    RogLog (RogLogError, "ROGPAK: unsupported codec %u", Pak->Header.Codec);
    Status = EFI_UNSUPPORTED;
    goto Fail;
  }

  if ((Pak->Header.IndexOffset != ROGPAK_HEADER_SIZE) ||
      (Pak->Header.IndexEntrySize != ROGPAK_INDEX_ENTRY_SIZE))
  {
    RogLog (RogLogError, "ROGPAK: invalid index layout offset=%u entrySize=%u",
            Pak->Header.IndexOffset, Pak->Header.IndexEntrySize);
    Status = EFI_VOLUME_CORRUPTED;
    goto Fail;
  }

  if (Pak->Header.FileSize != ActualFileSize) {
    RogLog (RogLogError, "ROGPAK: length mismatch (header %lu, actual %lu)",
            Pak->Header.FileSize, ActualFileSize);
    Status = EFI_VOLUME_CORRUPTED;
    goto Fail;
  }

  IndexBytes64 = (UINT64)Pak->Header.FrameCount * (UINT64)Pak->Header.IndexEntrySize;
  if (IndexBytes64 > (ActualFileSize - Pak->Header.IndexOffset)) {
    RogLog (RogLogError, "ROGPAK: index table exceeds file length");
    Status = EFI_VOLUME_CORRUPTED;
    goto Fail;
  }

  if ((Pak->Header.DataOffset < (Pak->Header.IndexOffset + IndexBytes64)) ||
      (Pak->Header.DataOffset > ActualFileSize) ||
      ((Pak->Header.DataOffset & 7U) != 0))
  {
    RogLog (RogLogError, "ROGPAK: invalid DataOffset %u", Pak->Header.DataOffset);
    Status = EFI_VOLUME_CORRUPTED;
    goto Fail;
  }

  IndexBytes = (UINTN)IndexBytes64;
  Pak->Index = AllocatePool (IndexBytes);
  if (Pak->Index == NULL) {
    Status = EFI_OUT_OF_RESOURCES;
    goto Fail;
  }

  Status = File->SetPosition (File, Pak->Header.IndexOffset);
  if (!EFI_ERROR (Status)) {
    Status = RogReadExact (File, Pak->Index, IndexBytes);
  }

  if (EFI_ERROR (Status)) {
    RogLog (RogLogError, "ROGPAK: cannot read frame index (%a)", RogDebugStatusName (Status));
    goto Fail;
  }

  IndexCrc = RogCrc32 (Pak->Index, IndexBytes);
  if (IndexCrc != Pak->Header.IndexCrc32) {
    RogLog (RogLogError, "ROGPAK: index CRC32 mismatch (stored %08x, computed %08x)",
            Pak->Header.IndexCrc32, IndexCrc);
    Status = EFI_CRC_ERROR;
    goto Fail;
  }

  ExpectedOffset = Pak->Header.DataOffset;
  MaxFrameSize   = 0;
  QoiMaxForFrame = 14ULL + ((UINT64)Pak->Header.Width * Pak->Header.Height) * 5ULL + 8ULL;
  if (QoiMaxForFrame > ROG_QOI_MAX_FRAME_BYTES) {
    QoiMaxForFrame = ROG_QOI_MAX_FRAME_BYTES;
  }

  for (I = 0; I < Pak->Header.FrameCount; I++) {
    Entry = &Pak->Index[I];
    if ((Entry->Flags & 0xFFFFFF00U) != 0 || (Entry->Flags & 0xFFU) != ROGPAK_CODEC_QOI) {
      RogLog (RogLogError, "ROGPAK: frame %u has invalid flags %08x", I, Entry->Flags);
      Status = EFI_VOLUME_CORRUPTED;
      goto Fail;
    }

    if ((Entry->Size == 0) || ((UINT64)Entry->Size > QoiMaxForFrame)) {
      RogLog (RogLogError, "ROGPAK: frame %u has invalid compressed size %u", I, Entry->Size);
      Status = EFI_VOLUME_CORRUPTED;
      goto Fail;
    }

    if ((UINT64)Entry->Offset != ExpectedOffset) {
      RogLog (RogLogError, "ROGPAK: frame %u offset %u is not contiguous (expected %lu)",
              I, Entry->Offset, ExpectedOffset);
      Status = EFI_VOLUME_CORRUPTED;
      goto Fail;
    }

    if (((UINT64)Entry->Offset + Entry->Size) > ActualFileSize) {
      RogLog (RogLogError, "ROGPAK: frame %u payload extends beyond end of file", I);
      Status = EFI_VOLUME_CORRUPTED;
      goto Fail;
    }

    if (Entry->Size > MaxFrameSize) {
      MaxFrameSize = Entry->Size;
    }

    ExpectedOffset = ((UINT64)Entry->Offset + Entry->Size + 7ULL) & ~7ULL;
  }

  if (ExpectedOffset != ActualFileSize) {
    RogLog (RogLogError, "ROGPAK: file has unexpected trailing bytes (indexed end %lu, file %lu)",
            ExpectedOffset, ActualFileSize);
    Status = EFI_VOLUME_CORRUPTED;
    goto Fail;
  }

  // Stream the data region once to validate the whole-file data CRC before
  // playback.  A fixed 64 KiB chunk is allocated; frames are never all loaded.
  ChunkSize = 64U * 1024U;
  Chunk     = AllocatePool (ChunkSize);
  if (Chunk == NULL) {
    Status = EFI_OUT_OF_RESOURCES;
    goto Fail;
  }

  Status = File->SetPosition (File, Pak->Header.DataOffset);
  if (EFI_ERROR (Status)) {
    FreePool (Chunk);
    goto Fail;
  }

  DataCrc   = 0;
  Remaining = ActualFileSize - Pak->Header.DataOffset;
  while (Remaining > 0) {
    UINTN  Want = (Remaining > ChunkSize) ? ChunkSize : (UINTN)Remaining;

    Status = File->Read (File, &Want, Chunk);
    if (EFI_ERROR (Status) || (Want == 0)) {
      RogLog (RogLogError, "ROGPAK: data CRC read failed (%a)", RogDebugStatusName (Status));
      FreePool (Chunk);
      Status = EFI_ERROR (Status) ? Status : EFI_VOLUME_CORRUPTED;
      goto Fail;
    }

    DataCrc    = RogCrc32Update (DataCrc, Chunk, Want);
    Remaining -= Want;
  }

  FreePool (Chunk);

  if (DataCrc != Pak->Header.DataCrc32) {
    RogLog (RogLogError, "ROGPAK: data region CRC32 mismatch (stored %08x, computed %08x)",
            Pak->Header.DataCrc32, DataCrc);
    Status = EFI_CRC_ERROR;
    goto Fail;
  }

  Pak->File         = File;
  Pak->FileSize     = ActualFileSize;
  Pak->MaxFrameSize = (UINT32)MaxFrameSize;

  // Allocate a 1 MiB sequential read-ahead cache.  Allocation failure is not
  // fatal: RogPakReadFrame falls back to direct per-frame reads.
  Pak->CacheBuffer   = AllocatePool (ROG_PAK_CACHE_BYTES);
  Pak->CacheCapacity = (Pak->CacheBuffer != NULL) ? ROG_PAK_CACHE_BYTES : 0U;
  Pak->CacheFileOffset = 0;
  Pak->CacheSize       = 0;
  Pak->CacheValid      = FALSE;
  Root->Close (Root);

  RogLog (RogLogInfo, "ROGPAK: header OK version=%u.%u size=%ux%u fps=%u/%u frames=%u holdFrame=%u trailingHold=%u",
          (UINT32)Pak->Header.Major, (UINT32)Pak->Header.Minor,
          Pak->Header.Width, Pak->Header.Height,
          Pak->Header.FpsNumerator, Pak->Header.FpsDenominator,
          Pak->Header.FrameCount, Pak->Header.HoldFrameIndex,
          Pak->Header.FrameCount - 1U - Pak->Header.HoldFrameIndex);
  RogLog (RogLogInfo, "ROGPAK: headerCRC=%08x indexCRC=%08x dataCRC=%08x fileSize=%lu maxFrameSize=%u cache=%u bytes",
          Pak->Header.HeaderCrc32, Pak->Header.IndexCrc32, Pak->Header.DataCrc32,
          ActualFileSize, Pak->MaxFrameSize, Pak->CacheCapacity);
  return EFI_SUCCESS;

Fail:
  if (File != NULL) {
    File->Close (File);
  }

  if (Root != NULL) {
    Root->Close (Root);
  }

  if (Pak->CacheBuffer != NULL) {
    FreePool (Pak->CacheBuffer);
    Pak->CacheBuffer = NULL;
  }

  if (Pak->Index != NULL) {
    FreePool (Pak->Index);
    Pak->Index = NULL;
  }

  RogPakReset (Pak);
  return Status;
}

EFI_STATUS
RogPakReadFrame (
  IN  ROGPAK_FILE  *Pak,
  IN  UINT32       FrameIndex,
  OUT VOID         *Buffer,
  IN  UINTN        BufferSize,
  OUT UINT32       *OutSize
  )
{
  EFI_STATUS           Status;
  ROGPAK_FRAME_ENTRY  *Entry;
  UINTN                Want;
  UINT32               Crc;

  if ((Pak == NULL) || (Pak->File == NULL) || (Buffer == NULL) || (OutSize == NULL)) {
    return EFI_INVALID_PARAMETER;
  }

  if (FrameIndex >= Pak->Header.FrameCount) {
    return EFI_INVALID_PARAMETER;
  }

  Entry = &Pak->Index[FrameIndex];
  if (BufferSize < Entry->Size) {
    RogLog (RogLogError, "ROGPAK: buffer too small for frame %u (%lu < %u)",
            FrameIndex, (UINT64)BufferSize, Entry->Size);
    return EFI_BAD_BUFFER_SIZE;
  }

  Want = Entry->Size;

  // Fast path: frame lies completely inside the read-ahead cache.
  if ((Pak->CacheBuffer != NULL) && (Pak->CacheCapacity != 0U) && (Entry->Size <= Pak->CacheCapacity)) {
    if (!Pak->CacheValid ||
        (Entry->Offset < Pak->CacheFileOffset) ||
        (((UINT64)Entry->Offset + Entry->Size) > ((UINT64)Pak->CacheFileOffset + Pak->CacheSize)))
    {
      UINT64  Remaining;
      UINTN   ReadSize;

      Remaining = Pak->FileSize - Entry->Offset;
      ReadSize  = (Remaining > Pak->CacheCapacity) ? (UINTN)Pak->CacheCapacity : (UINTN)Remaining;
      Status = Pak->File->SetPosition (Pak->File, Entry->Offset);
      if (!EFI_ERROR (Status)) {
        Status = RogReadExact (Pak->File, Pak->CacheBuffer, ReadSize);
        if (!EFI_ERROR (Status)) {
          Pak->CacheFileOffset = Entry->Offset;
          Pak->CacheSize       = (UINT32)ReadSize;
          Pak->CacheValid      = TRUE;
        } else {
          Pak->CacheValid = FALSE;
        }
      } else {
        Pak->CacheValid = FALSE;
      }
    }

    if (Pak->CacheValid &&
        (Entry->Offset >= Pak->CacheFileOffset) &&
        (((UINT64)Entry->Offset + Entry->Size) <= ((UINT64)Pak->CacheFileOffset + Pak->CacheSize)))
    {
      CopyMem (Buffer, Pak->CacheBuffer + (UINTN)(Entry->Offset - Pak->CacheFileOffset), Entry->Size);
      goto VerifyCrc;
    }
    // Cache refill failed or the frame is larger than the cache: direct read.
  }

  Status = Pak->File->SetPosition (Pak->File, Entry->Offset);
  if (EFI_ERROR (Status)) {
    RogLog (RogLogError, "ROGPAK: seek failed for frame %u (%a)", FrameIndex, RogDebugStatusName (Status));
    return Status;
  }

  Want   = Entry->Size;
  Status = RogReadExact (Pak->File, Buffer, Want);
  if (EFI_ERROR (Status)) {
    RogLog (RogLogError, "ROGPAK: read failed for frame %u (%a)", FrameIndex, RogDebugStatusName (Status));
    return Status;
  }

VerifyCrc:

  Crc = RogCrc32 (Buffer, Want);
  if (Crc != Entry->Crc32) {
    RogLog (RogLogError, "ROGPAK: frame %u CRC32 mismatch (stored %08x, computed %08x)",
            FrameIndex, Entry->Crc32, Crc);
    return EFI_CRC_ERROR;
  }

  *OutSize = Entry->Size;
  return EFI_SUCCESS;
}