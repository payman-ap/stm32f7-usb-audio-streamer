/* PC build of joystick.c for test_joystick.py. */
#include "../Src/joystick.c"
__declspec(dllexport) int j_update(int d, unsigned ms) { return joystick_update((joy_direction_t)d, ms); }
__declspec(dllexport) int j_direction(int dx, int dy, int last)
{
  return joystick_direction(dx, dy, (joy_direction_t)last);
}
