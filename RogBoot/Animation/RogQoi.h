/** @file
  Minimal QOI decoder writing directly into EFI_GRAPHICS_OUTPUT_BLT_PIXEL BGRA.

  The decoder optionally reports the bounding rectangle of all non-black pixels
  (ContentBounds), which lets the presenter blit only the dirty region.
**/

#ifndef ROG_QOI_H_
#define ROG_QOI_H_

#include "../RogCommon.h"

EFI_STATUS
RogQoiDecode (
  IN  CONST UINT8                     *Data,
  IN  UINTN                           Size,
  IN  UINT32                          ExpectedWidth,
  IN  UINT32                          ExpectedHeight,
  OUT EFI_GRAPHICS_OUTPUT_BLT_PIXEL   *Dst,
  IN  UINT64                          DstPixels,
  OUT ROG_RECT                        *ContentBounds OPTIONAL
  );

#endif // ROG_QOI_H_
