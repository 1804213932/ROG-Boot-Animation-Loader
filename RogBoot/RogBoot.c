/** @file
  ROG Boot Animation Loader - UEFI x64 application entry and flow control.

  Flow (Chainload):
    firmware POST -> RogBoot.efi (F12 USB or installed Boot####)
      -> GOP check -> ROGPAK validation -> complete ROG animation + logo hold
      -> read BootOrder/Boot#### -> validate bootmgfw.efi -> LoadImage -> StartImage
      -> existing Windows Boot Manager -> Windows 11.

  Flow (Demo, default):
    same animation path, then show playback/device report and return to firmware
    or wait for a key.  Never writes NVRAM, never writes the internal ESP.

  SPDX-License-Identifier: LicenseRef-MITNC-1.1
  Rights-Reserved: TDM reserved under EU 2019/790 Art. 4(3), subject to LICENSE
**/

#include "RogCommon.h"
#include "Config/RogConfig.h"
#include "Debug/RogDebug.h"
#include "Common/RogFile.h"
#include "Graphics/RogGraphics.h"
#include "Animation/RogPak.h"
#include "Animation/RogAnimation.h"
#include "Input/RogInput.h"
#include "Security/SecureBoot.h"
#include "Boot/WindowsBoot.h"

typedef struct {
  EFI_HANDLE                         ImageHandle;
  EFI_SYSTEM_TABLE                   *SystemTable;
  EFI_LOADED_IMAGE_PROTOCOL          *LoadedImage;
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL    *FileSystem;
  CHAR16                             VolumeLabel[64];
  CHAR8                              LoadedImagePath[320];
  ROG_CONFIG                         Config;
  ROG_SECURE_BOOT_INFO               SecureBoot;
  ROG_GRAPHICS                       Graphics;
  BOOLEAN                            GraphicsReady;
  ROGPAK_FILE                        Pak;
  BOOLEAN                            PakOpen;
  ROG_ANIMATION_STATS                Anim;
  ROG_WINDOWS_BOOT_RESULT            BootResult;
} ROG_APP;

STATIC
VOID
RogAppGetBootDeviceInfo (
  IN OUT ROG_APP  *App
  )
{
  EFI_STATUS                   Status;
  EFI_FILE_PROTOCOL            *Root;
  EFI_FILE_SYSTEM_INFO         *FsInfo;
  UINTN                        InfoSize;
  UINT8                        Scratch[512];
  CHAR16                       *PathText;

  UnicodeSPrint (App->VolumeLabel, sizeof (App->VolumeLabel), L"NO_LABEL");
  AsciiSPrint (App->LoadedImagePath, sizeof (App->LoadedImagePath), "unknown");

  if (App->FileSystem != NULL) {
    Root = NULL;
    Status = App->FileSystem->OpenVolume (App->FileSystem, &Root);
    if (!EFI_ERROR (Status) && (Root != NULL)) {
      ZeroMem (Scratch, sizeof (Scratch));
      InfoSize = sizeof (Scratch);
      FsInfo   = (EFI_FILE_SYSTEM_INFO *)Scratch;
      Status   = Root->GetInfo (Root, &gEfiFileSystemInfoGuid, &InfoSize, FsInfo);
      if (!EFI_ERROR (Status)) {
        UnicodeSPrint (App->VolumeLabel, sizeof (App->VolumeLabel), L"%s", FsInfo->VolumeLabel);
      }

      Root->Close (Root);
    }
  }

  if ((App->LoadedImage != NULL) && (App->LoadedImage->FilePath != NULL)) {
    PathText = ConvertDevicePathToText (App->LoadedImage->FilePath, FALSE, FALSE);
    if (PathText != NULL) {
      UnicodeStrToAsciiStrS (PathText, App->LoadedImagePath, sizeof (App->LoadedImagePath));
      FreePool (PathText);
    }
  }
}

