#include "media_button.h"

#define BOUNCE_MS 10U     /* a contact may open and close a few times */
#define NEXT_PRESS_MS 350U /* longest pause between two presses */
#define HOLD_MS 450U
#define VOLUME_REPEAT_MS 100U
#define SEEK_REPEAT_MS 200U

media_action_t media_button_update(bool down, uint32_t now_ms)
{
  static bool pressed, holding;
  static uint32_t change_ms; /* last accepted press or release */
  static uint32_t repeat_ms;
  static uint32_t presses;

  if ((down != pressed) && (now_ms - change_ms >= BOUNCE_MS))
  {
    pressed = down;
    change_ms = now_ms;
    if (down)
    {
      presses++;
    }
    else if (holding)
    {
      holding = false;
      presses = 0;
    }
    return MEDIA_NONE;
  }

  if (pressed)
  {
    static const media_action_t held[4] = {MEDIA_VOLUME_UP, MEDIA_VOLUME_DOWN, MEDIA_FORWARD,
                                           MEDIA_BACK};
    if ((presses == 0U) || (presses > 4U) || (now_ms - change_ms < HOLD_MS))
    {
      return MEDIA_NONE;
    }
    const uint32_t repeat = (presses <= 2U) ? VOLUME_REPEAT_MS : SEEK_REPEAT_MS;
    if (holding && (now_ms - repeat_ms < repeat))
    {
      return MEDIA_NONE;
    }
    holding = true;
    repeat_ms = now_ms;
    return held[presses - 1U];
  }

  if ((presses > 0U) && (now_ms - change_ms > NEXT_PRESS_MS))
  {
    static const media_action_t clicked[3] = {MEDIA_PLAY_PAUSE, MEDIA_NEXT, MEDIA_PREVIOUS};
    const uint32_t n = presses;
    presses = 0;
    return (n <= 3U) ? clicked[n - 1U] : MEDIA_NONE;
  }
  return MEDIA_NONE;
}
