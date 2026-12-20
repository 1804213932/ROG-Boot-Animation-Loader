/** @file
  CRC-32 (IEEE 802.3 / zlib polynomial 0xEDB88320).

  The update helper accepts and returns the same running value as Python's
  zlib.crc32(data, crc): start with 0, then update over chunks.
**/

#include "RogCrc32.h"

STATIC UINT32   mCrcTable[256];
STATIC BOOLEAN  mCrcTableReady = FALSE;

STATIC
VOID
RogCrc32BuildTable (
  VOID
  )
{
  UINT32  Index;
  UINT32  Bit;
  UINT32  Value;

  for (Index = 0; Index < 256; Index++) {
    Value = Index;
    for (Bit = 0; Bit < 8; Bit++) {
      if ((Value & 1U) != 0) {
        Value = 0xEDB88320U ^ (Value >> 1);
      } else {
        Value >>= 1;
      }
    }

    mCrcTable[Index] = Value;
  }

  mCrcTableReady = TRUE;
}

UINT32
RogCrc32Update (
  IN UINT32      Crc,
  IN CONST VOID  *Data,
  IN UINTN       Length
  )
{
  CONST UINT8  *Bytes;
  UINT32       Value;

  if ((Data == NULL) || (Length == 0)) {
    return Crc;
  }

  if (!mCrcTableReady) {
    RogCrc32BuildTable ();
  }

  Bytes = (CONST UINT8 *)Data;
  Value = Crc ^ 0xFFFFFFFFU;
  while (Length-- > 0) {
    Value = mCrcTable[(Value ^ *Bytes++) & 0xFFU] ^ (Value >> 8);
  }

  return Value ^ 0xFFFFFFFFU;
}

UINT32
RogCrc32 (
  IN CONST VOID  *Data,
  IN UINTN       Length
  )
{
  return RogCrc32Update (0, Data, Length);
}