#include "ui.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "assets.h"
#include "audio_io.h"
#include "joystick.h"
#include "main.h"
#include "media_button.h"
#include "settings.h"
#include "soundboard.h"
#include "stm32746g_discovery_lcd.h"
#include "stm32746g_discovery_ts.h"
#include "usbd_headset.h"
#include "version.h"

#define LCD_W 480
#define LCD_H 272
#define RGB(r, g, b) \
  ((uint16_t)((((r) & 0xF8) << 8) | (((g) & 0xFC) << 3) | ((b) >> 3)))

#define COL_BACK RGB(10, 13, 20)
#define COL_PANEL RGB(22, 28, 40)
#define COL_GRID RGB(40, 50, 68)
#define COL_BUTTON RGB(38, 48, 66)
#define COL_TEXT RGB(232, 238, 246)
#define COL_DIM RGB(130, 145, 168)
#define COL_MIC RGB(255, 170, 72)
#define COL_OFF RGB(232, 72, 88)
static const uint16_t colours[4] = {RGB(64, 214, 178), RGB(84, 160, 255), RGB(178, 132, 255),
                                    RGB(240, 120, 176)};
static uint16_t accent;

/* Layout in pixels */
#define PANEL_X 8
#define PANEL_W 464 /* = WAVE_POINTS = 58 bars of 8 pixels */
#define TAB_Y 238

typedef enum
{
  PAGE_HOME,
  PAGE_MEDIA,
  PAGE_EQ,
  PAGE_EFFECTS,
  PAGE_FUN,
  PAGE_MIC,
  PAGE_ROUTING,
  PAGE_SETTINGS,
  PAGES
} page_t;
static const char *const page_name[PAGES] = {"Home", "Media", "EQ", "Effects",
                                              "Fun", "Mic", "Routing", "Settings"};

/* Two screen images in SDRAM: one is shown while the other is drawn. */
static uint16_t *const frame_buf[2] = {(uint16_t *)0xC0000000, (uint16_t *)0xC0040000};
static uint32_t back = 1;
static uint16_t *fb;

extern LTDC_HandleTypeDef hLtdcHandler; /* defined in ST's LCD driver */

static bool touch_ok;
static bool asleep;
static bool talk_held; /* microphone button on the screen held down */
static bool reset_armed;

/* Not static, so that a debugger can read and change them */
volatile int ui_page = PAGE_HOME;
volatile bool ui_speaker_mute, ui_mic_mute;

/* ---- Drawing ------------------------------------------------------------- */

static void fill(int x, int y, int w, int h, uint16_t color)
{
  if ((w <= 0) || (h <= 0))
  {
    return;
  }
  /* DMA2D fills rectangles in hardware (RM0385, DMA2D chapter, register-to-memory). */
  DMA2D->CR = DMA2D_CR_MODE; /* both bits: register-to-memory */
  DMA2D->OPFCCR = 2U;        /* RGB565 */
  DMA2D->OCOLR = color;
  DMA2D->OMAR = (uint32_t)&fb[y * LCD_W + x];
  DMA2D->OOR = (uint32_t)(LCD_W - w);
  DMA2D->NLR = ((uint32_t)w << DMA2D_NLR_PL_Pos) | (uint32_t)h;
  __DSB();
  DMA2D->CR |= DMA2D_CR_START;
  while (DMA2D->CR & DMA2D_CR_START)
  {
  }
}

static uint16_t mix(uint16_t bg, uint16_t fg, int a) /* a: 0 to 16 */
{
  int r = (bg >> 11) + ((((fg >> 11) - (bg >> 11)) * a) / 16);
  int g = ((bg >> 5) & 63) + (((((fg >> 5) & 63) - ((bg >> 5) & 63)) * a) / 16);
  int b = (bg & 31) + ((((fg & 31) - (bg & 31)) * a) / 16);
  return (uint16_t)((r << 11) | (g << 5) | b);
}

/* Draws part of an opacity map over a plain background colour. The background is given,
 * not read back, because reading the external memory is slow. */
static void stamp(const uint8_t *px, int stride, int x, int y, int w, int h, uint16_t color,
                  uint16_t bg)
{
  uint16_t shade[17];
  for (int a = 0; a <= 16; a++)
  {
    shade[a] = mix(bg, color, a);
  }
  for (int row = 0; row < h; row++, px += stride)
  {
    uint16_t *dst = &fb[(y + row) * LCD_W + x];
    for (int col = 0; col < w; col++)
    {
      const int a = (px[col] + 8) / 16;
      if (a > 0)
      {
        dst[col] = shade[a];
      }
    }
  }
}

static void mask_at(const mask_t *m, int cx, int cy, uint16_t color, uint16_t bg)
{
  stamp(m->px, m->w, cx - m->w / 2, cy - m->h / 2, m->w, m->h, color, bg);
}

/* Large disc with smooth left and right edges, row by row */
static void big_disc(int cx, int cy, int r, uint16_t color, uint16_t bg)
{
  for (int dy = -r; dy <= r; dy++)
  {
    const float half = sqrtf((float)(r * r - dy * dy));
    const int w = (int)half;
    fill(cx - w, cy + dy, 2 * w + 1, 1, color);
    const uint16_t edge = mix(bg, color, (int)(16.0f * (half - (float)w)));
    uint16_t *row = &fb[(cy + dy) * LCD_W + cx];
    row[-w - 1] = edge;
    row[w + 1] = edge;
  }
}

/* Rectangle with corners from a disc of the same radius */
static void round_rect(int x, int y, int w, int h, const mask_t *disc, uint16_t color,
                       uint16_t bg)
{
  const int r = disc->w / 2;
  fill(x + r, y, w - 2 * r, h, color);
  fill(x, y + r, r, h - 2 * r, color);
  fill(x + w - r, y + r, r, h - 2 * r, color);
  stamp(disc->px, 2 * r, x, y, r, r, color, bg);
  stamp(disc->px + r, 2 * r, x + w - r, y, r, r, color, bg);
  stamp(disc->px + 2 * r * r, 2 * r, x, y + h - r, r, r, color, bg);
  stamp(disc->px + 2 * r * r + r, 2 * r, x + w - r, y + h - r, r, r, color, bg);
}

static int text_width(const char *s, const font_t *font)
{
  int w = 0;
  for (; *s != '\0'; s++)
  {
    w += font->glyphs[*s - ' '].advance;
  }
  return w;
}

static void text(int x, int y, const char *s, const font_t *font, uint16_t color, uint16_t bg)
{
  for (; *s != '\0'; s++)
  {
    const glyph_t *g = &font->glyphs[*s - ' '];
    stamp(&font->px[g->offset], g->w, x, y, g->w, font->height, color, bg);
    x += g->advance;
  }
}

static void text_centred(int cx, int y, const char *s, const font_t *font, uint16_t color,
                         uint16_t bg)
{
  text(cx - text_width(s, font) / 2, y, s, font, color, bg);
}

/* ---- Page contents ------------------------------------------------------- */

/* Everything that can be touched has an id: one of these, or a row or tab number. */
typedef enum
{
  HIT_NONE,
  HIT_SPEAKER,
  HIT_MINUS,
  HIT_VOLUME,
  HIT_PLUS,
  HIT_MIC,
  HIT_TO_MIC,
  HIT_TO_EQ,
  HIT_EQ_GRAPH,
  HIT_PRESET, /* five presets */
  HIT_EQ_ON = HIT_PRESET + 5,
  HIT_SOFT,
  HIT_TEST,
  HIT_RESET,
  HIT_PAD,
  HIT_VOICE_PAD,
  HIT_SOUND, /* one per sound */
  HIT_MEDIA_VOLUME = HIT_SOUND + SOUNDS_MAX, /* two choices */
  HIT_MEDIA_SEEK = HIT_MEDIA_VOLUME + 2, /* two choices */
  HIT_TAB = HIT_MEDIA_SEEK + 2, /* one per page */
  HIT_ROW = HIT_TAB + PAGES
} hit_t;

typedef struct
{
  int16_t x, y, w, h;
} box_t;

static bool inside(const box_t *b, int x, int y)
{
  return (x >= b->x) && (x < b->x + b->w) && (y >= b->y) && (y < b->y + b->h);
}

/* Rows: one setting each */
typedef enum
{
  ROW_SLIDER,
  ROW_SWITCH,
  ROW_CHOICE
} row_type_t;

typedef struct
{
  uint8_t page, type, setting;
  int16_t y;
  const char *label;
  const char *unit;            /* slider */
  uint8_t step;                /* slider */
  uint8_t count;               /* choice */
  int16_t x;                   /* choice: left edge of the first button */
  const char *const *names;    /* choice */
  uint8_t first;               /* choice: value of the first button, for a second row */
} row_t;

