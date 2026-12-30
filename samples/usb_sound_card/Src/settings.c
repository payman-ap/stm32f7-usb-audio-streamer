#include "settings.h"

#include <string.h>

#include "audio_io.h"
#include "mic_enhance.h"
#include "play_fx.h"
#include "stm32f7xx_hal.h"

/* Sector 7: 256 KB (RM0385, flash chapter, sector table). The linker script keeps the
 * program out of it. Every save adds a record, and the sector is erased only at startup,
 * so saving never interrupts the sound for long and the flash wears very slowly. */
#define SECTOR FLASH_SECTOR_7
#define SECTOR_ADDRESS 0x080C0000U
#define RECORD_WORDS 32U
#define RECORDS (0x40000U / (4U * RECORD_WORDS))
#define ERASE_ABOVE (RECORDS * 3U / 4U)
#define MAGIC 0x57A10000U /* plus the number of settings in the record */

typedef union
{
  uint32_t word[RECORD_WORDS];
  struct
  {
    uint32_t magic;
    int16_t value[SET_COUNT];
  } s;
} record_t;
_Static_assert(sizeof(record_t) == 4U * RECORD_WORDS, "record too small");

int16_t settings[SET_COUNT];
static int16_t saved[SET_COUNT];
static uint32_t used; /* records in the sector */

const setting_range_t setting_range[SET_COUNT] = {
  [SET_VOLUME] = {VOLUME_MIN_DB, VOLUME_MAX_DB, VOLUME_START_DB},
  [SET_EQ_ON] = {0, 1, 1},
  [SET_EQ_BAND ... SET_EQ_BAND + EQ_BANDS - 1] = {-12, 12, 0},
  [SET_SOFT_TREBLE] = {0, 1, 1},
  [SET_REVERB] = {0, 100, 0},
  [SET_WIDTH] = {0, 200, 100},
  [SET_CROSSFEED] = {0, 100, 0},
  [SET_NIGHT] = {0, 1, 0},
  [SET_VOICE] = {0, VOICE_EFFECTS - 1, VOICE_NORMAL},
  [SET_METHOD] = {0, MIC_METHODS - 1, MIC_CLEAR},
  [SET_REDUCTION] = {6, 30, 18},
  [SET_AUTO_LEVEL] = {0, 1, 1},
  [SET_GAIN] = {0, 36, 20},
  [SET_PC_TO_PHONES] = {0, 100, 100},
  [SET_MIC_TO_PHONES] = {0, 100, 0},
  [SET_PC_TO_USB] = {0, 100, 0},
  [SET_MIC_TO_USB] = {0, 100, 100},
  [SET_DUCK] = {0, 1, 0},
  [SET_OUTPUT] = {0, 2, OUTPUT_STEREO},
  [SET_SHOW_WAVE] = {0, 1, 0},
  [SET_SHOW_CPU] = {0, 1, 1},
  [SET_HOLD_TO_TALK] = {0, 1, 0},
  [SET_SLEEP] = {0, 3, 0},
  [SET_COLOUR] = {0, 3, 0},
  [SET_MEDIA_VOLUME] = {0, 1, 0},
  [SET_MEDIA_SEEK] = {0, 1, 0},
  [SET_ECHO] = {0, 1, 1},
};

static const record_t *record(uint32_t i)
{
  return &((const record_t *)SECTOR_ADDRESS)[i];
}

static uint32_t checksum(const record_t *r) /* FNV-1a over all words but the last */
{
  uint32_t h = 2166136261U;
  for (uint32_t i = 0; i < RECORD_WORDS - 1U; i++)
  {
    h = (h ^ r->word[i]) * 16777619U;
  }
  return h;
}

static bool blank(const record_t *r)
{
  for (uint32_t i = 0; i < RECORD_WORDS; i++)
  {
    if (r->word[i] != 0xFFFFFFFFU)
    {
      return false;
    }
  }
  return true;
}

void settings_set(setting_t id, int value)
{
  const setting_range_t *r = &setting_range[id];
  settings[id] = (int16_t)((value < r->min) ? r->min : ((value > r->max) ? r->max : value));
}

void settings_reset(void)
{
  for (int i = 0; i < SET_COUNT; i++)
  {
    settings[i] = setting_range[i].start;
  }
}

static void save(void)
{
#ifndef SELF_TEST /* the self-test must not overwrite the user's settings */
  if (used < RECORDS)
  {
    record_t r;
    memset(&r, 0, sizeof r);
    r.s.magic = MAGIC | (uint32_t)SET_COUNT;
    memcpy(r.s.value, settings, sizeof settings);
    r.word[RECORD_WORDS - 1U] = checksum(&r);
    HAL_FLASH_Unlock();
    for (uint32_t i = 0; i < RECORD_WORDS; i++)
    {
      /* An error leaves a record with a wrong checksum, which is ignored later */
      (void)HAL_FLASH_Program(FLASH_TYPEPROGRAM_WORD, (uint32_t)&record(used)->word[i], r.word[i]);
    }
    HAL_FLASH_Lock();
    used++;
  }
#endif
  memcpy(saved, settings, sizeof saved);
}

void settings_load(void)
{
  settings_reset();
  used = RECORDS;
  while ((used > 0U) && blank(record(used - 1U)))
  {
    used--;
  }
  bool found = false;
  for (uint32_t i = used; (i > 0U) && !found; i--)
  {
    const record_t *r = record(i - 1U);
    /* A record of an older version has fewer settings: the new ones keep their defaults */
    const int stored = (int)(r->s.magic & 0xFFFFU);
    if (((r->s.magic & 0xFFFF0000U) == MAGIC) && (stored <= SET_COUNT) &&
        (r->word[RECORD_WORDS - 1U] == checksum(r)))
    {
      for (int k = 0; k < stored; k++)
      {
        settings_set((setting_t)k, r->s.value[k]);
      }
      found = true;
    }
  }
#ifdef SELF_TEST
  settings_reset(); /* the expected results start from the defaults */
#endif
  memcpy(saved, settings, sizeof saved);
#ifndef SELF_TEST
  if (used > ERASE_ABOVE) /* nearly full, or still holding another program's data */
  {
    FLASH_EraseInitTypeDef erase = {.TypeErase = FLASH_TYPEERASE_SECTORS,
                                    .Sector = SECTOR,
                                    .NbSectors = 1,
                                    .VoltageRange = FLASH_VOLTAGE_RANGE_3};
    uint32_t error;
    HAL_FLASH_Unlock();
    const bool erased = (HAL_FLASHEx_Erase(&erase, &error) == HAL_OK);
    HAL_FLASH_Lock();
    used = erased ? 0U : RECORDS;
    if (erased && found)
    {
      save();
    }
  }
#endif
}

void settings_poll(uint32_t now_ms)
{
  static int16_t last[SET_COUNT];
  static uint32_t changed_ms;
  if (memcmp(last, settings, sizeof last) != 0)
  {
    memcpy(last, settings, sizeof last);
    changed_ms = now_ms;
  }
  else if ((memcmp(saved, settings, sizeof saved) != 0) && (now_ms - changed_ms > 2000U))
  {
    save();
  }
}
