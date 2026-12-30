#include "voice_fx.h"

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "fast_math.h"

#define FS 48000.0f
#define N VOICE_FX_BLOCK

#ifdef _MSC_VER
#define EXTERNAL
#else
#define EXTERNAL __attribute__((section(".sdram")))
#endif

/* One delay line for all effects. Clearing 128 KB when the effect changes would take too
 * long, so samples from before the change are read as zero instead. */
#define LINE 32768U /* power of two: 0.68 s */
static float line[LINE] EXTERNAL;
static uint32_t line_pos; /* the newest sample is at line_pos - 1 */
static uint32_t line_filled;

static voice_effect_t last_effect;
static float phase[6]; /* slow oscillators, 0 to 1 */
static float filter[4][2];
static float low;
static float copy_last[3];
static uint32_t noise_state = 1;

#define ROOM 432U /* 9 ms */
static float room[ROOM] EXTERNAL;
static uint32_t room_pos;

typedef struct
{
  float ratio, strength;
} pad_t;
static pad_t pad_now, pad_target;

static void clear_state(void)
{
  line_filled = 0;
  memset(phase, 0, sizeof phase);
  memset(filter, 0, sizeof filter);
  memset(room, 0, sizeof room);
  room_pos = 0;
  memset(copy_last, 0, sizeof copy_last);
  low = 0.0f;
  pad_now = pad_target;
}

void voice_fx_init(void)
{
  pad_target = (pad_t){1.0f, 0.0f};
  clear_state();
  line_pos = 0;
  noise_state = 1;
  last_effect = VOICE_NORMAL;
}

static uint32_t noise(void)
{
  noise_state = noise_state * 1664525U + 1013904223U;
  return noise_state >> 8; /* 24 bits; the lowest ones are not random enough */
}

/* sin(2 pi p) for p from 0 to 1, error below 0.0011 */
static float sine(float p)
{
  const float a = 2.0f * p - 1.0f;
  const float y = -4.0f * a * (1.0f - fabsf(a));
  return y * (0.775f + 0.225f * fabsf(y));
}

static float oscillator(float *p, float hz)
{
  *p += hz * (1.0f / FS);
  *p -= (*p >= 1.0f) ? 1.0f : 0.0f;
  return sine(*p);
}

/* For slow oscillators: calculated every RAMP samples, with a straight line in between */
#define RAMP 32U
typedef struct
{
  float value, step;
} ramp_t;

static ramp_t ramp(float *p, float hz)
{
  const float from = sine(*p);
  *p += hz * ((float)RAMP / FS);
  *p -= (*p >= 1.0f) ? 1.0f : 0.0f;
  return (ramp_t){from, (sine(*p) - from) * (1.0f / (float)RAMP)};
}

static float ramp_next(ramp_t *r)
{
  r->value += r->step;
  return r->value;
}

static void line_write(float x)
{
  line[line_pos % LINE] = x;
  line_pos++;
  line_filled += (line_filled < LINE);
}

/* delay in samples, from 1 */
static float line_read(uint32_t delay)
{
  return (delay <= line_filled) ? line[(line_pos - delay) % LINE] : 0.0f;
}

static float line_between(float delay)
{
  const uint32_t whole = (uint32_t)delay;
  const float a = line_read(whole), b = line_read(whole + 1U);
  return a + (delay - (float)whole) * (b - a);
}

/* Soft clipping to -1 .. 1 */
static float clip(float x)
{
  return x / (1.0f + fabsf(x));
}

/* Second-order Butterworth filter */
typedef struct
{
  float b0, b1, a1, a2;
} section_t;

static section_t butterworth(float tan, bool high) /* tan(pi f / fs) */
{
  const float d = 1.0f / (1.0f + 1.41421356f * tan + tan * tan);
  const float b0 = high ? d : tan * tan * d;
  return (section_t){b0, high ? -2.0f * b0 : 2.0f * b0, 2.0f * (tan * tan - 1.0f) * d,
                     (1.0f - 1.41421356f * tan + tan * tan) * d};
}