STATIC
VOID
RogAppLogBanner (
  IN CONST ROG_APP  *App,
  IN CONST CHAR8    *AnimationState,
  IN CONST CHAR8    *WindowsBootState
  )
{
  CHAR8  LabelAscii[96];
  CHAR8  AnimFileState[16];

  UnicodeStrToAsciiStrS (App->VolumeLabel, LabelAscii, sizeof (LabelAscii));
  if (App->PakOpen) {
    AsciiSPrint (AnimFileState, sizeof (AnimFileState), "FOUND");
  } else if (AnimationState[0] == 'D') {
    AsciiSPrint (AnimFileState, sizeof (AnimFileState), "DISABLED");
  } else {
    AsciiSPrint (AnimFileState, sizeof (AnimFileState), "MISSING/INVALID");
  }

  RogLog (RogLogInfo, "ROG BOOT LOADER");
  RogLog (RogLogInfo, "=========================");
  RogLog (RogLogInfo, " UEFI Architecture : X64");
  RogLog (RogLogInfo, " GOP Status        : %a", App->GraphicsReady ? "OK" : "NOT AVAILABLE");
  RogLog (RogLogInfo, " Graphics Mode     : %ux%u (mode %u/%u, requested %a)",
          App->GraphicsReady ? App->Graphics.Width : 0,
          App->GraphicsReady ? App->Graphics.Height : 0,
          App->GraphicsReady ? App->Graphics.CurrentMode : 0,
          App->GraphicsReady ? App->Graphics.MaxMode : 0,
          RogConfigDisplayModeName (App->Config.DisplayMode));
  RogLog (RogLogInfo, " Pixel Format      : %a",
          App->GraphicsReady ? RogGraphicsPixelFormatName (App->Graphics.PixelFormat) : "N/A");
  RogLog (RogLogInfo, " Animation File    : %a", AnimFileState);
  RogLog (RogLogInfo, " Animation Format  : %a", App->PakOpen ? "ROGPAK 1.0" : "N/A");
  if (App->PakOpen) {
    RogLog (RogLogInfo, " Animation Size    : %ux%u", App->Pak.Header.Width, App->Pak.Header.Height);
    RogLog (RogLogInfo, " Animation FPS     : %u/%u", App->Pak.Header.FpsNumerator, App->Pak.Header.FpsDenominator);
    RogLog (RogLogInfo, " Frame Count       : %u (hold frame %u, trailing slots %u)",
            App->Pak.Header.FrameCount, App->Pak.Header.HoldFrameIndex,
            App->Pak.Header.FrameCount - 1U - App->Pak.Header.HoldFrameIndex);
  }

  RogLog (RogLogInfo, " Animation Status  : %a", AnimationState);
  RogLog (RogLogInfo, " Secure Boot       : %a (SetupMode=%a, certTable=%a)",
          RogSecureBootStateName (&App->SecureBoot),
          App->SecureBoot.SetupMode ? "ON" : "OFF",
          App->SecureBoot.ImageHasCertTable ? "PRESENT" : "ABSENT");
  RogLog (RogLogInfo, " Boot Device       : \"%a\" / %a", LabelAscii, App->LoadedImagePath);
  RogLog (RogLogInfo, " Boot Mode         : %a", RogConfigBootModeName (App->Config.BootMode));
  RogLog (RogLogInfo, " Chainload Target  : %a", WindowsBootState);
  RogLog (RogLogInfo, "=========================");
  RogLogEvent ("BOOT_BANNER");
  RogLogFlush ();
}

STATIC
VOID
RogAppShowGopError (
  IN ROG_APP     *App,
  IN EFI_STATUS  Status
  )
{
  ROG_INPUT_STATE  Input;
  BOOLEAN          TimedOut;

  RogLog (RogLogError, "App: GOP unavailable (%a); safe exit without touching boot configuration",
          RogDebugStatusName (Status));
  RogLogEvent ("GOP_ERROR_SCREEN");
  RogConsoleClear ();
  RogConsolePrint ("ROG BOOT ANIMATION LOADER - GRAPHICS ERROR\r\n");
  RogConsolePrint ("=========================================\r\n\r\n");
  RogConsolePrint ("EFI_GRAPHICS_OUTPUT_PROTOCOL (GOP) is not available.\r\n");
  RogConsolePrint ("Status: %a (0x%lx)\r\n\r\n", RogDebugStatusName (Status), (UINT64)Status);
  RogConsolePrint ("No graphics mode was changed.  No NVRAM or disk was modified.\r\n");
  RogConsolePrint ("The program will safely return to the firmware boot menu.\r\n");
  RogConsolePrint ("Press any key to continue (auto-continue in 10 seconds)...\r\n");
  RogLogFlush ();
  RogInputWaitAny (&Input, 10000, &TimedOut);
  (VOID)App;
}

