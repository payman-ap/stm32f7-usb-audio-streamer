/* Short single-precision versions of functions that are called for every sample or bin.
 * Checked against NumPy by test_mic_enhance.py. */
#ifndef FAST_MATH_H
#define FAST_MATH_H

#include <math.h>
#include <stdint.h>
#include <string.h>

/* To the nearest integer, ties to even. The compiler calls a library function for lrintf. */
static inline int32_t fast_round(float x)
{
#ifdef _MSC_VER
  return (int32_t)lrintf(x);
#else
  __asm("vcvtr.s32.f32 %0, %0" : "+t"(x));
  int32_t i;
  memcpy(&i, &x, sizeof i);
  return i;
#endif
}

/* exp(x), relative error below 4e-6. x is limited to -87 .. 88. */
static inline float fast_exp(float x)
{
  x = (x < -87.0f) ? -87.0f : ((x > 88.0f) ? 88.0f : x);
  const int32_t n = fast_round(x * 1.44269504f); /* exp(x) = 2^n exp(r) */
  const float r = x - (float)n * 0.693145752f - (float)n * 1.42860677e-6f;
  const float p =
      1.0f + r * (1.0f + r * (0.5f + r * (0.166666667f + r * (0.0416666667f + r * 0.00833333333f))));
  const uint32_t bits = (uint32_t)(n + 127) << 23;
  float scale;
  memcpy(&scale, &bits, sizeof scale);
  return p * scale;
}

/* Natural logarithm of a normal number x > 0, error below 3e-7 or one rounding step */
static inline float fast_log(float x)
{
  uint32_t bits;
  memcpy(&bits, &x, sizeof bits);
  /* x = 2^n m, with m from 0.707 to 1.414 */
  const int32_t n = (int32_t)(bits - 0x3F3504F3U) >> 23;
  bits -= (uint32_t)n << 23;
  float m;
  memcpy(&m, &bits, sizeof m);
  const float s = (m - 1.0f) / (m + 1.0f), q = s * s;
  return (float)n * 0.693147181f +
         2.0f * s * (1.0f + q * (0.333333333f + q * (0.2f + q * 0.142857143f)));
}

static inline float fast_from_db(float db) /* amplitude */
{
  return fast_exp(0.115129255f * db);
}

static inline float fast_power_db(float power)
{
  return 4.34294482f * fast_log(power);
}

/* Angle of (x, y) in radians, error below 2e-5. (0, 0) gives 0. */
static inline float fast_atan2(float y, float x)
{
  const float ax = fabsf(x), ay = fabsf(y);
  const float q = fminf(ax, ay) / (fmaxf(ax, ay) + 1e-30f), s = q * q;
  /* Abramowitz and Stegun, 4.4.49 */
  float a = q * (1.0f + s * (-0.3333314528f + s * (0.1999355085f + s * (-0.1420889944f +
            s * (0.1065626393f + s * (-0.0752896400f + s * (0.0429096138f +
            s * (-0.0161657367f + s * 0.0028662257f))))))));
  a = (ay > ax) ? 1.57079633f - a : a;
  a = (x < 0.0f) ? 3.14159265f - a : a;
  return (y < 0.0f) ? -a : a;
}

#endif
