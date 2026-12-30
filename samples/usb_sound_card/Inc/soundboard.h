/* Short sounds in flash, played to the headphones and to the USB microphone at the same time.
 * Stored as IMA ADPCM (4 bits per sample) at 12 or 16 kHz; made by tools/make_sounds.py. */
#ifndef SOUNDBOARD_H
#define SOUNDBOARD_H

#include <stdbool.h>
#include <stdint.h>

#define SOUNDS_MAX 8U

typedef struct
{
  const char *name;
  const uint8_t *data; /* first sample in the low half of the byte */
  uint32_t samples;
  uint32_t factor; /* 48 kHz / sampling rate: 3 or 4 */
} sound_t;

extern const sound_t sounds[];
extern const uint32_t sound_count;

typedef enum
{
  SOUND_TO_PHONES,
  SOUND_TO_USB,
  SOUND_OUTPUTS
} sound_output_t;

void soundboard_init(void);

/* ---- Main loop ---- */
void soundboard_play(int sound); /* replaces the current sound; -1: stop */
int soundboard_playing(float *progress); /* -1: none. progress: 0 to 1 */

/* ---- Audio interrupts, one per output ---- */
/* Adds the next samples to x: 48 kHz, full scale is 1. Returns false if nothing plays. */
bool soundboard_add(sound_output_t output, float *x, uint32_t samples, float gain);

#endif