STATIC
VOID
RogAppShowAssetError (
  IN ROG_APP     *App,
  IN EFI_STATUS  Status
  )
{
  ROG_INPUT_STATE  Input;
  BOOLEAN          TimedOut;

  RogLogEvent ("ASSET_ERROR_SCREEN");
  RogConsoleClear ();
  RogConsolePrint ("ROG BOOT ANIMATION LOADER - ANIMATION RESOURCE ERROR\r\n");
  RogConsolePrint ("=====================================================\r\n\r\n");
  RogConsolePrint ("File  : \\EFI\\ROG\\ROG_ANIMATION.ROGPAK\r\n");
  RogConsolePrint ("Result: missing, unreadable, or failed ROGPAK/CRC validation\r\n");
  RogConsolePrint ("Status: %a (0x%lx)\r\n\r\n", RogDebugStatusName (Status), (UINT64)Status);
  if (App->Config.BootMode == RogBootModeChainload) {
    RogConsolePrint ("BootMode=Chainload: continuing to Windows Boot Manager after this message.\r\n");
  } else {
    RogConsolePrint ("BootMode=Demo: no boot configuration was changed.\r\n");
    RogConsolePrint ("Press any key to return to firmware boot menu (auto-continue in 15 seconds)...\r\n");
  }

  RogLogFlush ();
  if (App->Config.BootMode == RogBootModeChainload) {
    RogInputWaitAny (&Input, 2500, &TimedOut);
  } else {
    RogInputWaitAny (&Input, 15000, &TimedOut);
  }
}

