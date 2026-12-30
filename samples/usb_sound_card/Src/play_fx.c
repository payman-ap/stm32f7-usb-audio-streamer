#include "play_fx.h"

#include <math.h>
#include <string.h>

#include "fast_math.h"

#define FS 48000.0f
#define PI_F 3.14159265f
#define BAND_Q 1.41421356f /* one octave */

/* The reverb needs 200 KB: external SDRAM, in a part that is cached. */
#ifdef _MSC_VER
#define SDRAM
#else
#define SDRAM __attribute__((section(".sdram")))
#endif

const float eq_band_hz[EQ_BANDS] = {31.25f, 62.5f, 125.0f, 250.0f, 500.0f,
                                    1000.0f, 2000.0f, 4000.0f, 8000.0f, 16000.0f};

static play_config_t next, now; /* `now` belongs to the audio interrupt */
static volatile bool changed;

/* Equaliser: state variable filters (A. Simper, 2013). They give the same response as the
 * usual peaking biquad, but stay accurate at low frequencies in single precision. */
typedef struct
{
  float db;                  /* moves towards the wanted gain */
  float g;                   /* tan(pi f / fs) */
  float a1, a2, a3, m1;
  float s1[2], s2[2];
} band_t;
static band_t band[EQ_BANDS];
static float preamp_db, preamp;

static float width, cross, wet, duck_gain;

/* Crossfeed: the other channel, low-passed at 700 Hz and 0.3 ms later */
#define CROSS_DELAY 14U
static float cross_low[2], cross_line[2][CROSS_DELAY];
static uint32_t cross_pos;
static float cross_coef;

/* Reverb: Freeverb (Jezar at Dreampoint, public domain), lengths scaled to 48 kHz */
#define COMBS 8
#define ALLPASSES 4
#define LONGEST 1800U
static const uint16_t comb_length[COMBS] = {1215, 1293, 1390, 1476, 1548, 1623, 1695, 1760};
static const uint16_t allpass_length[ALLPASSES] = {605, 480, 371, 245};
#define STEREO_SPREAD 25U
typedef struct
{
  float *line;
  uint32_t length, pos;
  float low;
} delay_t;
static float comb_line[2][COMBS][LONGEST] SDRAM;
static float allpass_line[2][ALLPASSES][LONGEST / 2U] SDRAM;
static delay_t comb[2][COMBS], allpass[2][ALLPASSES];
static bool reverb_clear;

static float night_env, night_gain, limiter_env;

static void set_band(band_t *b, float db)
{
  b->db = db;
  const float a = fast_from_db(0.5f * db);
  const float k = 1.0f / (BAND_Q * a);
  b->a1 = 1.0f / (1.0f + b->g * (b->g + k));
  b->a2 = b->g * b->a1;
  b->a3 = b->g * b->a2;
  b->m1 = k * (a * a - 1.0f);
}

void play_fx_init(void)
{
  memset(band, 0, sizeof band);
  for (int i = 0; i < EQ_BANDS; i++)
  {
    band[i].g = tanf(PI_F * eq_band_hz[i] / FS);
    set_band(&band[i], 0.0f);
  }
  memset(comb_line, 0, sizeof comb_line);
  memset(allpass_line, 0, sizeof allpass_line);
  for (uint32_t ch = 0; ch < 2U; ch++)
  {
    for (int i = 0; i < COMBS; i++)
    {
      comb[ch][i] = (delay_t){comb_line[ch][i], comb_length[i] + ch * STEREO_SPREAD, 0, 0.0f};
    }
    for (int i = 0; i < ALLPASSES; i++)
    {
      allpass[ch][i] =
          (delay_t){allpass_line[ch][i], allpass_length[i] + ch * STEREO_SPREAD, 0, 0.0f};
    }
  }
  memset(cross_low, 0, sizeof cross_low);
  memset(cross_line, 0, sizeof cross_line);
  cross_coef = 1.0f - expf(-2.0f * PI_F * 700.0f / FS);
  memset(&now, 0, sizeof now);
  now.width = 1.0f;
  now.pc_level = 1.0f;
  next = now;
  changed = false;
  preamp_db = 0.0f;
  preamp = 1.0f;
  width = 1.0f;
  cross = 0.0f;
  wet = 0.0f;
  duck_gain = 1.0f;
  night_env = 0.0f;
  night_gain = 1.0f;
  limiter_env = 0.0f;
  reverb_clear = true;
}

void play_fx_configure(const play_config_t *config)
{
  changed = false; /* the interrupt must not take a half-written copy */
  next = *config;
#ifndef _MSC_VER
  __asm volatile("dmb");
#endif
  changed = true;
}

