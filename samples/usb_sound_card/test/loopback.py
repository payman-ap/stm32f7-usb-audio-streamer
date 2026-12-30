"""Digital loopback test for the self-test build, which sends the left channel that it
plays back as its microphone. The recording must be an exact copy, sample for sample.

Usage: python test/loopback.py <folder with exclusive.exe> [seconds]
"""
import subprocess
import sys
from pathlib import Path

import numpy as np

FS = 48000
folder = Path(sys.argv[1])
seconds = int(sys.argv[2]) if len(sys.argv) > 2 else 20
rng = np.random.default_rng(3)
play = rng.integers(-2000, 2001, (seconds * FS, 2), dtype="<i2")  # white noise, -29 dBFS
play.tofile(folder / "play.raw")
r = subprocess.run([str(folder / "exclusive.exe"), str(folder / "play.raw"),
                    str(folder / "rec.raw")], capture_output=True, text=True)
print(r.stdout.strip())
if r.returncode:
    sys.exit(2)
x, y = play[:, 0].astype(int), np.fromfile(folder / "rec.raw", "<i2").astype(int)
m = 2**17
c = np.fft.irfft(np.fft.rfft(y[:m], 2 * m) * np.conj(np.fft.rfft(x[:FS], 2 * m)))
start = int(np.argmax(c[:m]))
n = min(len(x), len(y) - start)
wrong = np.flatnonzero(x[:n] != y[start:start + n])
print(f"compared {n} samples ({n / FS:.1f} s), offset {1000 * start / FS:.1f} ms, "
      f"different: {len(wrong)}" + (f", first at {wrong[0] / FS:.3f} s" if len(wrong) else ""))
sys.exit(1 if len(wrong) or n < 0.9 * len(x) else 0)
