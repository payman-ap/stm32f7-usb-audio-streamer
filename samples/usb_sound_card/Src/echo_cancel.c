#include "echo_cancel.h"

#include <math.h>
#include <string.h>

#include "fast_math.h"
#include "real_fft.h"

#define N 1024U
#define MICS 2U

/* Large arrays go to SRAM on the board; the variances fit in DTCM. */
#ifdef _MSC_VER
#define BIG
#else
#define BIG __attribute__((section(".sram")))
#endif

/* The filter is split into partitions of one block each. High frequencies fade faster in
 * a room and get fewer partitions, which saves almost half of the work. */
#define LOW_BINS 171U /* bins 0 to 170: up to 8 kHz */
#define LOW_PARTS 12U
#define HIGH_BINS (ECHO_BINS - LOW_BINS)
#define HIGH_PARTS 4U
#define CELLS (LOW_BINS * LOW_PARTS + HIGH_BINS * HIGH_PARTS)

#define FORGET 0.998f        /* per block: how steady the room is assumed to be */
#define START_VARIANCE 0.03f /* of the first partition; larger values learn more slowly */
#define START_FADE 0.6f      /* per partition */
#define NEAR_SMOOTH 0.7f
#define TAIL_DECAY 0.61f     /* energy per block of the echo beyond the filter: 0.3 s to -60 dB */
#define SILENCE 1e-10f       /* mean square of the played signal */
#define ACTIVE_BLOCKS 24U    /* the echo and its tail are over after this many silent blocks */

typedef struct
{
  float re, im;
} cplx;

typedef struct
{
  uint32_t first_bin, bins, parts, start; /* start: first cell in the arrays */
} band_t;
static const band_t bands[2] = {{0, LOW_BINS, LOW_PARTS, 0},
                                {LOW_BINS, HIGH_BINS, HIGH_PARTS, LOW_BINS * LOW_PARTS}};

/* All partitions of one bin are next to each other, and both microphones are handled in
 * one pass: the data cache is only 4 KB, so the order of access decides the speed. */
static cplx x_spec[CELLS] BIG;       /* played signal, newest block at slot newest[band] */
static cplx filter[MICS][CELLS] BIG; /* by age: partition 0 first */
static float variance[MICS][CELLS];  /* uncertainty of each filter value */
static uint32_t newest[2];

static float x_time[N] BIG;
static float work[N] BIG;
static float spec[MICS][N] BIG;
static float near_power[MICS][ECHO_BINS] BIG; /* everything that is not echo */
static float uncertain[MICS][ECHO_BINS];
static cplx ahead[MICS][ECHO_BINS] BIG; /* prediction for the next block, without its newest part */
static float left_over[ECHO_BINS] BIG;
static float tail[ECHO_BINS] BIG;

static uint32_t silent_blocks, constrain;
static float mic_energy, out_energy;
echo_stats_t echo_stats;

void echo_cancel_init(void)
{
  memset(x_spec, 0, sizeof x_spec);
  memset(filter, 0, sizeof filter);
  memset(x_time, 0, sizeof x_time);
  memset(near_power, 0, sizeof near_power);
  memset(ahead, 0, sizeof ahead);
  memset(uncertain, 0, sizeof uncertain);
  memset(tail, 0, sizeof tail);
  memset(left_over, 0, sizeof left_over);
  for (uint32_t m = 0; m < MICS; m++)
  {
    for (uint32_t b = 0; b < 2U; b++)
    {
      float v = START_VARIANCE;
      for (uint32_t p = 0; p < bands[b].parts; p++, v *= START_FADE)
      {
        for (uint32_t k = 0; k < bands[b].bins; k++)
        {
          variance[m][bands[b].start + k * bands[b].parts + p] = v;
        }
      }
    }
  }
  newest[0] = newest[1] = 0;
  silent_blocks = ACTIVE_BLOCKS;
  constrain = 0;
  mic_energy = out_energy = 0.0f;
  memset(&echo_stats, 0, sizeof echo_stats);
}

static void add_played(const float *played)
{
  memcpy(x_time, &x_time[ECHO_BLOCK], ECHO_BLOCK * sizeof x_time[0]);
  memcpy(&x_time[ECHO_BLOCK], played, ECHO_BLOCK * sizeof x_time[0]);
  memcpy(work, x_time, sizeof work);
  real_fft_forward(work, spec[0]);
  spec[0][0] = 0.0f; /* DC, and Nyquist in the imaginary part, are not used */
  spec[0][1] = 0.0f;
  for (uint32_t b = 0; b < 2U; b++)
  {
    const cplx *from = (const cplx *)spec[0] + bands[b].first_bin;
    newest[b] = (newest[b] + bands[b].parts - 1U) % bands[b].parts;
    for (uint32_t k = 0; k < bands[b].bins; k++)
    {
      x_spec[bands[b].start + k * bands[b].parts + newest[b]] = from[k];
    }
  }
}

