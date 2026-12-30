/* PC build of play_fx.c for test_play_fx.py. */
#include "../Src/play_fx.c"
#define API __declspec(dllexport)

API void p_init(void) { play_fx_init(); }
API void p_config(const float *eq, float pre, float w, float cf, float rv, int night, int mode)
{
  play_config_t c = {{0}, pre, w, cf, rv, night != 0, 1.0f, (output_mode_t)mode};
  memcpy(c.eq_db, eq, sizeof c.eq_db);
  play_fx_configure(&c);
}
API void p_run(const int16_t *in, int16_t *out, int frames, int duck)
{
  play_fx_run(in, out, frames, NULL, duck != 0, NULL);
}
API float p_response(const float *eq, float hz) { return play_fx_eq_response_db(eq, hz); }
