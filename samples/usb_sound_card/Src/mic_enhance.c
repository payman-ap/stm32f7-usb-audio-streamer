#include "mic_enhance.h"

#include <math.h>
#include <string.h>

#include "fast_math.h"
#include "real_fft.h"

#define N 1024U
#define BINS (N / 2U) /* bin 0 (DC) is always zeroed; Nyquist is dropped */
#define FS 48000.0f
#define TWO_PI 6.28318531f

/* Large arrays go to SRAM on the board. */
#ifdef _MSC_VER
#define BIG
#define EXTERNAL
#else
#define BIG __attribute__((section(".sram")))
#define EXTERNAL __attribute__((section(".sdram"))) /* slower, for the voice effects */
#endif

#define MAX_DELAY 12        /* samples: microphones up to 8.5 cm apart */
#define DELAY_STEPS (4 * MAX_DELAY + 1) /* half-sample steps */
#define PHAT_FIRST 7U       /* 330 Hz */
#define PHAT_LAST 128U      /* 6 kHz */
#define SPEECH_FIRST 7U
#define SPEECH_LAST 85U     /* 4 kHz */

#define FOCUS_FIRST 11U     /* 515 Hz: below, the phase says little about direction */
#define FOCUS_WIDTH 0.8f    /* samples of delay */
#define ECHO_FLOOR 1e-5f    /* -50 dB */
#define XI_MIN 0.00316f     /* -25 dB */
#define NOISE_START_BLOCKS 20U
#define AGC_TARGET_DB (-22.0f)
#define AGC_MAX_DB 30.0f
#define LIMIT 0.891f        /* -1 dBFS */

typedef struct
{
  float re, im;
} cplx;

static float window[N] BIG;
static float history[2][N] BIG;
static float work[N] BIG;
static float spec[2][N] BIG; /* re, im pairs */
static float out_spec[N] BIG;
static float overlap[MIC_HOP] BIG;
static float block[MIC_HOP] BIG;

static cplx s12[BINS] BIG;   /* smoothed cross spectrum */
static float s11[BINS] BIG;
static float s22[BINS] BIG;
static cplx phat[BINS] BIG;  /* smoothed cross spectrum, phase only */
static float noise[BINS] BIG;
static float echo_before[BINS] BIG; /* echo in the previous block */
static float presence[BINS] BIG;
static float prev_clean[BINS] BIG; /* gain^2 * |Y|^2 of the previous block */

#define PITCH_LINE 2048U /* power of two */
#define PITCH_SPAN 1200.0f /* 25 ms */
static float pitch_line[PITCH_LINE] EXTERNAL;
static uint32_t pitch_pos;
static float pitch_phase;
static float radio_state[2][2]; /* high-pass, low-pass */

static float hp_b[3], hp_a[2], hp_state[2][2];
static uint32_t blocks;
static cplx steer[DELAY_STEPS][2]; /* exp(-j w tau) at the first bin, and per bin */
static float focus_low; /* 0..1: how much of the last block came from the talker */
static float level_db, block_db, agc_db, limiter_env;
mic_stats_t mic_stats;

void mic_enhance_init(void)
{
  for (uint32_t n = 0; n < N; n++)
  {
    window[n] = sinf(0.5f * TWO_PI * (float)n / (float)N); /* square root of periodic Hann */
  }
  memset(history, 0, sizeof history);
  memset(overlap, 0, sizeof overlap);
  memset(s12, 0, sizeof s12);
  memset(s11, 0, sizeof s11);
  memset(s22, 0, sizeof s22);
  memset(phat, 0, sizeof phat);
  memset(noise, 0, sizeof noise);
  memset(echo_before, 0, sizeof echo_before);
  memset(presence, 0, sizeof presence);
  memset(prev_clean, 0, sizeof prev_clean);
  memset(hp_state, 0, sizeof hp_state);
  memset(pitch_line, 0, sizeof pitch_line);
  memset(radio_state, 0, sizeof radio_state);
  pitch_phase = 0.0f;
  memset(&mic_stats, 0, sizeof mic_stats);
  blocks = 0;
  focus_low = 1.0f;
  level_db = -45.0f;
  block_db = -100.0f;
  agc_db = 12.0f;
  limiter_env = 0.0f;

  for (uint32_t i = 0; i < DELAY_STEPS; i++)
  {
    const float w1 = TWO_PI * (0.5f * (float)i - (float)MAX_DELAY) / (float)N;
    steer[i][0] = (cplx){cosf(w1 * (float)PHAT_FIRST), -sinf(w1 * (float)PHAT_FIRST)};
    steer[i][1] = (cplx){cosf(w1), -sinf(w1)};
  }

  /* Second-order Butterworth high-pass at 100 Hz (bilinear transform) */
  const float k = tanf(0.5f * TWO_PI * 100.0f / FS);
  const float d = 1.0f / (1.0f + 1.41421356f * k + k * k);
  hp_b[0] = d;
  hp_b[1] = -2.0f * d;
  hp_b[2] = d;
  hp_a[0] = 2.0f * (k * k - 1.0f) * d;
  hp_a[1] = (1.0f - 1.41421356f * k + k * k) * d;
}

