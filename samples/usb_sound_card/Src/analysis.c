#include "analysis.h"

#include <math.h>

#include "stm32f7xx.h"
#include "arm_math.h"

#define N ANALYSIS_FRAMES
#define FALL_DB_PER_FRAME 1.5f

static float window[N] __attribute__((section(".sdram")));
static float time_buf[N] __attribute__((section(".sram")));
static float freq_buf[N] __attribute__((section(".sram")));
static float power[N / 2U] __attribute__((section(".sram")));

static arm_rfft_fast_instance_f32 fft;
static uint16_t first_bin[SPECTRUM_BARS];
static uint16_t last_bin[SPECTRUM_BARS];

static float bar_edge_hz(uint32_t bar)
{
  return SPECTRUM_FMIN_HZ *
         powf(SPECTRUM_FMAX_HZ / SPECTRUM_FMIN_HZ, (float)bar / (float)SPECTRUM_BARS);
}

void analysis_init(analysis_result_t *result)
{
  arm_rfft_fast_init_f32(&fft, N);
  for (uint32_t n = 0; n < N; n++)
  {
    window[n] = 0.5f - 0.5f * cosf(2.0f * PI * (float)n / (float)N);
  }
  const float hz_per_bin = SAMPLE_RATE_HZ / (float)N;
  for (uint32_t b = 0; b < SPECTRUM_BARS; b++)
  {
    float lo = bar_edge_hz(b) / hz_per_bin;
    float hi = bar_edge_hz(b + 1U) / hz_per_bin;
    uint32_t first = (uint32_t)ceilf(lo);
    uint32_t last = (uint32_t)ceilf(hi) - 1U;
    if (last < first) /* band narrower than one bin: use the nearest bin */
    {
      first = last = (uint32_t)lroundf(sqrtf(lo * hi));
    }
    result->smooth_db[b] = SPECTRUM_FLOOR_DB;
    first_bin[b] = (uint16_t)first;
    last_bin[b] = (uint16_t)last;
  }
}

/* power[k] = max(power[k], squared amplitude of channel `ch` at bin k), full scale = 1 */
static void add_channel(const int16_t *pcm, uint32_t ch)
{
  for (uint32_t n = 0; n < N; n++)
  {
    time_buf[n] = (float)pcm[2U * n + ch] * (1.0f / 32768.0f) * window[n];
  }
  arm_rfft_fast_f32(&fft, time_buf, freq_buf, 0); /* overwrites time_buf */

  /* Sine amplitude = 2 |X[k]| / sum(window), and the periodic Hann window sums to N/2.
     Bin 0 is skipped: the output stores DC and Nyquist there. */
  const float scale = (4.0f / (float)N) * (4.0f / (float)N);
  for (uint32_t k = 1; k < N / 2U; k++)
  {
    float re = freq_buf[2U * k];
    float im = freq_buf[2U * k + 1U];
    float p = scale * (re * re + im * im);
    if (p > power[k])
    {
      power[k] = p;
    }
  }
}

static float mono(const int16_t *pcm, uint32_t n)
{
  return ((float)pcm[2U * n] + (float)pcm[2U * n + 1U]) * (0.5f / 32768.0f);
}

void analysis_run(const int16_t *pcm, analysis_result_t *result)
{
  for (uint32_t k = 0; k < N / 2U; k++)
  {
    power[k] = 0.0f;
  }
  add_channel(pcm, 0);
  add_channel(pcm, 1);

  for (uint32_t b = 0; b < SPECTRUM_BARS; b++)
  {
    float p = 1e-10f; /* -100 dB floor */
    for (uint32_t k = first_bin[b]; k <= last_bin[b]; k++)
    {
      p = fmaxf(p, power[k]);
    }
    float db = 10.0f * log10f(p);
    result->bar_db[b] = db;
    result->smooth_db[b] = fmaxf(db, fmaxf(result->smooth_db[b] - FALL_DB_PER_FRAME,
                                           SPECTRUM_FLOOR_DB));
  }

  /* Start at a rising zero crossing, like an oscilloscope trigger, so the trace
     stands still for a steady tone. */
  uint32_t start = N - WAVE_POINTS;
  for (uint32_t n = N - WAVE_POINTS; n > N - WAVE_POINTS - 2400U; n--)
  {
    if ((mono(pcm, n - 1U) < 0.0f) && (mono(pcm, n) >= 0.0f))
    {
      start = n;
      break;
    }
  }
  for (uint32_t i = 0; i < WAVE_POINTS; i++)
  {
    result->wave[i] = mono(pcm, start + i);
  }
}
