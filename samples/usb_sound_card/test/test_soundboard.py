"""PC test of the soundboard: decoding, both outputs, stopping and changing.
Usage: test_soundboard.py <folder with sound.dll>
"""
import ctypes
import sys
from pathlib import Path

import numpy as np
from scipy.signal import butter, resample_poly, sosfiltfilt

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "tools"))
import make_sounds as make

dll = ctypes.CDLL(str(Path(sys.argv[1]) / "sound.dll"))
ptr = lambda a: a.ctypes.data_as(ctypes.c_void_p)
PHONES, USB = 0, 1
ok = True


def check(name, passed, detail):
    global ok
    ok &= bool(passed)
    print(f"{'PASS' if passed else 'FAIL'}  sound {name}: {detail}")


def playing():
    p = ctypes.c_float()
    return dll.t_playing(ctypes.byref(p)), p.value


def run(output, seconds, block):
    x = np.zeros(int(seconds * 48000) // block * block, "<f4")
    for i in range(0, len(x), block):
        dll.t_add(output, ptr(x[i:]), block)
    return x.astype(float)


info = {}
for i in range(dll.t_count()):
    name, n, f = ctypes.create_string_buffer(32), ctypes.c_int(), ctypes.c_int()
    dll.t_info(i, name, ctypes.byref(n), ctypes.byref(f))
    info[name.value.decode()] = (i, n.value, f.value)

# Against the Python decoder and SciPy's interpolation, up to 70 % of the stored bandwidth.
# Above that, the short filter on the board rolls off earlier.
make.rng = np.random.default_rng(1)
for name, sound in (("Ba-dum-tss", make.ba_dum_tss), ("Drum roll", make.drum_roll), ("Crickets", make.crickets)):
    i, n, f = info[name]
    factor, pcm = make.prepare(sound())
    decoded = make.encode(pcm)[1] / 32768
    ref = resample_poly(decoded, factor, 1)
    dll.t_init()
    dll.t_play(i)
    y = run(USB, len(ref) / 48000 + 0.1, 512)
    first = 512 + 6 * factor  # the block of the change, and the filter
    low = butter(8, 0.7 / factor, output="sos")
    part = sosfiltfilt(low, ref)
    y_part = sosfiltfilt(low, y)
    best = min((np.sqrt(np.mean((y_part[first + d: first + d + len(ref) - 200] - part[:-200]) ** 2)), d)
               for d in range(-20, 21))
    db = 20 * np.log10(best[0] / np.sqrt(np.mean(part ** 2)))
    power = np.abs(np.fft.rfft(y)) ** 2
    above = 10 * np.log10(power[int(len(power) * 1.25 / factor):].sum() / power.sum())
    check(name, (n, f) == (len(pcm), factor) and db < -30 and above < -35,
          f"difference to SciPy {db:.0f} dB, unwanted sound above the band {above:.0f} dB")

for name, (i, n, f) in info.items():
    dll.t_init()
    dll.t_play(i)
    a, b = run(PHONES, 6, 96), run(USB, 6, 512)
    m = min(len(a) - 96, len(b) - 512)
    peak = np.abs(a).max()
    loud = 20 * np.log10(np.sqrt(np.mean(a[np.abs(a) > 0.02] ** 2)))
    check(f"{name}, both outputs", np.array_equal(a[96: 96 + m], b[512: 512 + m]) and peak < 1.0
          and playing()[0] == -1, f"equal, peak {peak:.2f}, level {loud:.0f} dB, ends by itself")

dll.t_init()
dll.t_play(0)
x = run(PHONES, 0.5, 96)
now, progress = playing()
seconds = list(info.values())[0][1] * list(info.values())[0][2] / 48000
check("progress", now == 0 and abs(progress - 0.5 / seconds) < 0.01, f"{100 * progress:.0f} % after 0.5 s")
dll.t_play(-1)
y = run(PHONES, 0.1, 96)
step = np.abs(np.diff(np.r_[x[-1], y[:97]])).max()
check("stop", playing()[0] == -1 and not y[96:].any() and step < 2 * np.abs(np.diff(x)).max(),
      f"silent after 2 ms, largest step {step:.3f}, while playing {np.abs(np.diff(x)).max():.3f}")
dll.t_play(0)
run(PHONES, 0.2, 96)
dll.t_play(1)
dll.t_play(2)
run(PHONES, 0.2, 96)
check("quick changes", playing()[0] == 2, "the last one plays")
sys.exit(not ok)