float play_fx_eq_response_db(const float *eq_db, float hz)
{
  const float t = tanf(PI_F * hz / FS);
  float sum = 0.0f;
  for (int i = 0; i < EQ_BANDS; i++)
  {
    /* |(1 - w^2 + j w A/Q) / (1 - w^2 + j w / (A Q))|^2 */
    const float w = t / band[i].g;
    const float a = fast_from_db(0.5f * eq_db[i]);
    const float r = (1.0f - w * w) * (1.0f - w * w);
    const float n = w * a / BAND_Q, d = w / (a * BAND_Q);
    sum += fast_power_db((r + n * n) / (r + d * d));
  }
  return sum;
}

/* Moves *x towards the target by a fraction and ends exactly on it */
static float approach(float *x, float target, float fraction)
{
  *x += fraction * (target - *x);
  if (fabsf(*x - target) < 1e-4f)
  {
    *x = target;
  }
  return *x;
}

static void run_band(band_t *b, float *x, uint32_t frames)
{
  for (uint32_t ch = 0; ch < 2U; ch++)
  {
    float s1 = b->s1[ch], s2 = b->s2[ch];
    for (uint32_t i = ch; i < 2U * frames; i += 2U)
    {
      const float v3 = x[i] - s2;
      const float v1 = b->a1 * s1 + b->a2 * v3;
      const float v2 = s2 + b->a2 * s1 + b->a3 * v3;
      s1 = 2.0f * v1 - s1;
      s2 = 2.0f * v2 - s2;
      x[i] += b->m1 * v1;
    }
    b->s1[ch] = s1;
    b->s2[ch] = s2;
  }
}

static void equaliser(float *x, uint32_t frames)
{
  for (int i = 0; i < EQ_BANDS; i++)
  {
    band_t *b = &band[i];
    const float step = now.eq_db[i] - b->db;
    if (step != 0.0f)
    {
      /* At most 0.25 dB per block of 2 ms, so dragging makes no clicks */
      set_band(b, (fabsf(step) <= 0.25f) ? now.eq_db[i] : b->db + copysignf(0.25f, step));
    }
    if (b->db != 0.0f)
    {
      run_band(b, x, frames);
    }
    else
    {
      b->s1[0] = b->s1[1] = b->s2[0] = b->s2[1] = 0.0f;
    }
  }
  const float step = now.preamp_db - preamp_db;
  if (step != 0.0f)
  {
    preamp_db = (fabsf(step) <= 0.25f) ? now.preamp_db : preamp_db + copysignf(0.25f, step);
    preamp = fast_from_db(preamp_db);
  }
  if (preamp != 1.0f)
  {
    for (uint32_t i = 0; i < 2U * frames; i++)
    {
      x[i] *= preamp;
    }
  }
}

static void reverb(float *x, uint32_t frames)
{
  /* Room size and damping of a medium room */
  const float feedback = 0.84f, damp = 0.25f;
  float in[96]; /* both channels get the same input */
  float add[96];
  for (uint32_t i = 0; i < frames; i++)
  {
    in[i] = (x[2U * i] + x[2U * i + 1U]) * 0.015f;
  }
  for (uint32_t ch = 0; ch < 2U; ch++)
  {
    memset(add, 0, frames * sizeof add[0]);
    for (int c = 0; c < COMBS; c++)
    {
      delay_t *d = &comb[ch][c];
      uint32_t p = d->pos;
      float low = d->low;
      for (uint32_t i = 0; i < frames; i++)
      {
        const float y = d->line[p];
        add[i] += y;
        low = y * (1.0f - damp) + low * damp + 1e-20f;
        d->line[p] = in[i] + low * feedback;
        p = (p + 1U == d->length) ? 0U : p + 1U;
      }
      d->pos = p;
      d->low = low;
    }
    for (int c = 0; c < ALLPASSES; c++)
    {
      delay_t *d = &allpass[ch][c];
      uint32_t p = d->pos;
      for (uint32_t i = 0; i < frames; i++)
      {
        const float y = d->line[p];
        const float v = add[i];
        add[i] = y - v;
        d->line[p] = v + 0.5f * y;
        p = (p + 1U == d->length) ? 0U : p + 1U;
      }
      d->pos = p;
    }
    for (uint32_t i = 0; i < frames; i++)
    {
      x[2U * i + ch] += 3.0f * wet * add[i];
    }
  }
}

/* Compressor: quiet parts 9 dB louder, loud parts reduced 3:1 above -30 dBFS */
static void night_mode(float *x, uint32_t frames)
{
  for (uint32_t start = 0; start < frames; start += 16U)
  {
    const uint32_t n = (frames - start < 16U) ? frames - start : 16U;
    float peak = 0.0f;
    for (uint32_t i = 2U * start; i < 2U * (start + n); i++)
    {
      peak = fmaxf(peak, fabsf(x[i]));
    }
    /* 5 ms attack, 200 ms release */
    night_env += ((peak > night_env) ? 0.064f : 0.00166f) * (peak - night_env);
    float target = 1.0f;
    if (now.night)
    {
      const float level_db = 2.0f * fast_power_db(night_env + 1e-6f);
      const float over = fmaxf(level_db + 30.0f, 0.0f);
      target = fast_from_db(9.0f - over * (2.0f / 3.0f));
    }
    float g = night_gain;
    const float step = (target - g) / (float)n;
    for (uint32_t i = start; i < start + n; i++)
    {
      g += step;
      x[2U * i] *= g;
      x[2U * i + 1U] *= g;
    }
    night_gain = target;
  }
}