STATIC
EFI_STATUS
RogAppPauseCallback (
  IN VOID    *Context,
  IN UINT32  CurrentFrame,
  IN UINT32  FrameCount
  )
{
  ROG_APP          *App = (ROG_APP *)Context;
  ROG_INPUT_STATE  Input;
  BOOLEAN          TimedOut;
  EFI_STATUS       Status;

  if (App == NULL) {
    return EFI_SUCCESS;
  }

  RogLog (RogLogInfo, "App: showing F1 debug pause screen at frame %u/%u", CurrentFrame, FrameCount);
  RogLogFlush ();
  RogConsoleClear ();
  RogConsolePrint ("ROG BOOT LOADER - DEBUG PAUSE (F1)\r\n");
  RogConsolePrint ("==================================\r\n\r\n");
  RogConsolePrint ("UEFI Architecture : X64\r\n");
  RogConsolePrint ("GOP               : OK, %ux%u, %a, %u px/line\r\n",
                   App->Graphics.Width, App->Graphics.Height,
                   RogGraphicsPixelFormatName (App->Graphics.PixelFormat),
                   App->Graphics.PixelsPerScanLine);
  RogConsolePrint ("Display fit       : %ux%u at (%u,%u), %a\r\n",
                   App->Graphics.DestWidth, App->Graphics.DestHeight,
                   App->Graphics.DestX, App->Graphics.DestY,
                   App->Graphics.NeedsScale ? "nearest" : "none");
  RogConsolePrint ("Animation file    : \\EFI\\ROG\\ROG_ANIMATION.ROGPAK\r\n");
  RogConsolePrint ("ROGPAK            : v%u.%u, %ux%u, FPS %u/%u\r\n",
                   (UINT32)App->Pak.Header.Major, (UINT32)App->Pak.Header.Minor,
                   App->Pak.Header.Width, App->Pak.Header.Height,
                   App->Pak.Header.FpsNumerator, App->Pak.Header.FpsDenominator);
  RogConsolePrint ("Frame             : %u / %u (hold frame %u)\r\n",
                   CurrentFrame, FrameCount - 1U, App->Pak.Header.HoldFrameIndex);
  RogConsolePrint ("Stats             : played=%u skip=%u late=%u err=%u/%u a24=%a\r\n",
                   App->Anim.PlayedFrames, App->Anim.LateSkippedFrames,
                   App->Anim.LateTicks, App->Anim.DecodeErrors, App->Anim.DrawErrors,
                   App->Anim.Adaptive24 ? "YES" : "NO");
  RogConsolePrint ("ROGPAK CRC        : header/index/data verified at load\r\n");
  RogConsolePrint ("Secure Boot       : %a (SetupMode=%a, certTable=%a)\r\n",
                   RogSecureBootStateName (&App->SecureBoot),
                   App->SecureBoot.SetupMode ? "ON" : "OFF",
                   App->SecureBoot.ImageHasCertTable ? "PRESENT" : "ABSENT");
  RogConsolePrint ("Boot Mode         : %a\r\n", RogConfigBootModeName (App->Config.BootMode));
  RogConsolePrint ("Boot Device       : %a\r\n", App->LoadedImagePath);
  RogConsolePrint ("Config            : %a, FPS=%u, %ux%u, Loop=%u, Skip=%u, DirtyRect=%u\r\n",
                   RogConfigBootModeName (App->Config.BootMode),
                   App->Config.Fps, App->Config.Width, App->Config.Height,
                   (UINT32)App->Config.Loop, (UINT32)App->Config.AllowSkip,
                   (UINT32)App->Config.DirtyRect);
  RogConsolePrint ("\r\nPress any key to resume; ESC or S skips to final logo.\r\n");
  RogLogEvent ("DEBUG_SCREEN");
  RogLogFlush ();

  for (;;) {
    Status = RogInputWaitAny (&Input, 30000, &TimedOut);
    if (TimedOut || (Status == EFI_TIMEOUT)) {
      RogLog (RogLogInfo, "App: debug pause timed out; resuming playback");
      return EFI_SUCCESS;
    }

    if (Input.Skip) {
      RogLog (RogLogInfo, "App: skip requested from debug pause screen");
      return EFI_ABORTED;
    }

    if (Input.Any) {
      RogLog (RogLogInfo, "App: resuming playback from debug pause screen");
      return EFI_SUCCESS;
    }
  }
}

STATIC
VOID
RogAppPrintStats (
  IN CONST ROG_APP  *App
  )
{
  CONST ROG_ANIMATION_STATS  *A = &App->Anim;

  RogConsolePrint ("Animation result : %a\r\n",
                   A->Completed ? "COMPLETE" : (A->Skipped ? "SKIPPED TO FINAL LOGO" : "FAILED"));
  RogConsolePrint ("Frames           : played=%u sequential=%u lastIndex=%u/%u\r\n",
                   A->PlayedFrames, A->SequentialFrames,
                   A->LastFrameIndex, A->PakFrameCount - 1U);
  RogConsolePrint ("Logo hold        : frame %u held across %u blank source slots\r\n",
                   A->HoldFrameIndex, A->PakFrameCount - 1U - A->HoldFrameIndex);
  RogConsolePrint ("Frame rate       : source=%u/%u initial=%u final=%u a24=%a\r\n",
                   A->SourceFpsNum, A->SourceFpsDen, A->InitialFps, A->FinalFps,
                   A->Adaptive24 ? "YES" : "NO");
  if (A->MeasuredFpsValid) {
    RogConsolePrint ("Measured FPS     : %u.%02u (avg %lu us, min %lu, max %lu)\r\n",
                     A->MeasuredFpsX100 / 100U, A->MeasuredFpsX100 % 100U,
                     A->AvgIntervalUs, A->MinIntervalUs, A->MaxIntervalUs);
  } else {
    RogConsolePrint ("Measured FPS     : N/A (skip or late frames; not full rate)\r\n");
  }

  RogConsolePrint ("Intervals        : %u (measurement valid=%a)\r\n",
                   A->FrameIntervals, A->MeasuredFpsValid ? "YES" : "NO");
  RogConsolePrint ("Timeline         : %lu us total; tail hold %lu us\r\n",
                   A->PlaybackTimelineUs, A->FinalHoldTotalUs);
  RogConsolePrint ("Total run        : %lu us (paused %lu us, debug pauses=%u)\r\n",
                   A->TotalRunUs, A->PausedUs, A->DebugPauses);
  RogConsolePrint ("Late / errors    : lateTicks=%u lateSkipped=%u decErr=%u drwErr=%u\r\n",
                   A->LateTicks, A->LateSkippedFrames, A->DecodeErrors, A->DrawErrors);
  if (A->ProfileFrames > 0U) {
    UINT64  Frames;
    UINT64  Drawn;

    Frames = (UINT64)A->ProfileFrames;
    Drawn  = (UINT64)A->DirtyBlits + (UINT64)A->FullBlits;
    RogConsolePrint ("Profile avg us   : read=%lu decode=%lu scale=%lu blt=%lu render=%lu\r\n",
                     A->ReadSumUs / Frames, A->DecodeSumUs / Frames,
                     (Drawn > 0U) ? (A->ScaleSumUs / Drawn) : 0ULL,
                     (Drawn > 0U) ? (A->BltSumUs / Drawn) : 0ULL,
                     A->RenderSumUs / Frames);
    RogConsolePrint ("Dirty blits      : dirty=%u full=%u empty=%u; blit pixels=%lu\r\n",
                     A->DirtyBlits, A->FullBlits, A->EmptyDraws, A->BlitPixelsTotal);
  }

  RogConsolePrint ("ROGPAK checks    : header/index/data CRC32 OK\r\n");
  RogConsolePrint ("Frames presented : %u (final logo duplicated in tail slots)\r\n",
                   A->PlayedFrames);
}

