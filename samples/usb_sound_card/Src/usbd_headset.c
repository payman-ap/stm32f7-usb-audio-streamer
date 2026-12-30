/* The board's audio clock runs freely, and the PC adapts to it ("asynchronous"):
 *  - Speaker: a feedback endpoint tells the PC how many frames to send per ms.
 *  - Microphone: the board sends 47 to 49 samples per ms, as they are captured.
 * So no samples are ever dropped or repeated. (USB 2.0 section 5.12.4; USB Audio 1.0) */
#include "usbd_headset.h"

#include "audio_io.h"
#include "usbd_core.h"
#include "usbd_ctlreq.h"

#define EP_SPEAKER 0x01U
#define EP_FEEDBACK 0x81U
#define EP_MIC 0x82U
#define SPEAKER_PACKET (AUDIO_MAX_FRAMES_PER_MS * 4U)
#define MIC_PACKET (AUDIO_MAX_FRAMES_PER_MS * 2U)
#define FEEDBACK_REFRESH 3U /* every 2^3 = 8 ms */

#define IF_CONTROL 0U
#define IF_SPEAKER 1U
#define IF_MIC 2U

/* Unit numbers in the control interface */
#define ID_SPEAKER_IN 1U
#define ID_SPEAKER_MUTE 2U
#define ID_SPEAKER_OUT 3U
#define ID_MIC_IN 4U
#define ID_MIC_MUTE 5U
#define ID_MIC_OUT 6U

#define W(x) LOBYTE(x), HIBYTE(x)
#define CONTROL_LENGTH 71U
#define CONFIG_LENGTH 202U
#define REQ_SET_CUR 0x01U
#define REQ_GET_CUR 0x81U

/* Audio stream interface without data (alternate 0), and its start with data (1) */
#define STREAM_IF(num, endpoints, terminal) \
  9, 0x04, num, 0, 0, 0x01, 0x02, 0, 0, \
  9, 0x04, num, 1, endpoints, 0x01, 0x02, 0, 0, \
  7, 0x24, 0x01, terminal, 1, W(0x0001) /* PCM */
#define FORMAT(channels) \
  11, 0x24, 0x02, 0x01, channels, 2, 16, 1, 0x80, 0xBB, 0x00 /* 48000 Hz */

__ALIGN_BEGIN static uint8_t config_desc[] __ALIGN_END = {
  9, 0x02, W(CONFIG_LENGTH), 3, 1, 0, 0xC0, 50,

  /* Control interface: PC -> mute -> headphones, and microphone -> mute -> PC */
  9, 0x04, IF_CONTROL, 0, 0, 0x01, 0x01, 0, 0,
  10, 0x24, 0x01, W(0x0100), W(CONTROL_LENGTH), 2, IF_SPEAKER, IF_MIC,
  12, 0x24, 0x02, ID_SPEAKER_IN, W(0x0101), 0, 2, W(0x0003), 0, 0,
  10, 0x24, 0x06, ID_SPEAKER_MUTE, ID_SPEAKER_IN, 1, 0x01, 0, 0, 0,
  9, 0x24, 0x03, ID_SPEAKER_OUT, W(0x0302), 0, ID_SPEAKER_MUTE, 0,
  12, 0x24, 0x02, ID_MIC_IN, W(0x0201), 0, 1, W(0x0000), 0, 0,
  9, 0x24, 0x06, ID_MIC_MUTE, ID_MIC_IN, 1, 0x01, 0, 0,
  9, 0x24, 0x03, ID_MIC_OUT, W(0x0101), 0, ID_MIC_MUTE, 0,

  STREAM_IF(IF_SPEAKER, 2, ID_SPEAKER_IN),
  FORMAT(2),
  9, 0x05, EP_SPEAKER, 0x05, W(SPEAKER_PACKET), 1, 0, EP_FEEDBACK,
  7, 0x25, 0x01, 0, 0, W(0),
  9, 0x05, EP_FEEDBACK, 0x01, W(3), 1, FEEDBACK_REFRESH, 0,

  STREAM_IF(IF_MIC, 1, ID_MIC_OUT),
  FORMAT(1),
  9, 0x05, EP_MIC, 0x05, W(MIC_PACKET), 1, 0, 0,
  7, 0x25, 0x01, 0, 0, W(0),
};
_Static_assert(sizeof config_desc == CONFIG_LENGTH, "wrong configuration length");

__ALIGN_BEGIN static uint8_t qualifier_desc[] __ALIGN_END = {10, 0x06, 0, 2, 0, 0, 0, 0x40, 1, 0};

volatile headset_state_t headset;

__ALIGN_BEGIN static int16_t speaker_packet[2U * AUDIO_MAX_FRAMES_PER_MS + 2U] __ALIGN_END;
__ALIGN_BEGIN static int16_t mic_packet[AUDIO_MAX_FRAMES_PER_MS + 1U] __ALIGN_END;
__ALIGN_BEGIN static uint8_t feedback_packet[4] __ALIGN_END;
__ALIGN_BEGIN static uint8_t control_byte[4] __ALIGN_END;
static uint32_t mic_packet_bytes;
static uint32_t feedback_wait; /* SOFs until the next feedback packet; 0 = none planned */
static uint8_t pending_unit;
static uint8_t alternate[3];

