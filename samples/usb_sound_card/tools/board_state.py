"""Reads the running board through ST-LINK, stopping it only for a moment: saves the screen
as a PNG and prints the counters. With the self-test build it also checks the touches.

Usage: python tools/board_state.py release|selftest <screen.png> [--page N] [--set NAME=VALUE ...]
--page opens a page first (0 Home ... 7 Settings), --set changes settings, e.g. REVERB=50.
"""
import argparse
import glob
import os
import re
import struct
import subprocess
import sys
import tempfile
import time
from pathlib import Path

import numpy as np
from PIL import Image

ROOT = Path(__file__).resolve().parent.parent
CLI = r"C:\Program Files\STMicroelectronics\STM32Cube\STM32CubeProgrammer\bin\STM32_Programmer_CLI.exe"
NM = sorted(glob.glob(r"C:\ST\STM32CubeIDE\STM32CubeIDE\plugins\*gnu-tools-for-stm32*win32*"
                      r"\tools\bin\arm-none-eabi-nm.exe"))[-1]
arg = argparse.ArgumentParser()
arg.add_argument("build")
arg.add_argument("png")
arg.add_argument("--page", type=int)
arg.add_argument("--set", nargs="*", default=[])
arg = arg.parse_args()

sym = {}
for line in subprocess.run([NM, str(ROOT / f"build/{arg.build}/usb_sound_card.elf")],
                           capture_output=True, text=True, check=True).stdout.splitlines():
    part = line.split()
    if len(part) == 3:
        sym[part[2]] = int(part[0], 16)

# Setting numbers from the enumeration in settings.h
number, ids = 0, {}
text = (ROOT / "Inc/settings.h").read_text().split("typedef enum")[1].split("}")[0]
for name, plus in re.findall(r"SET_(\w+)(?: = SET_EQ_BAND \+ (\d+))?,?", re.sub(r"/\*.*?\*/", "", text)):
    if name == "EQ_BAND" and "EQ_BAND" in ids:
        continue
    number = ids["EQ_BAND"] + int(plus) if plus else number
    ids[name] = number
    number += 1
count = ids["COUNT"]


def cli(*args):
    r = subprocess.run([CLI, "-c", "port=SWD", "mode=HOTPLUG", *args], capture_output=True, text=True)
    if r.returncode != 0:
        sys.exit(r.stdout)
    return r.stdout


write = []
if arg.page is not None:
    write += ["-w32", hex(sym["ui_page"]), hex(arg.page)]
for item in arg.set:
    name, value = item.split("=")
    write += ["-w16", hex(sym["settings"] + 2 * ids[name]), hex(int(value) & 0xFFFF)]
if write:
    cli(*write)
    time.sleep(0.6)

with tempfile.TemporaryDirectory() as tmp:
    ram_file, fb_file = os.path.join(tmp, "ram.bin"), os.path.join(tmp, "fb.bin")
    out = cli("-halt", "-u", "0x20000000", "0x10000", ram_file, "-u", "0xC0000000", "0x80000",
              fb_file, "-r32", "0x400168AC", "4", "-r32", "0xE000ED28", "4", "-run")
    ram, fb = Path(ram_file).read_bytes(), Path(fb_file).read_bytes()
word = {l.split(":")[0].strip(): l.split(":")[1].strip() for l in out.splitlines() if l.startswith("0x")}


def get(name, fmt, offset=0):
    return struct.unpack_from("<" + fmt, ram, sym[name] - 0x20000000 + offset)


