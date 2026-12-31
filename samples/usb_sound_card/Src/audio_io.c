#include "audio_io.h"

#include <math.h>
#include <string.h>

#include "audio_tap.h"
#include "echo_cancel.h"
#include "fast_math.h"
#include "real_fft.h"
#include "soundboard.h"
#include "stm32746g_discovery_audio.h"

#define SRAM __attribute__((section(".sram")))
#define SDRAM __attribute__((section(".sdram")))

#define HALF 96U /* frames per DMA half: 2 ms */

#define PLAY_FIFO 2048U   /* frames, power of two */
#define PLAY_START 576U   /* begin playing at this level */
#define PLAY_TARGET 480.0f /* level that the feedback holds: 10 ms */
#define MIC_BLOCKS 4U
#define MIC_FIFO 4096U    /* samples, power of two */
/* Captured but not yet sent: one block (512), up to one block time of processing (512),
 * the steps of DMA and USB (144) and a margin */
#define MIC_TARGET 1344.0f
#define CONTROL_GAIN (1.0f / 2048.0f) /* frames per ms, per frame of error */

/* An interrupt that the board does not use otherwise, triggered by software at the
 * lowest priority: the enhancement interrupts drawing, and the audio interrupts it. */
#define DSP_IRQn CEC_IRQn
#define DSP_IRQHandler CEC_IRQHandler

extern SAI_HandleTypeDef haudio_out_sai;
extern SAI_HandleTypeDef haudio_in_sai;

/* DMA buffers are in DTCM, which is never cached */
static int16_t tx_dma[2U * 2U * HALF];
static int16_t rx_dma[2U * 2U * HALF];

static int16_t play_fifo[2U * PLAY_FIFO] SRAM;
static volatile uint32_t play_wr, play_rd; /* frame counts that wrap */
static volatile bool play_active, play_restart;

static int16_t mic_in[MIC_BLOCKS][2U * MIC_HOP] SRAM;
static int16_t mic_block[MIC_HOP] SRAM;
static int16_t mic_fifo[MIC_FIFO] SRAM;
static volatile uint32_t mic_captured;  /* frames from the codec */
static volatile uint32_t mic_processed; /* samples in mic_fifo so far */
static uint32_t mic_sent;
static float mic_fraction;

volatile bool audio_mic_mute;
volatile audio_counters_t audio_counters;
static audio_route_t route; /* written with the enhancement interrupt off */

/* The PC sound as mono, for mixing into the microphone. The self-test sends exactly the
 * left channel back instead of the microphone. */
static int16_t pc_mono[MIC_FIFO] SRAM;
static volatile uint32_t pc_wr;

/* What the headphone output plays, as mono: the reference for the echo cancellation.
 * Both DMA streams start together. The first half is written after 96 samples, when the
 * other half starts to play, so played[n] leaves the board while microphone sample
 * n + 192 is captured. The reference is delayed by 64 samples less than that, so that the
 * echo always lies inside the filter. The user's own voice is left out: the filter would
 * try to remove the voice with its own copy. */
#define PLAYED_DELAY (2U * HALF - 64U)
static float played[MIC_FIFO / 2U] SRAM;
#define PLAYED_LENGTH (MIC_FIFO / 2U)

/* The enhanced voice for the headphones. It is ready at most two blocks after its first
 * sample was captured; two halves more cover the steps of the interrupts. */
#define VOICE_RING 2048U /* power of two */
#define VOICE_DELAY (2U * MIC_HOP + 2U * HALF)
static int16_t voice_ring[VOICE_RING] SDRAM;

#define TEST_LENGTH (5U * 48000U)
static int16_t test_voice[TEST_LENGTH] SDRAM;
static volatile voice_test_t test_state;
static volatile uint32_t test_pos;

static volatile bool talking;

/* ---- Codec (main loop) --------------------------------------------------- */

static void codec(uint16_t reg, uint16_t value)
{
  AUDIO_IO_Write(AUDIO_I2C_ADDRESS, reg, value);
}