/* ---- Streams -------------------------------------------------------------- */

static void send_feedback(USBD_HandleTypeDef *pdev)
{
  const uint32_t f = headset.feedback; /* 10.14 fixed point, 3 bytes */
  feedback_packet[0] = (uint8_t)f;
  feedback_packet[1] = (uint8_t)(f >> 8);
  feedback_packet[2] = (uint8_t)(f >> 16);
  (void)USBD_LL_Transmit(pdev, EP_FEEDBACK, feedback_packet, 3);
}

static void send_mic(USBD_HandleTypeDef *pdev)
{
  mic_packet_bytes = 2U * audio_mic_read(mic_packet);
  (void)USBD_LL_Transmit(pdev, EP_MIC, (uint8_t *)mic_packet, mic_packet_bytes);
}

static void receive_speaker(USBD_HandleTypeDef *pdev)
{
  (void)USBD_LL_PrepareReceive(pdev, EP_SPEAKER, (uint8_t *)speaker_packet, SPEAKER_PACKET);
}

static void speaker_stop(USBD_HandleTypeDef *pdev)
{
  if (headset.speaker_streaming)
  {
    headset.speaker_streaming = false;
    feedback_wait = 0;
    (void)USBD_LL_CloseEP(pdev, EP_SPEAKER);
    (void)USBD_LL_CloseEP(pdev, EP_FEEDBACK);
    (void)USBD_LL_FlushEP(pdev, EP_FEEDBACK);
    audio_play_stop();
  }
}

static void mic_stop(USBD_HandleTypeDef *pdev)
{
  if (headset.mic_streaming)
  {
    headset.mic_streaming = false;
    (void)USBD_LL_CloseEP(pdev, EP_MIC);
    (void)USBD_LL_FlushEP(pdev, EP_MIC);
  }
}

static void set_interface(USBD_HandleTypeDef *pdev, uint8_t interface, uint8_t alt)
{
  alternate[interface] = alt;
  if (interface == IF_SPEAKER)
  {
    speaker_stop(pdev);
    if (alt == 1U)
    {
      (void)USBD_LL_OpenEP(pdev, EP_SPEAKER, USBD_EP_TYPE_ISOC, SPEAKER_PACKET);
      (void)USBD_LL_OpenEP(pdev, EP_FEEDBACK, USBD_EP_TYPE_ISOC, 3);
      audio_play_start();
      headset.feedback = 48U << 14;
      headset.speaker_streaming = true;
      receive_speaker(pdev);
      send_feedback(pdev);
    }
  }
  else if (interface == IF_MIC)
  {
    mic_stop(pdev);
    if (alt == 1U)
    {
      (void)USBD_LL_OpenEP(pdev, EP_MIC, USBD_EP_TYPE_ISOC, MIC_PACKET);
      audio_mic_start();
      headset.mic_streaming = true;
      send_mic(pdev);
    }
  }
}

/* ---- USB class functions, all in the USB interrupt ------------------------- */

static uint8_t Init(USBD_HandleTypeDef *pdev, uint8_t cfgidx)
{
  UNUSED(pdev);
  UNUSED(cfgidx);
  alternate[IF_SPEAKER] = 0;
  alternate[IF_MIC] = 0;
  return (uint8_t)USBD_OK;
}

static uint8_t DeInit(USBD_HandleTypeDef *pdev, uint8_t cfgidx)
{
  UNUSED(cfgidx);
  speaker_stop(pdev);
  mic_stop(pdev);
  return (uint8_t)USBD_OK;
}

static uint8_t class_request(USBD_HandleTypeDef *pdev, USBD_SetupReqTypedef *req)
{
  const uint8_t unit = HIBYTE(req->wIndex);
  const bool is_mute = ((req->bmRequest & 0x1FU) == 0x01U) && (HIBYTE(req->wValue) == 0x01U) &&
                       ((unit == ID_SPEAKER_MUTE) || (unit == ID_MIC_MUTE));
  if (is_mute && (req->bRequest == REQ_GET_CUR))
  {
    control_byte[0] = (unit == ID_MIC_MUTE) ? headset.mic_mute : headset.speaker_mute;
    (void)USBD_CtlSendData(pdev, control_byte, MIN(req->wLength, 1U));
    return (uint8_t)USBD_OK;
  }
  if (is_mute && (req->bRequest == REQ_SET_CUR) && (req->wLength == 1U))
  {
    pending_unit = unit;
    (void)USBD_CtlPrepareRx(pdev, control_byte, 1);
    return (uint8_t)USBD_OK;
  }
  USBD_CtlError(pdev, req);
  return (uint8_t)USBD_FAIL;
}

