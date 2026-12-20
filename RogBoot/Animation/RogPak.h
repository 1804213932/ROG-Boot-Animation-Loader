/** @file
  ROGPAK v1.0 container parser (fixed little-endian layout).
**/

#ifndef ROG_PAK_H_
#define ROG_PAK_H_

#include "../RogCommon.h"

#define ROGPAK_HEADER_SIZE        72U
#define ROGPAK_INDEX_ENTRY_SIZE   16U
#define ROGPAK_CODEC_QOI          1U
#define ROGPAK_MAJOR_VERSION      1U
#define ROGPAK_MINOR_VERSION      0U

#pragma pack(1)
typedef struct {
  CHAR8     Magic[4];          // "ROGP"
  UINT16    Major;
  UINT16    Minor;
  UINT32    HeaderSize;
  UINT32    HoldFrameIndex;
  UINT32    Width;
  UINT32    Height;
  UINT32    FpsNumerator;
  UINT32    FpsDenominator;
  UINT32    FrameCount;
  UINT32    IndexOffset;
  UINT32    IndexEntrySize;
  UINT32    DataOffset;
  UINT32    IndexCrc32;
  UINT32    DataCrc32;
  UINT64    FileSize;
  UINT32    Codec;
  UINT32    HeaderCrc32;
} ROGPAK_HEADER;

typedef struct {
  UINT32    Offset;
  UINT32    Size;
  UINT32    Crc32;
  UINT32    Flags;
} ROGPAK_FRAME_ENTRY;
#pragma pack()

STATIC_ASSERT (sizeof (ROGPAK_HEADER) == ROGPAK_HEADER_SIZE, "ROGPAK_HEADER must be 72 bytes");
STATIC_ASSERT (sizeof (ROGPAK_FRAME_ENTRY) == ROGPAK_INDEX_ENTRY_SIZE, "ROGPAK_FRAME_ENTRY must be 16 bytes");

typedef struct {
  EFI_FILE_PROTOCOL    *File;
  ROGPAK_HEADER        Header;
  ROGPAK_FRAME_ENTRY   *Index;
  UINT32               MaxFrameSize;
  UINT64               FileSize;

  // Optional read-ahead cache for sequential frame playback.  A single large
  // file read covers several consecutive frames, avoiding one SetPosition +
  // Read round trip per frame through the USB mass-storage stack.
  UINT8                *CacheBuffer;
  UINT32               CacheCapacity;
  UINT64               CacheFileOffset;
  UINT32               CacheSize;
  BOOLEAN              CacheValid;
} ROGPAK_FILE;

EFI_STATUS
RogPakOpen (
  IN  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL  *FileSystem,
  IN  CONST CHAR16                     *Path OPTIONAL,
  OUT ROGPAK_FILE                      *Pak
  );

VOID
RogPakClose (
  IN OUT ROGPAK_FILE  *Pak
  );

EFI_STATUS
RogPakReadFrame (
  IN  ROGPAK_FILE  *Pak,
  IN  UINT32       FrameIndex,
  OUT VOID         *Buffer,
  IN  UINTN        BufferSize,
  OUT UINT32       *OutSize
  );

#endif // ROG_PAK_H_