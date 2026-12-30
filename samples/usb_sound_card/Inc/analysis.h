/* Spectrum and waveform for the display.
 *
 * Spectrum: 4096-point FFT at 48 kHz (11.7 Hz per bin, 85 ms), periodic Hann window.
 * Level in dBFS: a full-scale sine reads 0 dB when its frequency is on a bin, and up to
 * 1.4 dB low between bins. Each bar shows the strongest bin in its band, from the louder
 * of the two channels. Bars are spaced evenly in log frequency, 20 Hz to 20 kHz.
 */
#ifndef ANALYSIS_H
#define ANALYSIS_H

#include <stdint.h>

#define ANALYSIS_FRAMES 4096U
#define SAMPLE_RATE_HZ 48000.0f
#define SPECTRUM_BARS 58U
#define SPECTRUM_FMIN_HZ 20.0f
#define SPECTRUM_FMAX_HZ 20000.0f
#define SPECTRUM_FLOOR_DB (-100.0f)
#define WAVE_POINTS 464U /* one sample per pixel: 9.7 ms */

typedef struct
{
  float bar_db[SPECTRUM_BARS];     /* this frame, no smoothing */
  float smooth_db[SPECTRUM_BARS];  /* rises at once, falls slowly */
  float wave[WAVE_POINTS];         /* mean of left and right, -1 to 1 */
} analysis_result_t;

/* Also sets the smoothed levels in result to the floor. */
void analysis_init(analysis_result_t *result);

/* pcm: ANALYSIS_FRAMES interleaved stereo frames. */
void analysis_run(const int16_t *pcm, analysis_result_t *result);

#endif
