/* USB device: stereo speaker and mono microphone (USB Audio Class 1.0, 48 kHz, 16 bit),
 * and media keys (USB HID 1.11). */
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

/* Media keys: bits of one report, in the order of the HID descriptor */
#define KEY_PLAY_PAUSE 0x01U
#define KEY_NEXT 0x02U
#define KEY_PREVIOUS 0x04U
#define KEY_VOLUME_UP 0x08U
#define KEY_VOLUME_DOWN 0x10U
#define KEY_FAST_FORWARD 0x20U
#define KEY_REWIND 0x40U
/* Ordinary keys, by their number in the HID usage table "Keyboard/Keypad" */
#define KEYBOARD_RIGHT 0x4FU
#define KEYBOARD_LEFT 0x50U
#define KEYBOARD_F24 0x73U

/* Main loop: press and release one key on the PC. Ignored when not connected. */
void headset_press_media(uint8_t key);
void headset_press_keyboard(uint8_t key);

#endif
