/* Icons and fonts as opacity maps, 0 to 255, one byte per pixel. */
#ifndef ASSETS_H
#define ASSETS_H

#include <stdint.h>

typedef struct
{
  uint8_t w, h;
  const uint8_t *px;
} mask_t;

typedef struct
{
  uint16_t offset;
  uint8_t w, advance;
} glyph_t;

typedef struct
{
  uint8_t height;
  const glyph_t *glyphs; /* characters 32 to 126 */
  const uint8_t *px;
} font_t;

extern const mask_t disc_26, disc_20, disc_10, disc_7, disc_3;
extern const mask_t icon_speaker, icon_speaker_off, icon_mic, icon_mic_off;
extern const mask_t icon_plus, icon_minus;
extern const mask_t icon_play, icon_next, icon_previous, icon_louder, icon_quieter;
extern const font_t font_small, font_medium, font_large;

#endif
