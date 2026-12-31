/* Restarts the board after a fault, instead of leaving it dead until somebody unplugs it.
 * The PC then sees the sound card disappear and come back within about two seconds. */
#ifndef RESTART_H
#define RESTART_H

#include <stdbool.h>
#include <stdint.h>

typedef enum
{
  RESTART_NONE, /* power on, or the reset button */
  RESTART_FAULT,
  RESTART_ERROR, /* a part of the hardware did not start */
  RESTART_WATCHDOG
} restart_reason_t;

typedef struct
{
  uint32_t reason; /* restart_reason_t */
  uint32_t count;  /* restarts since power on */
  uint32_t address, status; /* of a fault: the instruction, and the register CFSR */
} restart_t;
extern restart_t last_restart; /* why the board started this time */

void restart_init(void); /* first, before the clocks are changed */
void restart_error(void) __attribute__((noreturn));

/* The watchdog restarts the board 3.5 to 10 s after the last call of restart_alive. */
void restart_watchdog_start(void);
void restart_alive(bool audio_runs);

#endif