void audio_set_volume(int db)
{
  /* 0 = -57 dB, 1 dB per step. 0x40: not muted, 0x100: update left and right together */
  const uint16_t v = (uint16_t)(0x140 | (db + 57));
  codec(0x1C, v);
  codec(0x1D, v);
  codec(0x26, v); /* loudspeaker outputs */
  codec(0x27, v);
}

void audio_set_mute(bool mute)
{
  codec(0x420, mute ? 0x0200 : 0x0010); /* soft mute, or ramp up */
}

void audio_set_soft_treble(bool on)
{
  /* The codec's own five-band equaliser. Gain code 12 = 0 dB, 1 dB per step:
     band 4 -2 dB, band 5 (treble shelf) -5 dB. */
  codec(0x481, on ? (uint16_t)((10U << 11) | (7U << 6)) : 0x6300);
  codec(0x480, on ? 0x6319 : 0x6318); /* bit 0: enable */
}

int audio_io_init(void)
{
  real_fft_init();
  mic_enhance_init();
  echo_cancel_init();
  memset(played, 0, sizeof played);
  memset(voice_ring, 0, sizeof voice_ring);
  play_fx_init();
  soundboard_init();
  memset(mic_fifo, 0, sizeof mic_fifo);
  memset(mic_in, 0, sizeof mic_in);
  memset(pc_mono, 0, sizeof pc_mono);

  if (BSP_AUDIO_IN_OUT_Init(INPUT_DEVICE_DIGITAL_MICROPHONE_2, OUTPUT_DEVICE_HEADPHONE,
                            48000, 16, 2) != AUDIO_OK)
  {
    return -1;
  }
  audio_set_volume(VOLUME_START_DB); /* ST's driver starts at +6 dB */

  /* ST's setup changes the data on the rising clock edge, where the codec reads it.
     Change it on the falling edge instead (RM0385, SAI_xCR1 bit CKSTR; WM8994 datasheet,
     AIF1 bit clock). Play in slots 0 and 2; the microphones arrive in slots 1 and 3. */
  __HAL_SAI_DISABLE(&haudio_in_sai);
  __HAL_SAI_DISABLE(&haudio_out_sai);
  haudio_out_sai.Init.ClockStrobing = SAI_CLOCKSTROBING_FALLINGEDGE;
  haudio_out_sai.SlotInit.SlotActive = CODEC_AUDIOFRAME_SLOT_02;
  if ((HAL_SAI_Init(&haudio_out_sai) != HAL_OK) || (HAL_SAI_Init(&haudio_in_sai) != HAL_OK))
  {
    return -1;
  }

  /* Same priority for both directions, above the enhancement */
  HAL_NVIC_SetPriority(DMA2_Stream4_IRQn, 13, 0);
  HAL_NVIC_SetPriority(DMA2_Stream7_IRQn, 13, 0);
  HAL_NVIC_SetPriority(DSP_IRQn, 15, 0);
  HAL_NVIC_EnableIRQ(DSP_IRQn);

  /* The receiver is clocked by the transmitter, so start it first */
  if ((HAL_SAI_Receive_DMA(&haudio_in_sai, (uint8_t *)rx_dma, 4U * HALF) != HAL_OK) ||
      (HAL_SAI_Transmit_DMA(&haudio_out_sai, (uint8_t *)tx_dma, 4U * HALF) != HAL_OK))
  {
    return -1;
  }

  codec(0x620, 0x0003); /* ADC and DAC in high-performance mode (oversampling 128) */
  codec(0x450, 0x0098); /* microphone compressor off: it would disturb the enhancement */
  codec(0x411, 0x1800); /* microphone high-pass: 4 Hz instead of 760 Hz at 48 kHz */
  codec(0x404, 0x01EF); /* microphone gain +17.6 dB */
  codec(0x405, 0x01EF);
  audio_set_mute(false);
  return 0;
}

/* ---- Settings (main loop) -------------------------------------------------- */

