/* Two-microphone speech enhancement: stereo in, mono out, 48 kHz.
 *
 * Per block of 512 frames (10.7 ms), with a 1024-point FFT and square-root Hann windows:
 *   1. 100 Hz high-pass on each microphone.
 *   2. Direction: GCC-PHAT finds the time difference between the microphones
 *      (Knapp and Carter, 1976), updated only while someone speaks.
 *   3. Delay-and-sum beamformer: aligns the microphones and averages them.
 *   4. Noise level per bin, from the speech presence probability
 *      (Gerkmann and Hendriks, 2012).
 *   5. Noise reduction per bin, by one of the methods below.
 *   6. Voice effect, then automatic or manual level, and a peak limiter at -1 dBFS.
 *
 * Delay: 512 frames of processing plus 512 to collect a block, 21.3 ms in total.
 */
#ifndef MIC_ENHANCE_H
#define MIC_ENHANCE_H

#include <stdbool.h>
#include <stdint.h>

#define MIC_HOP 512U

typedef enum
{
  MIC_OFF,      /* plain average of both microphones */
  MIC_BEAM,     /* delay-and-sum only */
  MIC_SUBTRACT, /* + power spectral subtraction (Berouti et al., 1979) */
  MIC_WIENER,   /* + Wiener gain, decision-directed (Scalart and Filho, 1996) */
  MIC_CLEAR,    /* + log-spectral amplitude gain (Ephraim and Malah, 1985) and a
                   coherence post-filter (Zelinski, 1988) */
  MIC_FOCUS,    /* as MIC_CLEAR, and lowers sound from other directions. Two microphones
                   only see the angle to the line through them: with one above the other,
                   above and below, but not left and right */
  MIC_METHODS
} mic_method_t;

typedef enum
{
  VOICE_NORMAL,
  VOICE_DEEP,  /* 25 % lower */
  VOICE_HIGH,  /* 40 % higher */
  VOICE_ROBOT, /* all phases equal: one constant pitch */
  VOICE_RADIO, /* 300 to 3400 Hz with distortion */
  VOICE_EFFECTS
} voice_effect_t;

typedef struct
{
  mic_method_t method;
  voice_effect_t effect;
  float reduction_db; /* most noise reduction, e.g. 18 */
  bool auto_level;
  float gain_db;      /* used when auto_level is false */
} mic_config_t;

typedef struct
{
  float delay_samples; /* microphone 2 relative to microphone 1; positive = later */
  float speech;        /* speech presence 0 to 1 */
  float agc_db;        /* level control gain */
  float out_db;        /* RMS of the output block, dBFS */
  float peak_db;       /* peak level, falls by 28 dB/s; 0 if the microphones overload */
} mic_stats_t;

void mic_enhance_init(void);

/* in: MIC_HOP interleaved stereo frames. out: MIC_HOP mono samples.
 * echo: power spectrum of the echo left in this block (echo_cancel_run), or NULL. */
void mic_enhance_run(const int16_t *in, int16_t *out, const mic_config_t *config,
                     const float *echo);

extern mic_stats_t mic_stats;

#endif
