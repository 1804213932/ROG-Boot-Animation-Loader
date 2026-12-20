/** @file
  GOP initialization, aspect-preserving scaling and Blt-based presentation.
**/

#ifndef ROG_GRAPHICS_H_
#define ROG_GRAPHICS_H_

#include "../RogCommon.h"
#include "../Config/RogConfig.h"

typedef struct {
  EFI_GRAPHICS_OUTPUT_PROTOCOL        *Gop;
  UINT32                              Width;
  UINT32                              Height;
  UINT32                              PixelsPerScanLine;
  EFI_GRAPHICS_PIXEL_FORMAT PixelFormat;
  UINT64                              FrameBufferBase;
  UINT64                              FrameBufferSize;
  UINT32                              CurrentMode;
  UINT32                              MaxMode;
  BOOLEAN                             Has720p;
  BOOLEAN                             Has1080p;
  UINT32                              Mode720p;
  UINT32                              Mode1080p;
  BOOLEAN                             ModeSwitched;
  BOOLEAN                             Ready;

  // Scaler state for the current animation dimensions.
  UINT32                              SrcWidth;
  UINT32                              SrcHeight;
  UINT32                              DestX;
  UINT32                              DestY;
  UINT32                              DestWidth;
  UINT32                              DestHeight;
  BOOLEAN                             NeedsScale;
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL       *ScaleBuffer;
  UINT32                              *XMap;
  UINT32                              *YMap;
  UINTN                               ScaleBufferBytes;
  UINT32                              DrawErrors;

  // Lightweight performance counters (always collected; time values are 0
  // when no UEFI time source is available).
  UINT64                              BltCalls;
  UINT64                              BltPixelsLast;
  UINT64                              BltPixelsTotal;
  UINT32                              LastScaleUs;
  UINT32                              LastBltUs;
  UINT32                              LastDrawX;
  UINT32                              LastDrawY;
  UINT32                              LastDrawWidth;
  UINT32                              LastDrawHeight;
} ROG_GRAPHICS;

EFI_STATUS
RogGraphicsInit (
  OUT ROG_GRAPHICS         *Graphics,
  IN  ROG_DISPLAY_MODE     RequestedMode
  );

EFI_STATUS
RogGraphicsClearScreen (
  IN ROG_GRAPHICS  *Graphics
  );

EFI_STATUS
RogGraphicsPrepareScaler (
  IN OUT ROG_GRAPHICS  *Graphics,
  IN UINT32            SrcWidth,
  IN UINT32            SrcHeight
  );

/**
  Draw a rectangular region of the decoded source frame.

  SrcRect is expressed in source pixel coordinates (0..SrcWidth/0..SrcHeight).
  With DirtyRect the caller passes only the union of the previous and current
  non-black bounds; everything outside is already black on screen.  The full
  frame is drawn when SrcRect equals the whole source.
**/
EFI_STATUS
RogGraphicsDrawRect (
  IN ROG_GRAPHICS                         *Graphics,
  IN CONST EFI_GRAPHICS_OUTPUT_BLT_PIXEL  *Source,
  IN CONST ROG_RECT                       *SrcRect
  );

/** Convenience wrapper: draw the complete source frame. */
EFI_STATUS
RogGraphicsDrawFrame (
  IN ROG_GRAPHICS  *Graphics,
  IN CONST EFI_GRAPHICS_OUTPUT_BLT_PIXEL  *Source
  );

VOID
RogGraphicsCleanup (
  IN OUT ROG_GRAPHICS  *Graphics
  );

CONST CHAR8 *
RogGraphicsPixelFormatName (
  IN EFI_GRAPHICS_PIXEL_FORMAT  Format
  );

#endif // ROG_GRAPHICS_H_