/** @file
  Small SimpleFileSystem helpers used by config, log, animation and boot code.
**/

#ifndef ROG_FILE_H_
#define ROG_FILE_H_

#include "../RogCommon.h"

EFI_STATUS
RogFileGetSize (
  IN  EFI_FILE_PROTOCOL  *File,
  OUT UINT64             *Size
  );

EFI_STATUS
RogFileExists (
  IN  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL  *FileSystem,
  IN  CONST CHAR16                     *Path,
  OUT UINT64                           *Size OPTIONAL
  );

EFI_STATUS
RogFileReadAll (
  IN  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL  *FileSystem,
  IN  CONST CHAR16                     *Path,
  IN  UINTN                            MaxSize,
  OUT VOID                             **Buffer,
  OUT UINTN                            *BufferSize
  );

EFI_STATUS
RogFileReadFirstBytes (
  IN  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL  *FileSystem,
  IN  CONST CHAR16                     *Path,
  OUT UINT8                            *Bytes,
  IN  UINTN                            Count
  );

#endif // ROG_FILE_H_