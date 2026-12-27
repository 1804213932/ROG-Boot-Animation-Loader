/** @file
  Keyboard input polling via SimpleTextInputEx (preferred) or SimpleTextInput.

  Uses a 50 ms UEFI periodic timer event while waiting so no busy-spin loop is
  used.  During playback the animation timer event itself provides the polling
  cadence (one poll per frame, ~33 ms at 30 FPS).

  SPDX-License-Identifier: LicenseRef-MITNC-1.1
  Rights-Reserved: TDM reserved under EU 2019/790 Art. 4(3), subject to LICENSE
**/

#include "RogInput.h"
#include "../Debug/RogDebug.h"

STATIC EFI_SIMPLE_TEXT_INPUT_EX_PROTOCOL  *mInputEx = NULL;
STATIC BOOLEAN                            mInputReady = FALSE;

STATIC
VOID
RogInputHandleKey (
  IN  UINT16           ScanCode,
  IN  UINT16           UnicodeChar,
  OUT ROG_INPUT_STATE  *State
  )
{
  if ((ScanCode == SCAN_F1) || (UnicodeChar == 0)) {
    if (ScanCode == SCAN_F1) {
      State->Debug = TRUE;
    }
  }

  if ((ScanCode == SCAN_ESC) || (UnicodeChar == 0x1B) || (UnicodeChar == 's') || (UnicodeChar == 'S')) {
    State->Skip = TRUE;
  } else if ((ScanCode == SCAN_F1) || (UnicodeChar == 0)) {
    // Debug (F1) or another function key; handled above where relevant.
  } else if ((UnicodeChar == 'r') || (UnicodeChar == 'R')) {
    State->Reboot = TRUE;
  } else if (UnicodeChar != 0) {
    State->Other = TRUE;
  } else if ((ScanCode != SCAN_F1) && (ScanCode != SCAN_ESC)) {
    State->Other = TRUE;
  }

  State->Any = TRUE;
  State->KeyCount++;
}

EFI_STATUS
RogInputInit (
  VOID
  )
{
  EFI_STATUS  Status;

  mInputEx = NULL;
  Status   = gBS->LocateProtocol (&gEfiSimpleTextInputExProtocolGuid, NULL, (VOID **)&mInputEx);
  if (EFI_ERROR (Status)) {
    mInputEx = NULL;
  }

  mInputReady = (BOOLEAN)((mInputEx != NULL) || ((gST != NULL) && (gST->ConIn != NULL)));
  RogLog (RogLogInfo, "Input: protocol=%a available=%a",
          RogInputProtocolName (), mInputReady ? "YES" : "NO");
  return mInputReady ? EFI_SUCCESS : EFI_NOT_FOUND;
}

BOOLEAN
RogInputAvailable (
  VOID
  )
{
  return mInputReady;
}

CONST CHAR8 *
RogInputProtocolName (
  VOID
  )
{
  if (mInputEx != NULL) {
    return "SimpleTextInputEx";
  }

  if ((gST != NULL) && (gST->ConIn != NULL)) {
    return "SimpleTextInput";
  }

  return "NONE";
}

VOID
RogInputPoll (
  OUT ROG_INPUT_STATE  *State
  )
{
  EFI_STATUS    Status;
  EFI_KEY_DATA  KeyData;
  EFI_INPUT_KEY Key;

  if (State == NULL) {
    return;
  }

  ZeroMem (State, sizeof (*State));
  if (!mInputReady) {
    return;
  }

  if (mInputEx != NULL) {
    for (;;) {
      ZeroMem (&KeyData, sizeof (KeyData));
      Status = mInputEx->ReadKeyStrokeEx (mInputEx, &KeyData);
      if (EFI_ERROR (Status)) {
        break;
      }

      RogInputHandleKey (KeyData.Key.ScanCode, KeyData.Key.UnicodeChar, State);
    }

    return;
  }

  if ((gST != NULL) && (gST->ConIn != NULL)) {
    for (;;) {
      ZeroMem (&Key, sizeof (Key));
      Status = gST->ConIn->ReadKeyStroke (gST->ConIn, &Key);
      if (EFI_ERROR (Status)) {
        break;
      }

      RogInputHandleKey (Key.ScanCode, Key.UnicodeChar, State);
    }
  }
}

EFI_STATUS
RogInputWaitAny (
  OUT ROG_INPUT_STATE  *State,
  IN  UINT32           TimeoutMs,
  OUT BOOLEAN          *TimedOut
  )
{
  EFI_STATUS  Status;
  EFI_EVENT   TimerEvent;
  UINTN       EventIndex;
  UINT32      ElapsedMs;

  if (State == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  ZeroMem (State, sizeof (*State));
  if (TimedOut != NULL) {
    *TimedOut = FALSE;
  }

  RogInputPoll (State);
  if (State->Any) {
    return EFI_SUCCESS;
  }

  if (!mInputReady) {
    if (TimedOut != NULL) {
      *TimedOut = TRUE;
    }

    return EFI_TIMEOUT;
  }

  TimerEvent = NULL;
  Status     = gBS->CreateEvent (EVT_TIMER, TPL_APPLICATION, NULL, NULL, &TimerEvent);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Status = gBS->SetTimer (TimerEvent, TimerPeriodic, 500000ULL); // 50 ms
  if (EFI_ERROR (Status)) {
    gBS->CloseEvent (TimerEvent);
    return Status;
  }

  ElapsedMs = 0;
  for (;;) {
    Status = gBS->WaitForEvent (1, &TimerEvent, &EventIndex);
    if (EFI_ERROR (Status)) {
      break;
    }

    RogInputPoll (State);
    if (State->Any) {
      Status = EFI_SUCCESS;
      break;
    }

    if (TimeoutMs != 0) {
      ElapsedMs += 50;
      if (ElapsedMs >= TimeoutMs) {
        if (TimedOut != NULL) {
          *TimedOut = TRUE;
        }

        Status = EFI_TIMEOUT;
        break;
      }
    }
  }

  gBS->SetTimer (TimerEvent, TimerCancel, 0);
  gBS->CloseEvent (TimerEvent);
  return Status;
}