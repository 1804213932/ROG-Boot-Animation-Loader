/** @file
  Future UEFI audio extension interface (DESIGN PLACEHOLDER - NOT BUILT in 1.0.0).

  Version 1.0.0 deliberately does not play audio in UEFI: ordinary firmware has
  no standard audio output protocol, and Realtek HDA codecs require a dedicated
  controller/codec driver.  This header only reserves the module boundary so a
  future PCM playback backend can be added without changing the animation or
  Windows chain-load code paths.

  Contract for any future implementation:
    - Audio is strictly optional and fail-open: no device, init failure, decode
      failure or underrun must never block or delay the visual animation or the
      Windows Boot Manager hand-off.
    - UEFI runtime should output PCM only; AAC is converted offline by tools.
    - A conservative fixed volume cap / default-muted policy must be applied.

  SPDX-License-Identifier: LicenseRef-MITNC-1.1
  Rights-Reserved: TDM reserved under EU 2019/790 Art. 4(3), subject to LICENSE
**/

#ifndef ROG_AUDIO_H_
#define ROG_AUDIO_H_

#include "../RogCommon.h"

typedef struct {
  UINT32    SampleRate;      ///< PCM sample rate in Hz (e.g. 44100, 48000)
  UINT8     Channels;        ///< 2 for stereo
  UINT8     BitsPerSample;   ///< 16 for signed little-endian PCM
  UINT32    TotalFrames;     ///< PCM frames in the stream
  UINT32    StartDelayMs;    ///< Delay from animation start before playback
} ROG_AUDIO_STREAM_INFO;

typedef struct {
  EFI_STATUS (*Probe)   (OUT BOOLEAN *DeviceAvailable);
  EFI_STATUS (*Init)    (IN CONST ROG_AUDIO_STREAM_INFO *Info);
  EFI_STATUS (*Start)   (VOID);
  EFI_STATUS (*Poll)    (VOID);
  EFI_STATUS (*Stop)    (VOID);
  EFI_STATUS (*Release) (VOID);
} ROG_AUDIO_OPS;

/** Returns NULL in v1.0.0 (audio module not built). */
CONST ROG_AUDIO_OPS *
RogAudioGetOps (
  VOID
  );

#endif // ROG_AUDIO_H_