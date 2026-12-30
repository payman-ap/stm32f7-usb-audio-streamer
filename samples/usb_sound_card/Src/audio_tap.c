#include "audio_tap.h"

#include <string.h>

#include "stm32f7xx_hal.h"

/* Twice the largest read, so the interrupt never overwrites frames being copied. */
#define RING_FRAMES 8192U /* power of two */

static int16_t ring[2U * RING_FRAMES] __attribute__((section(".sdram")));
static volatile uint32_t frames_written; /* counts up forever and may wrap */
static volatile uint32_t last_write_ms;
static volatile bool any_audio;

void audio_tap_init(void)
{
  memset(ring, 0, sizeof ring);
}

void audio_tap_write(const int16_t *pcm, uint32_t frames)
{
  uint32_t w = frames_written;
  for (uint32_t i = 0; i < frames; i++, w++)
  {
    uint32_t p = 2U * (w % RING_FRAMES);
    ring[p] = pcm[2U * i];
    ring[p + 1U] = pcm[2U * i + 1U];
  }
  __DMB(); /* the data must be in memory before the new count */
  frames_written = w;
  last_write_ms = HAL_GetTick();
  any_audio = true;
}

#ifdef SELF_TEST
#include <math.h>
/* A signal with a known spectrum, so the display can be checked without sound:
 * left 1000 Hz at -12 dBFS, right 5000 Hz at -40 dBFS. */
bool audio_tap_read(int16_t *pcm, uint32_t frames, uint32_t timeout_ms)
{
  (void)timeout_ms;
  static int16_t left[48], right[48]; /* one period: 1 ms */
  if (left[12] == 0)
  {
    const float w = 2.0f * 3.14159265f / 48.0f;
    for (uint32_t i = 0; i < 48U; i++)
    {
      left[i] = (int16_t)lrintf(8230.96f * sinf(w * (float)i));
      right[i] = (int16_t)lrintf(327.68f * sinf(w * (float)((5U * i) % 48U)));
    }
  }
  for (uint32_t i = 0; i < frames; i++)
  {
    pcm[2U * i] = left[i % 48U];
    pcm[2U * i + 1U] = right[i % 48U];
  }
  return true;
}
#else
bool audio_tap_read(int16_t *pcm, uint32_t frames, uint32_t timeout_ms)
{
  uint32_t w = frames_written;
  __DMB();
  if (!any_audio || (HAL_GetTick() - last_write_ms > timeout_ms))
  {
    memset(pcm, 0, 2U * frames * sizeof pcm[0]);
    return false;
  }
  uint32_t r = w - frames;
  for (uint32_t i = 0; i < frames; i++, r++)
  {
    uint32_t p = 2U * (r % RING_FRAMES);
    pcm[2U * i] = ring[p];
    pcm[2U * i + 1U] = ring[p + 1U];
  }
  return true;
}
#endif
