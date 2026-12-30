#include "real_fft.h"

#include <string.h>

#include "stm32f7xx.h"
#include "arm_math.h"
#include "arm_common_tables.h"

static arm_rfft_fast_instance_f32 fft;

/* Copies of the constant tables in DTCM, which needs no wait states. Flash has seven,
 * and the 4 KB data cache cannot hold the tables and the data at the same time. */
static float twiddle[1024], twiddle_real[1024];
static uint16_t bit_reversal[ARMBITREVINDEXTABLE_512_TABLE_LENGTH];

void real_fft_init(void)
{
  arm_rfft_fast_init_f32(&fft, 1024);
  memcpy(twiddle, fft.Sint.pTwiddle, sizeof twiddle);
  memcpy(twiddle_real, fft.pTwiddleRFFT, sizeof twiddle_real);
  memcpy(bit_reversal, fft.Sint.pBitRevTable, sizeof bit_reversal);
  fft.Sint.pTwiddle = twiddle;
  fft.pTwiddleRFFT = twiddle_real;
  fft.Sint.pBitRevTable = bit_reversal;
}

void real_fft_forward(float *time, float *spectrum)
{
  arm_rfft_fast_f32(&fft, time, spectrum, 0);
}

void real_fft_inverse(float *spectrum, float *time)
{
  arm_rfft_fast_f32(&fft, spectrum, time, 1);
}