STATIC
VOID
RogAppShowResultScreen (
  IN ROG_APP  *App
  )
{
  ROG_INPUT_STATE  Input;
  BOOLEAN          TimedOut;
  CHAR8            LabelAscii[96];

  UnicodeStrToAsciiStrS (App->VolumeLabel, LabelAscii, sizeof (LabelAscii));
  RogLogEvent ("RESULT_SCREEN");
  RogLogFlush ();
  RogConsoleClear ();
  RogConsolePrint ("ROG BOOT ANIMATION LOADER - DEMO RESULT\r\n");
  RogConsolePrint ("======================================\r\n\r\n");
  RogAppPrintStats (App);
  RogConsolePrint ("Graphics mode    : %ux%u, %a, mode %u/%u, request=%a\r\n",
                   App->Graphics.Width, App->Graphics.Height,
                   RogGraphicsPixelFormatName (App->Graphics.PixelFormat),
                   App->Graphics.CurrentMode, App->Graphics.MaxMode,
                   RogConfigDisplayModeName (App->Config.DisplayMode));
  RogConsolePrint ("Scaler           : %ux%u -> %ux%u at (%u,%u), %a\r\n",
                   App->Pak.Header.Width, App->Pak.Header.Height,
                   App->Graphics.DestWidth, App->Graphics.DestHeight,
                   App->Graphics.DestX, App->Graphics.DestY,
                   App->Graphics.NeedsScale ? "nearest" : "none");
  RogConsolePrint ("Secure Boot      : %a (SetupMode=%a, certTable=%a)\r\n",
                   RogSecureBootStateName (&App->SecureBoot),
                   App->SecureBoot.SetupMode ? "ON" : "OFF",
                   App->SecureBoot.ImageHasCertTable ? "PRESENT" : "ABSENT");
  RogConsolePrint ("Boot device      : \"%a\" / %a\r\n", LabelAscii, App->LoadedImagePath);
  RogConsolePrint ("Boot mode        : Demo (NVRAM/BootOrder/internal ESP untouched)\r\n");
  RogConsolePrint ("Chainload status : NOT REQUIRED (DEMO)\r\n\r\n");
  RogConsolePrint ("Press any key to return to firmware boot menu; R reboots.\r\n");
  RogConsolePrint ("Auto-continue in 30 seconds.\r\n");

  RogLog (RogLogInfo, "App: Demo result screen displayed; GOP=%ux%u format=%a scale=%ux%u at (%u,%u) needsScale=%a",
          App->Graphics.Width, App->Graphics.Height,
          RogGraphicsPixelFormatName (App->Graphics.PixelFormat),
          App->Graphics.DestWidth, App->Graphics.DestHeight,
          App->Graphics.DestX, App->Graphics.DestY,
          App->Graphics.NeedsScale ? "YES" : "NO");
  RogLog (RogLogInfo, "App: animation completed=%a skipped=%a played=%u sequential=%u intervals=%u measuredFPS=%u.%02u valid=%a adaptive24=%a decodeErr=%u drawErr=%u lateTicks=%u lateSkipped=%u finalFps=%u",
          App->Anim.Completed ? "YES" : "NO", App->Anim.Skipped ? "YES" : "NO",
          App->Anim.PlayedFrames, App->Anim.SequentialFrames, App->Anim.FrameIntervals,
          App->Anim.MeasuredFpsX100 / 100U, App->Anim.MeasuredFpsX100 % 100U,
          App->Anim.MeasuredFpsValid ? "YES" : "NO",
          App->Anim.Adaptive24 ? "YES" : "NO",
          App->Anim.DecodeErrors, App->Anim.DrawErrors,
          App->Anim.LateTicks, App->Anim.LateSkippedFrames, App->Anim.FinalFps);
  RogLogFlush ();

  RogInputWaitAny (&Input, 30000, &TimedOut);
  if (Input.Reboot) {
    RogLog (RogLogInfo, "App: user pressed R on Demo result screen; warm reboot requested");
    RogLogFlush ();
    gRT->ResetSystem (EfiResetWarm, EFI_SUCCESS, 0, NULL);
  } else if (TimedOut) {
    RogLog (RogLogInfo, "App: Demo result screen timed out; returning to firmware");
  } else {
    RogLog (RogLogInfo, "App: key pressed on Demo result screen; returning to firmware");
  }
}

