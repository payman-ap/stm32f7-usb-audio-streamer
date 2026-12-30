"""Shows where the processor spends its time, without stopping it: samples the program
counter (DWT_PCSR, Armv7-M Architecture Reference Manual) through ST-LINK.

Usage: python tools/profile.py release|selftest [samples]
"""
import bisect
import collections
import glob
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
CLI = r"C:\Program Files\STMicroelectronics\STM32Cube\STM32CubeProgrammer\bin\STM32_Programmer_CLI.exe"
NM = sorted(glob.glob(r"C:\ST\STM32CubeIDE\STM32CubeIDE\plugins\*gnu-tools-for-stm32*win32*"
                      r"\tools\bin\arm-none-eabi-nm.exe"))[-1]
samples = int(sys.argv[2]) if len(sys.argv) > 2 else 1200
code = sorted((int(p[0], 16) & ~1, p[-1]) for p in (l.split() for l in subprocess.run(
    [NM, str(ROOT / f"build/{sys.argv[1]}/usb_sound_card.elf")], capture_output=True, text=True,
    check=True).stdout.splitlines()) if p[-2] in "tTwW")
start = [a for a, _ in code]
hits = collections.Counter()
while sum(hits.values()) < samples:
    r = subprocess.run([CLI, "-c", "port=SWD", "mode=HOTPLUG"] + ["-r32", "0xE000101C", "4"] * 200,
                       capture_output=True, text=True)
    pcs = [int(l.split(":")[1], 16) for l in r.stdout.splitlines() if l.startswith("0xE000101C")]
    if not pcs:
        sys.exit(r.stdout)
    for pc in pcs:
        hits[code[bisect.bisect_right(start, pc) - 1][1] if pc != 0xFFFFFFFF else "asleep"] += 1
total = sum(hits.values())
for name, n in hits.most_common(28):
    print(f"{100 * n / total:5.1f} %  {name}")
