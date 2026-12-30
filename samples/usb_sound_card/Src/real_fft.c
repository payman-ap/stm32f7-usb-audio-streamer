#include "real_fft.h"

#include "stm32f7xx.h"
#include "arm_math.h"

static arm_rfft_fast_instance_f32 fft;

void real_fft_init(void)
{
  arm_rfft_fast_init_f32(&fft, 1024);
}

void real_fft_forward(float *time, float *spectrum)
{
  arm_rfft_fast_f32(&fft, time, spectrum, 0);
}

void real_fft_inverse(float *spectrum, float *time)
{
  arm_rfft_fast_f32(&fft, spectrum, time, 1);
}
