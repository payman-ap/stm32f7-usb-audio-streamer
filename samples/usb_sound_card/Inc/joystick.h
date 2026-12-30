/* Turns the movements of a joystick into media actions:
 *   up, down     volume; repeats while held
 *   left, right  once: previous or next track; twice or held: seek
 *   centre       play or pause, when released without moving away
 * The joystick is drawn on the touchscreen, because this board has no real one. A real one
 * only needs to call joystick_update with its direction. */
#ifndef JOYSTICK_H
#define JOYSTICK_H

#include <stdint.h>

typedef enum
{
  JOY_NONE,
  JOY_CENTRE,
  JOY_UP,
  JOY_DOWN,
  JOY_LEFT,
  JOY_RIGHT
} joy_direction_t;

typedef enum
{
  MEDIA_NONE,
  MEDIA_PLAY_PAUSE,
  MEDIA_NEXT,
  MEDIA_PREVIOUS,
  MEDIA_FORWARD,
  MEDIA_BACK,
  MEDIA_VOLUME_UP,
  MEDIA_VOLUME_DOWN
} media_action_t;

/* Direction of a finger dx, dy pixels from the centre (dy down). last: previous result,
 * so that a finger near a border does not flicker between two directions. */
joy_direction_t joystick_direction(int dx, int dy, joy_direction_t last);

/* Call every 10 to 50 ms. Returns at most one action. */
media_action_t joystick_update(joy_direction_t direction, uint32_t now_ms);

#endif
