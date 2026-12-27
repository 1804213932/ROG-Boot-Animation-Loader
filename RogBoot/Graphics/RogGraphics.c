/** @file
  GOP graphics backend for ROG Boot Animation Loader.

  Design choices:
    - Never write the linear framebuffer directly; every presentation goes
      through GOP Blt (BufferToVideo / VideoFill), so RGBX/BGRX/BitMask/BltOnly
      backends remain compatible.
    - The firmware's current mode is kept unless config explicitly requests a
      supported 720p/1080p mode (SetMode is optional and non-fatal).
    - The 16:9 source is fitted with integer letterboxing; pixels are never
      stretched or cropped.  Scaling uses precomputed nearest-neighbour X/Y
      maps into a reusable destination-sized buffer; exact-size modes blit
      directly.
    - RogGraphicsDrawRect redraws only a sub-rectangle of the source frame.
      The animation engine passes the union of the previous and current
      non-black bounds, so a mostly-black logo animation only transfers and
      scales the small logo region instead of the whole screen.
    - Every frame is presented in a single Blt call (no tearing/flicker inside
      a frame); black bars are cleared once before playback.

  SPDX-License-Identifier: LicenseRef-MITNC-1.1
  Rights-Reserved: TDM reserved under EU 2019/790 Art. 4(3), subject to LICENSE
**/

#include "RogGraphics.h"
#include "../Debug/RogDebug.h"

CONST CHAR8 *
RogGraphicsPixelFormatName (
  IN EFI_GRAPHICS_PIXEL_FORMAT  Format
  )
{
  switch (Format) {
    case PixelRedGreenBlueReserved8BitPerColor:
      return "RGBX";
    case PixelBlueGreenRedReserved8BitPerColor:
      return "BGRX";
    case PixelBitMask:
      return "BITMASK";
    case PixelBltOnly:
      return "BLT_ONLY";
    default:
      return "UNKNOWN";
  }
}

STATIC
VOID
RogGraphicsUpdateModeFields (
  IN OUT ROG_GRAPHICS  *Graphics
  )
{
  Graphics->Width             = Graphics->Gop->Mode->Info->HorizontalResolution;
  Graphics->Height            = Graphics->Gop->Mode->Info->VerticalResolution;
  Graphics->PixelFormat       = Graphics->Gop->Mode->Info->PixelFormat;
  Graphics->PixelsPerScanLine = Graphics->Gop->Mode->Info->PixelsPerScanLine;
  Graphics->FrameBufferBase   = Graphics->Gop->Mode->FrameBufferBase;
  Graphics->FrameBufferSize   = Graphics->Gop->Mode->FrameBufferSize;
  Graphics->CurrentMode       = Graphics->Gop->Mode->Mode;
  Graphics->MaxMode           = Graphics->Gop->Mode->MaxMode;
}