static const char *const voice_names[] = {"Normal", "Deep", "High", "Robot", "Radio",
                                         "Whisper", "Alien", "Monster", "Choir", "Cave", "Anonymous"};
static const char *const method_names[] = {"Off", "Beam", "Subtract", "Wiener", "Clear", "Focus"};
static const char *const method_help[] = {
  "No processing: the average of both microphones",
  "Points both microphones at you. Most natural, removes little noise",
  "Beam + spectral subtraction. Simple, may leave watery sounds",
  "Beam + Wiener filter. Strong and smooth",
  "Beam + log-spectral gain + less room sound. Best for calls",
  "Clear + turns down sound from other directions than yours",
};
static const char *const output_names[] = {"Stereo", "Mono", "Swap L/R"};
static const char *const sleep_names[] = {"Never", "1 min", "5 min", "15 min"};
static const char *const colour_names[] = {"Mint", "Blue", "Violet", "Pink"};

#define ROW_H 30
#define SLIDER_X 184
#define SLIDER_W 216

static const row_t rows[] = {
  {PAGE_EFFECTS, ROW_SLIDER, SET_REVERB, 28, "Reverb", "%", 5},
  {PAGE_EFFECTS, ROW_SLIDER, SET_WIDTH, 59, "Stereo width", "%", 5},
  {PAGE_EFFECTS, ROW_SLIDER, SET_CROSSFEED, 90, "Crossfeed", "%", 5},
  {PAGE_EFFECTS, ROW_SWITCH, SET_NIGHT, 121, "Night mode: evens out loud and quiet"},
  {PAGE_EFFECTS, ROW_CHOICE, SET_VOICE, 153, "My voice", NULL, 0, 5, 96, voice_names},
  {PAGE_EFFECTS, ROW_CHOICE, SET_VOICE, 187, NULL, NULL, 0, 6, 8, voice_names + 5, 5},

  {PAGE_MIC, ROW_CHOICE, SET_METHOD, 28, NULL, NULL, 0, 6, 8, method_names},
  {PAGE_MIC, ROW_SLIDER, SET_REDUCTION, 78, "Noise reduction", "dB", 1},
  {PAGE_MIC, ROW_SWITCH, SET_AUTO_LEVEL, 108, "Automatic level"},
  {PAGE_MIC, ROW_SLIDER, SET_GAIN, 138, "Manual gain", "dB", 1},

  {PAGE_ROUTING, ROW_SLIDER, SET_PC_TO_PHONES, 28, "PC to headphones", "%", 5},
  {PAGE_ROUTING, ROW_SLIDER, SET_MIC_TO_PHONES, 59, "Mic to headphones", "%", 5},
  {PAGE_ROUTING, ROW_SLIDER, SET_PC_TO_USB, 90, "PC to USB mic", "%", 5},
  {PAGE_ROUTING, ROW_SLIDER, SET_MIC_TO_USB, 121, "Mic to USB mic", "%", 5},
  {PAGE_ROUTING, ROW_SWITCH, SET_DUCK, 152, "Lower the PC sound while I talk"},
  {PAGE_ROUTING, ROW_CHOICE, SET_OUTPUT, 192, "Headphones", NULL, 0, 3, 184, output_names},

  {PAGE_SETTINGS, ROW_SWITCH, SET_SHOW_WAVE, 26, "Waveform on the Home page"},
  {PAGE_SETTINGS, ROW_SWITCH, SET_SHOW_CPU, 54, "CPU load in the top bar"},
  {PAGE_SETTINGS, ROW_SWITCH, SET_HOLD_TO_TALK, 82, "Hold the mic button on Home to talk"},
  {PAGE_SETTINGS, ROW_SWITCH, SET_ECHO, 110, "Echo cancellation for loudspeakers"},
  {PAGE_SETTINGS, ROW_CHOICE, SET_SLEEP, 140, "Screen off", NULL, 0, 4, 112, sleep_names},
  {PAGE_SETTINGS, ROW_CHOICE, SET_COLOUR, 173, "Colour", NULL, 0, 4, 112, colour_names},
};
#define ROWS (sizeof rows / sizeof rows[0])

/* Other touch areas; larger than the drawing where there is room */
#define BUTTON_Y 178 /* centre of the round buttons */
#define LABEL_Y 208
#define VOL_X 130
#define VOL_W 96
#define VOL_Y 188
#define VOL_MID (VOL_X + VOL_W / 2)
#define METER_X 356
#define VOLUME_STEPS (VOLUME_MAX_DB - VOLUME_MIN_DB)

#define PAD_X 240 /* joystick: centre, radius, distance of the icons */
#define PAD_Y 131
#define PAD_R 97
#define PAD_ICONS 69

#define FUN_Y 28 /* soundboard and voice pad */
#define FUN_H 204
#define SOUNDS_W 226
#define VOICE_X 242
#define VOICE_W 230

#define EQ_Y 28
#define EQ_H 144
#define EQ_STEP_DB (EQ_H / 24) /* pixels per dB */
#define EQ_BUTTON_Y 198

static const struct
{
  uint8_t page, id;
  box_t box;
} areas[] = {
  {PAGE_HOME, HIT_SPEAKER, {0, 148, 69, 86}},   {PAGE_HOME, HIT_MINUS, {69, 148, 51, 86}},
  {PAGE_HOME, HIT_VOLUME, {120, 148, 117, 86}}, {PAGE_HOME, HIT_PLUS, {237, 148, 52, 86}},
  {PAGE_HOME, HIT_MIC, {289, 148, 78, 86}},     {PAGE_HOME, HIT_TO_MIC, {370, 148, 110, 40}},
  {PAGE_HOME, HIT_TO_EQ, {370, 188, 110, 46}},  {PAGE_EQ, HIT_EQ_GRAPH, {0, 26, 480, 164}},
  {PAGE_EQ, HIT_PRESET, {8, 194, 55, 40}},      {PAGE_EQ, HIT_PRESET + 1, {63, 194, 55, 40}},
  {PAGE_EQ, HIT_PRESET + 2, {118, 194, 55, 40}}, {PAGE_EQ, HIT_PRESET + 3, {173, 194, 55, 40}},
  {PAGE_EQ, HIT_PRESET + 4, {228, 194, 55, 40}}, {PAGE_EQ, HIT_EQ_ON, {296, 194, 66, 40}},
  {PAGE_EQ, HIT_SOFT, {366, 194, 106, 40}},     {PAGE_MIC, HIT_TEST, {330, 176, 150, 58}},
  {PAGE_SETTINGS, HIT_RESET, {300, 204, 180, 31}},
  {PAGE_FUN, HIT_VOICE_PAD, {VOICE_X, 24, 480 - VOICE_X, 211}},
  {PAGE_MEDIA, HIT_PAD, {138, 26, 204, 208}},
  {PAGE_MEDIA, HIT_MEDIA_VOLUME, {0, 52, 130, 38}},
  {PAGE_MEDIA, HIT_MEDIA_VOLUME + 1, {0, 90, 130, 38}},
  {PAGE_MEDIA, HIT_MEDIA_SEEK, {350, 52, 130, 38}},
  {PAGE_MEDIA, HIT_MEDIA_SEEK + 1, {350, 90, 130, 38}},
};

static const struct
{
  const char *name;
  int8_t db[EQ_BANDS];
} presets[5] = {
  {"Flat", {0}},
  {"Bass", {6, 5, 4, 2, 0, 0, 0, 0, 0, 0}},
  {"Vocal", {-4, -3, -1, 1, 2, 4, 4, 2, 0, -1}},
  {"Bright", {0, 0, 0, 0, 0, 1, 2, 4, 5, 5}},
  {"Smile", {5, 4, 2, 0, -2, -2, 0, 2, 4, 5}},
};

static int active_preset(void) /* -1: own curve */
{
  for (int p = 0; p < 5; p++)
  {
    int same = 0;
    for (int b = 0; b < EQ_BANDS; b++)
    {
      same += (settings[SET_EQ_BAND + b] == presets[p].db[b]);
    }
    if (same == EQ_BANDS)
    {
      return p;
    }
  }
  return -1;
}

/* Response of the equaliser at every 8th pixel of the graph, band 0 in the first tenth */
#define EQ_POINTS (PANEL_W / 8 + 1)
static float eq_curve[EQ_POINTS];
static float eq_peak_db;

static void compute_eq_curve(void)
{
  float db[EQ_BANDS];
  for (int b = 0; b < EQ_BANDS; b++)
  {
    db[b] = settings[SET_EQ_BAND + b];
  }
  eq_peak_db = 0.0f;
  for (int i = 0; i < EQ_POINTS; i++)
  {
    const float octave = (float)(8 * i * EQ_BANDS) / (float)PANEL_W - 0.5f;
    eq_curve[i] = play_fx_eq_response_db(db, eq_band_hz[0] * powf(2.0f, octave));
    eq_peak_db = fmaxf(eq_peak_db, eq_curve[i]);
  }
}

