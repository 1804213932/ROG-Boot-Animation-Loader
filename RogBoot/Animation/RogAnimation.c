/** @file
  Animation playback engine.

  Frame pacing uses a UEFI periodic timer event and WaitForEvent(); no busy
  spin loop is used for normal playback.  Every frame is read on demand from
  ROGPAK (never the full animation decoded at once), CRC-32 checked, decoded
  into a single reusable source-sized BGRA buffer and presented with one GOP
  Blt.  With DirtyRect=1 the QOI decoder reports the non-black content bounds
  and only the union of the previous and current bounds is scaled and blitted.

  If three consecutive frames overrun the frame period at 30 FPS, the engine
  switches to 24 FPS.  If overruns continue at 24 FPS, a late frame index is
  skipped while the final complete-logo frame is always rendered and held.
  The supplied source has a short blank tail after the final logo; frames up
  to HoldFrameIndex are displayed, then the complete logo is held across the
  tail slots and for ROG_FINAL_HOLD_MS.

  SPDX-License-Identifier: LicenseRef-MITNC-1.1
  Rights-Reserved: TDM reserved under EU 2019/790 Art. 4(3), subject to LICENSE
**/

#include "RogAnimation.h"
#include "RogCrc32.h"
#include "RogQoi.h"
#include "../Input/RogInput.h"
#include "../Debug/RogDebug.h"

#define ROG_TIMER_100NS_PER_SECOND  10000000ULL

STATIC
UINT64
RogAnimationPeriodForFps (
  IN UINT32  FpsNum,
  IN UINT32  FpsDen
  )
{
  UINT64  Period;

  Period = ((ROG_TIMER_100NS_PER_SECOND * (UINT64)FpsDen) + (UINT64)(FpsNum / 2)) / (UINT64)FpsNum;
  if (Period < 10000ULL) {
    Period = 10000ULL; // clamp to 1 ms minimum
  }

  return Period;
}

STATIC
BOOLEAN
RogRectIsEmpty (
  IN CONST ROG_RECT  *Rect
  )
{
  return (BOOLEAN)((Rect->Width == 0) || (Rect->Height == 0));
}

STATIC
VOID
RogRectUnion (
  IN CONST ROG_RECT  *A,
  IN CONST ROG_RECT  *B,
  OUT ROG_RECT       *Out
  )
{
  UINT32  Ax1;
  UINT32  Ay1;
  UINT32  Bx1;
  UINT32  By1;
  UINT32  X0;
  UINT32  Y0;
  UINT32  X1;
  UINT32  Y1;

  if (RogRectIsEmpty (A)) {
    *Out = *B;
    return;
  }

  if (RogRectIsEmpty (B)) {
    *Out = *A;
    return;
  }

  Ax1 = A->X + A->Width;
  Ay1 = A->Y + A->Height;
  Bx1 = B->X + B->Width;
  By1 = B->Y + B->Height;
  X0  = (A->X < B->X) ? A->X : B->X;
  Y0  = (A->Y < B->Y) ? A->Y : B->Y;
  X1  = (Ax1 > Bx1) ? Ax1 : Bx1;
  Y1  = (Ay1 > By1) ? Ay1 : By1;
  Out->X      = X0;
  Out->Y      = Y0;
  Out->Width  = X1 - X0;
  Out->Height = Y1 - Y0;
}

STATIC
BOOLEAN
RogRectEquals (
  IN CONST ROG_RECT  *A,
  IN CONST ROG_RECT  *B
  )
{
  return (BOOLEAN)((A->X == B->X) && (A->Y == B->Y) && (A->Width == B->Width) && (A->Height == B->Height));
}

STATIC
VOID
RogAnimationProfileMax (
  IN OUT UINT64  *MaxValue,
  IN UINT64      Value
  )
{
  if (Value > *MaxValue) {
    *MaxValue = Value;
  }
}

