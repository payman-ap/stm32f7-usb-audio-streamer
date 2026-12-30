/* Acoustic echo cancellation: removes the sound of the board's own output from both
 * microphones, so that loudspeakers can be used in a call.
 *
 * An FIR filter per microphone, 128 ms long (43 ms above 8 kHz), predicts the echo from
 * the played signal. It runs in the frequency domain in blocks of 512 samples
 * (overlap-save, 1024-point FFT) and is adapted by a diagonal Kalman filter:
 *   G. Enzner, P. Vary, "Frequency-domain adaptive Kalman filter for acoustic echo
 *   control in hands-free telephones", Signal Processing 86 (2006)
 *   F. Kuech, E. Mabande, G. Enzner, "State-space architecture of the partitioned-block-
 *   based acoustic echo controller", ICASSP 2014
 * The Kalman filter also estimates how much echo is left; mic_enhance removes that part.
 *
 * The played signal is the mean of left and right. Sound that differs between two
 * loudspeakers is therefore removed less well than speech, which is the same in both.
 *
 * Delay added: none. Scale: full scale = 1, except the 16-bit input and output. */
#ifndef ECHO_CANCEL_H
#define ECHO_CANCEL_H

#include <stdbool.h>
#include <stdint.h>

#define ECHO_BLOCK 512U
#define ECHO_BINS 512U

void echo_cancel_init(void);

/* played: ECHO_BLOCK samples; must not lag behind its echo in mic.
 * mic: ECHO_BLOCK interleaved stereo frames, changed in place.
 * Returns the power spectrum of the echo that is left (1024-point FFT of 512 samples),
 * or NULL if nothing was played. */
const float *echo_cancel_run(const float *played, int16_t *mic);

typedef struct
{
  float reduction_db; /* by the filter alone, while something plays */
  bool active;
} echo_stats_t;
extern echo_stats_t echo_stats;

#endif