static float run_section(const section_t *s, float x, float *z)
{
  const float y = s->b0 * x + z[0];
  z[0] = s->b1 * x - s->a1 * y + z[1];
  z[1] = s->b0 * x - s->a2 * y;
  return y;
}

/* Pitch change with two moving read positions in the delay line. Each fades out before it
 * jumps back, while the other is at full level. */
#define PITCH_SPAN 1200.0f /* 25 ms */
typedef struct
{
  float delay[2], fade; /* fade: share of the first position */
} heads_t;

static heads_t pitch_heads(float ratio, float *p)
{
  *p += (1.0f - ratio) * (1.0f / PITCH_SPAN);
  *p += (*p < 0.0f) ? 1.0f : ((*p >= 1.0f) ? -1.0f : 0.0f);
  const float q = (*p >= 0.5f) ? *p - 0.5f : *p + 0.5f;
  return (heads_t){{2.0f + *p * PITCH_SPAN, 2.0f + q * PITCH_SPAN},
                   1.0f - fabsf(2.0f * *p - 1.0f)};
}

static float pitch(float x, float ratio, float *p)
{
  line_write(x);
  const heads_t h = pitch_heads(ratio, p);
  return h.fade * line_between(h.delay[0]) + (1.0f - h.fade) * line_between(h.delay[1]);
}

/* Adds a copy with another pitch to y. The block is already in the delay line. One copy at
 * a time for the whole block is kinder to the small data cache than all copies together.
 * Only every second sample is calculated and the others are interpolated, so the result
 * needs a low-pass well below 12 kHz. last: the previous value. */
static void add_pitched(float *y, float gain, float ratio, float *p, float *last)
{
  const uint32_t first = line_pos - N + 1U; /* line_pos after the first sample */
  const uint32_t filled = line_filled;      /* at the end of the block */
  for (uint32_t n = 1; n < N; n += 2U)
  {
    const heads_t h = pitch_heads(2.0f * ratio - 1.0f, p); /* moves twice as far */
    float sum = 0.0f;
    for (uint32_t i = 0; i < 2U; i++)
    {
      const uint32_t whole = (uint32_t)h.delay[i];
      if (whole + N <= filled + n) /* recorded since the effect was chosen */
      {
        const float a = line[(first + n - whole) % LINE];
        const float b = line[(first + n - whole - 1U) % LINE];
        const float v = a + (h.delay[i] - (float)whole) * (b - a);
        sum += (i == 0U) ? h.fade * v : (1.0f - h.fade) * v;
      }
    }
    y[n - 1U] += 0.5f * gain * (*last + sum);
    y[n] += gain * sum;
    *last = sum;
  }
}

static void radio(float *x)
{
  const section_t high = butterworth(0.0196375f, true); /* 300 Hz */
  const section_t lower = butterworth(0.2261f, false);  /* 3400 Hz */
  for (uint32_t n = 0; n < N; n++)
  {
    const float y = run_section(&high, x[n], filter[0]);
    x[n] = 0.1f * run_section(&lower, clip(60.0f * y), filter[1]);
  }
}

static void alien(float *x)
{
  for (uint32_t n = 0; n < N; n++)
  {
    /* Every frequency f becomes f - 70 and f + 70 Hz, so harmonics no longer fit */
    const float y = x[n] * oscillator(&phase[0], 70.0f);
    line_write(y + 0.6f * line_read(240)); /* resonances every 200 Hz */
    x[n] = line_read(1);
  }
}

static void monster(float *x)
{
  const section_t lower = butterworth(0.2679f, false); /* 4 kHz */
  ramp_t slow = {0};
  for (uint32_t n = 0; n < N; n++)
  {
    if (n % RAMP == 0U)
    {
      slow = ramp(&phase[1], 27.0f);
    }
    const float growl = 1.0f + 0.45f * ramp_next(&slow);
    const float y = pitch(x[n], 0.6f, &phase[0]) * growl;
    x[n] = 0.1f * run_section(&lower, clip(25.0f * y), filter[0]);
  }
}