/**
  Read, decode and present one ROGPAK frame.

  DisplayedBounds tracks the non-black rectangle currently visible on screen;
  FrameBounds receives the non-black rectangle of this frame.  When DirtyRect
  is enabled only the union of both rectangles is drawn, which keeps the old
  pixels cleared and paints the new content in one GOP Blt.
**/
STATIC
VOID
RogAnimationRenderOne (
  IN  ROGPAK_FILE                     *Pak,
  IN  ROG_GRAPHICS                    *Graphics,
  IN  CONST ROG_CONFIG                *Config,
  IN  UINT8                           *Compressed,
  IN  EFI_GRAPHICS_OUTPUT_BLT_PIXEL   *FrameBuffer,
  IN  UINT32                          Index,
  IN OUT ROG_RECT                     *DisplayedBounds,
  OUT ROG_RECT                        *FrameBounds,
  IN OUT ROG_ANIMATION_STATS          *Stats,
  OUT EFI_STATUS                      *DecodeStatus,
  OUT EFI_STATUS                      *DrawStatus
  )
{
  EFI_STATUS  Status;
  UINT32      CompressedSize;
  ROG_RECT    Full;
  ROG_RECT    DrawRect;
  BOOLEAN     TimeValid;
  UINT64      StartUs;
  UINT64      ReadEndUs;
  UINT64      DecodeEndUs;
  UINT64      DrawEndUs;
  UINT64      DurUs;
  UINT64      StageUs;

  *DecodeStatus = EFI_SUCCESS;
  *DrawStatus   = EFI_SUCCESS;
  CompressedSize = 0;
  FrameBounds->X = 0;
  FrameBounds->Y = 0;
  FrameBounds->Width = 0;
  FrameBounds->Height = 0;
  Full.X      = 0;
  Full.Y      = 0;
  Full.Width  = Pak->Header.Width;
  Full.Height = Pak->Header.Height;
  DrawRect    = Full;
  TimeValid   = RogTimeValid ();
  StartUs     = TimeValid ? RogTimeNowUs () : 0;

  Status = RogPakReadFrame (Pak, Index, Compressed, Pak->MaxFrameSize, &CompressedSize);
  ReadEndUs = TimeValid ? RogTimeNowUs () : StartUs;
  Stats->ProfileFrames++;
  if (TimeValid) {
    DurUs = (ReadEndUs >= StartUs) ? (ReadEndUs - StartUs) : 0;
    Stats->ReadSumUs += DurUs;
    RogAnimationProfileMax (&Stats->MaxReadUs, DurUs);
  }

  if (EFI_ERROR (Status)) {
    *DecodeStatus = Status;
    return;
  }

  Status = RogQoiDecode (
             Compressed,
             CompressedSize,
             Pak->Header.Width,
             Pak->Header.Height,
             FrameBuffer,
             (UINT64)Pak->Header.Width * Pak->Header.Height,
             FrameBounds
             );
  if (EFI_ERROR (Status)) {
    *DecodeStatus = Status;
    return;
  }

  DecodeEndUs = TimeValid ? RogTimeNowUs () : ReadEndUs;
  if (TimeValid) {
    DurUs = (DecodeEndUs >= ReadEndUs) ? (DecodeEndUs - ReadEndUs) : 0;
    Stats->DecodeSumUs += DurUs;
    RogAnimationProfileMax (&Stats->MaxDecodeUs, DurUs);
  }

  if (Config->DirtyRect) {
    ROG_RECT  UnionRect;

    RogRectUnion (DisplayedBounds, FrameBounds, &UnionRect);
    DrawRect = UnionRect;
  } else {
    DrawRect = Full;
  }

  if (RogRectIsEmpty (&DrawRect)) {
    // Both the previous and the current frame are entirely black; the screen
    // is already black (cleared before playback), so no Blt is needed.
    Stats->EmptyDraws++;
    DrawEndUs = TimeValid ? RogTimeNowUs () : DecodeEndUs;
    *DisplayedBounds = *FrameBounds;
  } else {
    if (Config->DirtyRect && !RogRectEquals (&DrawRect, &Full)) {
      Stats->DirtyBlits++;
    } else {
      Stats->FullBlits++;
    }

    Status = RogGraphicsDrawRect (Graphics, FrameBuffer, &DrawRect);
    DrawEndUs = TimeValid ? RogTimeNowUs () : DecodeEndUs;
    StageUs = Graphics->LastScaleUs;
    Stats->ScaleSumUs += StageUs;
    RogAnimationProfileMax (&Stats->MaxScaleUs, StageUs);
    StageUs = Graphics->LastBltUs;
    Stats->BltSumUs += StageUs;
    RogAnimationProfileMax (&Stats->MaxBltUs, StageUs);
    Stats->BlitPixelsTotal += Graphics->BltPixelsLast;
    if (EFI_ERROR (Status)) {
      *DrawStatus = Status;
      // Force the next frame to repaint the entire source area.
      DisplayedBounds->X = 0;
      DisplayedBounds->Y = 0;
      DisplayedBounds->Width = Full.Width;
      DisplayedBounds->Height = Full.Height;
    } else {
      *DisplayedBounds = *FrameBounds;
    }
  }

  if (TimeValid) {
    DurUs = (DrawEndUs >= StartUs) ? (DrawEndUs - StartUs) : 0;
    Stats->RenderSumUs += DurUs;
    RogAnimationProfileMax (&Stats->MaxRenderUs, DurUs);
  }
}

STATIC
BOOLEAN
RogAnimationShouldPause (
  IN CONST ROG_CONFIG    *Config,
  IN CONST ROG_INPUT_STATE *Input
  )
{
  return (BOOLEAN)(Config->DebugEnabled && Input->Debug);
}

