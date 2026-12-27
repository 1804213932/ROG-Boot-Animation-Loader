/** @file
  ROG Boot Animation Loader - INI configuration parser.

  Supported sections: [Boot], [Animation], [Debug], [Windows].
  Keys and values are ASCII, case-insensitive; lines starting with ';' or '#'
  are comments. Missing keys keep their built-in defaults.

  SPDX-License-Identifier: LicenseRef-MITNC-1.1
  Rights-Reserved: TDM reserved under EU 2019/790 Art. 4(3), subject to LICENSE
**/

#include "RogConfig.h"
#include "../Common/RogFile.h"
#include "../Debug/RogDebug.h"

STATIC
CHAR8 *
RogTrim (
  IN CHAR8  *String
  )
{
  CHAR8  *Start;
  CHAR8  *End;

  Start = String;
  while ((*Start == ' ') || (*Start == '\t') || (*Start == '\r') || (*Start == '\n')) {
    Start++;
  }

  End = Start + AsciiStrLen (Start);
  while ((End > Start) &&
         ((End[-1] == ' ') || (End[-1] == '\t') || (End[-1] == '\r') || (End[-1] == '\n')))
  {
    End--;
  }

  *End = '\0';
  return Start;
}

STATIC
BOOLEAN
RogParseBool (
  IN  CONST CHAR8  *Value,
  OUT BOOLEAN      *Result
  )
{
  if ((AsciiStriCmp (Value, "1") == 0) ||
      (AsciiStriCmp (Value, "true") == 0) ||
      (AsciiStriCmp (Value, "yes") == 0) ||
      (AsciiStriCmp (Value, "on") == 0))
  {
    *Result = TRUE;
    return TRUE;
  }

  if ((AsciiStriCmp (Value, "0") == 0) ||
      (AsciiStriCmp (Value, "false") == 0) ||
      (AsciiStriCmp (Value, "no") == 0) ||
      (AsciiStriCmp (Value, "off") == 0))
  {
    *Result = FALSE;
    return TRUE;
  }

  return FALSE;
}

STATIC
BOOLEAN
RogParseUint32 (
  IN  CONST CHAR8  *Value,
  OUT UINT32       *Result
  )
{
  UINT64  Acc;
  CONST CHAR8  *P;

  if ((Value == NULL) || (*Value == '\0')) {
    return FALSE;
  }

  Acc = 0;
  for (P = Value; *P != '\0'; P++) {
    if ((*P < '0') || (*P > '9')) {
      return FALSE;
    }

    Acc = Acc * 10 + (UINT32)(*P - '0');
    if (Acc > MAX_UINT32) {
      return FALSE;
    }
  }

  *Result = (UINT32)Acc;
  return TRUE;
}

STATIC
VOID
RogCopyValueString (
  IN  CHAR8    *Value,
  OUT CHAR16   *Dest,
  IN  UINTN    DestChars
  )
{
  UINTN  Len;

  Len = AsciiStrLen (Value);
  if ((Len >= 2) && (Value[0] == '"') && (Value[Len - 1] == '"')) {
    Value[Len - 1] = '\0';
    Value++;
    Len -= 2;
  }

  if (DestChars == 0) {
    return;
  }

  UnicodeSPrint (Dest, DestChars * sizeof (CHAR16), L"%a", Value);
  Dest[DestChars - 1] = L'\0';
}

VOID
RogConfigDefaults (
  OUT ROG_CONFIG  *Config
  )
{
  ZeroMem (Config, sizeof (*Config));
  Config->BootMode         = RogBootModeDemo;
  Config->AnimationEnabled = TRUE;
  Config->Fps              = 30;
  Config->Width            = 1920;
  Config->Height           = 1080;
  Config->Loop             = FALSE;
  Config->AutoPlay         = TRUE;
  Config->AllowSkip        = TRUE;
  Config->DirtyRect        = TRUE;
  Config->DisplayMode      = RogDisplay1080p;
  Config->DebugEnabled     = FALSE;
  Config->WriteLog         = TRUE;
  Config->WindowsAutoDetect = TRUE;
  UnicodeSPrint (Config->WindowsTarget, sizeof (Config->WindowsTarget), L"Windows Boot Manager");
  Config->WindowsBootEntry[0] = L'\0';
}

CONST CHAR8 *
RogConfigBootModeName (
  IN ROG_BOOT_MODE  Mode
  )
{
  return (Mode == RogBootModeChainload) ? "Chainload" : "Demo";
}

CONST CHAR8 *
RogConfigDisplayModeName (
  IN ROG_DISPLAY_MODE  Mode
  )
{
  switch (Mode) {
    case RogDisplay720p:
      return "720p";
    case RogDisplay1080p:
      return "1080p";
    case RogDisplayKeep:
    default:
      return "Keep";
  }
}