void play_fx_run(const int16_t *in, int16_t *out, uint32_t frames, const float *own_voice,
                 bool duck, float *pc_mono)
{
  float x[2U * 96U];
  while (frames > 96U)
  {
    play_fx_run(in, out, 96U, own_voice, duck, pc_mono);
    in += 2U * 96U;
    out += 2U * 96U;
    own_voice = (own_voice != NULL) ? own_voice + 96U : NULL;
    pc_mono = (pc_mono != NULL) ? pc_mono + 96U : NULL;
    frames -= 96U;
  }
  if (changed)
  {
    now = next;
    changed = false;
  }

  for (uint32_t i = 0; i < frames; i++)
  {
    float l = (float)in[2U * i] * (1.0f / 32768.0f);
    float r = (float)in[2U * i + 1U] * (1.0f / 32768.0f);
    if (now.mode == OUTPUT_MONO)
    {
      l = r = 0.5f * (l + r);
    }
    x[2U * i] = (now.mode == OUTPUT_SWAP) ? r : l;
    x[2U * i + 1U] = (now.mode == OUTPUT_SWAP) ? l : r;
  }

  equaliser(x, frames);

  if ((width != 1.0f) || (now.width != 1.0f))
  {
    for (uint32_t i = 0; i < frames; i++)
    {
      const float side = 0.5f * (x[2U * i] - x[2U * i + 1U]) *
                         (approach(&width, now.width, 0.002f) - 1.0f);
      x[2U * i] += side;
      x[2U * i + 1U] -= side;
    }
  }

  if ((cross != 0.0f) || (now.crossfeed != 0.0f))
  {
    for (uint32_t i = 0; i < frames; i++)
    {
      const float g = 0.5f * approach(&cross, now.crossfeed, 0.002f);
      cross_low[0] += cross_coef * (x[2U * i] - cross_low[0]);
      cross_low[1] += cross_coef * (x[2U * i + 1U] - cross_low[1]);
      const float from_r = cross_line[1][cross_pos], from_l = cross_line[0][cross_pos];
      cross_line[0][cross_pos] = cross_low[0];
      cross_line[1][cross_pos] = cross_low[1];
      cross_pos = (cross_pos + 1U) % CROSS_DELAY;
      /* Bass moves partly to the other ear; the total stays the same */
      x[2U * i] += g * (from_r - cross_low[0]);
      x[2U * i + 1U] += g * (from_l - cross_low[1]);
    }
  }

  if ((wet != 0.0f) || (now.reverb != 0.0f))
  {
    approach(&wet, now.reverb, 0.1f);
    reverb(x, frames);
    reverb_clear = false;
  }
  else if (!reverb_clear)
  {
    /* Off: empty the delay lines a little at a time, ready for the next use */
    static uint32_t line;
    if (line < 2U * COMBS)
    {
      memset(comb_line[line / COMBS][line % COMBS], 0, sizeof comb_line[0][0]);
    }
    else
    {
      const uint32_t a = line - 2U * COMBS;
      memset(allpass_line[a / ALLPASSES][a % ALLPASSES], 0, sizeof allpass_line[0][0]);
    }
    if (++line == 2U * (COMBS + ALLPASSES))
    {
      line = 0;
      reverb_clear = true;
    }
  }

  if (now.night || (night_gain != 1.0f))
  {
    night_mode(x, frames);
  }

  const float duck_target = now.pc_level * (duck ? 0.178f : 1.0f); /* -15 dB */
  for (uint32_t i = 0; i < frames; i++)
  {
    float l = x[2U * i], r = x[2U * i + 1U];
    if (duck_gain != duck_target)
    {
      /* Down in about 60 ms, back up in about 500 ms */
      approach(&duck_gain, duck_target, duck ? 0.0007f : 0.00008f);
    }
    if (duck_gain != 1.0f)
    {
      l *= duck_gain;
      r *= duck_gain;
    }
    const float pc = 0.5f * (l + r);
    if (own_voice != NULL)
    {
      l += own_voice[i];
      r += own_voice[i];
    }
    /* Limiter at full scale: instant attack, 50 ms release */
    limiter_env = fmaxf(fmaxf(fabsf(l), fabsf(r)), limiter_env * 0.99958f);
    const float g = (limiter_env > 0.99997f) ? 0.99997f / limiter_env : 1.0f;
    if (pc_mono != NULL)
    {
      pc_mono[i] = pc * g;
    }
    out[2U * i] = (int16_t)fast_round(l * g * 32768.0f);
    out[2U * i + 1U] = (int16_t)fast_round(r * g * 32768.0f);
  }
}
