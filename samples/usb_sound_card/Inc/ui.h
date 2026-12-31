/* Screen and touch. Eight pages with a tab bar: Home, Media, EQ,
 * Effects, Fun, Mic, Routing, Settings.
 * The blue button on the board controls the media player (media_button.h). */
#ifndef UI_H
#define UI_H

#include <stdbool.h>

#include "analysis.h"

typedef struct
{
  bool connected;        /* the PC has set up the USB device */
  bool playing;          /* the PC is sending sound */
  bool mic_in_use;       /* a program on the PC is recording */
  bool host_speaker_mute, host_mic_mute;
  float mic_db;          /* peak level of the microphone after processing, dBFS */
  float mic_delay;       /* direction of the talker, samples between the microphones */
  float speech;          /* 0 to 1 */
  uint32_t cpu_load;     /* percent */
  bool echo_active;      /* the echo cancellation has something to do */
  float echo_db;         /* reduction by its filter */
} ui_status_t;

/* Starts the display, the external memory and the touchscreen. */
int ui_init(void);

/* Reads the blue button. Called every millisecond by the SysTick interrupt. */
void ui_button_tick(void);

/* Whether the next image shows the spectrum or waveform */
bool ui_needs_analysis(void);

/* Reads the touchscreen, applies the settings and draws one image.
 * Uses I2C and waits for the display, so call it only from the main loop. */
void ui_update(const analysis_result_t *a, const ui_status_t *status);

#endif
