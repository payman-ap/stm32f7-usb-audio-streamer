/* Second line of defence against echo, after the filter in echo_cancel.
 *
 * The filter subtracts an exact copy of the echo. That fails for a while after the
 * loudspeaker was moved or turned up, and always for a part that distorts. This part only
 * learns how loud the echo is: in 20 bands, for sound that was played up to 0.4 s ago
 * (regression between spectral magnitudes, as in C. Faller, J. Chen, "Suppressing acoustic
 * echo in a spectral envelope space", IEEE Trans. Speech Audio Process. 13(5), 2005).
 * What is not louder than the expected echo is lowered; a talker is louder and passes.
 *
 * One call per block of 512 samples. Spectra: 1024-point, re and im in turn, 512 bins. */
#ifndef ECHO_GUARD_H
#define ECHO_GUARD_H

#include <stdbool.h>
#include <stdint.h>

#define GUARD_BINS 512U
#define GUARD_LAGS 40U /* blocks */

typedef struct
{
  bool only_echo;    /* something plays, and nobody talks at the microphones */
  bool much_left;    /* and the filter does not remove much of it */
  bool useless;      /* the filter has removed next to nothing for a while */
  int32_t delay;     /* blocks between played sound and echo; -1: not known */
} guard_result_t;

void echo_guard_init(void);

/* Before echo_guard_run: the echo that the filter subtracts, a spectrum like the others
 * but of 1024 samples */
void echo_guard_copy(const float *copy);

/* played: newest block. left0, left1: both microphones after the filter; removed: energy
 * before the filter divided by the energy after it.
 * hurry: does not look for the delay in this block.
 * share: per bin, expected echo as a part of the power that is there; 1 or more: only echo */
guard_result_t echo_guard_run(const float *played, const float *left0, const float *left1,
                              float removed, bool hurry, float *share);

#endif
