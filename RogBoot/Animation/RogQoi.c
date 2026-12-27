/** @file
  Fast, bounds-checked QOI decoder for UEFI.

  Supports QOI_OP_INDEX, DIFF, LUMA, RUN, RGB and RGBA chunks and requires the
  exact 8-byte end marker.  Decoded pixels are emitted as GOP Blt pixels
  (Blue, Green, Red, Reserved = 0) using packed 32-bit stores; RUN chunks are
  filled with 64-bit stores (two pixels per write).  When ContentBounds is not
  NULL the decoder also tracks the bounding rectangle of all non-black pixels
  so the presenter can redraw only the dirty region of the screen.

  SPDX-License-Identifier: LicenseRef-MITNC-1.1
  Rights-Reserved: TDM reserved under EU 2019/790 Art. 4(3), subject to LICENSE
**/

#include "RogQoi.h"

STATIC
UINT32
RogQoiReadBe32 (
  IN CONST UINT8  *P
  )
{
  return ((UINT32)P[0] << 24) |
         ((UINT32)P[1] << 16) |
         ((UINT32)P[2] << 8) |
         (UINT32)P[3];
}

EFI_STATUS
RogQoiDecode (
  IN  CONST UINT8                     *Data,
  IN  UINTN                           Size,
  IN  UINT32                          ExpectedWidth,
  IN  UINT32                          ExpectedHeight,
  OUT EFI_GRAPHICS_OUTPUT_BLT_PIXEL   *Dst,
  IN  UINT64                          DstPixels,
  OUT ROG_RECT                        *ContentBounds OPTIONAL
  )
{
  UINT32      Width;
  UINT32      Height;
  UINT8       Channels;
  UINT8       Colorspace;
  UINT64      TotalPixels;
  UINT64      MaxSize;
  UINT64      Out;
  UINTN       Pos;
  UINT8       PxR;
  UINT8       PxG;
  UINT8       PxB;
  UINT8       PxA;
  UINT32      Index[64];
  UINT32      Hash;
  UINT32      Run;
  UINT32      Count;
  UINT32      Packed;
  UINT32      OutPacked;
  UINT8       B1;
  UINT8       B2;
  INT32       Vg;
  UINT32      MinX;
  UINT32      MinY;
  UINT32      MaxX;
  UINT32      MaxY;
  BOOLEAN     TrackBounds;
  BOOLEAN     AnyContent;
  UINT8       *DstPtr;
  UINT64      Pair;

  if ((Data == NULL) || (Dst == NULL) || (ExpectedWidth == 0) || (ExpectedHeight == 0)) {
    return EFI_INVALID_PARAMETER;
  }

  if ((Size < 22) || (Data[0] != 'q') || (Data[1] != 'o') || (Data[2] != 'i') || (Data[3] != 'f')) {
    return EFI_VOLUME_CORRUPTED;
  }

  Width      = RogQoiReadBe32 (Data + 4);
  Height     = RogQoiReadBe32 (Data + 8);
  Channels   = Data[12];
  Colorspace = Data[13];

  if ((Width != ExpectedWidth) || (Height != ExpectedHeight)) {
    return EFI_VOLUME_CORRUPTED;
  }

  if ((Width > ROG_PAK_MAX_DIMENSION) || (Height > ROG_PAK_MAX_DIMENSION)) {
    return EFI_VOLUME_CORRUPTED;
  }

  if (((Channels != 3) && (Channels != 4)) || (Colorspace > 1)) {
    return EFI_VOLUME_CORRUPTED;
  }

  TotalPixels = (UINT64)Width * (UINT64)Height;
  if ((TotalPixels == 0) || (TotalPixels > DstPixels)) {
    return EFI_BAD_BUFFER_SIZE;
  }

  // Worst-case QOI stream: 14-byte header + 5 bytes/pixel + 8-byte end marker.
  MaxSize = 14ULL + TotalPixels * 5ULL + 8ULL;
  if ((UINT64)Size > MaxSize) {
    return EFI_VOLUME_CORRUPTED;
  }

  ZeroMem (Index, sizeof (Index));
  PxR       = 0;
  PxG       = 0;
  PxB       = 0;
  PxA       = 255;
  Pos       = 14;
  Out       = 0;
  MinX      = Width;
  MinY      = Height;
  MaxX      = 0;
  MaxY      = 0;
  AnyContent = FALSE;
  TrackBounds = (BOOLEAN)(ContentBounds != NULL);

  while (Out < TotalPixels) {
    if (Pos >= Size) {
      return EFI_VOLUME_CORRUPTED;
    }

    B1 = Data[Pos++];
    if (B1 == 0xFE) {
      if ((Pos + 3) > Size) {
        return EFI_VOLUME_CORRUPTED;
      }

      PxR = Data[Pos++];
      PxG = Data[Pos++];
      PxB = Data[Pos++];
      Run = 1;
    } else if (B1 == 0xFF) {
      if ((Pos + 4) > Size) {
        return EFI_VOLUME_CORRUPTED;
      }

      PxR = Data[Pos++];
      PxG = Data[Pos++];
      PxB = Data[Pos++];
      PxA = Data[Pos++];
      Run = 1;
    } else if ((B1 & 0xC0) == 0x00) {
      Packed = Index[B1 & 0x3F];
      PxR    = (UINT8)(Packed & 0xFF);
      PxG    = (UINT8)((Packed >> 8) & 0xFF);
      PxB    = (UINT8)((Packed >> 16) & 0xFF);
      PxA    = (UINT8)((Packed >> 24) & 0xFF);
      Run    = 1;
    } else if ((B1 & 0xC0) == 0x40) {
      PxR = (UINT8)(PxR + ((B1 >> 4) & 0x03) - 2);
      PxG = (UINT8)(PxG + ((B1 >> 2) & 0x03) - 2);
      PxB = (UINT8)(PxB + (B1 & 0x03) - 2);
      Run = 1;
    } else if ((B1 & 0xC0) == 0x80) {
      if (Pos >= Size) {
        return EFI_VOLUME_CORRUPTED;
      }

      B2  = Data[Pos++];
      Vg  = (INT32)(B1 & 0x3F) - 32;
      PxR = (UINT8)((INT32)PxR + Vg + (INT32)((B2 >> 4) & 0x0F) - 8);
      PxG = (UINT8)((INT32)PxG + Vg);
      PxB = (UINT8)((INT32)PxB + Vg + (INT32)(B2 & 0x0F) - 8);
      Run = 1;
    } else {
      Run = (UINT32)(B1 & 0x3F) + 1;
    }

    if ((Out + Run) > TotalPixels) {
      return EFI_VOLUME_CORRUPTED;
    }

    // Keep the index layout identical to the original decoder / encoder
    // (R,G,B,A in little-endian bytes) so INDEX chunks decode unchanged.
    Packed = (UINT32)PxR |
             ((UINT32)PxG << 8) |
             ((UINT32)PxB << 16) |
             ((UINT32)PxA << 24);
    Hash = ((UINT32)PxR * 3U + (UINT32)PxG * 5U + (UINT32)PxB * 7U + (UINT32)PxA * 11U) & 63U;
    Index[Hash] = Packed;

    // EFI_GRAPHICS_OUTPUT_BLT_PIXEL bytes: Blue, Green, Red, Reserved.
    OutPacked = (UINT32)PxB | ((UINT32)PxG << 8) | ((UINT32)PxR << 16);

    if (TrackBounds && (OutPacked != 0)) {
      UINT64  P    = Out;
      UINT64  End  = Out + (UINT64)Run;
      UINT32  Row;
      UINT32  Col;
      UINT32  Span;
      UINT32  LastCol;

      while (P < End) {
        Row     = (UINT32)(P / Width);
        Col     = (UINT32)(P - ((UINT64)Row * Width));
        Span    = (UINT32)(End - P);
        if (Span > (Width - Col)) {
          Span = Width - Col;
        }

        LastCol = Col + Span - 1U;
        if (Col < MinX) {
          MinX = Col;
        }

        if (LastCol > MaxX) {
          MaxX = LastCol;
        }

        if (Row < MinY) {
          MinY = Row;
        }

        if (Row > MaxY) {
          MaxY = Row;
        }

        AnyContent = TRUE;
        P += Span;
      }
    }

    DstPtr = (UINT8 *)Dst + (UINTN)Out * sizeof (EFI_GRAPHICS_OUTPUT_BLT_PIXEL);
    Count  = Run;
    if (Count == 1U) {
      WriteUnaligned32 ((UINT32 *)DstPtr, OutPacked);
    } else {
      Pair = ((UINT64)OutPacked << 32) | (UINT64)OutPacked;
      while (Run >= 2U) {
        WriteUnaligned64 ((UINT64 *)DstPtr, Pair);
        DstPtr += sizeof (UINT64);
        Run    -= 2U;
      }

      if (Run != 0U) {
        WriteUnaligned32 ((UINT32 *)DstPtr, OutPacked);
      }
    }

    Out += Count;
  }

  if ((Pos + 8) != Size) {
    return EFI_VOLUME_CORRUPTED;
  }

  if ((Data[Pos] != 0) || (Data[Pos + 1] != 0) || (Data[Pos + 2] != 0) ||
      (Data[Pos + 3] != 0) || (Data[Pos + 4] != 0) || (Data[Pos + 5] != 0) ||
      (Data[Pos + 6] != 0) || (Data[Pos + 7] != 1))
  {
    return EFI_VOLUME_CORRUPTED;
  }

  if (TrackBounds) {
    if (AnyContent) {
      ContentBounds->X      = MinX;
      ContentBounds->Y      = MinY;
      ContentBounds->Width  = MaxX - MinX + 1U;
      ContentBounds->Height = MaxY - MinY + 1U;
    } else {
      ContentBounds->X      = 0;
      ContentBounds->Y      = 0;
      ContentBounds->Width  = 0;
      ContentBounds->Height = 0;
    }
  }

  return EFI_SUCCESS;
}