/* ---- Widgets ------------------------------------------------------------- */

static hit_t pressed = HIT_NONE;

static uint16_t face_of(uint16_t face, int id)
{
  return ((int)pressed == id) ? mix(face, COL_TEXT, 5) : face;
}

static void pill(int x, int y, int w, int h, const char *label, bool on, int id)
{
  const uint16_t face = face_of(on ? accent : COL_BUTTON, id);
  round_rect(x, y, w, h, &disc_10, face, COL_BACK);
  text_centred(x + w / 2, y + (h - font_small.height) / 2, label, &font_small,
               on ? COL_BACK : COL_TEXT, face);
}

static void slider(int x, int y, int w, int pos, uint16_t color, uint16_t knob)
{
  round_rect(x - 3, y - 3, w + 6, 6, &disc_3, COL_BUTTON, COL_BACK);
  round_rect(x - 3, y - 3, pos + 6, 6, &disc_3, color, COL_BACK);
  mask_at(&disc_7, x + pos, y, knob, COL_BACK);
}

/* Left edge of a button in a row of choices. The buttons share the width equally; in the
 * second row of voices, longer words get wider buttons. */
static int choice_left(const row_t *r, int i)
{
  const int width = LCD_W - 8 - r->x;
  if (r->first == 0U)
  {
    return r->x + i * (width / r->count);
  }
  int words = 0, before = 0;
  for (int k = 0; k < r->count; k++)
  {
    const int w = text_width(r->names[k], &font_small);
    words += w;
    before += (k < i) ? w : 0;
  }
  return r->x + before + i * (width - words) / r->count;
}

static void draw_row(const row_t *r)
{
  const setting_range_t *range = &setting_range[r->setting];
  const int value = settings[r->setting];
  const int mid = r->y + ROW_H / 2;
  /* Manual gain has no effect while the level is automatic */
  const bool dim = (r->setting == SET_GAIN) && settings[SET_AUTO_LEVEL];
  const bool leak = (r->setting == SET_PC_TO_USB) && (value > 0);
  if (r->label != NULL)
  {
    text(12, mid - font_medium.height / 2, leak ? "Others hear the PC" : r->label, &font_medium,
         leak ? COL_OFF : (dim ? COL_DIM : COL_TEXT), COL_BACK);
  }
  if (r->type == ROW_SLIDER)
  {
    const int pos = (value - range->min) * SLIDER_W / (range->max - range->min);
    slider(SLIDER_X, mid, SLIDER_W, pos, leak ? COL_OFF : (dim ? COL_DIM : accent),
           dim ? COL_DIM : COL_TEXT);
    char s[12];
    snprintf(s, sizeof s, "%d %s", value, r->unit);
    text(468 - text_width(s, &font_medium), mid - font_medium.height / 2, s, &font_medium,
         dim ? COL_DIM : COL_TEXT, COL_BACK);
  }
  else if (r->type == ROW_SWITCH)
  {
    const uint16_t face = value ? accent : COL_BUTTON;
    round_rect(428, mid - 10, 40, 20, &disc_10, face, COL_BACK);
    mask_at(&disc_7, value ? 458 : 438, mid, COL_TEXT, face);
  }
  else
  {
    for (int i = 0; i < r->count; i++)
    {
      const int left = choice_left(r, i);
      pill(left, r->y, choice_left(r, i + 1) - left - 6, ROW_H, r->names[i], i + r->first == value, HIT_NONE - 1);
    }
  }
}

/* ---- Header and pages ---------------------------------------------------- */

static bool mic_is_off(const ui_status_t *st)
{
  const bool own = settings[SET_HOLD_TO_TALK] ? !talk_held : ui_mic_mute;
  return own || st->host_mic_mute;
}

static media_action_t last_action; /* shown for a moment in place of the title */
static uint32_t last_action_ms;

static void draw_header(const ui_status_t *st)
{
  static const char *const action_names[] = {"", "Play / pause", "Next", "Previous", "Forward",
                                             "Back", "Volume up", "Volume down"};
  const bool show = (last_action != MEDIA_NONE) && (HAL_GetTick() - last_action_ms < 1500U);
  text(PANEL_X, 5, show ? action_names[last_action] : "STM32 Audio Streamer", &font_medium,
       show ? accent : COL_TEXT, COL_BACK);
  int x = PANEL_X + PANEL_W;
  if (settings[SET_SHOW_CPU])
  {
    char s[16];
    snprintf(s, sizeof s, "CPU %u%%", (unsigned)st->cpu_load);
    x -= text_width("CPU 00%", &font_small); /* fixed place, so nothing jumps around */
    text(x, 6, s, &font_small, (st->cpu_load > 90U) ? COL_OFF : COL_DIM, COL_BACK);
    x -= 14;
  }
  if (!st->connected)
  {
    const char *s = "USB not connected";
    text(x - text_width(s, &font_small), 6, s, &font_small, COL_DIM, COL_BACK);
    return;
  }
  const bool off = mic_is_off(st);
  const struct
  {
    const char *label;
    uint16_t color;
  } tag[2] = {{off ? "Mic off" : (st->mic_in_use ? "Mic in use" : "Mic idle"),
               off ? COL_OFF : (st->mic_in_use ? COL_MIC : COL_GRID)},
              {st->playing ? "Playing" : "Not playing", st->playing ? accent : COL_GRID}};
  for (int i = 0; i < 2; i++)
  {
    x -= text_width(tag[i].label, &font_small);
    text(x, 6, tag[i].label, &font_small, COL_DIM, COL_BACK);
    x -= 9;
    mask_at(&disc_3, x, 13, tag[i].color, COL_BACK);
    x -= 14;
  }
}

/* Left edge of a tab. Longer names get wider tabs. */
static int tab_left(int i)
{
  int words = 0, before = 0;
  for (int k = 0; k < PAGES; k++)
  {
    const int w = text_width(page_name[k], &font_medium);
    words += w;
    before += (k < i) ? w : 0;
  }
  return before + i * (LCD_W - words) / PAGES;
}

static void draw_tabs(void)
{
  fill(0, TAB_Y - 3, LCD_W, LCD_H - TAB_Y + 3, COL_PANEL);
  for (int i = 0; i < PAGES; i++)
  {
    const bool on = (i == ui_page);
    const int x = tab_left(i), w = tab_left(i + 1) - x;
    uint16_t bg = COL_PANEL;
    if (on || ((int)pressed == HIT_TAB + i))
    {
      bg = COL_GRID;
      round_rect(x + 1, TAB_Y, w - 2, 30, &disc_10, bg, COL_PANEL);
      if (on)
      {
        fill(x + w / 3, TAB_Y + 26, w - 2 * (w / 3), 3, accent);
      }
    }
    text_centred(x + w / 2, TAB_Y + 7, page_name[i], &font_medium, on ? COL_TEXT : COL_DIM,
                 bg);
  }
}

static void draw_wave(const float *wave, int top_y, int height)
{
  /* Zoom in by powers of two so that quiet music stays visible. */
  static int zoom = 1;
  float peak = 0.0f;
  for (uint32_t i = 0; i < WAVE_POINTS; i++)
  {
    peak = fmaxf(peak, fabsf(wave[i]));
  }
  while ((zoom > 1) && (peak * (float)zoom > 1.0f))
  {
    zoom /= 2;
  }
  if ((zoom < 64) && (peak > 0.0005f) && (peak * (float)zoom < 0.4f))
  {
    zoom *= 2;
  }

  const int half = height / 2 - 2;
  const int mid = top_y + height / 2;
  round_rect(PANEL_X, top_y, PANEL_W, height, &disc_10, COL_PANEL, COL_BACK);
  fill(PANEL_X, mid, PANEL_W, 1, COL_GRID);
  char s[8];
  snprintf(s, sizeof s, "x%d", zoom);
  text(PANEL_X + 8, top_y + 1, s, &font_small, COL_DIM, COL_PANEL);

  int prev = mid;
  for (uint32_t i = 0; i < WAVE_POINTS; i++)
  {
    const float v = fmaxf(-1.0f, fminf(1.0f, wave[i] * (float)zoom));
    const int y = mid - (int)lroundf(v * (float)half);
    const int from = (i == 0U) ? y : prev;
    const int top = (from < y) ? from : y, bottom = (from < y) ? y : from;
    for (int row = top; row <= bottom + 1; row++) /* two pixels thick */
    {
      fb[row * LCD_W + PANEL_X + (int)i] = accent;
    }
    prev = y;
  }
}