STATIC
VOID
RogConfigApplyKey (
  IN UINTN        Section,
  IN CONST CHAR8  *Key,
  IN CHAR8        *Value,
  IN OUT ROG_CONFIG  *Config,
  IN OUT UINT32   *Applied,
  IN OUT UINT32   *Unknown
  )
{
  BOOLEAN  BoolValue;
  UINT32   UintValue;

  // Section ids: 1 = Boot, 2 = Animation, 3 = Debug, 4 = Windows.
  if (Section == 1) {
    if (AsciiStriCmp (Key, "BootMode") == 0) {
      if (AsciiStriCmp (Value, "Demo") == 0) {
        Config->BootMode = RogBootModeDemo;
      } else if (AsciiStriCmp (Value, "Chainload") == 0) {
        Config->BootMode = RogBootModeChainload;
      } else {
        RogLog (RogLogWarn, "config: invalid BootMode '%a', keeping Demo", Value);
        (*Unknown)++;
        return;
      }

      (*Applied)++;
      return;
    }
  } else if (Section == 2) {
    if (AsciiStriCmp (Key, "Enabled") == 0) {
      if (RogParseBool (Value, &BoolValue)) {
        Config->AnimationEnabled = BoolValue;
        (*Applied)++;
      } else {
        (*Unknown)++;
      }

      return;
    }

    if (AsciiStriCmp (Key, "FPS") == 0) {
      if (RogParseUint32 (Value, &UintValue) && (UintValue >= 1) && (UintValue <= 60)) {
        Config->Fps = UintValue;
        (*Applied)++;
      } else {
        RogLog (RogLogWarn, "config: invalid FPS '%a' (expected 1..60)", Value);
        (*Unknown)++;
      }

      return;
    }

    if (AsciiStriCmp (Key, "Width") == 0) {
      if (RogParseUint32 (Value, &UintValue) && (UintValue >= 16) && (UintValue <= ROG_PAK_MAX_DIMENSION)) {
        Config->Width = UintValue;
        (*Applied)++;
      } else {
        (*Unknown)++;
      }

      return;
    }

    if (AsciiStriCmp (Key, "Height") == 0) {
      if (RogParseUint32 (Value, &UintValue) && (UintValue >= 16) && (UintValue <= ROG_PAK_MAX_DIMENSION)) {
        Config->Height = UintValue;
        (*Applied)++;
      } else {
        (*Unknown)++;
      }

      return;
    }

    if (AsciiStriCmp (Key, "Loop") == 0) {
      if (RogParseBool (Value, &BoolValue)) {
        Config->Loop = BoolValue;
        (*Applied)++;
      } else {
        (*Unknown)++;
      }

      return;
    }

    if (AsciiStriCmp (Key, "AutoPlay") == 0) {
      if (RogParseBool (Value, &BoolValue)) {
        Config->AutoPlay = BoolValue;
        (*Applied)++;
      } else {
        (*Unknown)++;
      }

      return;
    }

    if (AsciiStriCmp (Key, "AllowSkip") == 0) {
      if (RogParseBool (Value, &BoolValue)) {
        Config->AllowSkip = BoolValue;
        (*Applied)++;
      } else {
        (*Unknown)++;
      }

      return;
    }

    if (AsciiStriCmp (Key, "DirtyRect") == 0) {
      if (RogParseBool (Value, &BoolValue)) {
        Config->DirtyRect = BoolValue;
        (*Applied)++;
      } else {
        (*Unknown)++;
      }

      return;
    }

    if (AsciiStriCmp (Key, "DisplayMode") == 0) {
      if (AsciiStriCmp (Value, "Keep") == 0) {
        Config->DisplayMode = RogDisplayKeep;
      } else if (AsciiStriCmp (Value, "720p") == 0) {
        Config->DisplayMode = RogDisplay720p;
      } else if (AsciiStriCmp (Value, "1080p") == 0) {
        Config->DisplayMode = RogDisplay1080p;
      } else {
        RogLog (RogLogWarn, "config: invalid DisplayMode '%a', keeping current mode", Value);
        (*Unknown)++;
        return;
      }

      (*Applied)++;
      return;
    }
  } else if (Section == 3) {
    if (AsciiStriCmp (Key, "Enabled") == 0) {
      if (RogParseBool (Value, &BoolValue)) {
        Config->DebugEnabled = BoolValue;
        (*Applied)++;
      } else {
        (*Unknown)++;
      }

      return;
    }

    if (AsciiStriCmp (Key, "WriteLog") == 0) {
      if (RogParseBool (Value, &BoolValue)) {
        Config->WriteLog = BoolValue;
        (*Applied)++;
      } else {
        (*Unknown)++;
      }

      return;
    }
  } else if (Section == 4) {
    if (AsciiStriCmp (Key, "AutoDetect") == 0) {
      if (RogParseBool (Value, &BoolValue)) {
        Config->WindowsAutoDetect = BoolValue;
        (*Applied)++;
      } else {
        (*Unknown)++;
      }

      return;
    }

    if (AsciiStriCmp (Key, "Target") == 0) {
      RogCopyValueString (Value, Config->WindowsTarget, ROG_ARRAY_SIZE (Config->WindowsTarget));
      (*Applied)++;
      return;
    }

    if (AsciiStriCmp (Key, "BootEntry") == 0) {
      RogCopyValueString (Value, Config->WindowsBootEntry, ROG_ARRAY_SIZE (Config->WindowsBootEntry));
      (*Applied)++;
      return;
    }
  }

  (*Unknown)++;
  RogLog (RogLogWarn, "config: ignored unknown key '%a' in section %u", Key, (UINT32)Section);
}