a = np.frombuffer(fb, "<u2", 480 * 272, int(word["0x400168AC"], 16) - 0xC0000000)
a = a.reshape(272, 480).astype(int)
rgb = np.dstack([(a >> 11) * 255 // 31, ((a >> 5) & 63) * 255 // 63, (a & 31) * 255 // 31])
Image.fromarray(rgb.astype("u1")).save(arg.png)

print("fault register", word["0xE000ED28"], "| uptime", get("uwTick", "I")[0], "ms | CPU",
      get("cpu_load", "I")[0], "% | screen", get("frame_time_us", "I")[0], "us, max",
      get("frame_time_max_us", "I")[0], "us")
print("play underruns %d overruns %d | mic underruns %d overruns %d | levels %.0f %.0f | "
      "mic processing max %d us of 10667, playback max %d us of 2000" % get("audio_counters", "4I2f2I"))
r = get("last_restart", "4I")
print("last start: %s, restarts since power on: %d%s" % (
    ("power or reset button", "after a fault", "after a hardware error", "by the watchdog")[r[0]], r[1],
    " | fault at 0x%08X, CFSR %08X" % r[2:] if r[0] == 1 else ""))
h = get("headset", "4?7I")
print("speaker/mic streaming %d %d | feedback %.4f frames/ms | packets 47/48/49: %d %d %d"
      % (h[0], h[1], h[5] / 16384, *h[8:]))
print("mic: delay %.2f samples, speech %.2f, gain %.1f dB, level %.1f dBFS" % get("mic_stats", "4f"))
if "passthrough_errors" in sym:
    print("passthrough: %d samples checked, %d wrong" % (get("passthrough_checked", "I")[0], get("passthrough_errors", "I")[0]))
print("echo: filter %.1f dB, active %d" % get("echo_stats", "f?"))
now = get("settings", f"{count}h")
print("settings:", " ".join(f"{n}={now[i]}" for n, i in ids.items() if n != "COUNT"))

if "touch_check" not in sym:
    sys.exit(0)
LINE = [round(6 - 12 * i / 9) for i in range(10)]
HOME, MEDIA, EQ, EFFECTS, FUN, MIC, ROUTING, SETTINGS = range(8)
expected = [  # after each touch of the script in ui.c: page and what must be set
    (HOME, {"VOLUME": -11}), (HOME, {"VOLUME": -3}), (HOME, {"VOLUME": -30}),
    (HOME, {"speaker": 1}), (HOME, {"mic": 1}), (EQ, {}), (EQ, {"bands": [6, 5, 4, 2, 0, 0, 0, 0, 0, 0]}),
    (EQ, {"bands": LINE}), (EQ, {"SOFT_TREBLE": 0}), (EFFECTS, {}), (EFFECTS, {"REVERB": 50}),
    (EFFECTS, {"NIGHT": 1}), (EFFECTS, {"VOICE": 2}), (EFFECTS, {"VOICE": 9}), (MIC, {}), (MIC, {"METHOD": 5}),
    (MIC, {"AUTO_LEVEL": 0}), (MIC, {"GAIN": 18}),
    (FUN, {}), (FUN, {"sound": 1}), (FUN, {"pad": (100, -100)}), (FUN, {"sound": 0}), (ROUTING, {}), (ROUTING, {"PC_TO_USB": 100}),
    (ROUTING, {"OUTPUT": 2}), (SETTINGS, {}), (SETTINGS, {"SHOW_WAVE": 1}), (SETTINGS, {"COLOUR": 1}),
    (SETTINGS, {}), (SETTINGS, {"reset": 1}), (HOME, {}), (HOME, {"mic": 0}),
    (MEDIA, {}), (MEDIA, {"MEDIA_VOLUME": 1}), (MEDIA, {"VOLUME": -12}), (MEDIA, {"VOLUME": -13}),
    (MEDIA, {"MEDIA_SEEK": 1}), (MEDIA, {"MEDIA_VOLUME": 0}), *[(MEDIA, {})] * 5]
actions = ["", "play", "next", "previous", "forward", "back", "vol+", "vol-"]
expected_actions = ["vol+", "vol-", "play", "forward", "previous", "forward", "forward",
                    # blue button
                    "play", "next", "previous", *["vol+"] * 3, *["vol-"] * 2, "forward",
                    "back", "back", "play"]
default = {"VOLUME": -13, "EQ_ON": 1, "SOFT_TREBLE": 1, "REVERB": 0, "WIDTH": 100, "CROSSFEED": 0,
           "NIGHT": 0, "VOICE": 0, "METHOD": 4, "REDUCTION": 18, "AUTO_LEVEL": 1, "GAIN": 20,
           "PC_TO_PHONES": 100, "MIC_TO_PHONES": 0, "PC_TO_USB": 0, "MIC_TO_USB": 100, "DUCK": 0,
           "OUTPUT": 0, "SHOW_WAVE": 0, "SHOW_CPU": 1, "HOLD_TO_TALK": 0, "SLEEP": 0, "COLOUR": 0,
           "MEDIA_VOLUME": 0, "MEDIA_SEEK": 0, "ECHO": 1}
state, bands, mute = dict(default), [0] * 10, {"speaker": 0, "mic": 0}
fun = {"sound": 0, "pad": (0, 0)}
size = 18 + 2 * count
done = get("touch_checks_done", "I")[0]
good = 0
for i, (page, change) in enumerate(expected[:done]):
    c = get("touch_check", f"6h3H{count}h", size * i)
    for k, v in change.items():
        if k == "bands":
            bands = v
        elif k == "reset":
            state, bands = dict(default), [0] * 10
        elif k in mute:
            mute[k] = v
        elif k in fun:
            fun[k] = v
        else:
            state[k] = v
    if c[3:6] != (fun["sound"], *fun["pad"]):
        wrong_fun = [f"sound and pad {c[3:6]}"]
    else:
        wrong_fun = []
    v = c[9:]
    wrong = [f"{n}={v[ids[n]]} not {w}" for n, w in state.items() if v[ids[n]] != w]
    got = list(v[ids["EQ_BAND"]:ids["EQ_BAND"] + 10])
    if any(abs(p - q) > (1 if bands is LINE else 0) for p, q in zip(got, bands)):
        wrong.append(f"bands {got} not {bands}")
    if c[:3] != (page, mute["speaker"], mute["mic"]):
        wrong.append(f"page and mutes {c[:3]}")
    wrong += wrong_fun
    regs = (0x40 | (state["VOLUME"] + 57), 0x200 if mute["speaker"] else 0x10,
            0x6319 if state["SOFT_TREBLE"] else 0x6318)
    if (c[6] & 0x7F, c[7], c[8]) != regs:
        wrong.append(f"codec registers {[hex(x) for x in c[6:9]]}")
    good += not wrong
    if wrong:
        print(f"touch {i}: " + "; ".join(wrong))
print(f"touches: {good} of {len(expected)} right")
log = [actions[i] for i in get("media_log", "48B")[:get("media_count", "I")[0]]]
print("joystick and button:", "right" if log == expected_actions else f"WRONG, expected {expected_actions}", log)
