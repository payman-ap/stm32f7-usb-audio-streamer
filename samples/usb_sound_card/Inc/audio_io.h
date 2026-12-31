/* Codec, SAI and the buffers between them and USB.
 *
 * Playback: USB packets -> FIFO -> play_fx -> DMA -> SAI2 A -> codec -> headphones.
 * Microphones: codec -> SAI2 B -> DMA -> blocks of 512 -> mic_enhance -> FIFO -> USB.
 * Either sound can also be mixed into the other path.
 * SAI2 A and B run all the time from one clock; silence is sent when nothing plays. */
#ifndef AUDIO_IO_H
#define AUDIO_IO_H

#include <stdbool.h>
#include <stdint.h>

#include "mic_enhance.h"
#include "play_fx.h"

/* Headphone amplifier setting, in dB */
#define VOLUME_MIN_DB (-40)
#define VOLUME_MAX_DB 0
#define VOLUME_START_DB (-13)

#define AUDIO_MAX_FRAMES_PER_MS 49U

/* ---- Main loop only: these use I2C ---- */
int audio_io_init(void);
void audio_set_volume(int db);
void audio_set_mute(bool mute);
void audio_set_soft_treble(bool on);

/* ---- Settings, main loop ---- */
extern volatile bool audio_mic_mute;

typedef struct
{
  mic_config_t mic;
  float mic_to_usb, pc_to_usb; /* gains, 0 to 1 */
  /* Hear yourself, 0 to 1. Straight from the microphones, 2 to 4 ms late. Only with a voice
     effect it is the processed voice, which comes about 25 ms late. */
  float mic_to_phones;
  bool duck; /* lower the PC sound while you talk */
  bool echo_cancel;
  float output_gain; /* of the codec, set by volume and mute: the echo changes with it */
} audio_route_t;
void audio_configure(const play_config_t *play, const audio_route_t *route);

/* True while the PC sends sound */
bool audio_playing(void);

/* Records the processed microphone for 5 s, then plays it on the headphones */
typedef enum
{
  VOICE_TEST_OFF,
  VOICE_TEST_RECORD,
  VOICE_TEST_PLAY
} voice_test_t;
void audio_voice_test(bool start); /* false: stop */
voice_test_t audio_voice_test_state(float *seconds_left);

/* ---- USB interrupt only ---- */
void audio_play_start(void);
void audio_play_stop(void);
void audio_play_write(const int16_t *stereo, uint32_t frames);
/* Once per ms. Returns the frames per ms the PC should send, times 2^14. */
uint32_t audio_play_feedback(void);
void audio_mic_start(void);
/* Once per ms. Fills mono samples and returns how many: 47 to 49. */
uint32_t audio_mic_read(int16_t *mono);

/* Frames from the microphones so far. It counts as long as the audio hardware runs. */
uint32_t audio_captured(void);

typedef struct
{
  uint32_t play_underruns, play_overruns, mic_underruns, mic_overruns;
  float play_level, mic_level; /* smoothed FIFO levels in frames */
  uint32_t dsp_max_us, play_max_us;
} audio_counters_t;
extern volatile audio_counters_t audio_counters;

#endif
