#include "echo_guard.h"

#include <math.h>
#include <string.h>

#define BANDS 20U
#define SPEECH_FROM 4U /* bands from 380 Hz to 6 kHz decide whether somebody talks */
#define SPEECH_TO 15U
#define UP 0.002f       /* how fast more echo is learned while nothing proves it */
#define SLOW 0.03f
#define DISTORTED 0.06f /* sound that a loudspeaker adds, as a part of the echo */
#define OVER 2.0f       /* expected echo is taken 6 dB louder than learned */

#ifdef _MSC_VER
#define EXTERNAL
#define FAST
#else
#define FAST __attribute__((section(".itcm"))) /* cleared by echo_guard_init */
#define EXTERNAL __attribute__((section(".sdram")))
#endif

static const uint16_t edge[BANDS + 1U] = {1,  4,  6,  8,  11,  14,  18,  23,  29,  37, 47,
                                          60, 76, 97, 124, 158, 202, 257, 328, 418, 512};

/* Played magnitude, newest first from index newest. Every value is there twice, so that
 * the last GUARD_LAGS values are always in one piece. */
static float history[BANDS][2U * GUARD_LAGS] EXTERNAL;
static float weight[BANDS][GUARD_LAGS] FAST;  /* by age, newest first */
static float copied[BANDS] EXTERNAL;              /* echo that the filter subtracted */
static float quiet[BANDS] EXTERNAL;               /* background noise */
static float held[BANDS] EXTERNAL;
static float last_share[BANDS];
static uint32_t newest;
static float mean_left[BANDS] EXTERNAL, mean_expected[BANDS] EXTERNAL;
static float both, left_sum, expected_sum; /* for the similarity */

/* Is there a copy of the played sound in the microphone, and how late? The
 * coherence is steady for an echo and random for everything else. */
#define COPY_FIRST 10U /* 470 Hz to 3.4 kHz */
#define COPY_BINS 32U
#define COPY_STEP 2U
#define COPY_FORGET 0.06f
static float played_ring[GUARD_LAGS][2U * COPY_BINS] EXTERNAL;
static float played_power[COPY_BINS], mic_power[COPY_BINS];
static float played_scale[GUARD_LAGS][COPY_BINS] EXTERNAL;
static float steady[GUARD_LAGS][2U * COPY_BINS] FAST;
static float path; /* 1: there is an echo path, 0: for example headphones */
static float removed_mean;
static uint32_t talking; /* blocks until the guard may learn upwards again */

void echo_guard_init(void)
{
  memset(history, 0, sizeof history);
  memset(held, 0, sizeof held);
  memset(copied, 0, sizeof copied);
  memset(mean_left, 0, sizeof mean_left);
  memset(mean_expected, 0, sizeof mean_expected);
  for (uint32_t b = 0; b < BANDS; b++)
  {
    quiet[b] = 1.0f; /* falls to the real value at once */
    for (uint32_t d = 0; d < GUARD_LAGS; d++)
    {
      /* Assume a loud echo first. That is corrected downwards quickly. */
      weight[b][d] = (d < 4U) ? 0.25f : 0.0f;
    }
  }
  newest = 0;
  both = left_sum = expected_sum = 0.0f;
  memset(played_ring, 0, sizeof played_ring);
  memset(played_scale, 0, sizeof played_scale);
  memset(last_share, 0, sizeof last_share);
  memset(played_power, 0, sizeof played_power);
  memset(mic_power, 0, sizeof mic_power);
  memset(steady, 0, sizeof steady);
  path = 1.0f; /* careful until the opposite is known */
  removed_mean = 1.0f;
  talking = 0;
}

static float band_size(const float *s, uint32_t b)
{
  float sum = 0.0f;
  for (uint32_t k = edge[b]; k < edge[b + 1U]; k++)
  {
    sum += s[2U * k] * s[2U * k] + s[2U * k + 1U] * s[2U * k + 1U];
  }
  return sum;
}

/* Coherence between the microphone and the sound played d blocks earlier, averaged over the
 * bins. Unrelated sounds stay below 0.12, an echo reaches 0.2 to 0.4. */