/* spec = predicted echo; uncertain = expected power of its error. adapt() has already
 * summed all partitions but the first in ahead, so only the new block is added here. */
static void predict(void)
{
  for (uint32_t b = 0; b < 2U; b++)
  {
    const uint32_t parts = bands[b].parts;
    const cplx *x = &x_spec[bands[b].start + newest[b]];
    uint32_t cell = bands[b].start;
    for (uint32_t bin = bands[b].first_bin; bin < bands[b].first_bin + bands[b].bins; bin++)
    {
      const float xr = x->re, xi = x->im, half_power = 0.5f * (xr * xr + xi * xi);
      for (uint32_t m = 0; m < MICS; m++)
      {
        const cplx h = filter[m][cell];
        spec[m][2U * bin] = ahead[m][bin].re + xr * h.re - xi * h.im;
        spec[m][2U * bin + 1U] = ahead[m][bin].im + xr * h.im + xi * h.re;
        uncertain[m][bin] += half_power * variance[m][cell];
      }
      x += parts;
      cell += parts;
    }
  }
}

/* One step of the Kalman filter for one value; e: error spectrum times the step size */
static inline void update(cplx *h, float *v, float xr, float xi, float power, float er, float ei)
{
  const float keep = FORGET * FORGET;
  const float hr = h->re + *v * (xr * er + xi * ei);
  const float hi = h->im + *v * (xr * ei - xi * er);
  h->re = hr;
  h->im = hi;
  *v = keep * *v * (1.0f - *v * power) + (1.0f - keep) * (hr * hr + hi * hi);
}

static float step_size(uint32_t m, uint32_t bin)
{
  const float *e = &spec[m][2U * bin];
  float *n = &near_power[m][bin];
  *n = NEAR_SMOOTH * *n + (1.0f - NEAR_SMOOTH) * (e[0] * e[0] + e[1] * e[1]);
  return 1.0f / (uncertain[m][bin] + *n + 1e-9f);
}

/* Kalman update of the filters with the error spectra in spec. In the next block every
 * partition meets the played block that is now one partition younger. Adding that up here,
 * while the values are in registers, saves a second pass through the memory. */
static void adapt(void)
{
  for (uint32_t b = 0; b < 2U; b++)
  {
    const uint32_t parts = bands[b].parts, first_run = parts - newest[b];
    const cplx *x = &x_spec[bands[b].start];
    cplx *h0 = &filter[0][bands[b].start], *h1 = &filter[1][bands[b].start];
    float *v0 = &variance[0][bands[b].start], *v1 = &variance[1][bands[b].start];
    for (uint32_t bin = bands[b].first_bin; bin < bands[b].first_bin + bands[b].bins; bin++)
    {
      const float s0 = step_size(0, bin), s1 = step_size(1, bin);
      const float er0 = s0 * spec[0][2U * bin], ei0 = s0 * spec[0][2U * bin + 1U];
      const float er1 = s1 * spec[1][2U * bin], ei1 = s1 * spec[1][2U * bin + 1U];
      /* mean of both microphones */
      left_over[bin] = 0.5f * (uncertain[0][bin] + uncertain[1][bin]);

      float re0 = 0.0f, im0 = 0.0f, u0 = 0.0f, re1 = 0.0f, im1 = 0.0f, u1 = 0.0f;
      float younger_re = 0.0f, younger_im = 0.0f, younger_power = 0.0f;
      const cplx *now = x + newest[b];
      for (uint32_t p = 0; p < parts; p++, now++, h0++, h1++, v0++, v1++)
      {
        if (p == first_run)
        {
          now = x; /* the slots are a ring */
        }
        const float xr = now->re, xi = now->im;
        const float half_power = 0.5f * (xr * xr + xi * xi);
        update(h0, v0, xr, xi, s0 * half_power, er0, ei0);
        re0 += younger_re * h0->re - younger_im * h0->im;
        im0 += younger_re * h0->im + younger_im * h0->re;
        u0 += younger_power * *v0;
        update(h1, v1, xr, xi, s1 * half_power, er1, ei1);
        re1 += younger_re * h1->re - younger_im * h1->im;
        im1 += younger_re * h1->im + younger_im * h1->re;
        u1 += younger_power * *v1;
        younger_re = xr;
        younger_im = xi;
        younger_power = half_power;
      }
      x += parts;
      ahead[0][bin] = (cplx){re0, im0};
      ahead[1][bin] = (cplx){re1, im1};
      uncertain[0][bin] = u0;
      uncertain[1][bin] = u1;
    }
  }
}

