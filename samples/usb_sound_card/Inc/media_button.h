/* Media control with one push button, like the button of a headset:
 *   1 press    play or pause        held             volume up
 *   2 presses  next track           1 press, held    volume down
 *   3 presses  previous track       2 presses, held  skip forward
 *                                   3 presses, held  skip back
 * "1 press, held": press once, then press again and hold. */
#ifndef MEDIA_BUTTON_H
#define MEDIA_BUTTON_H

#include <stdbool.h>
#include <stdint.h>

#include "joystick.h"

/* Call every millisecond with the state of the button. Returns at most one action. */
media_action_t media_button_update(bool down, uint32_t now_ms);

#endif