void audio_configure(const play_config_t *play, const audio_route_t *new_route)
{
  play_fx_configure(play);
  HAL_NVIC_DisableIRQ(DSP_IRQn);
  route = *new_route;
  HAL_NVIC_EnableIRQ(DSP_IRQn);
}

bool audio_playing(void)
{
  return play_active;
}

void audio_voice_test(bool start)
{
  HAL_NVIC_DisableIRQ(DSP_IRQn);
  test_state = VOICE_TEST_OFF;
  __DMB();
  test_pos = 0;
  __DMB();
  test_state = start ? VOICE_TEST_RECORD : VOICE_TEST_OFF;
  HAL_NVIC_EnableIRQ(DSP_IRQn);
}

voice_test_t audio_voice_test_state(float *seconds_left)
{
  *seconds_left = (float)(TEST_LENGTH - test_pos) / 48000.0f;
  return test_state;
}

/* ---- SAI interrupts ------------------------------------------------------- */

#ifdef SELF_TEST
/* Known microphone samples, so that the passthrough can be checked one by one */
volatile uint32_t passthrough_checked, passthrough_errors;
static int16_t test_pattern(uint32_t c)
{
  return (int16_t)((c * 7919U) % 401U) - 200;
}
#endif

/* The user's own voice for the headphones. Returns false if there is nothing to add. */
static bool own_voice(float *voice)
{
  static float gain, low;
  static uint32_t rd;
  static bool processed; /* source: the enhanced voice, or straight from the microphones */
  const bool want_processed = (route.mic.effect != VOICE_NORMAL);
  float target = audio_mic_mute ? 0.0f : route.mic_to_phones * (processed ? 1.0f : 8.0f);
  bool any = false;
  memset(voice, 0, HALF * sizeof voice[0]);

  if (processed != want_processed)
  {
    if (gain == 0.0f)
    {
      processed = want_processed;
      low = 0.0f;
    }
    target = 0.0f; /* fade out before changing the source */
  }

  /* Stay a fixed time behind the capture, give or take one half, whichever interrupt
   * comes first */
  const uint32_t distance = processed ? VOICE_DELAY : 2U * HALF;
  const uint32_t behind = mic_captured - rd;
  if ((behind < distance - HALF) || (behind > distance + HALF))
  {
    rd = mic_captured - distance;
  }
  if ((gain != 0.0f) || (target != 0.0f))
  {
#ifdef SELF_TEST
    passthrough_checked += HALF;
    if (processed && ((int32_t)(mic_processed - rd) < (int32_t)HALF))
    {
      passthrough_errors++; /* not processed yet */
    }
#endif
    const float step = (target - gain) / (float)HALF;
    for (uint32_t i = 0; i < HALF; i++)
    {
      const uint32_t c = rd + i;
      gain += step;
      if (processed)
      {
        voice[i] = gain * (float)voice_ring[c % VOICE_RING] * (1.0f / 32768.0f);
        continue;
      }
      const int16_t *b = &mic_in[(c / MIC_HOP) % MIC_BLOCKS][2U * (c % MIC_HOP)];
#ifdef SELF_TEST
      passthrough_errors += (b[0] != test_pattern(c)) || (b[1] != test_pattern(c));
#endif
      const float x = ((float)b[0] + (float)b[1]) * (0.5f / 32768.0f);
      low += 0.0194f * (x - low); /* high-pass at 150 Hz */
      voice[i] = gain * (x - low);
    }
    gain = target;
    any = true;
  }
  rd += HALF;

  if (test_state == VOICE_TEST_PLAY)
  {
    const uint32_t p = test_pos;
    const uint32_t n = (TEST_LENGTH - p < HALF) ? TEST_LENGTH - p : HALF;
    for (uint32_t i = 0; i < n; i++)
    {
      voice[i] += (float)test_voice[p + i] * (1.0f / 32768.0f);
    }
    test_pos = p + n;
    if (p + n == TEST_LENGTH)
    {
      test_state = VOICE_TEST_OFF;
    }
    any = true;
  }
  return any;
}

