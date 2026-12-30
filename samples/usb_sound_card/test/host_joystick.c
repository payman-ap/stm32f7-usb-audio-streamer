/* PC build of joystick.c and media_button.c for test_joystick.py. */
#include "../Src/joystick.c"
#undef HOLD_MS
#undef VOLUME_REPEAT_MS
#undef SEEK_REPEAT_MS
#include "../Src/media_button.c"
__declspec(dllexport) int j_update(int d, unsigned ms) { return joystick_update((joy_direction_t)d, ms); }
__declspec(dllexport) int j_direction(int dx, int dy, int last)
{
  return joystick_direction(dx, dy, (joy_direction_t)last);
}
__declspec(dllexport) int j_button(int down, unsigned ms) { return media_button_update(down != 0, ms); }