EFI_STATUS
RogConfigLoad (
  IN  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL  *FileSystem,
  OUT ROG_CONFIG                       *Config
  )
{
  EFI_STATUS  Status;
  VOID        *Raw;
  UINTN       RawSize;
  CHAR8       *Text;
  CHAR8       *Cursor;
  CHAR8       *Line;
  CHAR8       *Equals;
  CHAR8       *Key;
  CHAR8       *Value;
  UINTN       Section;
  UINT32      Applied;
  UINT32      Unknown;

  RogConfigDefaults (Config);
  if (FileSystem == NULL) {
    return EFI_NOT_FOUND;
  }

  Status = RogFileReadAll (FileSystem, ROG_CONFIG_PATH, 16384, &Raw, &RawSize);
  if (EFI_ERROR (Status)) {
    RogLog (RogLogWarn, "config: %a not readable (%a), using defaults",
            "\\EFI\\ROG\\config.ini", RogDebugStatusName (Status));
    return Status;
  }

  Text = AllocatePool (RawSize + 1);
  if (Text == NULL) {
    FreePool (Raw);
    return EFI_OUT_OF_RESOURCES;
  }

  CopyMem (Text, Raw, RawSize);
  Text[RawSize] = '\0';
  FreePool (Raw);

  Section = 0;
  Applied = 0;
  Unknown = 0;
  Cursor  = Text;
  while (*Cursor != '\0') {
    Line = Cursor;
    while ((*Cursor != '\0') && (*Cursor != '\n')) {
      Cursor++;
    }

    if (*Cursor == '\n') {
      *Cursor = '\0';
      Cursor++;
    }

    Line = RogTrim (Line);
    if ((Line[0] == '\0') || (Line[0] == ';') || (Line[0] == '#')) {
      continue;
    }

    if (Line[0] == '[') {
      CHAR8  *Close = AsciiStrStr (Line, "]");
      if (Close != NULL) {
        *Close = '\0';
        Line    = RogTrim (Line + 1);
        if (AsciiStriCmp (Line, "Boot") == 0) {
          Section = 1;
        } else if (AsciiStriCmp (Line, "Animation") == 0) {
          Section = 2;
        } else if (AsciiStriCmp (Line, "Debug") == 0) {
          Section = 3;
        } else if (AsciiStriCmp (Line, "Windows") == 0) {
          Section = 4;
        } else {
          Section = 0;
          RogLog (RogLogWarn, "config: unknown section [%a] ignored", Line);
        }
      }

      continue;
    }

    Equals = AsciiStrStr (Line, "=");
    if ((Equals == NULL) || (Section == 0)) {
      continue;
    }

    *Equals = '\0';
    Key     = RogTrim (Line);
    Value   = RogTrim (Equals + 1);
    RogConfigApplyKey (Section, Key, Value, Config, &Applied, &Unknown);
  }

  FreePool (Text);
  RogLog (RogLogInfo, "config: loaded %a (%u keys applied, %u ignored)",
          "\\EFI\\ROG\\config.ini", Applied, Unknown);
  return EFI_SUCCESS;
}

VOID
RogConfigLog (
  IN CONST ROG_CONFIG  *Config
  )
{
  CHAR8  TargetAscii[80];
  CHAR8  EntryAscii[32];

  UnicodeStrToAsciiStrS (Config->WindowsTarget, TargetAscii, sizeof (TargetAscii));
  UnicodeStrToAsciiStrS (Config->WindowsBootEntry, EntryAscii, sizeof (EntryAscii));

  RogLog (RogLogInfo, "config: BootMode=%a AnimationEnabled=%u FPS=%u Size=%ux%u Loop=%u AutoPlay=%u AllowSkip=%u DirtyRect=%u DisplayMode=%a",
          RogConfigBootModeName (Config->BootMode),
          (UINT32)Config->AnimationEnabled,
          Config->Fps,
          Config->Width,
          Config->Height,
          (UINT32)Config->Loop,
          (UINT32)Config->AutoPlay,
          (UINT32)Config->AllowSkip,
          (UINT32)Config->DirtyRect,
          RogConfigDisplayModeName (Config->DisplayMode));
  RogLog (RogLogInfo, "config: Debug=%u WriteLog=%u WindowsAutoDetect=%u Target=\"%a\" BootEntry=\"%a\"",
          (UINT32)Config->DebugEnabled,
          (UINT32)Config->WriteLog,
          (UINT32)Config->WindowsAutoDetect,
          TargetAscii,
          EntryAscii);
}