/* Green, from -24 dBFS over yellow (-12) to orange (-6), and red from -3 dBFS */
static uint16_t level_colour(float db)
{
  const uint16_t green = RGB(64, 210, 120), yellow = RGB(250, 214, 64);
  if (db >= -3.0f)
  {
    return COL_OFF;
  }
  if (db >= -12.0f)
  {
    return mix(yellow, COL_MIC, (int)fminf(16.0f, (db + 12.0f) * (16.0f / 6.0f)));
  }
  return mix(green, yellow, (int)fmaxf(0.0f, (db + 24.0f) * (16.0f / 12.0f)));
}

static void draw_spectrum(const float *db, int top_y, int height)
{
  round_rect(PANEL_X, top_y, PANEL_W, height, &disc_10, COL_PANEL, COL_BACK);
  for (int d = 20; d < 100; d += 20)
  {
    fill(PANEL_X, top_y + d * height / 100, PANEL_W, 1, COL_GRID);
  }
  for (uint32_t b = 0; b < SPECTRUM_BARS; b++)
  {
    int h = (int)lroundf((db[b] - SPECTRUM_FLOOR_DB) * (float)height / 100.0f);
    h = (h < 0) ? 0 : ((h > height) ? height : h);
    /* Colour by height: blue, then the accent colour, then orange near full scale */
    for (int y = 0; y < h; y += 6)
    {
      const int part = (h - y < 6) ? h - y : 6;
      const int level = (y * 32) / height;
      const uint16_t c = (level < 16) ? mix(RGB(62, 110, 255), accent, level)
                                      : mix(accent, COL_MIC, level - 16);
      fill(PANEL_X + 8 * (int)b + 1, top_y + height - y - part, 6, part, c);
    }
  }
  static const char *const db_label[] = {"-20", "-40", "-60", "-80"};
  for (int i = 0; i < 4; i++)
  {
    text(PANEL_X + PANEL_W - 24, top_y + (20 * i + 20) * height / 100 - 14, db_label[i],
         &font_small, COL_DIM, COL_PANEL);
  }

  static const struct
  {
    float hz;
    const char *label;
  } tick[] = {{50, "50"},     {100, "100"},   {200, "200"}, {500, "500"},
              {1000, "1k"},   {2000, "2k"},   {5000, "5k"}, {10000, "10k"}};
  for (uint32_t i = 0; i < sizeof tick / sizeof tick[0]; i++)
  {
    const float pos = log10f(tick[i].hz / SPECTRUM_FMIN_HZ) /
                      log10f(SPECTRUM_FMAX_HZ / SPECTRUM_FMIN_HZ);
    text_centred(PANEL_X + (int)lroundf(pos * (float)PANEL_W), top_y + height + 1,
                 tick[i].label, &font_small, COL_DIM, COL_BACK);
  }
}

static void round_button(int cx, const mask_t *disc, const mask_t *icon, uint16_t face,
                         uint16_t ink, hit_t id)
{
  face = face_of(face, id);
  mask_at(disc, cx, BUTTON_Y, face, COL_BACK);
  mask_at(icon, cx, BUTTON_Y, ink, face);
}

static void draw_home(const analysis_result_t *a, const ui_status_t *st)
{
  if (settings[SET_SHOW_WAVE])
  {
    draw_wave(a->wave, 27, 38);
    draw_spectrum(a->smooth_db, 69, 63);
  }
  else
  {
    draw_spectrum(a->smooth_db, 27, 105);
  }

  const bool speaker_off = ui_speaker_mute || st->host_speaker_mute;
  const bool mic_off = mic_is_off(st);
  const bool hold = settings[SET_HOLD_TO_TALK];
  round_button(38, &disc_26, speaker_off ? &icon_speaker_off : &icon_speaker,
               speaker_off ? COL_OFF : COL_BUTTON, COL_TEXT, HIT_SPEAKER);
  round_button(96, &disc_20, &icon_minus, COL_BUTTON, COL_TEXT, HIT_MINUS);
  round_button(260, &disc_20, &icon_plus, COL_BUTTON, COL_TEXT, HIT_PLUS);
  round_button(322, &disc_26, mic_off ? &icon_mic_off : &icon_mic,
               mic_off ? COL_OFF : COL_MIC, mic_off ? COL_TEXT : COL_BACK, HIT_MIC);
  text_centred(38, LABEL_Y, speaker_off ? "Muted" : "Speaker", &font_small,
               speaker_off ? COL_OFF : COL_DIM, COL_BACK);
  /* The others in a call hear their own voice if the PC sound goes to the microphone */
  const bool leak = settings[SET_PC_TO_USB] > 0;
  text_centred(322, LABEL_Y, leak ? (mic_off ? "PC sound" : "Mic + PC") : mic_off ? (hold ? "Hold to talk" : "Muted") : (hold ? "Talking" : "Mic"),
               &font_small, (mic_off || leak) ? COL_OFF : COL_DIM, COL_BACK);

  /* Volume */
  const int volume = settings[SET_VOLUME];
  char s[16];
  snprintf(s, sizeof s, "%d dB", volume);
  text_centred(VOL_MID, 153, s, &font_large, speaker_off ? COL_DIM : COL_TEXT, COL_BACK);
  slider(VOL_X, VOL_Y, VOL_W, (volume - VOLUME_MIN_DB) * VOL_W / VOLUME_STEPS,
         speaker_off ? COL_DIM : accent, COL_TEXT);
  text_centred(VOL_MID, LABEL_Y, "Volume", &font_small, COL_DIM, COL_BACK);

  /* Microphone level: 9 steps of 6 dB. The last one lights from -3 dBFS */
  const int lit = mic_off ? 0 : (int)((st->mic_db + 57.0f) / 6.0f);
  for (int i = 0; i < 9; i++)
  {
    fill(METER_X, BUTTON_Y + 22 - 6 * i, 6, 4,
         (i < lit) ? level_colour(6.0f * (float)i - 51.0f) : COL_BUTTON);
  }

  snprintf(s, sizeof s, "Mic: %s", method_names[settings[SET_METHOD]]);
  pill(376, 151, 96, 30, s, settings[SET_METHOD] != MIC_OFF, HIT_TO_MIC);
  const int preset = active_preset();
  snprintf(s, sizeof s, "EQ: %s",
           !settings[SET_EQ_ON] ? "Off" : ((preset < 0) ? "Custom" : presets[preset].name));
  pill(376, 190, 96, 30, s, settings[SET_EQ_ON] && (preset != 0), HIT_TO_EQ);
}

static joy_direction_t joystick;       /* where the finger pushes it now */
static int stick_x, stick_y;           /* finger, relative to the centre */

static void draw_media(void)
{
  static const struct
  {
    joy_direction_t direction;
    int8_t x, y;
    const mask_t *icon;
  } arms[] = {{JOY_UP, 0, -PAD_ICONS, &icon_louder},
              {JOY_DOWN, 0, PAD_ICONS, &icon_quieter},
              {JOY_LEFT, -PAD_ICONS, 0, &icon_previous},
              {JOY_RIGHT, PAD_ICONS, 0, &icon_next}};
  big_disc(PAD_X, PAD_Y, PAD_R, COL_PANEL, COL_BACK);
  for (int i = 0; i < 4; i++)
  {
    const bool on = (joystick == arms[i].direction);
    if (on)
    {
      big_disc(PAD_X + arms[i].x, PAD_Y + arms[i].y, 24, COL_GRID, COL_PANEL);
    }
    mask_at(arms[i].icon, PAD_X + arms[i].x, PAD_Y + arms[i].y, on ? accent : COL_TEXT,
            on ? COL_GRID : COL_PANEL);
  }

  /* The stick follows the finger, up to 14 pixels from the centre */
  int x = 0, y = 0;
  if (joystick != JOY_NONE)
  {
    const float length = sqrtf((float)(stick_x * stick_x + stick_y * stick_y));
    const float scale = (length > 14.0f) ? 14.0f / length : 1.0f;
    x = (int)lroundf((float)stick_x * scale);
    y = (int)lroundf((float)stick_y * scale);
  }
  const uint16_t face = (joystick != JOY_NONE) ? accent : COL_BUTTON;
  big_disc(PAD_X + x, PAD_Y + y, 30, face, COL_PANEL);
  mask_at(&icon_play, PAD_X + x, PAD_Y + y, (joystick != JOY_NONE) ? COL_BACK : COL_TEXT, face);

  text(12, 34, "Volume of the", &font_small, COL_DIM, COL_BACK);
  pill(8, 56, 110, 30, "PC", !settings[SET_MEDIA_VOLUME], HIT_MEDIA_VOLUME);
  pill(8, 94, 110, 30, "Board", settings[SET_MEDIA_VOLUME], HIT_MEDIA_VOLUME + 1);
  text(366, 34, "Skip video with", &font_small, COL_DIM, COL_BACK);
  pill(362, 56, 110, 30, "Arrow keys", !settings[SET_MEDIA_SEEK], HIT_MEDIA_SEEK);
  pill(362, 94, 110, 30, "Media keys", settings[SET_MEDIA_SEEK], HIT_MEDIA_SEEK + 1);

  text(362, 172, "Once: next track", &font_small, COL_DIM, COL_BACK);
  text(362, 188, "Twice or hold:", &font_small, COL_DIM, COL_BACK);
  text(362, 204, "skip in the video", &font_small, COL_DIM, COL_BACK);

  text(12, 140, "Blue button", &font_small, COL_TEXT, COL_BACK);
  text(12, 156, "1x  play / pause", &font_small, COL_DIM, COL_BACK);
  text(12, 171, "2x  next", &font_small, COL_DIM, COL_BACK);
  text(12, 186, "3x  previous", &font_small, COL_DIM, COL_BACK);
  text(12, 201, "Hold: volume up", &font_small, COL_DIM, COL_BACK);
  text(12, 216, "1x + hold: down", &font_small, COL_DIM, COL_BACK);
}