EFI_STATUS
RogAnimationRun (
  IN  ROGPAK_FILE            *Pak,
  IN  ROG_GRAPHICS           *Graphics,
  IN  CONST ROG_CONFIG       *Config,
  IN  ROG_PAUSE_CALLBACK     PauseCallback OPTIONAL,
  IN  VOID                   *PauseContext OPTIONAL,
  OUT ROG_ANIMATION_STATS    *Stats
  )
{
  EFI_STATUS                     Status;
  EFI_STATUS                     DecodeStatus;
  EFI_STATUS                     DrawStatus;
  EFI_STATUS                     PauseStatus;
  EFI_EVENT                      TimerEvent;
  BOOLEAN                        TimerArmed;
  UINT32                         SrcW;
  UINT32                         SrcH;
  UINT64                         Pixels;
  UINTN                          FrameBytes;
  UINT8                          *Compressed;
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  *FrameBuffer;
  UINT32                         InitialFps;
  UINT64                         InitialPeriod;
  UINT64                         CurrentPeriod;
  UINT32                         EffectiveFps;
  UINT32                         Index;
  UINT32                         SkipNext;
  UINT32                         LateStreak;
  UINT32                         TrailingSlots;
  UINT32                         TrailingIndex;
  UINT32                         HoldTick;
  UINT32                         HoldTicks;
  UINTN                          EventIndex;
  UINT32                         LoopPasses;
  BOOLEAN                        SkippedThisPass;
  ROG_INPUT_STATE                Input;
  BOOLEAN                        TimedOut;
  UINT64                         RunStartUs;
  UINT64                         PassStartUs;
  UINT64                         PassEndUs;
  UINT64                         PassPrevUs;
  UINT64                         PauseStartUs;
  UINT64                         PauseEndUs;
  UINT64                         NowUs;
  UINT64                         IntervalUs;
  UINT64                         PassPausedUs;
  UINT64                         PassTimelineUs;
  UINT32                         PassSequential;
  UINT64                         PassIntervalSum;
  UINT64                         PassMinInterval;
  UINT64                         PassMaxInterval;
  UINT64                         HoldStartUs;
  UINT64                         ExtraHoldStartUs;
  UINT64                         ExtraHoldPausedUs;
  UINT32                         FrameCount;
  UINT32                         HoldFrame;
  ROG_RECT                       DisplayedBounds;
  ROG_RECT                       FrameBounds;
  ROG_RECT                       FullRect;
  
  if ((Pak == NULL) || (Pak->File == NULL) || (Graphics == NULL) || (Config == NULL) || (Stats == NULL)) {
    return EFI_INVALID_PARAMETER;
  }

  ZeroMem (Stats, sizeof (*Stats));
  ZeroMem (&DisplayedBounds, sizeof (DisplayedBounds));
  ZeroMem (&FrameBounds, sizeof (FrameBounds));
  SrcW        = Pak->Header.Width;
  SrcH        = Pak->Header.Height;
  FrameCount  = Pak->Header.FrameCount;
  HoldFrame   = Pak->Header.HoldFrameIndex;
  Pixels      = (UINT64)SrcW * (UINT64)SrcH;
  FrameBytes  = (UINTN)Pixels * sizeof (EFI_GRAPHICS_OUTPUT_BLT_PIXEL);

  FullRect.X      = 0;
  FullRect.Y      = 0;
  FullRect.Width  = SrcW;
  FullRect.Height = SrcH;
  Stats->RequestedConfigFps = Config->Fps;
  Stats->SourceFpsNum       = Pak->Header.FpsNumerator;
  Stats->SourceFpsDen       = Pak->Header.FpsDenominator;
  Stats->PakFrameCount      = FrameCount;
  Stats->HoldFrameIndex     = HoldFrame;

  InitialFps = (Pak->Header.FpsNumerator + (Pak->Header.FpsDenominator / 2U)) / Pak->Header.FpsDenominator;
  if (InitialFps == 0) {
    InitialFps = 1;
  }

  Stats->InitialFps   = InitialFps;
  Stats->FinalFps     = InitialFps;
  Stats->MinIntervalUs = MAX_UINT64;
  Stats->MaxIntervalUs = 0;

  if ((Config->Fps != 0) && (Config->Fps != InitialFps)) {
    RogLog (RogLogWarn, "Animation: config FPS=%u differs from ROGPAK FPS=%u; ROGPAK timing is authoritative",
            Config->Fps, InitialFps);
  }

  if ((Config->Width != SrcW) || (Config->Height != SrcH)) {
    RogLog (RogLogWarn, "Animation: config size %ux%u differs from ROGPAK %ux%u; using ROGPAK dimensions",
            Config->Width, Config->Height, SrcW, SrcH);
  }

  RogLog (RogLogInfo, "Animation: ROGPAK valid, frames=%u holdFrame=%u trailingSlots=%u sourceFPS=%u/%u (~%u FPS)",
          FrameCount, HoldFrame, FrameCount - 1U - HoldFrame,
          Pak->Header.FpsNumerator, Pak->Header.FpsDenominator, InitialFps);
  RogLog (RogLogInfo, "Animation: DirtyRect optimization=%a; scaler=%a",
          Config->DirtyRect ? "ON" : "OFF",
          Graphics->NeedsScale ? "enabled" : "direct-1080p");

  Status = RogGraphicsPrepareScaler (Graphics, SrcW, SrcH);
  if (EFI_ERROR (Status)) {
    RogLog (RogLogError, "Animation: scaler preparation failed (%a)", RogDebugStatusName (Status));
    return Status;
  }

  Compressed  = AllocatePool (Pak->MaxFrameSize);
  FrameBuffer = AllocatePool (FrameBytes);
  TimerEvent  = NULL;
  if ((Compressed == NULL) || (FrameBuffer == NULL)) {
    RogLog (RogLogError, "Animation: frame buffer allocation failed (frame=%lu bytes, compressedMax=%u bytes)",
            (UINT64)FrameBytes, Pak->MaxFrameSize);
    Status = EFI_OUT_OF_RESOURCES;
    goto CleanupBuffers;
  }

  Status = gBS->CreateEvent (EVT_TIMER, TPL_APPLICATION, NULL, NULL, &TimerEvent);
  if (EFI_ERROR (Status)) {
    RogLog (RogLogError, "Animation: cannot create timer event (%a)", RogDebugStatusName (Status));
    goto CleanupBuffers;
  }

  if (RogTimeValid ()) {
    RunStartUs = RogTimeNowUs ();
  } else {
    RunStartUs = 0;
  }

  InitialPeriod = RogAnimationPeriodForFps (Pak->Header.FpsNumerator, Pak->Header.FpsDenominator);
  CurrentPeriod = InitialPeriod;
  EffectiveFps  = InitialFps;
  LoopPasses    = 0;
  TimerArmed    = FALSE;
  SkippedThisPass = FALSE;

  do {
    LoopPasses++;
    Stats->LoopCount = LoopPasses - 1U;
    SkippedThisPass  = FALSE;
    if (LoopPasses > 1U) {
      // Remove the previous pass's final logo before restarting frame 0.
      Status = RogGraphicsClearScreen (Graphics);
      if (EFI_ERROR (Status)) {
        RogLog (RogLogError, "Animation: clear screen on loop restart failed (%a)", RogDebugStatusName (Status));
        goto StopTimer;
      }
    }

    ZeroMem (&DisplayedBounds, sizeof (DisplayedBounds));
    ZeroMem (&FrameBounds, sizeof (FrameBounds));
    SkipNext         = 0;
    LateStreak       = 0;
    PassSequential   = 0;
    PassIntervalSum  = 0;
    PassMinInterval  = MAX_UINT64;
    PassMaxInterval  = 0;
    PassPausedUs     = 0;
    Stats->Adaptive24 = FALSE;
    EffectiveFps      = InitialFps;
    CurrentPeriod     = InitialPeriod;

    RogLogEvent ("PASS_BEGIN");

    // First frame is decoded and shown immediately, outside the frame timer.
    RogAnimationRenderOne (Pak, Graphics, Config, Compressed, FrameBuffer, 0,
                           &DisplayedBounds, &FrameBounds, Stats, &DecodeStatus, &DrawStatus);
    if (EFI_ERROR (DecodeStatus) || EFI_ERROR (DrawStatus)) {
      Status = EFI_ERROR (DecodeStatus) ? DecodeStatus : DrawStatus;
      if (EFI_ERROR (DecodeStatus)) {
        Stats->DecodeErrors++;
      } else {
        Stats->DrawErrors++;
      }

      RogLog (RogLogError, "Animation: frame 0 failed (decode=%a draw=%a)", RogDebugStatusName (DecodeStatus),
              RogDebugStatusName (DrawStatus));
      goto StopTimer;
    }

    Stats->PlayedFrames++;
    Stats->SequentialFrames++;
    Stats->LastFrameIndex = 0;
    PassSequential        = 1;
    PassStartUs           = RogTimeValid () ? RogTimeNowUs () : 0;
    PassPrevUs            = PassStartUs;
    RogLog (RogLogInfo, "Animation: frame 0000 shown");
    RogLogEvent ("PLAYBACK_START");

    if (!Config->AutoPlay) {
      RogLog (RogLogInfo, "Animation: AutoPlay=0, waiting up to 30s for a key to start");
      RogInputWaitAny (&Input, 30000, &TimedOut);
      if (TimedOut) {
        RogLog (RogLogWarn, "Animation: AutoPlay wait timed out; starting playback");
      } else if (Input.Skip && Config->AllowSkip) {
        Stats->Skipped = TRUE;
        SkippedThisPass = TRUE;
        RogLog (RogLogInfo, "Animation: skip requested while waiting for AutoPlay");
        RogLogEvent ("SKIP_KEY");
      } else if (Input.Skip) {
        RogLog (RogLogInfo, "Animation: ESC/S ignored because AllowSkip=0");
      }
    }

    if (!SkippedThisPass) {
      Status = gBS->SetTimer (TimerEvent, TimerPeriodic, CurrentPeriod);
      if (EFI_ERROR (Status)) {
        RogLog (RogLogError, "Animation: SetTimer failed (%a)", RogDebugStatusName (Status));
        goto StopTimer;
      }

      TimerArmed = TRUE;
      Index      = 1;

      while (Index <= HoldFrame) {
        Status = gBS->WaitForEvent (1, &TimerEvent, &EventIndex);
        if (EFI_ERROR (Status)) {
          RogLog (RogLogError, "Animation: WaitForEvent failed (%a)", RogDebugStatusName (Status));
          goto StopTimer;
        }

        RogInputPoll (&Input);

        if (Input.Skip && Config->AllowSkip) {
          Stats->Skipped  = TRUE;
          SkippedThisPass = TRUE;
          RogLog (RogLogInfo, "Animation: ESC/S pressed at frame %u; skipping to final logo", Index);
          RogLogEvent ("SKIP_KEY");
          break;
        }

        if (RogAnimationShouldPause (Config, &Input)) {
          if (PauseCallback != NULL) {
            gBS->SetTimer (TimerEvent, TimerCancel, 0);
            TimerArmed = FALSE;
            Stats->DebugPaused = TRUE;
            Stats->DebugPauses++;
            RogLog (RogLogInfo, "Animation: F1 debug pause requested at frame %u", Stats->LastFrameIndex);
            RogLogEvent ("DEBUG_PAUSE");
            PauseStartUs = RogTimeValid () ? RogTimeNowUs () : 0;
            PauseStatus  = PauseCallback (PauseContext, Stats->LastFrameIndex, FrameCount);
            PauseEndUs   = RogTimeValid () ? RogTimeNowUs () : 0;
            if (PauseEndUs >= PauseStartUs) {
              PassPausedUs += (PauseEndUs - PauseStartUs);
              Stats->PausedUs += (PauseEndUs - PauseStartUs);
            }

            RogLogEvent ("DEBUG_RESUME");
            if (PauseStatus == EFI_ABORTED) {
              Stats->Skipped  = TRUE;
              SkippedThisPass = TRUE;
              RogLog (RogLogInfo, "Animation: skip requested from debug pause screen");
              break;
            }

            // Debug text was drawn over the logo; restore the last frame.
            RogGraphicsClearScreen (Graphics);
            DrawStatus = RogGraphicsDrawFrame (Graphics, FrameBuffer);
            if (EFI_ERROR (DrawStatus)) {
              DisplayedBounds = FullRect;
              RogLog (RogLogWarn, "Animation: full redraw after debug pause failed (%a)", RogDebugStatusName (DrawStatus));
            } else {
              DisplayedBounds = FrameBounds;
            }

            PassPrevUs = RogTimeValid () ? RogTimeNowUs () : 0;
            Status     = gBS->SetTimer (TimerEvent, TimerPeriodic, CurrentPeriod);
            if (EFI_ERROR (Status)) {
              RogLog (RogLogError, "Animation: SetTimer resume failed (%a)", RogDebugStatusName (Status));
              goto StopTimer;
            }

            TimerArmed = TRUE;
            continue;
          }
        }

        if (SkipNext > 0) {
          Stats->LateSkippedFrames += SkipNext;
          RogLog (RogLogWarn, "Animation: skipping %u late frame(s) before index %u", SkipNext, Index);
          Index    += SkipNext;
          SkipNext  = 0;
          if (Index > HoldFrame) {
            break;
          }
        }

        RogAnimationRenderOne (Pak, Graphics, Config, Compressed, FrameBuffer, Index,
                               &DisplayedBounds, &FrameBounds, Stats, &DecodeStatus, &DrawStatus);
        if (EFI_ERROR (DecodeStatus) || EFI_ERROR (DrawStatus)) {
          if (EFI_ERROR (DecodeStatus)) {
            Stats->DecodeErrors++;
          } else {
            Stats->DrawErrors++;
          }

          RogLog (RogLogError, "Animation: frame %04u failed (decode=%a draw=%a)", Index,
                  RogDebugStatusName (DecodeStatus), RogDebugStatusName (DrawStatus));
          if (Index == HoldFrame) {
            Status = EFI_ERROR (DecodeStatus) ? DecodeStatus : DrawStatus;
            goto StopTimer;
          }

          Index++;
          continue;
        }

        Stats->PlayedFrames++;
        Stats->SequentialFrames++;
        Stats->LastFrameIndex = Index;
        PassSequential++;

        if (RogTimeValid ()) {
          NowUs      = RogTimeNowUs ();
          IntervalUs = (NowUs >= PassPrevUs) ? (NowUs - PassPrevUs) : 0;
          PassPrevUs = NowUs;
          if (IntervalUs > 0) {
            PassIntervalSum += IntervalUs;
            if (IntervalUs < PassMinInterval) {
              PassMinInterval = IntervalUs;
            }

            if (IntervalUs > PassMaxInterval) {
              PassMaxInterval = IntervalUs;
            }
          }
        }

        // A still-signaled periodic timer means rendering consumed the whole
        // frame budget.  CheckEvent() consumes that pending tick.
        if (gBS->CheckEvent (TimerEvent) == EFI_SUCCESS) {
          Stats->LateTicks++;
          LateStreak++;
          if ((EffectiveFps > ROG_ADAPTIVE_MIN_FPS) && (LateStreak >= 3)) {
            EffectiveFps      = ROG_ADAPTIVE_MIN_FPS;
            CurrentPeriod     = RogAnimationPeriodForFps (ROG_ADAPTIVE_MIN_FPS, 1);
            Stats->Adaptive24 = TRUE;
            Stats->FinalFps   = EffectiveFps;
            LateStreak        = 0;
            Status            = gBS->SetTimer (TimerEvent, TimerPeriodic, CurrentPeriod);
            RogLog (RogLogWarn, "Animation: sustained frame overruns; adaptive FPS lowered from %u to %u (period=%lu x100ns)",
                    InitialFps, EffectiveFps, CurrentPeriod);
            RogLogEvent ("ADAPTIVE_FPS_24");
            if (EFI_ERROR (Status)) {
              RogLog (RogLogError, "Animation: SetTimer adaptive switch failed (%a)", RogDebugStatusName (Status));
              goto StopTimer;
            }
          } else if (EffectiveFps <= ROG_ADAPTIVE_MIN_FPS) {
            if ((Index < HoldFrame) && (SkipNext == 0)) {
              SkipNext = 1;
            }
          }
        } else {
          LateStreak = 0;
        }

        Index++;
      }
    }

    // Always finish on the complete-logo frame, including after ESC/S skip.
    if (Stats->LastFrameIndex != HoldFrame) {
      RogAnimationRenderOne (Pak, Graphics, Config, Compressed, FrameBuffer, HoldFrame,
                             &DisplayedBounds, &FrameBounds, Stats, &DecodeStatus, &DrawStatus);
      if (EFI_ERROR (DecodeStatus) || EFI_ERROR (DrawStatus)) {
        Status = EFI_ERROR (DecodeStatus) ? DecodeStatus : DrawStatus;
        if (EFI_ERROR (DecodeStatus)) {
          Stats->DecodeErrors++;
        } else {
          Stats->DrawErrors++;
        }

        RogLog (RogLogError, "Animation: final hold frame %u failed (decode=%a draw=%a)", HoldFrame,
                RogDebugStatusName (DecodeStatus), RogDebugStatusName (DrawStatus));
        goto StopTimer;
      }

      Stats->PlayedFrames++;
      Stats->SequentialFrames++;
      Stats->LastFrameIndex = HoldFrame;
      PassSequential++;
    }

    // The final logo is now on screen.  Emit FINAL_FRAME once the logo frame
    // has been presented so external test harnesses can capture it during hold.
    HoldStartUs = RogTimeValid () ? RogTimeNowUs () : 0;
    Stats->FinalFrameUs = RogTimeValid () ? (HoldStartUs - RunStartUs) : 0;
    RogLogEvent ("FINAL_FRAME");
    RogLog (RogLogInfo, "Animation: final logo frame %u displayed (lastRendered=%u played=%u skipped=%a adaptive24=%a)",
            HoldFrame, Stats->LastFrameIndex, Stats->PlayedFrames,
            Stats->Skipped ? "YES" : "NO", Stats->Adaptive24 ? "YES" : "NO");

    // Hold the final logo across the remaining source tail slots so the total
    // on-screen timeline still matches the original 136/30 = 4.533 s duration.
    TrailingSlots = FrameCount - 1U - HoldFrame;
    if (!SkippedThisPass && TimerArmed && (TrailingSlots > 0)) {
      for (TrailingIndex = 0; TrailingIndex < TrailingSlots; TrailingIndex++) {
        Status = gBS->WaitForEvent (1, &TimerEvent, &EventIndex);
        if (EFI_ERROR (Status)) {
          break;
        }

        RogInputPoll (&Input);
        if (Input.Skip && Config->AllowSkip) {
          Stats->Skipped  = TRUE;
          SkippedThisPass = TRUE;
          RogLog (RogLogInfo, "Animation: ESC/S pressed during final logo hold");
          RogLogEvent ("SKIP_HOLD");
          break;
        }

        if (RogAnimationShouldPause (Config, &Input) && (PauseCallback != NULL)) {
          gBS->SetTimer (TimerEvent, TimerCancel, 0);
          TimerArmed = FALSE;
          Stats->DebugPaused = TRUE;
          Stats->DebugPauses++;
          RogLogEvent ("DEBUG_PAUSE");
          PauseStartUs = RogTimeValid () ? RogTimeNowUs () : 0;
          PauseStatus  = PauseCallback (PauseContext, HoldFrame, FrameCount);
          PauseEndUs   = RogTimeValid () ? RogTimeNowUs () : 0;
          if (PauseEndUs >= PauseStartUs) {
            PassPausedUs += (PauseEndUs - PauseStartUs);
            Stats->PausedUs += (PauseEndUs - PauseStartUs);
          }

          RogLogEvent ("DEBUG_RESUME");
          if (PauseStatus == EFI_ABORTED) {
            Stats->Skipped  = TRUE;
            SkippedThisPass = TRUE;
            break;
          }

          RogGraphicsClearScreen (Graphics);
          DrawStatus = RogGraphicsDrawFrame (Graphics, FrameBuffer);
          if (EFI_ERROR (DrawStatus)) {
            DisplayedBounds = FullRect;
            RogLog (RogLogWarn, "Animation: full redraw during tail hold failed (%a)", RogDebugStatusName (DrawStatus));
          } else {
            DisplayedBounds = FrameBounds;
          }

          Status = gBS->SetTimer (TimerEvent, TimerPeriodic, CurrentPeriod);
          if (EFI_ERROR (Status)) {
            break;
          }

          TimerArmed = TRUE;
        }
      }
    }

    if (TimerArmed) {
      gBS->SetTimer (TimerEvent, TimerCancel, 0);
      TimerArmed = FALSE;
    }

    PassEndUs = RogTimeValid () ? RogTimeNowUs () : 0;
    PassTimelineUs = (PassEndUs >= PassStartUs) ? (PassEndUs - PassStartUs) : 0;
    if (PassTimelineUs >= PassPausedUs) {
      PassTimelineUs -= PassPausedUs;
    }

    Stats->PlaybackTimelineUs += PassTimelineUs;
    if (!Stats->Skipped && (PassSequential >= 2)) {
      Stats->FrameIntervals += PassSequential - 1U;
      Stats->IntervalSumUs  += PassIntervalSum;
      if (PassMinInterval != MAX_UINT64) {
        if (PassMinInterval < Stats->MinIntervalUs) {
          Stats->MinIntervalUs = PassMinInterval;
        }

        if (PassMaxInterval > Stats->MaxIntervalUs) {
          Stats->MaxIntervalUs = PassMaxInterval;
        }
      }
    }

    if (Stats->Skipped) {
      break;
    }

    if (Config->Loop) {
      Stats->LoopWrapped = TRUE;
      RogLog (RogLogInfo, "Animation: Loop=1 -> restarting playback (pass %u)", LoopPasses);
      RogLogEvent ("LOOP_RESTART");
      continue;
    }

    break;
  } while (LoopPasses < 100U);

  if (Stats->Skipped) {
    RogLog (RogLogInfo, "Animation: skipped by user; final logo already displayed, settle hold %u ms", ROG_SKIP_SETTLE_MS);
  }

  // Final crisp-logo hold after the tail slots.  Use a 50 ms periodic timer and
  // poll input, so ESC can end the hold early and F1 can still show debug info.
  // A skipped playback gets a short settle hold (250 ms) so the final logo is
  // actually visible before Demo result / Windows chain-load takes the screen.
  {
    ExtraHoldStartUs = RogTimeValid () ? RogTimeNowUs () : 0;
    ExtraHoldPausedUs = 0;
    HoldTicks         = Stats->Skipped ? ((ROG_SKIP_SETTLE_MS + 49U) / 50U) : ((ROG_FINAL_HOLD_MS + 49U) / 50U);
    Status = gBS->SetTimer (TimerEvent, TimerPeriodic, 500000ULL);
    if (!EFI_ERROR (Status)) {
      TimerArmed = TRUE;
      for (HoldTick = 0; HoldTick < HoldTicks; HoldTick++) {
        Status = gBS->WaitForEvent (1, &TimerEvent, &EventIndex);
        if (EFI_ERROR (Status)) {
          break;
        }

        RogInputPoll (&Input);
        if (Input.Skip && Config->AllowSkip) {
          RogLog (RogLogInfo, "Animation: ESC/S pressed during final extra hold");
          RogLogEvent ("SKIP_HOLD");
          break;
        }

        if (RogAnimationShouldPause (Config, &Input) && (PauseCallback != NULL)) {
          gBS->SetTimer (TimerEvent, TimerCancel, 0);
          TimerArmed = FALSE;
          Stats->DebugPaused = TRUE;
          Stats->DebugPauses++;
          RogLogEvent ("DEBUG_PAUSE");
          PauseStartUs = RogTimeValid () ? RogTimeNowUs () : 0;
          PauseStatus  = PauseCallback (PauseContext, HoldFrame, FrameCount);
          PauseEndUs   = RogTimeValid () ? RogTimeNowUs () : 0;
          if (PauseEndUs >= PauseStartUs) {
            ExtraHoldPausedUs += (PauseEndUs - PauseStartUs);
            Stats->PausedUs   += (PauseEndUs - PauseStartUs);
          }

          RogLogEvent ("DEBUG_RESUME");
          RogGraphicsClearScreen (Graphics);
          DrawStatus = RogGraphicsDrawFrame (Graphics, FrameBuffer);
          if (EFI_ERROR (DrawStatus)) {
            DisplayedBounds = FullRect;
            RogLog (RogLogWarn, "Animation: full redraw during extra hold failed (%a)", RogDebugStatusName (DrawStatus));
          } else {
            DisplayedBounds = FrameBounds;
          }

          Status = gBS->SetTimer (TimerEvent, TimerPeriodic, 500000ULL);
          if (EFI_ERROR (Status)) {
            break;
          }

          TimerArmed = TRUE;
        }
      }

      if (TimerArmed) {
        gBS->SetTimer (TimerEvent, TimerCancel, 0);
        TimerArmed = FALSE;
      }
    }

    NowUs = RogTimeValid () ? RogTimeNowUs () : 0;
    Stats->FinalExtraHoldUs = (NowUs >= ExtraHoldStartUs) ? (NowUs - ExtraHoldStartUs) : 0;
    if (Stats->FinalExtraHoldUs >= ExtraHoldPausedUs) {
      Stats->FinalExtraHoldUs -= ExtraHoldPausedUs;
    }
  }

  Stats->Completed = (BOOLEAN)(!Stats->Skipped && (Stats->LastFrameIndex == HoldFrame) &&
                              (Stats->DecodeErrors == 0) && (Stats->DrawErrors == 0));
  if ((Stats->FrameIntervals > 0) && (Stats->IntervalSumUs > 0)) {
    Stats->AvgIntervalUs   = Stats->IntervalSumUs / Stats->FrameIntervals;
    Stats->MeasuredFpsX100 = (UINT32)(((UINT64)Stats->FrameIntervals * 100ULL * 1000000ULL + Stats->IntervalSumUs / 2ULL) / Stats->IntervalSumUs);
    Stats->MeasuredFpsValid = (BOOLEAN)(!Stats->Skipped && (Stats->LateSkippedFrames == 0));
  }

  if (RogTimeValid ()) {
    NowUs = RogTimeNowUs ();
    Stats->TotalRunUs = (NowUs >= RunStartUs) ? (NowUs - RunStartUs) : 0;
    if (Stats->TotalRunUs >= Stats->FinalFrameUs) {
      Stats->FinalHoldTotalUs = Stats->TotalRunUs - Stats->FinalFrameUs;
    }
  }

  if (Stats->MinIntervalUs == MAX_UINT64) {
    Stats->MinIntervalUs = 0;
  }

  RogLog (RogLogInfo, "Animation: summary completed=%a skipped=%a played=%u sequential=%u intervals=%u lateSkips=%u lateTicks=%u decodeErrors=%u drawErrors=%u adaptive24=%a finalFps=%u",
          Stats->Completed ? "YES" : "NO", Stats->Skipped ? "YES" : "NO",
          Stats->PlayedFrames, Stats->SequentialFrames, Stats->FrameIntervals,
          Stats->LateSkippedFrames, Stats->LateTicks,
          Stats->DecodeErrors, Stats->DrawErrors, Stats->Adaptive24 ? "YES" : "NO",
          Stats->FinalFps);
  RogLog (RogLogInfo, "Animation: timing timeline=%lu us intervals=%u avgInterval=%lu us min=%lu us max=%lu us measuredFPS=%u.%02u valid=%a finalTailHold=%lu us totalRun=%lu us paused=%lu us",
          Stats->PlaybackTimelineUs, Stats->FrameIntervals, Stats->AvgIntervalUs,
          Stats->MinIntervalUs, Stats->MaxIntervalUs,
          Stats->MeasuredFpsX100 / 100U, Stats->MeasuredFpsX100 % 100U,
          Stats->MeasuredFpsValid ? "YES" : "NO",
          Stats->FinalHoldTotalUs, Stats->TotalRunUs, Stats->PausedUs);
  if (Stats->ProfileFrames > 0U) {
    UINT64  DrawnFrames;
    UINT64  ProfileFrames;

    ProfileFrames = (UINT64)Stats->ProfileFrames;
    DrawnFrames   = (UINT64)Stats->DirtyBlits + (UINT64)Stats->FullBlits;
    RogLog (RogLogInfo, "Animation: profile frames=%u dirtyBlits=%u fullBlits=%u emptyDraws=%u blitPixels=%lu",
            Stats->ProfileFrames, Stats->DirtyBlits, Stats->FullBlits, Stats->EmptyDraws,
            Stats->BlitPixelsTotal);
    RogLog (RogLogInfo, "Animation: profile avgRead=%lu us maxRead=%lu us avgDecode=%lu us maxDecode=%lu us avgScale=%lu us maxScale=%lu us avgBlt=%lu us maxBlt=%lu us avgRender=%lu us maxRender=%lu us",
            Stats->ReadSumUs / ProfileFrames, Stats->MaxReadUs,
            Stats->DecodeSumUs / ProfileFrames, Stats->MaxDecodeUs,
            (DrawnFrames > 0U) ? (Stats->ScaleSumUs / DrawnFrames) : 0ULL, Stats->MaxScaleUs,
            (DrawnFrames > 0U) ? (Stats->BltSumUs / DrawnFrames) : 0ULL, Stats->MaxBltUs,
            Stats->RenderSumUs / ProfileFrames, Stats->MaxRenderUs);
  }

  RogLog (RogLogInfo, "Animation: status=%a; final logo frame %u is on screen",
          Stats->Completed ? "COMPLETE" : (Stats->Skipped ? "SKIPPED_TO_LOGO" : "FAILED"),
          HoldFrame);

  if (Stats->Skipped) {
    RogLogEvent ("ANIMATION_SKIPPED");
  } else if (Stats->Completed) {
    RogLogEvent ("ANIMATION_COMPLETE");
  } else {
    RogLogEvent ("ANIMATION_FAILED");
  }

  gBS->CloseEvent (TimerEvent);
  FreePool (Compressed);
  FreePool (FrameBuffer);
  if (Stats->Skipped) {
    return EFI_SUCCESS;
  }

  return Stats->Completed ? EFI_SUCCESS : EFI_DEVICE_ERROR;

StopTimer:
  if (TimerArmed) {
    gBS->SetTimer (TimerEvent, TimerCancel, 0);
  }

  Stats->Completed      = FALSE;
  Stats->MeasuredFpsValid = FALSE;
  if (Stats->MinIntervalUs == MAX_UINT64) {
    Stats->MinIntervalUs = 0;
  }

  RogLog (RogLogError, "Animation: playback stopped with error %a (0x%lx)", RogDebugStatusName (Status), (UINT64)Status);
  RogLogEvent ("ANIMATION_FAILED");
  if (TimerEvent != NULL) {
    gBS->CloseEvent (TimerEvent);
  }

  if (Compressed != NULL) {
    FreePool (Compressed);
  }

  if (FrameBuffer != NULL) {
    FreePool (FrameBuffer);
  }

  return Status;

CleanupBuffers:
  if (Compressed != NULL) {
    FreePool (Compressed);
  }

  if (FrameBuffer != NULL) {
    FreePool (FrameBuffer);
  }

  return Status;
}