static void play_half(int16_t *dst)
{
  static int16_t pc[2U * HALF];
  static float voice[HALF], pc_played[HALF];
  static float sound[HALF] SRAM;
  const uint32_t start = DWT->CYCCNT;
  if (play_restart)
  {
    play_restart = false;
    play_active = false;
    play_rd = play_wr;
  }
  const uint32_t level = play_wr - play_rd;
  if (!play_active && (level >= PLAY_START))
  {
    play_active = true;
  }
  if (play_active && (level < HALF))
  {
    play_active = false; /* wait until the FIFO has filled again */
    audio_counters.play_underruns++;
  }
  if (play_active)
  {
    uint32_t r = play_rd;
    for (uint32_t i = 0; i < HALF; i++, r++)
    {
      pc[2U * i] = play_fifo[2U * (r % PLAY_FIFO)];
      pc[2U * i + 1U] = play_fifo[2U * (r % PLAY_FIFO) + 1U];
    }
    play_rd = r;
  }
  else
  {
    memset(pc, 0, sizeof pc);
  }

  const uint32_t w = pc_wr;
  for (uint32_t i = 0; i < HALF; i++)
  {
#ifdef SELF_TEST
    pc_mono[(w + i) % MIC_FIFO] = pc[2U * i];
#else
    pc_mono[(w + i) % MIC_FIFO] = (int16_t)((pc[2U * i] + pc[2U * i + 1U]) / 2);
#endif
  }
  pc_wr = w + HALF;

  bool add = own_voice(voice);
  memset(sound, 0, sizeof sound);
  if (soundboard_add(SOUND_TO_PHONES, sound, HALF, 0.7f))
  {
    for (uint32_t i = 0; i < HALF; i++)
    {
      voice[i] += sound[i];
    }
    add = true;
  }
  play_fx_run(pc, dst, HALF, add ? voice : NULL,
              (route.duck && talking) || (test_state != VOICE_TEST_OFF), pc_played);
  for (uint32_t i = 0; i < HALF; i++)
  {
    played[(w + i) % PLAYED_LENGTH] = pc_played[i] + sound[i]; /* also cancelled if loudspeakers play it */
  }
  audio_tap_write(dst, HALF); /* the display shows what you hear */

  const uint32_t us = (DWT->CYCCNT - start) / (SystemCoreClock / 1000000U);
  if (us > audio_counters.play_max_us)
  {
    audio_counters.play_max_us = us;
  }
}

static void capture_half(const int16_t *src)
{
  uint32_t c = mic_captured;
  for (uint32_t i = 0; i < HALF; i++, c++)
  {
    int16_t *b = mic_in[(c / MIC_HOP) % MIC_BLOCKS];
#ifdef SELF_TEST
    (void)src;
    b[2U * (c % MIC_HOP)] = b[2U * (c % MIC_HOP) + 1U] = test_pattern(c);
#else
    b[2U * (c % MIC_HOP)] = src[2U * i];
    b[2U * (c % MIC_HOP) + 1U] = src[2U * i + 1U];
#endif
  }
  mic_captured = c;
  if (c - mic_processed >= MIC_HOP)
  {
    NVIC_SetPendingIRQ(DSP_IRQn);
  }
}

void BSP_AUDIO_OUT_HalfTransfer_CallBack(void)
{
  play_half(&tx_dma[0]);
}
void BSP_AUDIO_OUT_TransferComplete_CallBack(void)
{
  play_half(&tx_dma[2U * HALF]);
}
void BSP_AUDIO_IN_HalfTransfer_CallBack(void)
{
  capture_half(&rx_dma[0]);
}
void BSP_AUDIO_IN_TransferComplete_CallBack(void)
{
  capture_half(&rx_dma[2U * HALF]);
}

uint32_t audio_captured(void)
{
  return mic_captured;
}

/* ---- Enhancement interrupt ------------------------------------------------ */