static float find_copy(const float *played, const float *mic, int32_t *delay)
{
  float now[2U * COPY_BINS], mic_scale[COPY_BINS], clear[GUARD_LAGS], best = 0.0f;
  for (uint32_t k = 0; k < COPY_BINS; k++)
  {
    const float *x = &played[2U * (COPY_STEP * k + COPY_FIRST)];
    const float *m = &mic[2U * (COPY_STEP * k + COPY_FIRST)];
    played_ring[newest][2U * k] = x[0];
    played_ring[newest][2U * k + 1U] = x[1];
    played_power[k] += COPY_FORGET * (x[0] * x[0] + x[1] * x[1] - played_power[k]);
    played_scale[newest][k] = 1.0f / (played_power[k] + 1e-7f);
    now[2U * k] = m[0];
    now[2U * k + 1U] = m[1];
    mic_power[k] += COPY_FORGET * (m[0] * m[0] + m[1] * m[1] - mic_power[k]);
    mic_scale[k] = 1.0f / (mic_power[k] + 1e-9f);
  }
  for (uint32_t d = 0; d < GUARD_LAGS; d++)
  {
    const uint32_t at = (newest + d) % GUARD_LAGS;
    const float *x = played_ring[at], *scale = played_scale[at];
    float *c = steady[d], sum = 0.0f;
    for (uint32_t k = 0; k < COPY_BINS; k++, x += 2, c += 2)
    {
      const float mr = now[2U * k], mi = now[2U * k + 1U];
      const float re = c[0] + COPY_FORGET * (mr * x[0] + mi * x[1] - c[0]);
      const float im = c[1] + COPY_FORGET * (mi * x[0] - mr * x[1] - c[1]);
      c[0] = re;
      c[1] = im;
      sum += (re * re + im * im) * scale[k] * mic_scale[k];
    }
    clear[d] = sum * (1.0f / (float)COPY_BINS);
    best = fmaxf(best, clear[d]);
  }
  *delay = -1;
  for (uint32_t d = 0; (d < GUARD_LAGS) && (*delay < 0) && (best > 0.15f); d++)
  {
    *delay = (clear[d] > 0.6f * best) ? (int32_t)d : -1;
  }
  return best;
}

void echo_guard_copy(const float *copy)
{
  for (uint32_t b = 0; b < BANDS; b++)
  {
    copied[b] = sqrtf(band_size(copy, b));
  }
}

