#include "soundboard.h"

#include <math.h>
#include <string.h>

/* Interpolation filter: windowed sinc, TAPS stored samples per output sample */
#define TAPS 12U /* multiple of 3 */
#define FACTOR_MAX 4U
static float taps[2][FACTOR_MAX][TAPS]; /* for factor 3 and 4 */

typedef struct
{
  uint32_t request; /* the one being played */
  const sound_t *sound;
  uint32_t next;    /* stored sample to decode */
  uint32_t part;    /* output samples since the last decoded one */
  int32_t value, index;
  float past[2U * TAPS]; /* the last TAPS samples, twice, so they are always in one piece */
  uint32_t past_pos;
} player_t;
static player_t players[SOUND_OUTPUTS];

/* One word, so that an interrupt never sees half of it: a count in the upper bits, and
 * the sound plus one in the lowest 8 (0: silence) */
static volatile uint32_t request;
static volatile uint32_t finished; /* last request that played to the end */
static volatile uint32_t position;

void soundboard_init(void)
{
  memset(players, 0, sizeof players);
  request = finished = position = 0;
  for (uint32_t f = 3; f <= FACTOR_MAX; f++)
  {
    for (uint32_t p = 0; p < f; p++)
    {
      float sum = 0.0f;
      for (uint32_t k = 0; k < TAPS; k++)
      {
        /* Distance to the wanted moment, in stored samples; k = 0 is the oldest */
        const float d = (float)k - 5.0f - (float)p / (float)f;
        const float a = 3.14159265f * d * 0.92f;
        const float w = cosf(3.14159265f * d / (float)TAPS);
        taps[f - 3U][p][k] = ((fabsf(a) < 1e-4f) ? 1.0f : sinf(a) / a) * w * w;
        sum += taps[f - 3U][p][k];
      }
      for (uint32_t k = 0; k < TAPS; k++)
      {
        taps[f - 3U][p][k] /= sum;
      }
    }
  }
}

void soundboard_play(int sound)
{
  const uint32_t count = (request >> 8) + 1U;
  request = (count << 8) | ((sound < 0) ? 0U : (uint32_t)sound + 1U);
}

int soundboard_playing(float *progress)
{
  const uint32_t now = request;
  const int sound = (int)(now & 0xFFU) - 1;
  *progress = 0.0f;
  if ((sound < 0) || (finished == now))
  {
    return -1;
  }
  *progress = fminf((float)position / (float)sounds[sound].samples, 1.0f);
  return sound;
}

static float decode(player_t *p)
{
  static const int16_t steps[89] = {
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66,
    73, 80, 88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408,
    449, 494, 544, 598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066,
    2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630,
    9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794,
    32767};
  static const int8_t change[8] = {-1, -1, -1, -1, 2, 4, 6, 8};
  const uint32_t code = (p->sound->data[p->next / 2U] >> (4U * (p->next % 2U))) & 15U;
  const int32_t step = steps[p->index];
  int32_t d = step >> 3;
  d += (code & 4U) ? step : 0;
  d += (code & 2U) ? step >> 1 : 0;
  d += (code & 1U) ? step >> 2 : 0;
  p->value += (code & 8U) ? -d : d;
  p->value = (p->value > 32767) ? 32767 : ((p->value < -32768) ? -32768 : p->value);
  p->index += change[code & 7U];
  p->index = (p->index > 88) ? 88 : ((p->index < 0) ? 0 : p->index);
  return (float)p->value * (1.0f / 32768.0f);
}

/* The filter needs samples after the wanted moment, so the sound ends TAPS samples later */
static float next_output(player_t *p)
{
  if (p->part == 0U)
  {
    const float x = (p->next < p->sound->samples) ? decode(p) : 0.0f;
    p->past[p->past_pos] = p->past[p->past_pos + TAPS] = x;
    p->past_pos = (p->past_pos + 1U) % TAPS;
    p->next++;
  }
  const float *h = taps[p->sound->factor - 3U][p->part];
  const float *x = &p->past[p->past_pos];
  /* Three sums at a time: the processor needs three cycles until a sum can be used again */
  float a = 0.0f, b = 0.0f, c = 0.0f;
  for (uint32_t k = 0; k < TAPS; k += 3U)
  {
    a += h[k] * x[k];
    b += h[k + 1U] * x[k + 1U];
    c += h[k + 2U] * x[k + 2U];
  }
  p->part = (p->part + 1U == p->sound->factor) ? 0U : p->part + 1U;
  return a + b + c;
}

bool soundboard_add(sound_output_t output, float *x, uint32_t samples, float gain)
{
  player_t *p = &players[output];
  const uint32_t now = request;
  const bool change = (now != p->request);
  const bool active = (p->sound != NULL);
  if (active)
  {
    /* A change fades the old sound out first; the new one starts at the next call */
    const float step = change ? gain / (float)samples : 0.0f;
    for (uint32_t i = 0; i < samples; i++)
    {
      gain -= step;
      x[i] += gain * next_output(p);
    }
    if (p->next >= p->sound->samples + TAPS)
    {
      p->sound = NULL;
      if (output == SOUND_TO_PHONES)
      {
        finished = p->request;
      }
    }
  }
  if (change)
  {
    const uint32_t sound = now & 0xFFU;
    memset(p, 0, sizeof *p);
    p->request = now;
    p->sound = ((sound > 0U) && (sound <= sound_count)) ? &sounds[sound - 1U] : NULL;
  }
  if (output == SOUND_TO_PHONES)
  {
    position = p->next;
  }
  return active;
}