/* A block lasts 10.67 ms. Above this time, the next one leaves out what can wait. */
#define HURRY_US 9300U

/* Removes the echo from one block of the microphones. Returns the power of the rest. */
static const echo_left_t *cancel_echo(uint32_t first, int16_t *mic, bool hurry)
{
  static float reference[MIC_HOP] SRAM;
  static float gain;
  const float step = (route.output_gain - gain) / (float)MIC_HOP;
  for (uint32_t i = 0; i < MIC_HOP; i++)
  {
    gain += step;
    reference[i] = gain * played[(first + i - PLAYED_DELAY) % PLAYED_LENGTH];
  }
  gain = route.output_gain;
#ifdef SELF_TEST
  /* An echo with known size and delay (300 samples) instead of the microphones.
   * It is 1.1 times what the output plays, so it follows the volume like a real one. */
  for (uint32_t i = 0; i < MIC_HOP; i++)
  {
    const float x = 36000.0f * gain * played[(first + i - PLAYED_DELAY - 300U) % PLAYED_LENGTH];
    mic[2U * i] = (int16_t)fast_round(x);
    mic[2U * i + 1U] = (int16_t)fast_round(0.8f * x);
  }
#endif
  return echo_cancel_run(reference, mic, hurry);
}

/* True from the start of speech until 0.8 s after it */
static void update_talking(void)
{
  static uint32_t hold;
  if (!audio_mic_mute && (mic_stats.speech > 0.7f) && (mic_stats.out_db > -45.0f))
  {
    hold = 75U; /* blocks of 10.7 ms */
  }
  talking = (hold > 0U);
  hold -= talking;
}

void DSP_IRQHandler(void)
{
  static float gain = 1.0f, pc_gain;
  static bool echo_was_on;
  static uint32_t last_us; /* time for the previous block */
  while (mic_captured - mic_processed >= MIC_HOP)
  {
    const uint32_t start = DWT->CYCCNT;
    uint32_t p = mic_processed;
    if (mic_captured - p > (MIC_BLOCKS - 1U) * MIC_HOP)
    {
      audio_counters.mic_overruns++; /* processing too slow: old data was overwritten */
    }
    /* A copy, because the echo cancellation changes it while own_voice() still reads the
       original */
    static int16_t mic[2U * MIC_HOP];
    memcpy(mic, mic_in[(p / MIC_HOP) % MIC_BLOCKS], sizeof mic);
    const echo_left_t *echo = NULL;
    if (route.echo_cancel)
    {
      echo = cancel_echo(p, mic, last_us > HURRY_US);
      echo_was_on = true;
    }
    else if (echo_was_on)
    {
      echo_cancel_init(); /* learns from the start when switched on again */
      echo_was_on = false;
    }
    mic_enhance_run(mic, mic_block, &route.mic, echo);
    for (uint32_t i = 0; i < MIC_HOP; i++)
    {
      voice_ring[(p + i) % VOICE_RING] = mic_block[i];
    }
    update_talking();
    if (test_state == VOICE_TEST_RECORD)
    {
      const uint32_t t = test_pos;
      const uint32_t n = (TEST_LENGTH - t < MIC_HOP) ? TEST_LENGTH - t : MIC_HOP;
      memcpy(&test_voice[t], mic_block, n * sizeof test_voice[0]);
      test_pos = t + n;
      if (t + n == TEST_LENGTH)
      {
        test_pos = 0;
        __DMB();
        test_state = VOICE_TEST_PLAY;
      }
    }
#ifdef SELF_TEST
    for (uint32_t i = 0; i < MIC_HOP; i++)
    {
      mic_block[i] = pc_mono[(p + i) % MIC_FIFO];
    }
#endif
    /* Changes are spread over one block, so there is no click */
    const float target = audio_mic_mute ? 0.0f : route.mic_to_usb;
    const float step = (target - gain) / (float)MIC_HOP;
    const float pc_step = (route.pc_to_usb - pc_gain) / (float)MIC_HOP;
    /* The soundboard is heard even while the microphone is muted */
    static float sound[MIC_HOP] SDRAM;
    memset(sound, 0, sizeof sound);
    soundboard_add(SOUND_TO_USB, sound, MIC_HOP, 32768.0f);
    for (uint32_t i = 0; i < MIC_HOP; i++, p++)
    {
      const float k = (float)i;
      const float x = (float)mic_block[i] * (gain + step * k) +
                      (float)pc_mono[p % MIC_FIFO] * (pc_gain + pc_step * k) + sound[i];
      mic_fifo[p % MIC_FIFO] = (int16_t)__SSAT(fast_round(x), 16);
    }
    gain = target;
    pc_gain = route.pc_to_usb;
    __DMB();
    mic_processed = p;
    const uint32_t us = (DWT->CYCCNT - start) / (SystemCoreClock / 1000000U);
    last_us = us;
    if (us > audio_counters.dsp_max_us)
    {
      audio_counters.dsp_max_us = us;
    }
  }
}