guard_result_t echo_guard_run(const float *played, const float *left0, const float *left1,
                              float removed, bool hurry, float *share)
{
  float size[BANDS], expected[BANDS], distortion[BANDS], norm[BANDS];
  guard_result_t r = {.delay = -1};
  float ab = 0.0f, aa = 0.0f, bb = 0.0f;
  newest = (newest + GUARD_LAGS - 1U) % GUARD_LAGS;
  for (uint32_t b = 0; b < BANDS; b++)
  {
    history[b][newest] = history[b][newest + GUARD_LAGS] = sqrtf(band_size(played, b));
    const float now = sqrtf(0.5f * (band_size(left0, b) + band_size(left1, b)));
    quiet[b] = (now < quiet[b]) ? now : fminf(quiet[b] * 1.002f + 1e-7f, now);
    size[b] = fmaxf(now - 2.0f * quiet[b], 0.0f);
    float sum = 0.0f, square = 1e-6f;
    const float *x = &history[b][newest], *w = weight[b];
    for (uint32_t d = 0; d < GUARD_LAGS; d++)
    {
      sum += w[d] * x[d];
      square += x[d] * x[d];
    }
    norm[b] = square;
    expected[b] = sum;
    /* A loudspeaker that distorts adds sound that the filter cannot know */
    distortion[b] = DISTORTED * copied[b];
    if ((b >= SPEECH_FROM) && (b < SPEECH_TO))
    {
      const float scale = 1.0f / (quiet[b] + 1e-6f); /* every band counts */
      float p = fminf(size[b] * scale, 100.0f), q = fminf(sum * scale, 100.0f);
      mean_left[b] += SLOW * (p - mean_left[b]);
      mean_expected[b] += SLOW * (q - mean_expected[b]);
      p -= mean_left[b]; /* only the changes: any two sounds are loud at times */
      q -= mean_expected[b];
      ab += p * q;
      aa += p * p;
      bb += q * q;
    }
  }
  static float copy; /* the last result stays valid for a few blocks */
  if (!hurry)
  {
    copy = find_copy(played, left0, &r.delay);
  }
  const float copy_found = fmaxf(0.0f, fminf((copy - 0.15f) * 12.0f, 1.0f));
  /* What is left is mostly echo: the filter does not work */
  const float failing = fmaxf(0.0f, fminf((copy - 0.16f) * 12.0f, 1.0f));
  if (history[SPEECH_FROM][newest] + history[SPEECH_TO][newest] > 0.01f)
  {
    removed_mean += 0.05f * (fminf(removed, 10.0f) - removed_mean);
    path = fmaxf(0.985f * path, fmaxf(copy_found, fminf(2.0f * (removed_mean - 1.2f), 1.0f)));
  }
  both += 0.05f * (ab - both);
  left_sum += 0.05f * (aa - left_sum);
  expected_sum += 0.05f * (bb - expected_sum);
  const float alike = both / sqrtf(left_sum * expected_sum + 1e-9f);
  /* Echo that got louder follows the expected pattern; a talker does not */
  const float trust = fmaxf(0.0f, fmaxf((alike - 0.5f) * 2.0f, failing));
  /* Much louder than expected, and no copy of the played sound: somebody talks */
  uint32_t louder = 0, loud = 0;
  for (uint32_t b = SPEECH_FROM; b < SPEECH_TO; b++)
  {
    const bool on = size[b] > 2.0f * quiet[b];
    loud += on;
    louder += on && (size[b] > 4.0f * fmaxf(fmaxf(expected[b], distortion[b]), held[b]));
  }
  if ((loud >= 3U) && (2U * louder >= loud) && (failing < 0.3f))
  {
    talking = 20U;
  }
  talking -= (talking > 0U);
  const float up = (talking > 0U) ? 0.0f : path * UP + 0.25f * trust * trust;

  uint32_t active = 0, echo_like = 0;
  for (uint32_t b = 0; b < BANDS; b++)
  {
    const float *x = &history[b][newest];
    float *w = weight[b];
    const float miss = size[b] - expected[b];
    const float step = ((miss > 0.0f) ? up : 0.3f) * miss / norm[b];
    const float keep = (path < 0.3f) ? 0.97f : 1.0f; /* no echo: forget it */
    if ((norm[b] > 1e-4f) || (keep < 1.0f))
    {
      for (uint32_t d = 0; d < GUARD_LAGS; d++)
      {
        w[d] = keep * fmaxf(w[d] + step * x[d], 0.0f);
      }
    }
    held[b] = fmaxf(fmaxf(expected[b], distortion[b]), 0.75f * held[b]);
    const float ratio = OVER * held[b] / (size[b] + quiet[b] + 1e-9f);
    expected[b] = 0.4f * ratio * ratio;
    if ((b >= SPEECH_FROM) && (b < SPEECH_TO) && (size[b] > 2.0f * quiet[b]))
    {
      active++;
      echo_like += (ratio >= 1.0f);
    }
  }
  r.only_echo = (active > 0U) && (4U * echo_like >= 3U * active);
  r.useless = (copy > 0.2f) && (removed_mean < 3.0f);
  r.much_left = r.only_echo && (copy > 0.18f) && (removed < 4.0f) && (active >= 5U);

  for (uint32_t b = 0; b < BANDS; b++)
  {
    /* mic_enhance works on blocks that overlap: the stronger echo of two counts */
    const float now = r.only_echo ? fmaxf(expected[b], 4.0f) : expected[b];
    const float s = fmaxf(now, last_share[b]);
    last_share[b] = now;
    for (uint32_t k = edge[b]; k < edge[b + 1U]; k++)
    {
      share[k] = s;
    }
  }
  share[0] = 0.0f;

  return r;
}