/* Exponential integral E1(x), x > 0 (Abramowitz and Stegun 5.1.53 and 5.1.56) */
static float expint(float x)
{
  if (x < 1.0f)
  {
    return -fast_log(x) - 0.57721566f +
           x * (0.99999193f +
                x * (-0.24991055f +
                     x * (0.05519968f + x * (-0.00976004f + x * 0.00107857f))));
  }
  float num = x * (x * (x * (x + 8.5733287401f) + 18.0590169730f) + 8.6347608925f) +
              0.2677737343f;
  float den = x * (x * (x * (x + 9.5733223454f) + 25.6329561486f) + 21.0996530827f) +
              3.9584969228f;
  return fast_exp(-x) / x * num / den;
}

static void load_input(const int16_t *in)
{
  for (uint32_t m = 0; m < 2U; m++)
  {
    memmove(history[m], &history[m][MIC_HOP], (N - MIC_HOP) * sizeof(float));
    float z0 = hp_state[m][0], z1 = hp_state[m][1];
    for (uint32_t n = 0; n < MIC_HOP; n++)
    {
      float x = (float)in[2U * n + m] * (1.0f / 32768.0f);
      float y = hp_b[0] * x + z0;
      z0 = hp_b[1] * x - hp_a[0] * y + z1;
      z1 = hp_b[2] * x - hp_a[1] * y;
      history[m][N - MIC_HOP + n] = y;
    }
    hp_state[m][0] = z0;
    hp_state[m][1] = z1;
  }
}

/* The delay whose phase slope best matches the cross spectrum. *peak is 1 for one clean
 * source and near 0 for unrelated noise. */
static float find_delay(float *peak)
{
  float score[DELAY_STEPS];
  float weight = 1e-9f;
  for (uint32_t k = PHAT_FIRST; k <= PHAT_LAST; k++)
  {
    weight += sqrtf(phat[k].re * phat[k].re + phat[k].im * phat[k].im);
  }
  uint32_t best = 0;
  for (uint32_t i = 0; i < DELAY_STEPS; i++)
  {
    /* c, s = exp(-j w tau), stepped from bin to bin by one rotation */
    const float cr = steer[i][1].re, sr = steer[i][1].im;
    float c = steer[i][0].re, s = steer[i][0].im;
    float sum = 0.0f;
    for (uint32_t k = PHAT_FIRST; k <= PHAT_LAST; k++)
    {
      sum += phat[k].re * c - phat[k].im * s;
      float t = c * cr - s * sr;
      s = c * sr + s * cr;
      c = t;
    }
    score[i] = sum;
    if (sum > score[best])
    {
      best = i;
    }
  }
  *peak = score[best] / weight;
  float offset = 0.0f;
  if ((best > 0U) && (best < DELAY_STEPS - 1U)) /* parabola through three points */
  {
    float l = score[best - 1U], m = score[best], r = score[best + 1U];
    float q = l - 2.0f * m + r;
    offset = (q < 0.0f) ? 0.5f * (l - r) / q : 0.0f;
  }
  return 0.5f * ((float)best + offset) - (float)MAX_DELAY;
}

/* Pitch change with two moving read positions in a delay line. Each fades out before it
 * jumps back, while the other is at full level. */
