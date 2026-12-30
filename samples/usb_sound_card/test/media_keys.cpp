// Shows the media keys that Windows receives from the board, and the key F24.
// It does not listen to any other keyboard key. Usage: media_keys <seconds>
#define NOMINMAX
#include <windows.h>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>
#pragma comment(lib, "user32")

int main(int argc, char **argv)
{
  const int seconds = (argc > 1) ? std::atoi(argv[1]) : 15;
  HWND window = CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
  // Consumer Control only: this usage page does not contain the letters of a keyboard
  RAWINPUTDEVICE consumer = {0x0C, 0x01, RIDEV_INPUTSINK, window};
  if (!RegisterRawInputDevices(&consumer, 1, sizeof consumer) ||
      !RegisterHotKey(nullptr, 1, MOD_NOREPEAT, VK_F24))
  {
    std::printf("cannot listen\n");
    return 2;
  }
  const char *const names[7] = {"play/pause", "next", "previous", "volume up",
                                "volume down", "fast forward", "rewind"};
  SetTimer(window, 1, 1000u * seconds, nullptr);
  MSG m;
  while (GetMessageW(&m, nullptr, 0, 0) > 0)
  {
    if (m.message == WM_TIMER)
    {
      break;
    }
    if (m.message == WM_HOTKEY)
    {
      std::printf("keyboard: F24\n");
    }
    if (m.message == WM_INPUT)
    {
      UINT size = 0;
      const HRAWINPUT h = reinterpret_cast<HRAWINPUT>(m.lParam);
      GetRawInputData(h, RID_INPUT, nullptr, &size, sizeof(RAWINPUTHEADER));
      std::vector<BYTE> data(size);
      if (GetRawInputData(h, RID_INPUT, data.data(), &size, sizeof(RAWINPUTHEADER)) != size) continue;
      const RAWINPUT *in = reinterpret_cast<const RAWINPUT *>(data.data());
      wchar_t device[256] = L"";
      UINT length = 256;
      GetRawInputDeviceInfoW(in->header.hDevice, RIDI_DEVICENAME, device, &length);
      if (std::wstring(device).find(L"VID_0483&PID_5730") == std::wstring::npos) continue;
      const BYTE *report = in->data.hid.bRawData;
      if (in->header.dwType == RIM_TYPEHID && in->data.hid.dwSizeHid >= 2 && report[0] == 1)
      {
        for (int bit = 0; bit < 7; bit++)
        {
          if (report[1] & (1 << bit)) std::printf("media: %s\n", names[bit]);
        }
        if (report[1] == 0) std::printf("media: released\n");
      }
    }
    std::fflush(stdout);
    DispatchMessageW(&m);
  }
  return 0;
}