static void draw_eq(void)
{
  const bool on = settings[SET_EQ_ON];
  const int mid = EQ_Y + EQ_H / 2;
  round_rect(PANEL_X, EQ_Y, PANEL_W, EQ_H, &disc_10, COL_PANEL, COL_BACK);
  for (int db = -6; db <= 6; db += 6)
  {
    fill(PANEL_X, mid - db * EQ_STEP_DB, PANEL_W, 1, COL_GRID);
  }
  text(PANEL_X + 4, mid - 6 * EQ_STEP_DB - 14, "+6", &font_small, COL_DIM, COL_PANEL);
  text(PANEL_X + 4, mid + 6 * EQ_STEP_DB - 14, "-6", &font_small, COL_DIM, COL_PANEL);

  const uint16_t ink = on ? accent : COL_DIM;
  const uint16_t shade = mix(COL_PANEL, ink, 4);
  int prev = 0;
  for (int px = 0; px < PANEL_W; px++)
  {
    const float part = (float)(px % 8) * 0.125f;
    const float db = eq_curve[px / 8] + part * (eq_curve[px / 8 + 1] - eq_curve[px / 8]);
    int y = mid - (int)lroundf(db * (float)EQ_STEP_DB);
    y = (y < EQ_Y + 1) ? EQ_Y + 1 : ((y > EQ_Y + EQ_H - 3) ? EQ_Y + EQ_H - 3 : y);
    /* Shaded between the curve and 0 dB */
    fill(PANEL_X + px, (y < mid) ? y : mid, 1, (y < mid) ? mid - y : y - mid, shade);
    const int from = (px == 0) ? y : prev;
    fill(PANEL_X + px, (from < y) ? from : y, 1, abs(from - y) + 2, ink);
    prev = y;
  }
  static const char *const hz[EQ_BANDS] = {"31", "62", "125", "250", "500",
                                           "1k", "2k", "4k", "8k", "16k"};
  for (int b = 0; b < EQ_BANDS; b++)
  {
    const int x = PANEL_X + (2 * b + 1) * PANEL_W / (2 * EQ_BANDS);
    const int db = settings[SET_EQ_BAND + b];
    int y = mid - db * EQ_STEP_DB;
    y = (y < EQ_Y + 7) ? EQ_Y + 7 : ((y > EQ_Y + EQ_H - 7) ? EQ_Y + EQ_H - 7 : y);
    mask_at(&disc_7, x, y, on ? COL_TEXT : COL_DIM, COL_PANEL);
    text_centred(x, EQ_Y + EQ_H + 3, hz[b], &font_small, COL_DIM, COL_BACK);
  }

  const int preset = active_preset();
  for (int i = 0; i < 5; i++)
  {
    pill(8 + 55 * i, EQ_BUTTON_Y, 51, 30, presets[i].name, i == preset, HIT_PRESET + i);
  }
  pill(300, EQ_BUTTON_Y, 62, 30, on ? "EQ on" : "EQ off", on, HIT_EQ_ON);
  pill(370, EQ_BUTTON_Y, 102, 30, "Soft treble", settings[SET_SOFT_TREBLE], HIT_SOFT);
}

static void draw_mic(const ui_status_t *st)
{
  text(12, 61, method_help[settings[SET_METHOD]], &font_small, COL_DIM, COL_BACK);

  text(12, 178, "Level", &font_small, COL_DIM, COL_BACK);
  const int w = (int)fmaxf(0.0f, fminf(200.0f, (st->mic_db + 60.0f) * (200.0f / 60.0f)));
  fill(90, 182, 200, 8, COL_BUTTON);
  for (int x = 0; x < w; x += 5) /* 1.5 dB each */
  {
    fill(90 + x, 182, (w - x < 5) ? w - x : 5, 8, level_colour(0.3f * (float)(x + 5) - 60.0f));
  }

  /* Tried on the board: a talker at the left gives a negative delay, so the microphone
     marked left is number 2 */
  text(12, 204, "Left / right", &font_small, COL_DIM, COL_BACK);
  round_rect(90, 208, 200, 6, &disc_3, COL_BUTTON, COL_BACK);
  fill(189, 205, 2, 12, COL_GRID);
  const float d = fmaxf(-4.0f, fminf(4.0f, st->mic_delay));
  mask_at(&disc_7, 190 + (int)lroundf(23.0f * d), 211, (st->speech > 0.5f) ? COL_MIC : COL_DIM,
          COL_BACK);

  if (st->echo_active && settings[SET_ECHO])
  {
    char e[24];
    snprintf(e, sizeof e, "Echo filter: -%d dB", (int)fmaxf(0.0f, st->echo_db));
    text_centred(401, 222, e, &font_small, COL_DIM, COL_BACK);
  }

  float left;
  const voice_test_t test = audio_voice_test_state(&left);
  char s[24] = "Record 5 s and listen";
  if (test != VOICE_TEST_OFF)
  {
    snprintf(s, sizeof s, "%s %d s", (test == VOICE_TEST_RECORD) ? "Recording" : "Playing",
             (int)left + 1);
  }
  const uint16_t face = face_of((test == VOICE_TEST_RECORD) ? COL_OFF
                                : (test == VOICE_TEST_PLAY) ? accent : COL_BUTTON, HIT_TEST);
  round_rect(330, 178, 142, 40, &disc_10, face, COL_BACK);
  text_centred(401, 191, s, &font_small, (test == VOICE_TEST_PLAY) ? COL_BACK : COL_TEXT, face);
}

/* The voice pad: finger position from -1 to 1, kept after the finger is lifted */
static float voice_across, voice_up;

static box_t sound_box(int i)
{
  const int columns = (sound_count > 4U) ? 2 : 1;
  const int lines = ((int)sound_count + columns - 1) / columns;
  const int w = SOUNDS_W / columns, h = FUN_H / lines;
  return (box_t){(int16_t)(8 + (i % columns) * w), (int16_t)(FUN_Y + (i / columns) * h),
                 (int16_t)w, (int16_t)h};
}

static void draw_fun(void)
{
  float progress;
  const int playing = soundboard_playing(&progress);
  for (int i = 0; i < (int)sound_count; i++)
  {
    const box_t b = sound_box(i);
    const int w = b.w - 6, h = b.h - 6;
    pill(b.x, b.y, w, h, sounds[i].name, i == playing, HIT_SOUND + i);
    if (i == playing)
    {
      fill(b.x + 10, b.y + h - 10, w - 20, 3, mix(accent, COL_BACK, 5));
      fill(b.x + 10, b.y + h - 10, (int)((float)(w - 20) * progress), 3, COL_BACK);
    }
  }

  const int cx = VOICE_X + VOICE_W / 2, cy = FUN_Y + (FUN_H - 6) / 2;
  round_rect(VOICE_X, FUN_Y, VOICE_W, FUN_H - 6, &disc_10, COL_PANEL, COL_BACK);
  fill(cx, FUN_Y + 26, 1, FUN_H - 58, COL_GRID);
  fill(VOICE_X + 42, cy, VOICE_W - 84, 1, COL_GRID);
  text_centred(cx, FUN_Y + 6, "echo", &font_small, COL_DIM, COL_PANEL);
  text_centred(cx, FUN_Y + FUN_H - 28, "robot", &font_small, COL_DIM, COL_PANEL);
  text_centred(VOICE_X + 22, cy - 7, "deep", &font_small, COL_DIM, COL_PANEL);
  text_centred(VOICE_X + VOICE_W - 22, cy - 7, "high", &font_small, COL_DIM, COL_PANEL);
  if (pressed == HIT_VOICE_PAD)
  {
    big_disc(cx + (int)(voice_across * (float)(VOICE_W / 2 - 22)),
             cy - (int)(voice_up * (float)(FUN_H / 2 - 25)), 18, accent, COL_PANEL);
  }
  else
  {
    big_disc(cx, cy, 18, COL_BUTTON, COL_PANEL);
    text_centred(cx, cy + 26, "Hold and talk", &font_small, COL_TEXT, COL_PANEL);
  }
}