static void change_pitch(float *x, float ratio)
{
  for (uint32_t n = 0; n < MIC_HOP; n++)
  {
    pitch_line[pitch_pos % PITCH_LINE] = x[n];
    pitch_phase += (1.0f - ratio) / PITCH_SPAN;
    pitch_phase -= floorf(pitch_phase);
    float sum = 0.0f;
    for (uint32_t head = 0; head < 2U; head++)
    {
      float p = pitch_phase + 0.5f * (float)head;
      p -= floorf(p);
      const float delay = 1.0f + p * PITCH_SPAN;
      const uint32_t whole = (uint32_t)delay;
      const float part = delay - (float)whole;
      const float a = pitch_line[(pitch_pos - whole) % PITCH_LINE];
      const float b = pitch_line[(pitch_pos - whole - 1U) % PITCH_LINE];
      const float fade = 1.0f - fabsf(2.0f * p - 1.0f);
      sum += fade * (a + part * (b - a));
    }
    x[n] = sum;
    pitch_pos++;
  }
}

/* Second-order Butterworth section; tan = tan(pi f / fs) */
static float butterworth(float x, float tan, bool high, float *z)
{
  const float d = 1.0f / (1.0f + 1.41421356f * tan + tan * tan);
  const float b0 = high ? d : tan * tan * d;
  const float b1 = high ? -2.0f * b0 : 2.0f * b0;
  const float y = b0 * x + z[0];
  z[0] = b1 * x - 2.0f * (tan * tan - 1.0f) * d * y + z[1];
  z[1] = b0 * x - (1.0f - 1.41421356f * tan + tan * tan) * d * y;
  return y;
}

static void radio(float *x)
{
  for (uint32_t n = 0; n < MIC_HOP; n++)
  {
    float y = butterworth(x[n], 0.0196375f, true, radio_state[0]); /* 300 Hz */
    y *= 60.0f;
    y = y / (1.0f + fabsf(y)); /* soft clipping, on purpose */
    x[n] = 0.1f * butterworth(y, 0.2261f, false, radio_state[1]); /* 3400 Hz */
  }
}

/* Gain for one bin from the power of noise and echo, before the lower limit */
static float reduction_gain(mic_method_t method, uint32_t k, float power, float unwanted)
{
  const float gamma = fminf(power / unwanted, 1000.0f);
  if (method == MIC_SUBTRACT)
  {
    /* Subtract more than the average noise when the signal is weak */
    const float alpha = fmaxf(1.0f, fminf(4.75f, 4.0f - 0.65f * fast_log(gamma + 1e-6f)));
    return sqrtf(fmaxf(1.0f - alpha / (gamma + 1e-6f), 0.0f));
  }
  float xi = 0.96f * prev_clean[k] / unwanted + 0.04f * fmaxf(gamma - 1.0f, 0.0f);
  xi = fmaxf(xi, XI_MIN);
  const float ratio = xi / (1.0f + xi);
  float gain = ratio;
  if (method != MIC_WIENER)
  {
    gain = fminf(ratio * fast_exp(0.5f * expint(fmaxf(ratio * gamma, 1e-6f))), 1.0f);
  }
  prev_clean[k] = gain * gain * power;
  return gain;
}

/* How much of the sound in one bin belongs to the talker, from both microphones.
 * ph = exp(j w delay) of the current direction. */
static float spatial_gain(uint32_t k, float ph_r, float ph_i)
{
  const float re = s12[k].re * ph_r + s12[k].im * ph_i;
  /* Shared part of the two microphones, after alignment: 1 = the same sound */
  const float shared = 2.0f * re / (s11[k] + s22[k] + 1e-16f);
  return sqrtf(fmaxf(fminf(shared, 1.0f), 0.1f));
}

/* 1 for sound from the talker's direction, towards 0 for other directions */
static float direction_gain(uint32_t k, float ph_r, float ph_i)
{
  const float re = s12[k].re * ph_r + s12[k].im * ph_i;
  const float im = s12[k].im * ph_r - s12[k].re * ph_i;
  const float off = fast_atan2(im, re) * (float)N / (TWO_PI * (float)k * FOCUS_WIDTH);
  return fast_exp(-0.5f * fminf(off * off, 40.0f));
}

