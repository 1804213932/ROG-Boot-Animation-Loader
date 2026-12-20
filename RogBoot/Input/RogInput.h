/** @file
  Keyboard input polling for skip/debug keys.
**/

#ifndef ROG_INPUT_H_
#define ROG_INPUT_H_

#include "../RogCommon.h"

typedef struct {
  BOOLEAN    Skip;      // ESC or S
  BOOLEAN    Debug;     // F1
  BOOLEAN    Other;     // any other key
  BOOLEAN    Reboot;    // R / r
  BOOLEAN    Any;
  UINT32     KeyCount;
} ROG_INPUT_STATE;

EFI_STATUS
RogInputInit (
  VOID
  );

BOOLEAN
RogInputAvailable (
  VOID
  );

CONST CHAR8 *
RogInputProtocolName (
  VOID
  );

VOID
RogInputPoll (
  OUT ROG_INPUT_STATE  *State
  );

EFI_STATUS
RogInputWaitAny (
  OUT ROG_INPUT_STATE  *State,
  IN  UINT32           TimeoutMs,
  OUT BOOLEAN          *TimedOut
  );

#endif // ROG_INPUT_H_