static void choir(float *x)
{
  static const struct
  {
    float hz, delay;
  } singer[4] = {{0.61f, 700.0f}, {0.83f, 980.0f}, {1.07f, 1290.0f}, {1.31f, 1630.0f}};
  ramp_t slow[4] = {0};
  for (uint32_t n = 0; n < N; n++)
  {
    if (n % RAMP == 0U)
    {
      for (uint32_t i = 0; i < 4U; i++)
      {
        slow[i] = ramp(&phase[i], singer[i].hz);
      }
    }
    line_write(x[n]);
    float sum = 0.8f * x[n];
    for (uint32_t i = 0; i < 4U; i++)
    {
      /* A changing delay changes the pitch, here by up to 1.0 to 2.1 % */
      sum += line_between(singer[i].delay + 125.0f * ramp_next(&slow[i]));
    }
    x[n] = 0.5f * sum;
  }
}

static void cave(float *x)
{
  for (uint32_t n = 0; n < N; n++)
  {
    /* The long echoes go round again, each time with less treble */
    const float back = 0.45f * line_read(11040) + 0.33f * line_read(17760); /* 230, 370 ms */
    low += 0.28f * (back - low); /* 2.5 kHz */
    /* First reflections of the walls */
    const float walls = 0.45f * line_read(1968) - 0.38f * line_read(3216) + 0.3f * line_read(4656);
    line_write(x[n] + low);
    x[n] += walls + 1.1f * low;
  }
}

static void anonymous(float *x)
{
  const section_t high = butterworth(0.0052361f, true);  /* 80 Hz */
  const section_t lower = butterworth(0.3057307f, false); /* 4.5 kHz */
  for (uint32_t n = 0; n < N; n++)
  {
    line_write(x[n]);
    x[n] = 0.0f;
  }
  /* The voice, the same slightly out of tune, and an octave below the original */
  add_pitched(x, 1.0f, 0.70f, &phase[0], &copy_last[0]);
  add_pitched(x, 0.7f, 0.735f, &phase[1], &copy_last[1]);
  add_pitched(x, 0.6f, 0.5f, &phase[2], &copy_last[2]);
  for (uint32_t n = 0; n < N; n++)
  {
    const float dirty = 0.1f * clip(12.0f * run_section(&high, x[n], filter[0]));
    /* A short echo that repeats: the sound of a small hard room */
    float *old = &room[room_pos];
    room_pos = (room_pos + 1U) % ROOM;
    *old = dirty + 0.42f * *old;
    x[n] = run_section(&lower, *old, filter[1]);
  }
}

/* Pitch and echo from the finger position. The robot part is in voice_fx_spectrum(). */
static void pad(float *x)
{
  const float echo_from = 0.6f * fmaxf(pad_now.strength, 0.0f);
  const float echo_step = (0.6f * fmaxf(pad_target.strength, 0.0f) - echo_from) / (float)N;
  const float ratio_step = (pad_target.ratio - pad_now.ratio) / (float)N;
  float echo = echo_from, ratio = pad_now.ratio;
  for (uint32_t n = 0; n < N; n++)
  {
    echo += echo_step;
    line_write(x[n] + echo * line_read(12000)); /* 250 ms */
  }
  const uint32_t first = line_pos - N + 1U; /* line_pos after the first sample */
  const uint32_t filled = line_filled;
  float correct = 0.0f;
  for (uint32_t n = 0; n < N; n++)
  {
    if (n % RAMP == 0U)
    {
      /* At normal pitch the read positions would stand still, and two copies with different
       * delays sound hollow. So move on slowly until only one of them is heard. */
      const float off = phase[0] - 0.5f * floorf(2.0f * phase[0] + 0.5f);
      const bool normal = fabsf(ratio - 1.0f) < 0.01f;
      correct = normal ? fmaxf(-0.03f, fminf(0.03f, off * (PITCH_SPAN / (float)RAMP))) : 0.0f;
    }
    ratio += ratio_step;
    const heads_t h = pitch_heads(ratio + correct, &phase[0]);
    float sum = 0.0f;
    for (uint32_t i = 0; i < 2U; i++)
    {
      const uint32_t whole = (uint32_t)h.delay[i];
      if (whole + N <= filled + n) /* recorded since the pad was touched */
      {
        const float a = line[(first + n - whole) % LINE];
        const float b = line[(first + n - whole - 1U) % LINE];
        const float v = a + (h.delay[i] - (float)whole) * (b - a);
        sum += (i == 0U) ? h.fade * v : (1.0f - h.fade) * v;
      }
    }
    x[n] = sum;
  }
  pad_now = pad_target;
}