/* ---- USB interrupt -------------------------------------------------------- */

/* Frames of the current DMA half that are already done, so that the FIFO levels below
 * change smoothly instead of in steps of 96. */
static float half_progress(const DMA_HandleTypeDef *dma)
{
  const uint32_t done = 4U * HALF - __HAL_DMA_GET_COUNTER(dma);
  return 0.5f * (float)(done % (2U * HALF));
}

void audio_play_start(void)
{
  audio_counters.play_level = PLAY_TARGET;
  play_restart = true;
}

void audio_play_stop(void)
{
  play_restart = true;
}

void audio_play_write(const int16_t *stereo, uint32_t frames)
{
  uint32_t w = play_wr;
  if (w - play_rd > PLAY_FIFO - frames)
  {
    audio_counters.play_overruns++;
    return;
  }
  for (uint32_t i = 0; i < frames; i++, w++)
  {
    play_fifo[2U * (w % PLAY_FIFO)] = stereo[2U * i];
    play_fifo[2U * (w % PLAY_FIFO) + 1U] = stereo[2U * i + 1U];
  }
  __DMB();
  play_wr = w;
}

uint32_t audio_play_feedback(void)
{
  if (play_active)
  {
    float level = (float)(play_wr - play_rd) - half_progress(haudio_out_sai.hdmatx);
    audio_counters.play_level += (level - audio_counters.play_level) * (1.0f / 128.0f);
  }
  float error = PLAY_TARGET - audio_counters.play_level;
  error = (error > 512.0f) ? 512.0f : ((error < -512.0f) ? -512.0f : error);
  return (uint32_t)((48.0f + error * CONTROL_GAIN) * 16384.0f);
}

void audio_mic_start(void)
{
  mic_sent = mic_captured - (uint32_t)MIC_TARGET;
  mic_fraction = 0.0f;
  audio_counters.mic_level = MIC_TARGET;
}

uint32_t audio_mic_read(int16_t *mono)
{
  const float level = (float)(mic_captured - mic_sent) + half_progress(haudio_in_sai.hdmarx);
  audio_counters.mic_level += (level - audio_counters.mic_level) * (1.0f / 128.0f);
  mic_fraction += 48.0f + (audio_counters.mic_level - MIC_TARGET) * CONTROL_GAIN;
  uint32_t n = (uint32_t)mic_fraction;
  n = (n < 47U) ? 47U : ((n > AUDIO_MAX_FRAMES_PER_MS) ? AUDIO_MAX_FRAMES_PER_MS : n);
  mic_fraction -= (float)n;

  if ((int32_t)(mic_processed - mic_sent) < (int32_t)n)
  {
    audio_counters.mic_underruns++;
    memset(mono, 0, n * sizeof mono[0]);
    audio_mic_start();
    return n;
  }
  for (uint32_t i = 0; i < n; i++, mic_sent++)
  {
    mono[i] = mic_fifo[mic_sent % MIC_FIFO];
  }
  return n;
}
