/** @file
  Animation playback engine: ROGPAK -> per-frame CRC -> QOI -> GOP Blt.
**/

#ifndef ROG_ANIMATION_H_
#define ROG_ANIMATION_H_

#include "../RogCommon.h"
#include "../Config/RogConfig.h"
#include "../Graphics/RogGraphics.h"
#include "RogPak.h"

typedef EFI_STATUS (*ROG_PAUSE_CALLBACK)(
  IN VOID   *Context,
  IN UINT32 CurrentFrame,
  IN UINT32 FrameCount
  );

typedef struct {
  BOOLEAN    Completed;
  BOOLEAN    Skipped;
  BOOLEAN    Adaptive24;
  BOOLEAN    DebugPaused;
  BOOLEAN    MeasuredFpsValid;
  BOOLEAN    LoopWrapped;

  UINT32     RequestedConfigFps;
  UINT32     SourceFpsNum;
  UINT32     SourceFpsDen;
  UINT32     InitialFps;
  UINT32     FinalFps;

  UINT32     PakFrameCount;
  UINT32     HoldFrameIndex;
  UINT32     LastFrameIndex;
  UINT32     PlayedFrames;
  UINT32     SequentialFrames;
  UINT32     FrameIntervals;
  UINT32     LateSkippedFrames;
  UINT32     LateTicks;
  UINT32     DecodeErrors;
  UINT32     DrawErrors;
  UINT32     DebugPauses;
  UINT32     LoopCount;

  UINT64     PlaybackTimelineUs;
  UINT64     IntervalSumUs;
  UINT64     FinalFrameUs;
  UINT64     FinalExtraHoldUs;
  UINT64     FinalHoldTotalUs;
  UINT64     TotalRunUs;
  UINT64     PausedUs;
  UINT64     MinIntervalUs;
  UINT64     MaxIntervalUs;
  UINT64     AvgIntervalUs;
  UINT32     MeasuredFpsX100;

  // Per-stage profiling counters for performance tuning.
  UINT32     ProfileFrames;
  UINT32     DirtyBlits;
  UINT32     FullBlits;
  UINT32     EmptyDraws;
  UINT64     BlitPixelsTotal;
  UINT64     ReadSumUs;
  UINT64     MaxReadUs;
  UINT64     DecodeSumUs;
  UINT64     MaxDecodeUs;
  UINT64     ScaleSumUs;
  UINT64     MaxScaleUs;
  UINT64     BltSumUs;
  UINT64     MaxBltUs;
  UINT64     RenderSumUs;
  UINT64     MaxRenderUs;
} ROG_ANIMATION_STATS;

EFI_STATUS
RogAnimationRun (
  IN  ROGPAK_FILE                       *Pak,
  IN  ROG_GRAPHICS                      *Graphics,
  IN  CONST ROG_CONFIG                  *Config,
  IN  ROG_PAUSE_CALLBACK                PauseCallback OPTIONAL,
  IN  VOID                              *PauseContext OPTIONAL,
  OUT ROG_ANIMATION_STATS               *Stats
  );

#endif // ROG_ANIMATION_H_