void mic_enhance_run(const int16_t *in, int16_t *out, const mic_config_t *config,
                     const float *echo)
{
  const mic_method_t method = config->method;
  const float gain_min = fast_from_db(-config->reduction_db);
  load_input(in);
  for (uint32_t m = 0; m < 2U; m++)
  {
    for (uint32_t n = 0; n < N; n++)
    {
      work[n] = history[m][n] * window[n];
    }
    real_fft_forward(work, spec[m]);
  }

  /* 2. Cross spectra and direction */
  bool speaking = mic_stats.speech > 0.5f; /* from the previous block */
  if (method == MIC_FOCUS)
  {
    /* Only the loudest talker sets the direction, not someone quieter further away */
    speaking = speaking && (block_db > level_db - 5.0f);
  }
  for (uint32_t k = 1; k < BINS; k++)
  {
    const float ar = spec[0][2U * k], ai = spec[0][2U * k + 1U];
    const float br = spec[1][2U * k], bi = spec[1][2U * k + 1U];
    const float cr = ar * br + ai * bi, ci = ai * br - ar * bi; /* X1 * conj(X2) */
    s11[k] += 0.2f * (ar * ar + ai * ai - s11[k]);
    s22[k] += 0.2f * (br * br + bi * bi - s22[k]);
    s12[k].re += 0.2f * (cr - s12[k].re);
    s12[k].im += 0.2f * (ci - s12[k].im);
    if (speaking && (k >= PHAT_FIRST) && (k <= PHAT_LAST))
    {
      /* Bins where speech dominates carry the direction */
      const float g = presence[k] / (sqrtf(cr * cr + ci * ci) + 1e-20f);
      phat[k].re += 0.05f * (cr * g - phat[k].re);
      phat[k].im += 0.05f * (ci * g - phat[k].im);
    }
  }
  if (speaking)
  {
    float peak;
    float d = find_delay(&peak);
    if (peak > 0.5f)
    {
      mic_stats.delay_samples += 0.1f * (d - mic_stats.delay_samples);
    }
  }

  /* 3 to 5. Align, average, and apply the gain per bin */
  const float w = (method != MIC_OFF) ? TWO_PI * mic_stats.delay_samples / (float)N : 0.0f;
  const float rot_r = cosf(w), rot_i = sinf(w);
  float ph_r = 1.0f, ph_i = 0.0f; /* exp(+j w k): undoes the delay of microphone 2 */
  float speech_sum = 0.0f;
  float focus_sum = 0.0f, focus_weight = 1e-9f;
  out_spec[0] = 0.0f;
  out_spec[1] = 0.0f;
  for (uint32_t k = 1; k < BINS; k++)
  {
    float t = ph_r * rot_r - ph_i * rot_i;
    ph_i = ph_r * rot_i + ph_i * rot_r;
    ph_r = t;
    const float br = spec[1][2U * k], bi = spec[1][2U * k + 1U];
    const float yr = 0.5f * (spec[0][2U * k] + br * ph_r - bi * ph_i);
    const float yi = 0.5f * (spec[0][2U * k + 1U] + br * ph_i + bi * ph_r);
    const float power = yr * yr + yi * yi + 1e-16f;

    /* This block overlaps the previous one: take the stronger echo of the two */
    float echo_now = 0.0f;
    if (echo != NULL)
    {
      echo_now = fmaxf(echo[k], echo_before[k]);
      echo_before[k] = echo[k];
    }
    else
    {
      echo_before[k] = 0.0f;
    }

    /* Noise level: updated in proportion to the probability that speech is absent.
       The first blocks are assumed to be noise. */
    if (blocks < NOISE_START_BLOCKS)
    {
      noise[k] += (power - noise[k]) / (float)(blocks + 1U);
      presence[k] = 0.0f;
    }
    else
    {
      const float xi1 = 31.6228f; /* 15 dB, the level assumed when speech is present */
      const float unwanted = noise[k] + echo_now;
      float e = power / unwanted * (xi1 / (1.0f + xi1));
      float p = 1.0f / (1.0f + (1.0f + xi1) * fast_exp(-fminf(e, 50.0f)));
      presence[k] += 0.1f * (p - presence[k]);
      if (presence[k] > 0.99f)
      {
        p = fminf(p, 0.99f); /* prevents a permanent lock after a jump in noise */
      }
      /* Not learned from blocks where the echo is stronger than the noise */
      noise[k] += 0.15f * (1.0f - p) * (noise[k] / unwanted) * (power - noise[k]);
      if ((k >= SPEECH_FIRST) && (k <= SPEECH_LAST))
      {
        speech_sum += p;
      }
    }

    float gain = 1.0f;
    if (method >= MIC_SUBTRACT)
    {
      gain = reduction_gain(method, k, power, noise[k] + echo_now);
      if (method >= MIC_CLEAR)
      {
        gain *= spatial_gain(k, ph_r, ph_i);
      }
      if (method == MIC_FOCUS)
      {
        /* The low bins cannot tell directions apart, so they follow the others */
        float g = focus_low;
        if (k >= FOCUS_FIRST)
        {
          g = direction_gain(k, ph_r, ph_i);
          if (k <= SPEECH_LAST)
          {
            const float weight = gain * sqrtf(power); /* noise counts little */
            focus_sum += weight * g;
            focus_weight += weight;
          }
        }
        gain *= g;
      }
    }
    else if (echo_now > 0.0f)
    {
      gain = sqrtf(fmaxf(1.0f - echo_now / power, 0.0f));
    }
    /* Noise is lowered to a floor that still sounds natural, echo much further */
    const float noise_floor = (method >= MIC_SUBTRACT) ? gain_min : 1.0f;
    const float floor_power = (noise_floor * noise_floor * noise[k] + ECHO_FLOOR * echo_now) /
                              (noise[k] + echo_now);
    gain = fmaxf(gain, sqrtf(floor_power));
    if (config->effect == VOICE_ROBOT)
    {
      /* Same phase everywhere puts one pulse in the middle of each block: 94 per second */
      out_spec[2U * k] = ((k & 1U) ? -gain : gain) * sqrtf(power);
      out_spec[2U * k + 1U] = 0.0f;
      continue;
    }
    out_spec[2U * k] = gain * yr;
    out_spec[2U * k + 1U] = gain * yi;
  }
  const float focus_now = focus_sum / focus_weight;
  focus_low += 0.5f * (fminf(1.0f, 1.6f * focus_now * focus_now) - focus_low);
  const float speech_now = speech_sum / (float)(SPEECH_LAST - SPEECH_FIRST + 1U);
  /* Typically a third of the bins are active in voiced speech: scale to 0..1 */
  mic_stats.speech += 0.4f * (fminf(3.0f * speech_now, 1.0f) - mic_stats.speech);
  if (blocks < 0xFFFFFFFFU)
  {
    blocks++;
  }

  real_fft_inverse(out_spec, work);
  for (uint32_t n = 0; n < MIC_HOP; n++)
  {
    block[n] = overlap[n] + work[n] * window[n];
    overlap[n] = work[n + MIC_HOP] * window[n + MIC_HOP];
  }

  /* 6. Voice effect, then level */
  if (config->effect == VOICE_DEEP)
  {
    change_pitch(block, 0.75f);
  }
  else if (config->effect == VOICE_HIGH)
  {
    change_pitch(block, 1.4f);
  }
  else if (config->effect == VOICE_RADIO)
  {
    radio(block);
  }

  float sum = 1e-12f;
  for (uint32_t n = 0; n < MIC_HOP; n++)
  {
    sum += block[n] * block[n];
  }
  block_db = fast_power_db(sum / (float)MIC_HOP);
  const float start_db = agc_db;
  const bool speech = mic_stats.speech > 0.6f;
  if (speech)
  {
    /* Follow loud parts quickly and quiet parts slowly */
    level_db += ((block_db > level_db) ? 0.10f : 0.01f) * (block_db - level_db);
  }
  if (!config->auto_level)
  {
    agc_db = config->gain_db; /* reached within one block */
  }
  else if (speech)
  {
    float want = fmaxf(0.0f, fminf(AGC_MAX_DB, AGC_TARGET_DB - level_db));
    /* At most +6 dB/s up and -24 dB/s down */
    agc_db += fmaxf(-0.256f, fminf(0.064f, want - agc_db));
  }
  float g = fast_from_db(start_db);
  const float g_step = (fast_from_db(agc_db) - g) / (float)MIC_HOP;
  float out_sum = 1e-12f, peak = 1e-6f;
  for (uint32_t n = 0; n < MIC_HOP; n++, g += g_step)
  {
    float x = block[n] * g;
    /* Limiter: instant attack, 50 ms release */
    limiter_env = fmaxf(fabsf(x), limiter_env * 0.99958f);
    if (limiter_env > LIMIT)
    {
      x *= LIMIT / limiter_env;
    }
    out_sum += x * x;
    peak = fmaxf(peak, fabsf(x));
    out[n] = (int16_t)fast_round(x * 32767.0f);
  }
  mic_stats.agc_db = agc_db;
  mic_stats.out_db = fast_power_db(out_sum / (float)MIC_HOP);
  for (uint32_t n = 0; n < 2U * MIC_HOP; n++)
  {
    if ((in[n] >= 32700) || (in[n] <= -32700))
    {
      peak = 1.0f;
      break;
    }
  }
  mic_stats.peak_db = fmaxf(fast_power_db(peak * peak), mic_stats.peak_db - 0.3f);
}
