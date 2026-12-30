/* 1024-point real FFT. The spectrum is re, im pairs for bins 0 to 511, unscaled forward
 * and scaled by 1/N inverse, like NumPy. Position 1 holds the Nyquist bin.
 * Both functions overwrite their input. */
#ifndef REAL_FFT_H
#define REAL_FFT_H

void real_fft_init(void);
void real_fft_forward(float *time, float *spectrum);
void real_fft_inverse(float *spectrum, float *time);

#endif