static void draw_page(const analysis_result_t *a, const ui_status_t *st)
{
  for (uint32_t i = 0; i < ROWS; i++)
  {
    if (rows[i].page == ui_page)
    {
      draw_row(&rows[i]);
    }
  }
  switch (ui_page)
  {
    case PAGE_HOME:
      draw_home(a, st);
      break;
    case PAGE_MEDIA:
      draw_media();
      break;
    case PAGE_EQ:
      draw_eq();
      break;
    case PAGE_EFFECTS:
      text(12, 219, "Crossfeed: headphones sound more like loudspeakers in front of you",
           &font_small, COL_DIM, COL_BACK);
      break;
    case PAGE_MIC:
      draw_mic(st);
      break;
    case PAGE_FUN:
      draw_fun();
      break;
    case PAGE_SETTINGS:
      text(12, 205, "Settings are saved automatically", &font_small, COL_DIM, COL_BACK);
      text(12, 219, "Version " FIRMWARE_VERSION " (" BUILD_ID ")", &font_small, COL_DIM, COL_BACK);
      pill(306, 206, 166, 26, reset_armed ? "Tap again to reset" : "Reset all settings",
           reset_armed, HIT_RESET);
      break;
    default:
      break;
  }
}

/* ---- Touch --------------------------------------------------------------- */

static void go_to(int page)
{
  ui_page = page;
  reset_armed = false;
}

static void touch_row(const row_t *r, int x, bool first)
{
  const setting_range_t *range = &setting_range[r->setting];
  if (r->type == ROW_SLIDER)
  {
    const float v = (float)((x - SLIDER_X) * (range->max - range->min)) / (float)SLIDER_W;
    settings_set(r->setting, range->min + r->step * (int)lroundf(v / (float)r->step));
  }
  else if (first && (r->type == ROW_SWITCH))
  {
    settings_set(r->setting, !settings[r->setting]);
  }
  else if (first && (x >= r->x))
  {
    int i = 0;
    while ((i < r->count - 1) && (x >= choice_left(r, i + 1)))
    {
      i++;
    }
    settings_set(r->setting, r->first + i);
  }
}

/* Position from the centre as -1 to 1; nothing happens close to the centre */
static float pad_axis(int distance, int reach)
{
  const float v = (float)distance / (float)reach;
  const float a = fminf((fabsf(v) - 0.12f) / 0.88f, 1.0f);
  return (a <= 0.0f) ? 0.0f : ((v < 0.0f) ? -a : a);
}

static void touch_voice_pad(int x, int y)
{
  voice_across = pad_axis(x - (VOICE_X + VOICE_W / 2), VOICE_W / 2 - 22);
  voice_up = pad_axis(FUN_Y + (FUN_H - 6) / 2 - y, FUN_H / 2 - 25);
}

/* Draws the equaliser curve with the finger */
static void touch_eq(int x, int y, bool first)
{
  static int last_band, last_db;
  int band = (x - PANEL_X) * EQ_BANDS / PANEL_W;
  band = (band < 0) ? 0 : ((band >= EQ_BANDS) ? EQ_BANDS - 1 : band);
  const int db = (int)lroundf((float)(EQ_Y + EQ_H / 2 - y) / (float)EQ_STEP_DB);
  if (first)
  {
    last_band = band;
    settings_set(SET_EQ_ON, 1);
  }
  /* A fast finger skips bands: fill them in with a straight line */
  const int n = abs(band - last_band);
  for (int i = 1; i <= n; i++)
  {
    settings_set((setting_t)(SET_EQ_BAND + last_band + ((band > last_band) ? i : -i)),
                 last_db + (db - last_db) * i / n);
  }
  settings_set((setting_t)(SET_EQ_BAND + band), db);
  last_band = band;
  last_db = db;
}

static hit_t find_hit(int x, int y)
{
  if (y >= TAB_Y - 3)
  {
    int i = 0;
    while ((i < PAGES - 1) && (x >= tab_left(i + 1)))
    {
      i++;
    }
    return (hit_t)(HIT_TAB + i);
  }
  for (int i = 0; (ui_page == PAGE_FUN) && (i < (int)sound_count); i++)
  {
    const box_t b = sound_box(i);
    if (inside(&b, x, y))
    {
      return (hit_t)(HIT_SOUND + i);
    }
  }
  for (uint32_t i = 0; i < sizeof areas / sizeof areas[0]; i++)
  {
    if ((areas[i].page == ui_page) && inside(&areas[i].box, x, y))
    {
      return (hit_t)areas[i].id;
    }
  }
  for (uint32_t i = 0; i < ROWS; i++)
  {
    if ((rows[i].page == ui_page) && (y >= rows[i].y) && (y < rows[i].y + ROW_H))
    {
      return (hit_t)(HIT_ROW + (int)i);
    }
  }
  return HIT_NONE;
}

static void first_touch(void)
{
  if (pressed != HIT_RESET)
  {
    reset_armed = false;
  }
  if ((pressed >= HIT_TAB) && (pressed < HIT_ROW))
  {
    go_to((int)pressed - HIT_TAB);
    return;
  }
  if ((pressed >= HIT_PRESET) && (pressed < HIT_EQ_ON))
  {
    for (int b = 0; b < EQ_BANDS; b++)
    {
      settings_set((setting_t)(SET_EQ_BAND + b), presets[pressed - HIT_PRESET].db[b]);
    }
    settings_set(SET_EQ_ON, 1);
    return;
  }
  if ((pressed >= HIT_SOUND) && (pressed < HIT_MEDIA_VOLUME))
  {
    float progress;
    const int sound = (int)pressed - HIT_SOUND;
    soundboard_play((soundboard_playing(&progress) == sound) ? -1 : sound);
    return;
  }
  if ((pressed >= HIT_MEDIA_VOLUME) && (pressed < HIT_TAB))
  {
    const int i = (int)pressed - HIT_MEDIA_VOLUME;
    settings_set((i < 2) ? SET_MEDIA_VOLUME : SET_MEDIA_SEEK, i % 2);
    return;
  }
  float left;
  switch (pressed)
  {
    case HIT_SPEAKER:
      ui_speaker_mute = !ui_speaker_mute;
      break;
    case HIT_MIC:
      ui_mic_mute = !settings[SET_HOLD_TO_TALK] && !ui_mic_mute;
      break;
    case HIT_TO_MIC:
      go_to(PAGE_MIC);
      break;
    case HIT_TO_EQ:
      go_to(PAGE_EQ);
      break;
    case HIT_EQ_ON:
      settings_set(SET_EQ_ON, !settings[SET_EQ_ON]);
      break;
    case HIT_SOFT:
      settings_set(SET_SOFT_TREBLE, !settings[SET_SOFT_TREBLE]);
      break;
    case HIT_TEST:
      audio_voice_test(audio_voice_test_state(&left) == VOICE_TEST_OFF);
      break;
    case HIT_RESET:
      if (reset_armed)
      {
        settings_reset();
      }
      reset_armed = !reset_armed;
      break;
    default:
      break;
  }
}

static void media_key(media_action_t action)
{
  const bool arrows = !settings[SET_MEDIA_SEEK];
  const bool board = settings[SET_MEDIA_VOLUME];
  switch (action)
  {
    case MEDIA_PLAY_PAUSE:
      headset_press_media(KEY_PLAY_PAUSE);
      break;
    case MEDIA_NEXT:
      headset_press_media(KEY_NEXT);
      break;
    case MEDIA_PREVIOUS:
      headset_press_media(KEY_PREVIOUS);
      break;
    case MEDIA_FORWARD:
    case MEDIA_BACK:
      if (arrows)
      {
        headset_press_keyboard((action == MEDIA_FORWARD) ? KEYBOARD_RIGHT : KEYBOARD_LEFT);
      }
      else
      {
        headset_press_media((action == MEDIA_FORWARD) ? KEY_FAST_FORWARD : KEY_REWIND);
      }
      break;
    case MEDIA_VOLUME_UP:
    case MEDIA_VOLUME_DOWN:
      if (board)
      {
        settings_set(SET_VOLUME, settings[SET_VOLUME] + ((action == MEDIA_VOLUME_UP) ? 1 : -1));
      }
      else
      {
        headset_press_media((action == MEDIA_VOLUME_UP) ? KEY_VOLUME_UP : KEY_VOLUME_DOWN);
      }
      break;
    default:
      break;
  }
}

