// Plays raw 48 kHz 16-bit stereo to the board and records its mono microphone, both in
// WASAPI exclusive mode: no mixing, volume or enhancement by Windows.
// Usage: exclusive play.raw record.raw      ("-" as play.raw with a number of seconds
//        as third argument records only)
#define NOMINMAX
#include <windows.h>
#include <audioclient.h>
#include <mmdeviceapi.h>
#include <functiondiscoverykeys_devpkey.h> // after mmdeviceapi.h
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
#pragma comment(lib, "ole32")

static void check(HRESULT hr, const char *what)
{
  if (FAILED(hr))
  {
    std::printf("%s failed: 0x%08lx\n", what, static_cast<unsigned long>(hr));
    std::exit(2);
  }
}

static IAudioClient *open(IMMDeviceEnumerator *all, EDataFlow flow, WORD channels)
{
  IMMDeviceCollection *list = nullptr;
  UINT count = 0;
  check(all->EnumAudioEndpoints(flow, DEVICE_STATE_ACTIVE, &list), "list devices");
  list->GetCount(&count);
  for (UINT i = 0; i < count; i++)
  {
    IMMDevice *device = nullptr;
    IPropertyStore *props = nullptr;
    PROPVARIANT name;
    PropVariantInit(&name);
    list->Item(i, &device);
    device->OpenPropertyStore(STGM_READ, &props);
    props->GetValue(PKEY_Device_FriendlyName, &name);
    if (name.vt != VT_LPWSTR || !std::wcsstr(name.pwszVal, L"STM32 Audio"))
    {
      continue;
    }
    IAudioClient *client = nullptr;
    check(device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                           reinterpret_cast<void **>(&client)), "activate");
    WAVEFORMATEX f = {WAVE_FORMAT_PCM, channels, 48000, 48000u * 2 * channels,
                      static_cast<WORD>(2 * channels), 16, 0};
    check(client->Initialize(AUDCLNT_SHAREMODE_EXCLUSIVE, 0, 2000000, 2000000, &f, nullptr),
          "open exclusive");
    return client;
  }
  std::printf("board not found\n");
  std::exit(2);
}

int main(int argc, char **argv)
{
  if (argc < 3)
  {
    return 2;
  }
  const bool play_too = std::strcmp(argv[1], "-") != 0;
  std::vector<char> play;
  if (play_too)
  {
    FILE *in = std::fopen(argv[1], "rb");
    if (!in) return 2;
    char buf[65536];
    for (size_t n; (n = std::fread(buf, 1, sizeof buf, in)) > 0;) play.insert(play.end(), buf, buf + n);
    std::fclose(in);
  }
  const size_t play_frames = play.size() / 4;
  const size_t want = play_too ? play_frames + 24000 : 48000u * std::atoi(argv[3]);

  check(CoInitializeEx(nullptr, COINIT_MULTITHREADED), "COM");
  IMMDeviceEnumerator *all = nullptr;
  check(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                         __uuidof(IMMDeviceEnumerator), reinterpret_cast<void **>(&all)),
        "enumerator");
  IAudioClient *mic = open(all, eCapture, 1);
  IAudioCaptureClient *capture = nullptr;
  check(mic->GetService(__uuidof(IAudioCaptureClient), reinterpret_cast<void **>(&capture)), "capture");
  IAudioClient *speaker = play_too ? open(all, eRender, 2) : nullptr;
  IAudioRenderClient *render = nullptr;
  UINT32 size = 0;
  size_t played = 0;
  auto feed = [&](UINT32 frames) {
    BYTE *data = nullptr;
    if (frames == 0 || FAILED(render->GetBuffer(frames, &data))) return;
    const size_t n = std::min<size_t>(frames, play_frames - played);
    std::memcpy(data, play.data() + 4 * played, 4 * n);
    std::memset(data + 4 * n, 0, 4 * (frames - n));
    played += n;
    render->ReleaseBuffer(frames, 0);
  };
  if (speaker)
  {
    check(speaker->GetService(__uuidof(IAudioRenderClient), reinterpret_cast<void **>(&render)), "render");
    speaker->GetBufferSize(&size);
    feed(size);
  }
  std::vector<short> rec;
  int gaps = 0;
  check(mic->Start(), "start microphone");
  if (speaker) check(speaker->Start(), "start speaker");
  const ULONGLONG limit = GetTickCount64() + 1000ull * want / 48000 + 5000;
  while (rec.size() < want && GetTickCount64() < limit)
  {
    UINT32 frames = 0;
    while (SUCCEEDED(capture->GetNextPacketSize(&frames)) && frames > 0)
    {
      BYTE *data = nullptr;
      DWORD flags = 0;
      if (capture->GetBuffer(&data, &frames, &flags, nullptr, nullptr) != S_OK) break;
      if ((flags & AUDCLNT_BUFFERFLAGS_DATA_DISCONTINUITY) && !rec.empty()) gaps++;
      const short *s = reinterpret_cast<const short *>(data);
      rec.insert(rec.end(), s, s + frames);
      capture->ReleaseBuffer(frames);
    }
    UINT32 padding = 0;
    if (speaker && SUCCEEDED(speaker->GetCurrentPadding(&padding))) feed(size - padding);
    Sleep(5);
  }
  mic->Stop();
  if (speaker) speaker->Stop();
  FILE *out = std::fopen(argv[2], "wb");
  if (!out) return 2;
  std::fwrite(rec.data(), 2, rec.size(), out);
  std::fclose(out);
  std::printf("recorded %zu frames, gaps reported by Windows: %d\n", rec.size(), gaps);
  return 0;
}
