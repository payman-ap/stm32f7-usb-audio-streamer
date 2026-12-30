/* Voice effects for the microphone, after the noise reduction.
 * Mono, 48 kHz, blocks of VOICE_FX_BLOCK samples, changed in place. Any level; the
 * automatic level control comes afterwards.
 * Delay added: up to 25 ms for the effects that change the pitch, otherwise none. */
#ifndef VOICE_FX_H
#define VOICE_FX_H

#define VOICE_FX_BLOCK 512U
#define VOICE_FX_BINS 512U

/* Saved in the settings: add new effects only at the end */
typedef enum
{
  VOICE_NORMAL,
  VOICE_DEEP,       /* 25 % lower */
  VOICE_HIGH,       /* 40 % higher */
  VOICE_ROBOT,      /* all phases equal: one constant pitch */
  VOICE_RADIO,      /* 300 to 3400 Hz with distortion */
  VOICE_WHISPER,    /* random phases: noise with the spectrum of the voice */
  VOICE_ALIEN,      /* ring modulation and a metallic resonance */
  VOICE_MONSTER,    /* 40 % lower, distorted and growling */
  VOICE_CHOIR,      /* five copies with changing delays */
  VOICE_CAVE,       /* repeating echoes that get duller */
  VOICE_ANONYMOUS,  /* three lower copies, distorted, with a short metallic echo */
  VOICE_EFFECTS
} voice_effect_t;

void voice_fx_init(void);

/* First, in the frequency domain. spectrum: re, im pairs of a 1024-point FFT with 50 %
 * overlap; bin 0 is not used. */
void voice_fx_spectrum(voice_effect_t effect, float *spectrum);

/* Then, in the time domain */
void voice_fx_run(voice_effect_t effect, float *x);

#endif
