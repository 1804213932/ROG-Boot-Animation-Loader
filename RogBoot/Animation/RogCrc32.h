/** @file
  CRC-32 (IEEE 802.3 / zlib polynomial 0xEDB88320), streaming update.
**/

#ifndef ROG_CRC32_H_
#define ROG_CRC32_H_

#include "../RogCommon.h"

UINT32
RogCrc32Update (
  IN UINT32      Crc,
  IN CONST VOID  *Data,
  IN UINTN       Length
  );

UINT32
RogCrc32 (
  IN CONST VOID  *Data,
  IN UINTN       Length
  );

#endif // ROG_CRC32_H_