#ifdef SELF_TEST
/* The self-test must not control the user's programs. It only notes the actions, and
 * sends the PC harmless keys for test/media_keys.cpp: F24, which programs do not use, and
 * one step of volume down and up again. */
volatile uint8_t media_log[48];
volatile uint32_t media_count;
static void media_do(media_action_t action)
{
  if (settings[SET_MEDIA_VOLUME])
  {
    media_key(action);
  }
  if (action == MEDIA_FORWARD)
  {
    headset_press_keyboard(KEYBOARD_F24);
  }
  else if (action == MEDIA_PREVIOUS)
  {
    headset_press_media(KEY_VOLUME_DOWN);
    headset_press_media(KEY_VOLUME_UP);
  }
  media_log[media_count % sizeof media_log] = (uint8_t)action;
  media_count++;
}
#else
#define media_do media_key
#endif

static void do_action(media_action_t action)
{
  if (action != MEDIA_NONE)
  {
    media_do(action);
    last_action = action;
    last_action_ms = HAL_GetTick();
  }
}

static void update_joystick(bool on_pad, int x, int y)
{
  if (on_pad)
  {
    stick_x = x - PAD_X;
    stick_y = y - PAD_Y;
  }
  joystick = on_pad ? joystick_direction(stick_x, stick_y, joystick) : JOY_NONE;
  do_action(joystick_update(joystick, HAL_GetTick()));
}

/* The blue button: the interrupt finds the actions, the main loop carries them out. */
#define BUTTON_QUEUE 16U /* power of two */
static volatile uint8_t button_queue[BUTTON_QUEUE];
static volatile uint32_t button_wr, button_rd;
static volatile bool button_ready;

#ifdef SELF_TEST
extern volatile uint32_t touch_checks_done;
/* Presses of the button in milliseconds, played after the touches: down, up, down, ... */
static bool button_is_down(void)
{
  static const uint16_t ms[] = {
    1500, 80,                        /* play or pause */
    800,  80, 120, 80,               /* next */
    800,  60, 90,  60,  90,  60,     /* previous */
    800,  700,                       /* volume up: at 450, 550 and 650 ms */
    800,  80, 120, 600,              /* volume down twice */
    800,  80, 120, 80,  120, 500,    /* forward once */
    800,  80, 120, 80,  120, 80, 120, 700, /* back twice */
    800,  2,  3,   80,               /* bouncing contact: play or pause once */
  };
  static uint32_t i, elapsed;
  if ((touch_checks_done < 43U) || (i >= sizeof ms / sizeof ms[0]))
  {
    return false;
  }
  if (++elapsed >= ms[i])
  {
    elapsed = 0;
    i++;
  }
  return (i % 2U) == 1U;
}
#else
static bool button_is_down(void)
{
  return BSP_PB_GetState(BUTTON_KEY) != 0U;
}
#endif

void ui_button_tick(void)
{
  if (!button_ready)
  {
    return;
  }
  const media_action_t action = media_button_update(button_is_down(), HAL_GetTick());
  if ((action != MEDIA_NONE) && (button_wr - button_rd < BUTTON_QUEUE))
  {
    button_queue[button_wr % BUTTON_QUEUE] = (uint8_t)action;
    button_wr++;
  }
}

static void update_button(void)
{
  while (button_rd != button_wr)
  {
    const media_action_t action = (media_action_t)button_queue[button_rd % BUTTON_QUEUE];
    button_rd++;
    do_action(action);
  }
}

/* Called once per image (33 ms). The element touched first keeps the finger until it is
 * lifted, so sliders can also be dragged outside their area. */
static void handle_touch(bool down, int x, int y)
{
  static bool was_down;
  static uint32_t held; /* images since the finger went down */

  if (!down)
  {
    was_down = false;
    pressed = HIT_NONE;
    return;
  }
  held++;
  const bool first = !was_down;
  if (first)
  {
    was_down = true;
    held = 0;
    pressed = find_hit(x, y);
    first_touch();
  }
  /* - and + act at once, then repeat after 0.4 s, about 8 times per second */
  const bool step = first || ((held >= 12U) && (held % 4U == 0U));
  if ((pressed == HIT_MINUS) && step)
  {
    settings_set(SET_VOLUME, settings[SET_VOLUME] - 2);
  }
  else if ((pressed == HIT_PLUS) && step)
  {
    settings_set(SET_VOLUME, settings[SET_VOLUME] + 2);
  }
  else if (pressed == HIT_VOLUME)
  {
    settings_set(SET_VOLUME, VOLUME_MIN_DB + (int)lroundf((float)((x - VOL_X) * VOLUME_STEPS) /
                                                          (float)VOL_W));
  }
  else if (pressed == HIT_EQ_GRAPH)
  {
    touch_eq(x, y, first);
  }
  else if (pressed == HIT_VOICE_PAD)
  {
    touch_voice_pad(x, y);
  }
  else if (pressed >= HIT_ROW)
  {
    touch_row(&rows[pressed - HIT_ROW], x, first);
  }
}

#ifndef SELF_TEST
static bool finger(int *x, int *y)
{
  if (!touch_ok)
  {
    return false;
  }
  TS_StateTypeDef ts = {0};
  BSP_TS_GetState(&ts);
  *x = ts.touchX[0];
  *y = ts.touchY[0];
  /* The controller reports at most 5 fingers; larger values are bus noise. */
  return (ts.touchDetected > 0U) && (ts.touchDetected <= TS_MAX_NB_TOUCH);
}
#endif

/* Switches the screen off after a while, and on again at a touch. That touch does nothing
 * else. Returns true while the touch must be ignored. */
static bool sleep_control(bool active)
{
  static const uint8_t minutes[4] = {0, 1, 5, 15};
  static uint32_t last_ms;
  static bool waking;
  const uint32_t now = HAL_GetTick();
  if (active)
  {
    last_ms = now;
    if (asleep)
    {
      BSP_LCD_DisplayOn();
      asleep = false;
      waking = true;
    }
  }
  else
  {
    waking = false;
    const uint32_t limit = 60000U * minutes[settings[SET_SLEEP]];
    if (!asleep && (limit > 0U) && (now - last_ms > limit))
    {
      while (LTDC->SRCR & LTDC_SRCR_VBR) /* finish the last image swap */
      {
        cpu_idle();
      }
      BSP_LCD_DisplayOff();
      asleep = true;
    }
  }
  return waking;
}

/* ---- Applying the settings ------------------------------------------------ */

static float percent(setting_t id)
{
  return (float)settings[id] * 0.01f;
}

static float loudness(setting_t id) /* squared: feels even to the ear */
{
  return percent(id) * percent(id);
}

static void apply(const ui_status_t *st)
{
  static int16_t done[SET_COUNT];
  static bool started, done_mute;
  static bool route_mute; /* mute state in the last audio_configure */
  static bool done_pad;
  static float done_across, done_up;

  accent = colours[settings[SET_COLOUR]];
  audio_mic_mute = mic_is_off(st);
  const bool mute = ui_speaker_mute || st->host_speaker_mute;
  if (mute != done_mute)
  {
    audio_set_mute(mute);
    done_mute = mute;
  }
  const bool pad = (pressed == HIT_VOICE_PAD);
  const bool pad_same = (pad == done_pad) &&
                        (!pad || ((voice_across == done_across) && (voice_up == done_up)));
  done_pad = pad;
  done_across = voice_across;
  done_up = voice_up;
  if (started && pad_same && (mute == route_mute) && (memcmp(done, settings, sizeof done) == 0))
  {
    return;
  }
  if (!started || (settings[SET_VOLUME] != done[SET_VOLUME]))
  {
    audio_set_volume(settings[SET_VOLUME]);
  }
  if (!started || (settings[SET_SOFT_TREBLE] != done[SET_SOFT_TREBLE]))
  {
    audio_set_soft_treble(settings[SET_SOFT_TREBLE]);
  }
  if (!started || (memcmp(&done[SET_EQ_BAND], &settings[SET_EQ_BAND],
                          EQ_BANDS * sizeof done[0]) != 0))
  {
    compute_eq_curve();
  }
  started = true;
  route_mute = mute;
  memcpy(done, settings, sizeof done);

  play_config_t play = {
    /* The whole sound is lowered by the highest boost, so nothing can clip */
    .preamp_db = settings[SET_EQ_ON] ? -eq_peak_db : 0.0f,
    .width = percent(SET_WIDTH),
    .crossfeed = percent(SET_CROSSFEED),
    .reverb = loudness(SET_REVERB),
    .night = settings[SET_NIGHT],
    .pc_level = loudness(SET_PC_TO_PHONES),
    .mode = (output_mode_t)settings[SET_OUTPUT],
  };
  for (int b = 0; b < EQ_BANDS; b++)
  {
    play.eq_db[b] = settings[SET_EQ_ON] ? (float)settings[SET_EQ_BAND + b] : 0.0f;
  }
  const audio_route_t route = {
    .mic = {.method = (mic_method_t)settings[SET_METHOD],
            .effect = pad ? VOICE_PAD : (voice_effect_t)settings[SET_VOICE],
            .reduction_db = settings[SET_REDUCTION],
            .auto_level = settings[SET_AUTO_LEVEL],
            .gain_db = settings[SET_GAIN],
            .pad_ratio = exp2f(voice_across), /* one octave each way */
            .pad_strength = voice_up},
    .mic_to_usb = loudness(SET_MIC_TO_USB),
    .pc_to_usb = loudness(SET_PC_TO_USB),
    .mic_to_phones = loudness(SET_MIC_TO_PHONES),
    .duck = settings[SET_DUCK],
    .echo_cancel = settings[SET_ECHO],
#ifdef SELF_TEST /* the touch script mutes the output, but the echo must still be tested */
    .output_gain = powf(10.0f, 0.05f * (float)settings[SET_VOLUME]),
#else
    .output_gain = mute ? 0.0f : powf(10.0f, 0.05f * (float)settings[SET_VOLUME]),
#endif
  };
  audio_configure(&play, &route);
}