STATIC
VOID
RogAppShowChainloadFailure (
  IN ROG_APP  *App
  )
{
  ROG_INPUT_STATE  Input;
  BOOLEAN          TimedOut;
  CONST ROG_WINDOWS_BOOT_RESULT  *B = &App->BootResult;

  RogLogEvent ("CHAINLOAD_FAIL_SCREEN");
  RogConsoleClear ();
  RogConsolePrint ("ROG BOOT ANIMATION LOADER - CHAINLOAD FAILED\r\n");
  RogConsolePrint ("============================================\r\n\r\n");
  RogConsolePrint ("Status             : %a (0x%lx)\r\n",
                   RogDebugStatusName (B->FinalStatus), (UINT64)B->FinalStatus);
  RogConsolePrint ("Diagnostic         : %a\r\n\r\n", B->Diagnostic);
  RogConsolePrint ("BootOrder entries  : %u\r\n", B->BootOrderCount);
  RogConsolePrint ("Name matches       : %u\r\n", B->NameMatchCount);
  RogConsolePrint ("Path-only matches  : %u\r\n", B->PathOnlyMatchCount);
  RogConsolePrint ("Entry chosen       : %a (Boot%04X)\r\n",
                   B->EntryChosen ? "YES" : "NO", (UINT32)B->BootNumber);
  RogConsolePrint ("Selectors          : auto=%a manual=%a\r\n",
                   B->AutoDetected ? "YES" : "NO", B->UsedManualSelector ? "YES" : "NO");
  RogConsolePrint ("LoadImage / Start  : %a / %a\r\n",
                   B->LoadImageCalled ? "called" : "not called",
                   B->StartImageCalled ? "called" : "not called");
  RogConsolePrint ("Child returned     : %a\r\n\r\n", B->ChildExitedNormally ? "YES" : "NO");
  RogConsolePrint ("No BCD, Secure Boot key, BitLocker or NVRAM variable was modified.\r\n");
  RogConsolePrint ("To pick a specific entry (e.g. HackBGRT), set [Windows] BootEntry=Boot####.\r\n");
  RogConsolePrint ("Press any key to return to firmware boot menu (wait 30 seconds).\r\n");
  RogLogFlush ();
  RogInputWaitAny (&Input, 30000, &TimedOut);
}