EFI_STATUS
RogGraphicsInit (
  OUT ROG_GRAPHICS      *Graphics,
  IN  ROG_DISPLAY_MODE  RequestedMode
  )
{
  EFI_STATUS                           Status;
  EFI_GRAPHICS_OUTPUT_MODE_INFORMATION *Info;
  UINTN                                InfoSize;
  UINT32                               Mode;
  UINT32                               TargetMode;
  BOOLEAN                              WantSwitch;

  if (Graphics == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  ZeroMem (Graphics, sizeof (*Graphics));

  Status = gBS->LocateProtocol (&gEfiGraphicsOutputProtocolGuid, NULL, (VOID **)&Graphics->Gop);
  if (EFI_ERROR (Status) || (Graphics->Gop == NULL)) {
    RogLog (RogLogError, "GOP: protocol not found (%a)", RogDebugStatusName (Status));
    return EFI_NOT_FOUND;
  }

  if ((Graphics->Gop->Mode == NULL) || (Graphics->Gop->Mode->Info == NULL)) {
    RogLog (RogLogError, "GOP: protocol instance has no current mode information");
    return EFI_DEVICE_ERROR;
  }

  RogGraphicsUpdateModeFields (Graphics);
  Graphics->Has720p  = FALSE;
  Graphics->Has1080p = FALSE;

  for (Mode = 0; Mode < Graphics->MaxMode; Mode++) {
    Info     = NULL;
    InfoSize = 0;
    Status   = Graphics->Gop->QueryMode (Graphics->Gop, Mode, &InfoSize, &Info);
    if (!EFI_ERROR (Status) && (Info != NULL)) {
      if ((Info->HorizontalResolution == 1280U) && (Info->VerticalResolution == 720U) && !Graphics->Has720p) {
        Graphics->Has720p = TRUE;
        Graphics->Mode720p = Mode;
      }

      if ((Info->HorizontalResolution == 1920U) && (Info->VerticalResolution == 1080U) && !Graphics->Has1080p) {
        Graphics->Has1080p = TRUE;
        Graphics->Mode1080p = Mode;
      }

      FreePool (Info);
    }
  }

  RogLog (RogLogInfo, "GOP: found; mode=%u/%u %ux%u format=%a ppsl=%u fb=0x%lx fbSize=%lu",
          Graphics->CurrentMode, Graphics->MaxMode,
          Graphics->Width, Graphics->Height,
          RogGraphicsPixelFormatName (Graphics->PixelFormat),
          Graphics->PixelsPerScanLine,
          Graphics->FrameBufferBase, Graphics->FrameBufferSize);
  RogLog (RogLogInfo, "GOP: modes available 1280x720=%a 1920x1080=%a; requested DisplayMode=%a",
          Graphics->Has720p ? "YES" : "NO",
          Graphics->Has1080p ? "YES" : "NO",
          RogConfigDisplayModeName (RequestedMode));

  WantSwitch = FALSE;
  TargetMode = 0;
  if ((RequestedMode == RogDisplay720p) && Graphics->Has720p) {
    WantSwitch = TRUE;
    TargetMode = Graphics->Mode720p;
  } else if ((RequestedMode == RogDisplay1080p) && Graphics->Has1080p) {
    WantSwitch = TRUE;
    TargetMode = Graphics->Mode1080p;
  }

  if ((RequestedMode != RogDisplayKeep) && !WantSwitch) {
    RogLog (RogLogWarn, "GOP: requested mode %a is not advertised by firmware; keeping current %ux%u",
            RogConfigDisplayModeName (RequestedMode), Graphics->Width, Graphics->Height);
  }

  if (WantSwitch) {
    if (TargetMode == Graphics->CurrentMode) {
      RogLog (RogLogInfo, "GOP: requested mode %a already active", RogConfigDisplayModeName (RequestedMode));
    } else {
      Status = Graphics->Gop->SetMode (Graphics->Gop, TargetMode);
      if (EFI_ERROR (Status)) {
        RogLog (RogLogWarn, "GOP: SetMode(%u) for %a failed (%a); keeping current mode",
                TargetMode, RogConfigDisplayModeName (RequestedMode), RogDebugStatusName (Status));
      } else {
        Graphics->ModeSwitched = TRUE;
        RogGraphicsUpdateModeFields (Graphics);
        RogLog (RogLogInfo, "GOP: switched to %ux%u format=%a ppsl=%u fb=0x%lx",
                Graphics->Width, Graphics->Height,
                RogGraphicsPixelFormatName (Graphics->PixelFormat),
                Graphics->PixelsPerScanLine, Graphics->FrameBufferBase);
      }
    }
  }

  Graphics->Ready = TRUE;
  return EFI_SUCCESS;
}

EFI_STATUS
RogGraphicsClearScreen (
  IN ROG_GRAPHICS  *Graphics
  )
{
  EFI_STATUS                      Status;
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL   Black;
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL   *Buffer;
  UINTN                           Bytes;
  UINTN                           Pixels;
  UINTN                           Index;

  if ((Graphics == NULL) || (Graphics->Gop == NULL) || !Graphics->Ready) {
    return EFI_NOT_READY;
  }

  ZeroMem (&Black, sizeof (Black));
  Status = Graphics->Gop->Blt (
                             Graphics->Gop,
                             &Black,
                             EfiBltVideoFill,
                             0,
                             0,
                             0,
                             0,
                             Graphics->Width,
                             Graphics->Height,
                             0
                             );
  if (!EFI_ERROR (Status)) {
    return EFI_SUCCESS;
  }

  RogLog (RogLogWarn, "GOP: VideoFill failed (%a); trying full black buffer", RogDebugStatusName (Status));
  Pixels = (UINTN)Graphics->Width * (UINTN)Graphics->Height;
  Bytes  = Pixels * sizeof (EFI_GRAPHICS_OUTPUT_BLT_PIXEL);
  Buffer = AllocatePool (Bytes);
  if (Buffer == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }

  ZeroMem (Buffer, Bytes);
  Status = Graphics->Gop->Blt (
                             Graphics->Gop,
                             Buffer,
                             EfiBltBufferToVideo,
                             0,
                             0,
                             0,
                             0,
                             Graphics->Width,
                             Graphics->Height,
                             (UINTN)Graphics->Width * sizeof (EFI_GRAPHICS_OUTPUT_BLT_PIXEL)
                             );
  FreePool (Buffer);
  if (EFI_ERROR (Status)) {
    RogLog (RogLogError, "GOP: unable to clear screen (%a)", RogDebugStatusName (Status));
  }

  // Keep the unused loop variable out of the binary on toolchains with -Wunused.
  (VOID)Index;
  return Status;
}

VOID
RogGraphicsCleanup (
  IN OUT ROG_GRAPHICS  *Graphics
  )
{
  if (Graphics == NULL) {
    return;
  }

  if (Graphics->ScaleBuffer != NULL) {
    FreePool (Graphics->ScaleBuffer);
    Graphics->ScaleBuffer = NULL;
  }

  if (Graphics->XMap != NULL) {
    FreePool (Graphics->XMap);
    Graphics->XMap = NULL;
  }

  if (Graphics->YMap != NULL) {
    FreePool (Graphics->YMap);
    Graphics->YMap = NULL;
  }

  Graphics->ScaleBufferBytes = 0;
  Graphics->NeedsScale       = FALSE;
  Graphics->Ready            = FALSE;
}

EFI_STATUS
RogGraphicsPrepareScaler (
  IN OUT ROG_GRAPHICS  *Graphics,
  IN UINT32            SrcWidth,
  IN UINT32            SrcHeight
  )
{
  UINT64  ScreenProduct;
  UINT64  SourceProduct;
  UINT64  DestWidth64;
  UINT64  DestHeight64;
  UINTN   BufferBytes;
  UINT32  X;
  UINT32  Y;

  if ((Graphics == NULL) || (Graphics->Gop == NULL) || !Graphics->Ready ||
      (SrcWidth == 0) || (SrcHeight == 0))
  {
    return EFI_INVALID_PARAMETER;
  }

  if (Graphics->ScaleBuffer != NULL) {
    FreePool (Graphics->ScaleBuffer);
    Graphics->ScaleBuffer = NULL;
  }

  if (Graphics->XMap != NULL) {
    FreePool (Graphics->XMap);
    Graphics->XMap = NULL;
  }

  if (Graphics->YMap != NULL) {
    FreePool (Graphics->YMap);
    Graphics->YMap = NULL;
  }

  Graphics->SrcWidth   = SrcWidth;
  Graphics->SrcHeight  = SrcHeight;
  Graphics->DrawErrors = 0;

  // Fit source aspect ratio inside the screen using exact integer arithmetic.
  ScreenProduct = (UINT64)Graphics->Width * SrcHeight;
  SourceProduct = (UINT64)Graphics->Height * SrcWidth;
  if (ScreenProduct >= SourceProduct) {
    // Screen is wider (or equal): height-limited.
    DestHeight64 = Graphics->Height;
    DestWidth64  = ((UINT64)Graphics->Height * SrcWidth + (SrcHeight / 2)) / SrcHeight;
  } else {
    // Screen is taller (or equal): width-limited.
    DestWidth64  = Graphics->Width;
    DestHeight64 = ((UINT64)Graphics->Width * SrcHeight + (SrcWidth / 2)) / SrcWidth;
  }

  if (DestWidth64 > Graphics->Width) {
    DestWidth64 = Graphics->Width;
  }

  if (DestHeight64 > Graphics->Height) {
    DestHeight64 = Graphics->Height;
  }

  Graphics->DestWidth  = (UINT32)DestWidth64;
  Graphics->DestHeight = (UINT32)DestHeight64;
  Graphics->DestX      = (Graphics->Width - Graphics->DestWidth) / 2;
  Graphics->DestY      = (Graphics->Height - Graphics->DestHeight) / 2;
  Graphics->NeedsScale = (BOOLEAN)((Graphics->DestWidth != SrcWidth) || (Graphics->DestHeight != SrcHeight));

  RogLog (RogLogInfo, "GOP: scaler source=%ux%u dest=%ux%u at (%u,%u) on %ux%u; scale=%a",
          SrcWidth, SrcHeight, Graphics->DestWidth, Graphics->DestHeight,
          Graphics->DestX, Graphics->DestY, Graphics->Width, Graphics->Height,
          Graphics->NeedsScale ? "nearest-neighbour" : "none (direct Blt)");
  if ((Graphics->DestWidth == SrcWidth) && (Graphics->DestHeight != SrcHeight)) {
    RogLog (RogLogWarn, "GOP: integer fit produced width match with height mismatch; scaling path enabled");
  }

  if (!Graphics->NeedsScale) {
    return EFI_SUCCESS;
  }

  BufferBytes = (UINTN)Graphics->DestWidth * (UINTN)Graphics->DestHeight * sizeof (EFI_GRAPHICS_OUTPUT_BLT_PIXEL);
  if ((BufferBytes == 0) || (Graphics->DestWidth > (MAX_UINTN / sizeof (EFI_GRAPHICS_OUTPUT_BLT_PIXEL) / Graphics->DestHeight))) {
    return EFI_BAD_BUFFER_SIZE;
  }

  Graphics->ScaleBuffer = AllocatePool (BufferBytes);
  Graphics->XMap        = AllocatePool ((UINTN)Graphics->DestWidth * sizeof (UINT32));
  Graphics->YMap        = AllocatePool ((UINTN)Graphics->DestHeight * sizeof (UINT32));
  if ((Graphics->ScaleBuffer == NULL) || (Graphics->XMap == NULL) || (Graphics->YMap == NULL)) {
    RogGraphicsCleanup (Graphics);
    return EFI_OUT_OF_RESOURCES;
  }

  Graphics->ScaleBufferBytes = BufferBytes;
  for (X = 0; X < Graphics->DestWidth; X++) {
    Graphics->XMap[X] = (UINT32)(((UINT64)X * SrcWidth) / Graphics->DestWidth);
  }

  for (Y = 0; Y < Graphics->DestHeight; Y++) {
    Graphics->YMap[Y] = (UINT32)(((UINT64)Y * SrcHeight) / Graphics->DestHeight);
  }

  RogLog (RogLogInfo, "GOP: scaler buffer allocated, %lu bytes, x-map %u entries, y-map %u entries",
          (UINT64)BufferBytes, Graphics->DestWidth, Graphics->DestHeight);
  return EFI_SUCCESS;
}

STATIC
UINT32
RogGraphicsElapsedUs (
  IN BOOLEAN  Valid,
  IN UINT64   Start,
  IN UINT64   End
  )
{
  UINT64  Delta;

  if (!Valid || (End < Start)) {
    return 0;
  }

  Delta = End - Start;
  if (Delta > MAX_UINT32) {
    return MAX_UINT32;
  }

  return (UINT32)Delta;
}

EFI_STATUS
RogGraphicsDrawRect (
  IN ROG_GRAPHICS                         *Graphics,
  IN CONST EFI_GRAPHICS_OUTPUT_BLT_PIXEL  *Source,
  IN CONST ROG_RECT                       *SrcRect
  )
{
  EFI_STATUS                            Status;
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL         *DstRow;
  CONST EFI_GRAPHICS_OUTPUT_BLT_PIXEL   *SrcRow;
  CONST EFI_GRAPHICS_OUTPUT_BLT_PIXEL   *SrcBase;
  UINT32                                *XMap;
  UINT32                                Y;
  UINT32                                X;
  UINT32                                SrcY;
  UINT32                                PrevSrcY;
  UINT32                                Dx0;
  UINT32                                Dx1;
  UINT32                                Dy0;
  UINT32                                Dy1;
  UINT32                                DrawW;
  UINT32                                DrawH;
  UINT32                                SrcXEnd;
  UINT32                                SrcYEnd;
  UINTN                                 RowBytes;
  BOOLEAN                               TimeValid;
  UINT64                                T0;
  UINT64                                T1;
  UINT64                                T2;

  if ((Graphics == NULL) || (Graphics->Gop == NULL) || !Graphics->Ready || (Source == NULL) || (SrcRect == NULL)) {
    return EFI_INVALID_PARAMETER;
  }

  Graphics->LastScaleUs    = 0;
  Graphics->LastBltUs      = 0;
  Graphics->BltPixelsLast  = 0;
  Graphics->LastDrawX      = 0;
  Graphics->LastDrawY      = 0;
  Graphics->LastDrawWidth  = 0;
  Graphics->LastDrawHeight = 0;
  Graphics->BltCalls++;

  // Empty rectangle: nothing to present (e.g. a completely black frame whose
  // previous frame was also completely black).
  if ((SrcRect->Width == 0) || (SrcRect->Height == 0)) {
    return EFI_SUCCESS;
  }

  SrcXEnd = SrcRect->X + SrcRect->Width;
  SrcYEnd = SrcRect->Y + SrcRect->Height;
  if ((SrcRect->X >= Graphics->SrcWidth) || (SrcRect->Y >= Graphics->SrcHeight) ||
      (SrcXEnd > Graphics->SrcWidth) || (SrcYEnd > Graphics->SrcHeight))
  {
    return EFI_INVALID_PARAMETER;
  }

  TimeValid = RogTimeValid ();
  T0        = TimeValid ? RogTimeNowUs () : 0;
  T1        = T0;
  Status    = EFI_SUCCESS;

  if (!Graphics->NeedsScale) {
    Dx0      = SrcRect->X;
    Dy0      = SrcRect->Y;
    DrawW    = SrcRect->Width;
    DrawH    = SrcRect->Height;
    SrcBase  = Source + (UINTN)Dy0 * Graphics->SrcWidth + Dx0;
    RowBytes = (UINTN)Graphics->SrcWidth * sizeof (EFI_GRAPHICS_OUTPUT_BLT_PIXEL);
    Status   = Graphics->Gop->Blt (
                               Graphics->Gop,
                               (EFI_GRAPHICS_OUTPUT_BLT_PIXEL *)SrcBase,
                               EfiBltBufferToVideo,
                               0,
                               0,
                               Graphics->DestX + Dx0,
                               Graphics->DestY + Dy0,
                               DrawW,
                               DrawH,
                               RowBytes
                               );
  } else {
    if ((Graphics->ScaleBuffer == NULL) || (Graphics->XMap == NULL) || (Graphics->YMap == NULL)) {
      return EFI_NOT_READY;
    }

    // Map the conservative source rectangle into destination coordinates.
    // floor() for the start and ceil() for the end may include a few extra
    // border pixels, which is harmless because the full frame is in memory.
    Dx0 = (UINT32)(((UINT64)SrcRect->X * Graphics->DestWidth) / Graphics->SrcWidth);
    Dx1 = (UINT32)((((UINT64)SrcXEnd * Graphics->DestWidth) + Graphics->SrcWidth - 1U) / Graphics->SrcWidth);
    Dy0 = (UINT32)(((UINT64)SrcRect->Y * Graphics->DestHeight) / Graphics->SrcHeight);
    Dy1 = (UINT32)((((UINT64)SrcYEnd * Graphics->DestHeight) + Graphics->SrcHeight - 1U) / Graphics->SrcHeight);
    if (Dx1 > Graphics->DestWidth) {
      Dx1 = Graphics->DestWidth;
    }

    if (Dy1 > Graphics->DestHeight) {
      Dy1 = Graphics->DestHeight;
    }

    if ((Dx0 >= Dx1) || (Dy0 >= Dy1)) {
      return EFI_SUCCESS;
    }

    DrawW   = Dx1 - Dx0;
    DrawH   = Dy1 - Dy0;
    XMap    = Graphics->XMap;
    PrevSrcY = MAX_UINT32;
    for (Y = Dy0; Y < Dy1; Y++) {
      SrcY   = Graphics->YMap[Y];
      SrcRow = Source + (UINTN)SrcY * Graphics->SrcWidth;
      DstRow = Graphics->ScaleBuffer + (UINTN)Y * Graphics->DestWidth;
      if ((Y > Dy0) && (SrcY == PrevSrcY)) {
        // Nearest-neighbour vertical upscaling repeats this row; copy it.
        CopyMem (
          DstRow + Dx0,
          DstRow - Graphics->DestWidth + Dx0,
          (UINTN)DrawW * sizeof (EFI_GRAPHICS_OUTPUT_BLT_PIXEL)
          );
      } else if (Graphics->DestWidth == Graphics->SrcWidth) {
        CopyMem (
          DstRow + Dx0,
          SrcRow + Dx0,
          (UINTN)DrawW * sizeof (EFI_GRAPHICS_OUTPUT_BLT_PIXEL)
          );
      } else {
        X = Dx0;
        for (; (X + 4U) <= Dx1; X += 4U) {
          DstRow[X]      = SrcRow[XMap[X]];
          DstRow[X + 1U] = SrcRow[XMap[X + 1U]];
          DstRow[X + 2U] = SrcRow[XMap[X + 2U]];
          DstRow[X + 3U] = SrcRow[XMap[X + 3U]];
        }

        for (; X < Dx1; X++) {
          DstRow[X] = SrcRow[XMap[X]];
        }
      }

      PrevSrcY = SrcY;
    }

    T1 = TimeValid ? RogTimeNowUs () : 0;
    Status = Graphics->Gop->Blt (
                               Graphics->Gop,
                               Graphics->ScaleBuffer,
                               EfiBltBufferToVideo,
                               Dx0,
                               Dy0,
                               Graphics->DestX + Dx0,
                               Graphics->DestY + Dy0,
                               DrawW,
                               DrawH,
                               (UINTN)Graphics->DestWidth * sizeof (EFI_GRAPHICS_OUTPUT_BLT_PIXEL)
                               );
  }

  T2 = TimeValid ? RogTimeNowUs () : 0;
  Graphics->LastScaleUs    = RogGraphicsElapsedUs (TimeValid, T0, T1);
  Graphics->LastBltUs      = RogGraphicsElapsedUs (TimeValid, T1, T2);
  Graphics->LastDrawX      = Dx0;
  Graphics->LastDrawY      = Dy0;
  Graphics->LastDrawWidth  = DrawW;
  Graphics->LastDrawHeight = DrawH;
  Graphics->BltPixelsLast  = (UINT64)DrawW * (UINT64)DrawH;
  Graphics->BltPixelsTotal += Graphics->BltPixelsLast;

  if (EFI_ERROR (Status)) {
    Graphics->DrawErrors++;
    if (Graphics->DrawErrors <= 3) {
      RogLog (RogLogError, "GOP: frame Blt failed (%a), error #%u (rect %ux%u at %u,%u)",
              RogDebugStatusName (Status), Graphics->DrawErrors, DrawW, DrawH, Dx0, Dy0);
    }
  }

  return Status;
}

EFI_STATUS
RogGraphicsDrawFrame (
  IN ROG_GRAPHICS                         *Graphics,
  IN CONST EFI_GRAPHICS_OUTPUT_BLT_PIXEL  *Source
  )
{
  ROG_RECT  Full;

  if ((Graphics == NULL) || (Source == NULL)) {
    return EFI_INVALID_PARAMETER;
  }

  Full.X      = 0;
  Full.Y      = 0;
  Full.Width  = Graphics->SrcWidth;
  Full.Height = Graphics->SrcHeight;
  return RogGraphicsDrawRect (Graphics, Source, &Full);
}