static uint8_t Setup(USBD_HandleTypeDef *pdev, USBD_SetupReqTypedef *req)
{
  static const uint16_t status = 0;
  const uint8_t interface = LOBYTE(req->wIndex);

  if ((req->bmRequest & USB_REQ_TYPE_MASK) == USB_REQ_TYPE_CLASS)
  {
    return class_request(pdev, req);
  }
  switch (req->bRequest)
  {
    case USB_REQ_GET_STATUS:
      (void)USBD_CtlSendData(pdev, (uint8_t *)&status, 2);
      return (uint8_t)USBD_OK;
    case USB_REQ_GET_INTERFACE:
      if (interface <= IF_MIC)
      {
        (void)USBD_CtlSendData(pdev, &alternate[interface], 1);
        return (uint8_t)USBD_OK;
      }
      break;
    case USB_REQ_SET_INTERFACE:
      if ((pdev->dev_state == USBD_STATE_CONFIGURED) && (interface <= IF_MIC) &&
          (req->wValue <= ((interface == IF_CONTROL) ? 0U : 1U)))
      {
        set_interface(pdev, interface, (uint8_t)req->wValue);
        return (uint8_t)USBD_OK;
      }
      break;
    case USB_REQ_CLEAR_FEATURE:
      return (uint8_t)USBD_OK;
    default:
      break;
  }
  USBD_CtlError(pdev, req);
  return (uint8_t)USBD_FAIL;
}

static uint8_t EP0_RxReady(USBD_HandleTypeDef *pdev)
{
  UNUSED(pdev);
  if (pending_unit == ID_SPEAKER_MUTE)
  {
    headset.speaker_mute = (control_byte[0] != 0U);
  }
  else if (pending_unit == ID_MIC_MUTE)
  {
    headset.mic_mute = (control_byte[0] != 0U);
  }
  pending_unit = 0;
  return (uint8_t)USBD_OK;
}

static uint8_t DataIn(USBD_HandleTypeDef *pdev, uint8_t epnum)
{
  if ((epnum == (EP_MIC & 0x0FU)) && headset.mic_streaming)
  {
    send_mic(pdev);
  }
  else if ((epnum == (EP_FEEDBACK & 0x0FU)) && headset.speaker_streaming)
  {
    headset.feedback_sent++;
    feedback_wait = (1U << FEEDBACK_REFRESH) - 1U;
  }
  return (uint8_t)USBD_OK;
}

static uint8_t DataOut(USBD_HandleTypeDef *pdev, uint8_t epnum)
{
  if ((epnum == EP_SPEAKER) && headset.speaker_streaming)
  {
    const uint32_t frames = USBD_LL_GetRxDataSize(pdev, epnum) / 4U;
    if (frames > 0U)
    {
      audio_play_write(speaker_packet, frames);
    }
    headset.packets_47 += (frames == 47U);
    headset.packets_48 += (frames == 48U);
    headset.packets_49 += (frames == 49U);
    receive_speaker(pdev);
  }
  return (uint8_t)USBD_OK;
}

static uint8_t SOF(USBD_HandleTypeDef *pdev)
{
  if (headset.speaker_streaming)
  {
    headset.feedback = audio_play_feedback();
    if ((feedback_wait > 0U) && (--feedback_wait == 0U))
    {
      send_feedback(pdev); /* the hardware offers it in the next frame */
    }
  }
  return (uint8_t)USBD_OK;
}

/* The PC did not read a packet in the frame it was offered: offer it in the next one.
 * For the feedback this also finds out in which of the 8 frames the PC asks. */
static uint8_t IsoINIncomplete(USBD_HandleTypeDef *pdev, uint8_t epnum)
{
  if ((epnum == (EP_MIC & 0x0FU)) && headset.mic_streaming)
  {
    headset.in_missed++;
    (void)USBD_LL_Transmit(pdev, EP_MIC, (uint8_t *)mic_packet, mic_packet_bytes);
  }
  else if ((epnum == (EP_FEEDBACK & 0x0FU)) && headset.speaker_streaming)
  {
    send_feedback(pdev);
  }
  return (uint8_t)USBD_OK;
}

static uint8_t IsoOUTIncomplete(USBD_HandleTypeDef *pdev, uint8_t epnum)
{
  if ((epnum == EP_SPEAKER) && headset.speaker_streaming)
  {
    headset.out_missed++;
    receive_speaker(pdev);
  }
  return (uint8_t)USBD_OK;
}

static uint8_t *get_config(uint16_t *length)
{
  *length = (uint16_t)sizeof config_desc;
  return config_desc;
}

static uint8_t *get_qualifier(uint16_t *length)
{
  *length = (uint16_t)sizeof qualifier_desc;
  return qualifier_desc;
}

USBD_ClassTypeDef USBD_Headset = {
  Init,       DeInit,     Setup,      NULL,       EP0_RxReady,     DataIn,           DataOut, SOF,
  IsoINIncomplete, IsoOUTIncomplete, get_config, get_config, get_config, get_qualifier,
};
