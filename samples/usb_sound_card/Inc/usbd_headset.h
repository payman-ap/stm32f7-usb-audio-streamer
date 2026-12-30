/* USB Audio Class 1.0 device: stereo speaker and mono microphone, 48 kHz, 16 bit. */
#ifndef USBD_HEADSET_H
#define USBD_HEADSET_H

#include <stdbool.h>

#include "usbd_def.h"

extern USBD_ClassTypeDef USBD_Headset;

typedef struct
{
  bool speaker_streaming, mic_streaming;
  bool speaker_mute, mic_mute; /* requested by the PC */
  uint32_t feedback_sent, feedback; /* count, and last value (frames per ms * 2^14) */
  uint32_t in_missed, out_missed;   /* USB frames without a transfer */
  uint32_t packets_47, packets_48, packets_49; /* speaker packets by size in frames */
} headset_state_t;
extern volatile headset_state_t headset;

#endif