/* ---- Self-test ------------------------------------------------------------ */

#ifdef SELF_TEST
#include "../Components/wm8994/wm8994.h"
/* Plays back a fixed series of touches and stores the settings after each one.
 * tools/board_state.py compares them with the expected values. */
typedef struct
{
  int16_t page, speaker_mute, mic_mute;
  int16_t playing, across, up; /* sound + 1; voice pad in percent */
  uint16_t volume_reg, mute_reg, treble_reg;
  int16_t value[SET_COUNT];
} touch_check_t;
static const struct
{
  int16_t x0, y0, x1, y1, images;
} script[] = {
  {260, 178, 260, 178, 2},  /* + */
  {260, 178, 260, 178, 21}, /* + held: 4 steps */
  {178, 188, 154, 188, 3},  /* volume bar to a quarter */
  {38, 178, 38, 178, 2},    /* speaker mute */
  {322, 178, 322, 178, 2},  /* microphone mute */
  {424, 205, 424, 205, 2},  /* shortcut to EQ */
  {90, 210, 90, 210, 2},    /* preset Bass */
  {31, 64, 449, 136, 4},    /* draw a line from +6 at the left to -6 at the right */
  {420, 210, 420, 210, 2},  /* soft treble off */
  {199, 255, 199, 255, 2},  /* tab Effects */
  {184, 43, 292, 43, 3},    /* reverb 50 % */
  {440, 136, 440, 136, 2},  /* night mode */
  {270, 168, 270, 168, 2},  /* voice High */
  {355, 202, 355, 202, 2},  /* second row: voice Cave */
  {303, 255, 303, 255, 2},  /* tab Mic */
  {430, 43, 430, 43, 2},    /* method Focus */
  {440, 123, 440, 123, 2},  /* automatic level off */
  {184, 153, 292, 153, 3},  /* manual gain 18 dB */
  {258, 255, 258, 255, 2},  /* tab Fun */
  {40, 50, 40, 50, 2},      /* first sound */
  {357, 127, 450, 205, 4},  /* voice pad: to high and robot */
  {40, 50, 40, 50, 2},      /* the sound again: stop */
  {362, 255, 362, 255, 2},  /* tab Routing */
  {200, 105, 400, 105, 3},  /* PC to USB mic 100 % */
  {460, 205, 460, 205, 2},  /* swap left and right */
  {440, 255, 440, 255, 2},  /* tab Settings */
  {440, 43, 440, 43, 2},    /* waveform on */
  {230, 177, 230, 177, 2},  /* colour Blue */
  {400, 214, 400, 214, 2},  /* reset: first tap changes nothing */
  {400, 214, 400, 214, 2},  /* reset: second tap */
  {31, 255, 31, 255, 2},    /* tab Home */
  {322, 178, 322, 178, 2},  /* microphone back on */
  {93, 255, 93, 255, 2},  /* tab Media */
  {60, 108, 60, 108, 2},    /* volume of the board */
  {240, 62, 240, 62, 2},    /* joystick up */
  {240, 131, 240, 200, 4},  /* dragged from the centre down */
  {400, 108, 400, 108, 2},  /* skip with media keys */
  {60, 70, 60, 70, 2},      /* volume of the PC again */
  {240, 131, 240, 131, 2},  /* centre: play or pause */
  {309, 131, 309, 131, 2},  /* right, */
  {309, 131, 309, 131, 2},  /* and a second time: forward */
  {171, 131, 171, 131, 2},  /* left once: previous, after a pause */
  {309, 131, 309, 131, 23}, /* right held: forward twice, with images of 33 or 34 ms */
};
#define TOUCHES (sizeof script / sizeof script[0])
volatile touch_check_t touch_check[TOUCHES];
volatile uint32_t touch_checks_done;

static bool scripted_finger(int *x, int *y)
{
  static uint32_t image;
  const uint32_t n = touch_checks_done;
  if (n >= TOUCHES)
  {
    return false;
  }
  if (image > (uint32_t)script[n].images) /* released, and applied one image ago */
  {
    float progress;
    touch_check_t c = {(int16_t)ui_page, ui_speaker_mute, ui_mic_mute,
                       (int16_t)(soundboard_playing(&progress) + 1),
                       (int16_t)lroundf(100.0f * voice_across), (int16_t)lroundf(100.0f * voice_up),
                       (uint16_t)AUDIO_IO_Read(AUDIO_I2C_ADDRESS, 0x1C),
                       (uint16_t)AUDIO_IO_Read(AUDIO_I2C_ADDRESS, 0x420),
                       (uint16_t)AUDIO_IO_Read(AUDIO_I2C_ADDRESS, 0x480), {0}};
    memcpy(c.value, settings, sizeof c.value);
    memcpy((void *)&touch_check[n], &c, sizeof c);
    touch_checks_done = n + 1U;
    image = 0;
    return false;
  }
  const int last = script[n].images - 1;
  const int i = (int)image++;
  *x = script[n].x0 + (script[n].x1 - script[n].x0) * ((i < last) ? i : last) / last;
  *y = script[n].y0 + (script[n].y1 - script[n].y0) * ((i < last) ? i : last) / last;
  return i <= last;
}
#endif

/* ---- Interface ----------------------------------------------------------- */

int ui_init(void)
{
  if (BSP_LCD_Init() != LCD_OK)
  {
    return -1;
  }
  for (uint32_t i = 0; i < 2U; i++)
  {
    fb = frame_buf[i];
    fill(0, 0, LCD_W, LCD_H, COL_BACK);
  }
  BSP_LCD_LayerRgb565Init(0, (uint32_t)frame_buf[0]);
  BSP_LCD_DisplayOn();
  /* Without touch the sound card still works, so this is not an error. */
  touch_ok = (BSP_TS_Init(LCD_W, LCD_H) == TS_OK);
  BSP_PB_Init(BUTTON_KEY, BUTTON_MODE_GPIO);
  button_ready = true;
  return 0;
}

bool ui_needs_analysis(void)
{
  return !asleep && (ui_page == PAGE_HOME);
}

void ui_update(const analysis_result_t *a, const ui_status_t *status)
{
  int x = 0, y = 0;
#ifdef SELF_TEST
  const bool down = scripted_finger(&x, &y);
#else
  const bool down = finger(&x, &y);
#endif
  /* The blue button also works while the screen is off, and leaves it off */
  const bool ignore = sleep_control(down);
  handle_touch(down && !ignore, x, y);
  talk_held = (pressed == HIT_MIC);
  update_button();
  update_joystick(pressed == HIT_PAD, x, y);
  apply(status);
  if (asleep)
  {
    return;
  }

  /* The last swap happens at the display's next vertical blank; until then the
     "back" image is still being shown. */
  while (LTDC->SRCR & LTDC_SRCR_VBR)
  {
    cpu_idle();
  }
  fb = frame_buf[back];
  fill(0, 0, LCD_W, LCD_H, COL_BACK);
  draw_header(status);
  draw_page(a, status);
  draw_tabs();

  __DSB();
  HAL_LTDC_SetAddress_NoReload(&hLtdcHandler, (uint32_t)fb, 0);
  HAL_LTDC_Reload(&hLtdcHandler, LTDC_RELOAD_VERTICAL_BLANKING);
  back ^= 1U;
}
