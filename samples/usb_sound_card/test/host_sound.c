/* PC build of the soundboard for test_soundboard.py */
#define _CRT_SECURE_NO_WARNINGS
#include "../Src/soundboard.c"

#define API __declspec(dllexport)
API void t_init(void) { soundboard_init(); }
API void t_play(int sound) { soundboard_play(sound); }
API int t_playing(float *progress) { return soundboard_playing(progress); }
API int t_add(int output, float *x, int n) { return soundboard_add((sound_output_t)output, x, n, 1.0f); }
API int t_count(void) { return (int)sound_count; }
API void t_info(int i, char *name, int *samples, int *factor)
{
  strncpy(name, sounds[i].name, 31);
  *samples = (int)sounds[i].samples;
  *factor = (int)sounds[i].factor;
}