/* A partition must describe only 512 samples, otherwise the block convolution wraps
 * around. One partition of one microphone is corrected per block, in turn. */
static void constrain_one(void)
{
  const uint32_t m = constrain % MICS, p = constrain / MICS;
  constrain = (constrain + 1U) % (MICS * LOW_PARTS);
  cplx *h = (cplx *)spec[0];
  memset(spec[0], 0, sizeof spec[0]);
  for (uint32_t b = 0; b < 2U; b++)
  {
    for (uint32_t k = 0; (p < bands[b].parts) && (k < bands[b].bins); k++)
    {
      h[bands[b].first_bin + k] = filter[m][bands[b].start + k * bands[b].parts + p];
    }
  }
  real_fft_inverse(spec[0], work);
  memset(&work[ECHO_BLOCK], 0, ECHO_BLOCK * sizeof work[0]);
  real_fft_forward(work, spec[0]);
  spec[0][0] = 0.0f;
  spec[0][1] = 0.0f;
  for (uint32_t b = 0; b < 2U; b++)
  {
    for (uint32_t k = 0; (p < bands[b].parts) && (k < bands[b].bins); k++)
    {
      filter[m][bands[b].start + k * bands[b].parts + p] = h[bands[b].first_bin + k];
    }
  }
}

/* Echo later than the filter: continues from its last partition and fades away */
static void add_tail(void)
{
  for (uint32_t b = 0; b < 2U; b++)
  {
    const uint32_t parts = bands[b].parts;
    const cplx *x = &x_spec[bands[b].start + (newest[b] + parts - 1U) % parts];
    const cplx *h = &filter[0][bands[b].start + parts - 1U];
    for (uint32_t k = 0; k < bands[b].bins; k++, x += parts, h += parts)
    {
      const uint32_t bin = bands[b].first_bin + k;
      const float power =
          0.5f * (x->re * x->re + x->im * x->im) * (h->re * h->re + h->im * h->im);
      left_over[bin] += tail[bin];
      tail[bin] = TAIL_DECAY * (tail[bin] + power);
    }
  }
}

const float *echo_cancel_run(const float *played, int16_t *mic)
{
  float energy = 0.0f;
  for (uint32_t n = 0; n < ECHO_BLOCK; n++)
  {
    energy += played[n] * played[n];
  }
  silent_blocks = (energy > SILENCE * (float)ECHO_BLOCK) ? 0U : silent_blocks + 1U;
  if (silent_blocks >= ACTIVE_BLOCKS)
  {
    silent_blocks = ACTIVE_BLOCKS;
    if (echo_stats.active)
    {
      echo_stats.active = false;
      memset(x_spec, 0, sizeof x_spec);
      memset(x_time, 0, sizeof x_time);
      memset(ahead, 0, sizeof ahead);
      memset(uncertain, 0, sizeof uncertain);
      memset(tail, 0, sizeof tail);
    }
    return NULL;
  }
  echo_stats.active = true;

  constrain_one(); /* before adapt(), which prepares the next prediction */
  add_played(played);
  predict();
  float in_sum = 0.0f, out_sum = 0.0f;
  for (uint32_t m = 0; m < MICS; m++)
  {
    real_fft_inverse(spec[m], work);
    float before = 0.0f, after = 0.0f;
    for (uint32_t n = 0; n < ECHO_BLOCK; n++)
    {
      const float y = (float)mic[2U * n + m] * (1.0f / 32768.0f);
      const float e = y - work[ECHO_BLOCK + n];
      before += y * y;
      after += e * e;
      work[ECHO_BLOCK + n] = e;
    }
    /* A wrong filter, for example after the loudspeaker was moved, can add sound. Then
       the microphone is used as it is, until the filter has learned the new path. */
    if (after < 1.5f * before)
    {
      for (uint32_t n = 0; n < ECHO_BLOCK; n++)
      {
        const float e = work[ECHO_BLOCK + n] * 32768.0f;
        mic[2U * n + m] = (int16_t)fast_round(fmaxf(-32768.0f, fminf(32767.0f, e)));
      }
    }
    in_sum += before;
    out_sum += (after < 1.5f * before) ? after : before;
    memset(work, 0, ECHO_BLOCK * sizeof work[0]);
    real_fft_forward(work, spec[m]);
    spec[m][0] = 0.0f;
    spec[m][1] = 0.0f;
  }
  adapt();
  add_tail();

  mic_energy += 0.05f * (in_sum - mic_energy);
  out_energy += 0.05f * (out_sum - out_energy);
  echo_stats.reduction_db = fast_power_db((mic_energy + 1e-9f) / (out_energy + 1e-9f));
  return left_over;
}
