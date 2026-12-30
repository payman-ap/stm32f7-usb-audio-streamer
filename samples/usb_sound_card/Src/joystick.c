#include "joystick.h"

#include <stdbool.h>
#include <stdlib.h>

#define CENTRE_RADIUS 34
#define HOLD_MS 400U
#define DOUBLE_MS 350U /* longest pause between two pushes */
#define VOLUME_REPEAT_MS 100U
#define SEEK_REPEAT_MS 200U

joy_direction_t joystick_direction(int dx, int dy, joy_direction_t last)
{
  const int radius = (last > JOY_CENTRE) ? CENTRE_RADIUS - 10 : CENTRE_RADIUS;
  if (dx * dx + dy * dy < radius * radius)
  {
    return JOY_CENTRE;
  }
  int ax = abs(dx), ay = abs(dy);
  if ((last == JOY_LEFT) || (last == JOY_RIGHT))
  {
    ax += ax / 3;
  }
  else if ((last == JOY_UP) || (last == JOY_DOWN))
  {
    ay += ay / 3;
  }
  if (ax >= ay)
  {
    return (dx > 0) ? JOY_RIGHT : JOY_LEFT;
  }
  return (dy > 0) ? JOY_DOWN : JOY_UP;
}

media_action_t joystick_update(joy_direction_t direction, uint32_t now_ms)
{
  static joy_direction_t held;    /* direction being pushed */
  static joy_direction_t waiting; /* left or right, pushed once: is there a second push? */
  static uint32_t start_ms, repeat_ms, release_ms;
  static bool moved, seeking;

  if (direction == JOY_NONE)
  {
    const joy_direction_t before = held;
    const bool click = (before == JOY_CENTRE) && !moved;
    held = JOY_NONE;
    moved = false;
    if (click)
    {
      return MEDIA_PLAY_PAUSE;
    }
    if (((before == JOY_LEFT) || (before == JOY_RIGHT)) && !seeking)
    {
      waiting = before;
      release_ms = now_ms;
    }
    seeking = false;
    if ((waiting != JOY_NONE) && (now_ms - release_ms > DOUBLE_MS))
    {
      const bool next = (waiting == JOY_RIGHT);
      waiting = JOY_NONE;
      return next ? MEDIA_NEXT : MEDIA_PREVIOUS;
    }
    return MEDIA_NONE;
  }

  if (direction != held)
  {
    if ((waiting != JOY_NONE) && (direction != waiting) && (direction != JOY_CENTRE))
    {
      /* Something else follows: the single push counts first. The new one is seen at the
         next call. */
      const bool next = (waiting == JOY_RIGHT);
      waiting = JOY_NONE;
      return next ? MEDIA_NEXT : MEDIA_PREVIOUS;
    }
    if ((direction == JOY_CENTRE) && ((held == JOY_LEFT) || (held == JOY_RIGHT)) && !seeking)
    {
      waiting = held; /* pulled back to the centre: the same as letting go */
      release_ms = now_ms;
    }
    seeking = false;
    held = direction;
    start_ms = now_ms;
    repeat_ms = now_ms;
    if (direction == JOY_CENTRE)
    {
      return MEDIA_NONE;
    }
    moved = true;
    if (direction == waiting) /* second push */
    {
      waiting = JOY_NONE;
      seeking = true;
      return (direction == JOY_RIGHT) ? MEDIA_FORWARD : MEDIA_BACK;
    }
    if (direction == JOY_UP)
    {
      return MEDIA_VOLUME_UP;
    }
    return (direction == JOY_DOWN) ? MEDIA_VOLUME_DOWN : MEDIA_NONE;
  }

  if ((direction == JOY_CENTRE) || (now_ms - start_ms < HOLD_MS))
  {
    return MEDIA_NONE;
  }
  const bool sideways = (direction == JOY_LEFT) || (direction == JOY_RIGHT);
  if (sideways && !seeking)
  {
    seeking = true;
    repeat_ms = now_ms;
    return (direction == JOY_RIGHT) ? MEDIA_FORWARD : MEDIA_BACK;
  }
  if (now_ms - repeat_ms < (sideways ? SEEK_REPEAT_MS : VOLUME_REPEAT_MS))
  {
    return MEDIA_NONE;
  }
  repeat_ms = now_ms;
  switch (direction)
  {
    case JOY_UP:
      return MEDIA_VOLUME_UP;
    case JOY_DOWN:
      return MEDIA_VOLUME_DOWN;
    case JOY_LEFT:
      return MEDIA_BACK;
    default:
      return MEDIA_FORWARD;
  }
}