STATIC
EFI_STATUS
RogAppRunChainload (
  IN ROG_APP  *App
  )
{
  EFI_STATUS  Status;

  RogLog (RogLogInfo, "App: animation phase complete; entering Windows chainload");
  RogLogEvent ("APP_CHAINLOAD_START");
  Status = RogWindowsBootChainload (&App->Config, &App->BootResult);
  if (EFI_ERROR (Status)) {
    RogLog (RogLogError, "App: Windows chainload failed: %a", RogDebugStatusName (Status));
    RogAppShowChainloadFailure (App);
    return Status;
  }

  // Reaching here with EFI_SUCCESS means StartImage returned normally.  Real
  // bootmgfw.efi normally never returns to RogBoot; it hands off to Windows.
  RogLog (RogLogWarn, "App: WindowsBoot child returned normally; displaying result and returning");
  RogAppShowChainloadFailure (App);
  return Status;
}

EFI_STATUS
EFIAPI
UefiMain (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS         Status;
  ROG_APP            App;
  EFI_STATUS         PakStatus;
  BOOLEAN            PakAttempted;
  ROG_INPUT_STATE    Input;
  BOOLEAN            TimedOut;

  ZeroMem (&App, sizeof (App));
  App.ImageHandle   = ImageHandle;
  App.SystemTable   = SystemTable;
  App.BootResult.FinalStatus = EFI_NOT_FOUND;

  Status = gBS->HandleProtocol (ImageHandle, &gEfiLoadedImageProtocolGuid, (VOID **)&App.LoadedImage);
  if (EFI_ERROR (Status) || (App.LoadedImage == NULL)) {
    App.LoadedImage = NULL;
  }

  if ((App.LoadedImage != NULL) && (App.LoadedImage->DeviceHandle != NULL)) {
    Status = gBS->HandleProtocol (
                    App.LoadedImage->DeviceHandle,
                    &gEfiSimpleFileSystemProtocolGuid,
                    (VOID **)&App.FileSystem
                    );
    if (EFI_ERROR (Status)) {
      App.FileSystem = NULL;
    }
  }

  RogDebugInit (App.FileSystem);
  RogLogEvent ("BOOT_START");

  RogConfigDefaults (&App.Config);
  if (App.FileSystem != NULL) {
    RogConfigLoad (App.FileSystem, &App.Config);
  } else {
    RogLog (RogLogError, "App: boot-volume SimpleFileSystem protocol not found; using defaults");
  }

  RogDebugConfigure (App.Config.DebugEnabled, App.Config.WriteLog);
  RogConfigLog (&App.Config);
  RogTimeInit ();
  RogAppGetBootDeviceInfo (&App);

  RogSecureBootRead (App.LoadedImage, &App.SecureBoot);
  RogSecureBootLog (&App.SecureBoot);
  RogInputInit ();

  if (App.FileSystem == NULL) {
    RogLog (RogLogError, "App: no readable boot volume; cannot load config, ROGPAK or log file");
    RogLogEvent ("APP_EXIT");
    RogLogFlush ();
    return EFI_NOT_FOUND;
  }

  RogLog (RogLogInfo, "App: %a v%a starting (image=%a)",
          ROG_APP_NAME, ROG_APP_VERSION, App.LoadedImagePath);
  PakAttempted = FALSE;
  PakStatus    = EFI_NOT_FOUND;

  if (!App.Config.AnimationEnabled) {
    RogAppLogBanner (&App, "DISABLED", (App.Config.BootMode == RogBootModeDemo) ? "NOT REQUIRED (DEMO)" : "CHAINLOAD PENDING");
    if (App.Config.BootMode == RogBootModeDemo) {
      if (App.Config.DebugEnabled) {
        RogConsoleClear ();
        RogConsolePrint ("ROG BOOT ANIMATION LOADER\r\nAnimation.Enabled=0 in config.ini.\r\n");
        RogConsolePrint ("No animation played. No boot configuration was modified.\r\n");
        RogConsolePrint ("Press any key to return to firmware boot menu (auto-continue in 15s)...\r\n");
        RogInputWaitAny (&Input, 15000, &TimedOut);
      }

      Status = EFI_SUCCESS;
      goto Exit;
    }

    Status = RogAppRunChainload (&App);
    goto Exit;
  }

  Status = RogGraphicsInit (&App.Graphics, App.Config.DisplayMode);
  if (EFI_ERROR (Status)) {
    App.GraphicsReady = FALSE;
    RogAppLogBanner (&App, "ERROR (GOP)", "NOT REQUIRED (DEMO)");
    RogAppShowGopError (&App, Status);
    Status = EFI_NOT_FOUND;
    goto Exit;
  }

  App.GraphicsReady = TRUE;
  Status = RogGraphicsClearScreen (&App.Graphics);
  if (EFI_ERROR (Status)) {
    RogLog (RogLogError, "App: cannot clear GOP screen (%a); safe exit", RogDebugStatusName (Status));
    RogAppShowGopError (&App, Status);
    goto Exit;
  }

  RogLogEvent ("GOP_READY");

  PakAttempted = TRUE;
  PakStatus    = RogPakOpen (App.FileSystem, ROG_PAK_PATH, &App.Pak);
  if (EFI_ERROR (PakStatus)) {
    App.PakOpen = FALSE;
    RogLog (RogLogError, "App: ROGPAK validation failed (%a)", RogDebugStatusName (PakStatus));
    RogAppLogBanner (&App, "ERROR (ROGPAK)", (App.Config.BootMode == RogBootModeDemo) ? "NOT REQUIRED (DEMO)" : "CHAINLOAD PENDING");
    RogAppShowAssetError (&App, PakStatus);
    if (App.Config.BootMode == RogBootModeChainload) {
      Status = RogAppRunChainload (&App);
      goto Exit;
    }

    Status = PakStatus;
    goto Exit;
  }

  App.PakOpen = TRUE;
  RogAppLogBanner (&App, "PLAYING", (App.Config.BootMode == RogBootModeDemo) ? "NOT REQUIRED (DEMO)" : "CHAINLOAD PENDING");

  Status = RogAnimationRun (
             &App.Pak,
             &App.Graphics,
             &App.Config,
             RogAppPauseCallback,
             &App,
             &App.Anim
             );
  if (EFI_ERROR (Status) || (!App.Anim.Completed && !App.Anim.Skipped)) {
    RogLog (RogLogError, "App: animation playback failed (%a); final logo may not be complete",
            RogDebugStatusName (Status));
    RogLogFlush ();
    RogAppShowAssetError (&App, Status);
    if (App.Config.BootMode == RogBootModeChainload) {
      Status = RogAppRunChainload (&App);
      goto Exit;
    }

    goto Exit;
  }

  RogLogEvent ("ANIMATION_DONE_HOLDING_FINAL");
  RogLogFlush ();

  if (App.Config.BootMode == RogBootModeChainload) {
    Status = RogAppRunChainload (&App);
  } else {
    if (App.Config.DebugEnabled) {
      RogAppShowResultScreen (&App);
    } else {
      RogLogEvent ("DEMO_RELEASE_DONE");
      RogLog (RogLogInfo, "App: release Demo mode completed; returning to firmware after logo hold");
    }

    Status = EFI_SUCCESS;
  }

Exit:
  RogLog (RogLogInfo, "App: exiting with %a (0x%lx); PakAttempted=%a PakStatus=%a",
          RogDebugStatusName (Status), (UINT64)Status,
          PakAttempted ? "YES" : "NO", RogDebugStatusName (PakStatus));
  RogLogEvent ("APP_EXIT");
  RogLogFlush ();

  if (App.PakOpen) {
    RogPakClose (&App.Pak);
    App.PakOpen = FALSE;
  }

  if (App.GraphicsReady) {
    RogGraphicsCleanup (&App.Graphics);
    App.GraphicsReady = FALSE;
  }

  RogLogClose ();
  return Status;
}