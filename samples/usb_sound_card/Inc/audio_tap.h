/* Copy of the incoming audio for the display. Written by the USB interrupt, read by
 * the main loop. Frames are interleaved stereo int16 (left, right). */
#ifndef AUDIO_TAP_H
#define AUDIO_TAP_H

#include <stdbool.h>
#include <stdint.h>

void audio_tap_init(void);

/* Called from the USB interrupt. */
void audio_tap_write(const int16_t *pcm, uint32_t frames);

/* Copies the newest `frames` frames (at most 4096). If no audio arrived for
 * timeout_ms, fills pcm with zeros and returns false. */
bool audio_tap_read(int16_t *pcm, uint32_t frames, uint32_t timeout_ms);

#endif
