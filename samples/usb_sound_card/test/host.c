/* PC build of the sound processing for the Python tests, with a plain FFT. */
#include <math.h>
#include "../Src/mic_enhance.c"
#define API __declspec(dllexport)

static void fft(double *re, double *im, int n, int sign)
{
  for (int i = 1, j = 0; i < n; i++)
  {
    int bit = n >> 1;
    for (; j & bit; bit >>= 1) j ^= bit;
    j ^= bit;
    if (i < j)
    {
      double t = re[i]; re[i] = re[j]; re[j] = t;
      t = im[i]; im[i] = im[j]; im[j] = t;
    }
  }
  for (int len = 2; len <= n; len *= 2)
    for (int k = 0; k < len / 2; k++)
    {
      double a = sign * 6.283185307179586 * k / len, c = cos(a), s = sin(a);
      for (int i = k; i < n; i += len)
      {
        int j = i + len / 2;
        double xr = re[j] * c - im[j] * s, xi = re[j] * s + im[j] * c;
        re[j] = re[i] - xr; im[j] = im[i] - xi;
        re[i] += xr; im[i] += xi;
      }
    }
}
static double re[N], im[N];
void real_fft_forward(float *t, float *f)
{
  for (int i = 0; i < (int)N; i++) { re[i] = t[i]; im[i] = 0; }
  fft(re, im, N, -1);
  for (int k = 0; k < (int)N / 2; k++) { f[2 * k] = (float)re[k]; f[2 * k + 1] = (float)im[k]; }
  f[1] = (float)re[N / 2];
}
void real_fft_inverse(float *f, float *t)
{
  re[0] = f[0]; im[0] = 0; re[N / 2] = f[1]; im[N / 2] = 0;
  for (int k = 1; k < (int)N / 2; k++)
  {
    re[k] = re[N - k] = f[2 * k]; im[k] = f[2 * k + 1]; im[N - k] = -f[2 * k + 1];
  }
  fft(re, im, N, 1);
  for (int i = 0; i < (int)N; i++) t[i] = (float)(re[i] / N);
}
API void t_init(void) { mic_enhance_init(); }
API void t_run(const int16_t *in, int16_t *out, int method, int effect, float reduction,
               int auto_level, float gain, float *stats)
{
  mic_config_t c = {(mic_method_t)method, (voice_effect_t)effect, reduction, auto_level != 0, gain};
  mic_enhance_run(in, out, &c);
  memcpy(stats, &mic_stats, sizeof mic_stats);
}
API float t_expint(float x) { return expint(x); }
API float t_exp(float x) { return fast_exp(x); }
API float t_log(float x) { return fast_log(x); }
