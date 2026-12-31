# STM32 Audio Streamer

A USB sound card with a touchscreen, running on the [STM32F746G-DISCO](https://www.st.com/en/evaluation-tools/32f746gdiscovery.html) board. The PC sees it as a loudspeaker, a microphone and a media keyboard, with no driver to install.

![The eight pages of the user interface](docs/images/pages.png)

*Home, Media, EQ, Effects, Fun, Mic, Routing and Settings, read from the board's display memory.*

## Features

- **Playback:** 48 kHz stereo over USB, with a 10-band equaliser, reverb, stereo width, crossfeed, night mode and a limiter
- **Microphone:** two onboard microphones, combined and cleaned up by a choice of methods, from simple beamforming to log-spectral noise reduction
- **Echo cancellation:** a frequency-domain Kalman filter per microphone, for calls with loudspeakers. A second stage hides what the filter misses, for example after the loudspeaker was moved or when it plays 200 ms late
- **Voice effects** that work in every program: deep, high, robot, radio, whisper, alien, monster, choir, cave and anonymous
- **Voice pad:** drag a finger while talking to change the pitch and add an echo or a robot voice
- **Soundboard:** short sounds for calls, heard by the others and in your headphones, even while the microphone is muted
- **Routing:** hear your own voice in the headphones, or mix the PC sound into the USB microphone
- **Media control:** play, skip and change the volume with a joystick on the touchscreen or with the blue button
- **Display:** live spectrum, waveform, microphone level and direction, and processor load
- **Settings** survive a restart
- **Recovery:** after a fault the board restarts by itself and is back in a few seconds

The blue button works like the one on a headset:

| Press | Alone | Then press again and hold |
| --- | --- | --- |
| Once | Play or pause | Volume down |
| Twice | Next track | Skip forward |
| Three times | Previous track | Skip back |

Holding it straight away raises the volume.

## How it works

```mermaid
flowchart LR
  PC1[PC sound over USB] --> FX[Equaliser and effects] --> HP[Headphones]
  MIC[Two microphones] --> AEC[Echo cancellation] --> NR[Beamforming, noise reduction, level] --> PC2[USB microphone]
  FX -. reference .-> AEC
```

Playback runs in 2 ms blocks at high interrupt priority. The microphone path works on blocks of 512 samples (10.7 ms) with a 1024-point FFT at low priority, and the display is drawn in the time that is left. A USB feedback endpoint keeps the PC at the speed of the board's audio clock.

## Measured

| What | Result |
| --- | --- |
| PC to board and back, digital loopback | 864,000 samples, none different |
| Microphone processing | at most 8.1 ms of every 10.7 ms with the default settings |
| Microphone processing with everything on | mostly up to 10.5 ms, 10.9 ms at worst; no gaps, but the screen gets slow |
| Processor load while playing and recording | up to 100 %: sound comes first, and the display takes the time that is left (about 30 updates per second) |
| Echo filter, simulated echo on the board | 25 dB lower |
| Echo filter in simulated rooms, on the PC | 14 to 26 dB lower; 42 to 59 dB with noise reduction |
| Simulated call: echo compared with your own voice | 48 dB lower; 35 dB with a very loud loudspeaker |
| The same in the first second after the loudspeaker was moved | 25 dB lower |

The echo figures come from simulated echoes, not yet from a real room.

## Build

You need Windows, the board and:

- STM32CubeIDE, for its compiler (tested with GCC 14.3). `build.ps1` looks for it in `C:\ST\STM32CubeIDE`
- STM32CubeProgrammer
- the STM32CubeF7 package 1.17.4 in `C:\Users\<you>\STM32Cube\Repository`. For another place, set the environment variable `CUBE` to the package folder

Connect the ST-LINK socket (CN14), then build and load:

```powershell
cd samples/usb_sound_card
./build.ps1 -Flash
```

Loading replaces the program on the board. Save the factory demo with STM32CubeProgrammer first if you want to keep it. The last flash sector (256 KB) is used for the settings.

Then connect the USB FS socket (CN13) to the PC and headphones to CN10. In Windows, choose **STM32 Audio Board** as the output and input device.

### Power: use both cables

Leave the jumper JP1 on `5V link`, as delivered, and connect both cables: CN14 powers the board and CN13 carries the sound.

> **Warning:** the board can also be powered from CN13 alone, with JP1 on `usb_fs` (UM1907, section 6.4), but this is not recommended here. On one board, the USB chip U15 was found to be very hot and the display dim shortly after changing to this setting. It is not known whether the setting was the cause. If you use it anyway, unplug all cables before you move the jumper, and unplug the board if a chip gets too hot to touch.

### Linux

No driver is needed: the board uses the standard USB audio and keyboard classes, and `snd-usb-audio` and `usbhid` are part of the kernel. This was checked against the source code of the kernel driver, but not yet tried on a Linux PC. To check it:

```bash
lsusb -d 0483:5730   # the board is found
aplay -l             # it is listed as a sound card ...
arecord -l           # ... and as a microphone
```

Then choose it in the sound settings of the desktop. It works at 48 kHz only. PipeWire and PulseAudio convert other rates; with plain ALSA, use `plughw:` instead of `hw:`.

### If others hear themselves

- **Routing:** "PC to USB mic" must be 0 %. Above that, the label turns red and says "Others hear the PC", and the microphone on the Home page is marked too.
- **Settings:** "Echo cancellation for loudspeakers" must be on. It only knows what the board itself plays, so the loudspeakers must be connected to the board.
- Headphones avoid the problem completely.

### Your own sounds

Three sounds are included. Put up to five recordings (mp3, m4a or wav, up to 5 s) into `samples/usb_sound_card/sounds/`, named like `1 Applause.mp3`, then build again after:

```powershell
python tools/make_sounds.py
```

A second of sound takes about 6 to 8 KB of flash. Git ignores this folder, because most recordings may not be published.

## Tests

The sound processing also compiles on the PC, where Python tests compare it with NumPy and SciPy. This needs Visual Studio with C++, and Python with NumPy and SciPy:

```powershell
./test/run.ps1
```

`./build.ps1 -SelfTest -Flash` loads a version that plays back scripted touches and button presses. `tools/board_state.py` then checks the results over ST-LINK, and `test/loopback.py` compares the sound sample by sample.

## Lessons from building it

- **The cache was the limit, not the arithmetic.** The first echo canceller took 9.5 ms per block. Storing the values in the order they are used, merging two passes and moving the FFT tables to DTCM brought it to 7.4 ms.
- **Two interrupts, one buffer.** The echo canceller changed microphone samples in place while a faster interrupt still read them. That sounded like glitches 94 times a second.
- **Library maths is expensive.** Short versions of `exp`, `log` and rounding cut the processor load from 91 % to 56 %.
- **Close microphones have limits.** At 21 mm apart, they cannot tell directions apart below about 500 Hz, where most of the energy of speech is.
- **Windows changes test signals.** It processes the microphone itself, so exact tests need exclusive mode.

## Contents

| Folder | What |
| --- | --- |
| [samples/usb_sound_card](samples/usb_sound_card) | The audio streamer |
| [samples/board_check](samples/board_check) | A small first test: LED, timer interrupt and serial port |
| [docs](docs/README.md) | Links to the datasheets and manuals |

## Licence

The code written for this project is under the [MIT licence](LICENSE). Some files come from STMicroelectronics and others and keep their own terms: see [THIRD_PARTY.md](THIRD_PARTY.md).

The USB vendor and product numbers belong to ST and are fine for experiments. A product would need its own.

The audio streamer was written with [Claude Code](https://claude.com/claude-code).
