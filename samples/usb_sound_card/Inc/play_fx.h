/* Processing of the sound for the headphones: 48 kHz stereo, blocks of any size.
 *
 * Order: mono/swap, 10-band equaliser, stereo width, crossfeed, reverb, night mode
 * (compressor), lowering while you talk, own voice, peak limiter.
 * With every setting neutral the output equals the input, sample for sample. */
#ifndef PLAY_FX_H
#define PLAY_FX_H

#include <stdbool.h>
#include <stdint.h>

#define EQ_BANDS 10
extern const float eq_band_hz[EQ_BANDS];

typedef enum
{
  OUTPUT_STEREO,
  OUTPUT_MONO,
  OUTPUT_SWAP
} output_mode_t;

typedef struct
{
  float eq_db[EQ_BANDS]; /* -12 to 12, one octave wide each */
  float preamp_db;       /* 0 or less, makes room for boosted bands */
  float width;           /* 0 = mono, 1 = unchanged, 2 = wide */
  float crossfeed;       /* 0 to 1 */
  float reverb;          /* 0 to 1 */
  bool night;
  float pc_level;        /* 0 to 1: how much of the PC sound reaches the headphones */
  output_mode_t mode;
} play_config_t;

void play_fx_init(void);

/* Takes effect smoothly. May be called while play_fx_run is interrupting. */
void play_fx_configure(const play_config_t *config);

/* in, out: interleaved stereo. own_voice: mono samples to add, or NULL.
 * duck = true lowers the PC sound by 15 dB.
 * pc_mono: gets the mean of left and right of what is played, without own_voice; or NULL. */
void play_fx_run(const int16_t *in, int16_t *out, uint32_t frames, const float *own_voice,
                 bool duck, float *pc_mono);

/* Exact gain of the equaliser at one frequency, in dB. Call play_fx_init first. */
float play_fx_eq_response_db(const float *eq_db, float hz);

#endif
