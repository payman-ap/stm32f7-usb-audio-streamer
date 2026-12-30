/* All user settings: one 16-bit number each, kept in the last flash sector.
 * Main loop only, except that a debugger may also change the numbers. */
#ifndef SETTINGS_H
#define SETTINGS_H

#include <stdint.h>

typedef enum
{
  SET_VOLUME, /* dB */
  SET_EQ_ON,
  SET_EQ_BAND, /* ten bands, dB */
  SET_SOFT_TREBLE = SET_EQ_BAND + 10,
  SET_REVERB,    /* percent, like the next two */
  SET_WIDTH,     /* 100 = unchanged */
  SET_CROSSFEED,
  SET_NIGHT,
  SET_VOICE,     /* voice_effect_t */
  SET_METHOD,    /* mic_method_t */
  SET_REDUCTION, /* dB */
  SET_AUTO_LEVEL,
  SET_GAIN,      /* dB */
  SET_PC_TO_PHONES, /* percent, like the next three */
  SET_MIC_TO_PHONES,
  SET_PC_TO_USB,
  SET_MIC_TO_USB,
  SET_DUCK,
  SET_OUTPUT, /* output_mode_t */
  SET_SHOW_WAVE,
  SET_SHOW_CPU,
  SET_HOLD_TO_TALK,
  SET_SLEEP,  /* index of the choices: never, 1, 5, 15 minutes */
  SET_COLOUR,
  SET_MEDIA_VOLUME, /* 0: volume of the PC, 1: volume of the board */
  SET_MEDIA_SEEK,   /* 0: arrow keys, 1: fast forward and rewind keys */
  SET_ECHO,         /* echo cancellation */
  /* Add new settings here, at the end: saved ones are found by their number */
  SET_COUNT
} setting_t;

extern int16_t settings[SET_COUNT];

typedef struct
{
  int16_t min, max, start;
} setting_range_t;
extern const setting_range_t setting_range[SET_COUNT];

/* Reads the stored settings, or the defaults. May erase the sector, which stops the
 * processor for a second or two: call it before audio starts. */
void settings_load(void);

void settings_set(setting_t id, int value); /* limits the value to its range */
void settings_reset(void);

/* Call regularly. Stores changed settings once they have been left alone for 2 s. */
void settings_poll(uint32_t now_ms);

#endif