void voice_fx_pad(float ratio, float strength)
{
  pad_target = (pad_t){ratio, strength};
}

void voice_fx_spectrum(voice_effect_t effect, float *spectrum)
{
  if ((effect == VOICE_PAD) && (pad_target.strength < 0.0f))
  {
    const float robot = -pad_target.strength;
    for (uint32_t k = 1; k < VOICE_FX_BINS; k++)
    {
      float *s = &spectrum[2U * k];
      const float size = robot * sqrtf(s[0] * s[0] + s[1] * s[1]);
      s[0] = (1.0f - robot) * s[0] + ((k % 2U) ? -size : size);
      s[1] = (1.0f - robot) * s[1];
    }
    return;
  }
  if ((effect != VOICE_ROBOT) && (effect != VOICE_WHISPER))
  {
    return;
  }
  for (uint32_t k = 1; k < VOICE_FX_BINS; k++)
  {
    float *s = &spectrum[2U * k];
    s[0] = sqrtf(s[0] * s[0] + s[1] * s[1]);
    s[1] = 0.0f;
  }
  if (effect == VOICE_ROBOT)
  {
    /* Same phase everywhere puts one pulse in the middle of each block: 94 per second */
    for (uint32_t k = 1; k < VOICE_FX_BINS; k += 2U)
    {
      spectrum[2U * k] = -spectrum[2U * k];
    }
    return;
  }

  /* Whisper: smooth over about 200 Hz, so that the harmonics of the voice disappear but
   * the vowels stay; then random phases. A whisper has little below 500 Hz. */
  float smooth = 0.0f;
  for (uint32_t k = 1; k < VOICE_FX_BINS; k++)
  {
    smooth += 0.25f * (spectrum[2U * k] - smooth);
    spectrum[2U * k] = smooth;
  }
  smooth = 0.0f;
  for (uint32_t k = VOICE_FX_BINS - 1U; k > 0U; k--)
  {
    smooth += 0.25f * (spectrum[2U * k] - smooth);
    const float size = (k < 12U) ? smooth * (float)(k * k) * (1.0f / 144.0f) : smooth;
    const float p = (float)noise() * (1.0f / 16777216.0f);
    spectrum[2U * k] = size * sine(p);
    spectrum[2U * k + 1U] = size * sine((p >= 0.75f) ? p - 0.75f : p + 0.25f);
  }
}

void voice_fx_run(voice_effect_t effect, float *x)
{
  if (effect != last_effect)
  {
    clear_state();
    last_effect = effect;
  }
  switch (effect)
  {
    case VOICE_DEEP:
    case VOICE_HIGH:
      for (uint32_t n = 0; n < N; n++)
      {
        x[n] = pitch(x[n], (effect == VOICE_DEEP) ? 0.75f : 1.4f, &phase[0]);
      }
      break;
    case VOICE_RADIO:
      radio(x);
      break;
    case VOICE_ALIEN:
      alien(x);
      break;
    case VOICE_MONSTER:
      monster(x);
      break;
    case VOICE_CHOIR:
      choir(x);
      break;
    case VOICE_CAVE:
      cave(x);
      break;
    case VOICE_ANONYMOUS:
      anonymous(x);
      break;
    case VOICE_PAD:
      pad(x);
      break;
    default:
      break; /* only in the frequency domain, or nothing */
  }
}
