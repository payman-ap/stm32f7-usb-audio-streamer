"""PC test of the microphone enhancement: synthetic speech, known delay, known noise.

Run test/run.ps1, which makes the speech file and the DLL first.
Usage: test_mic_enhance.py <folder with speech.wav and host.dll> <delays | methods>
"""
import ctypes
import sys
from pathlib import Path

import numpy as np
from scipy.io import wavfile
from scipy.signal import butter, lfilter, resample_poly
from scipy.special import exp1

FS, HOP, DELAY = 48000, 512, 512  # DELAY excludes the time to collect a block
folder, part = Path(sys.argv[1]), sys.argv[2]
dll = ctypes.CDLL(str(folder / "host.dll"))
dll.t_expint.restype = ctypes.c_float
dll.t_expint.argtypes = [ctypes.c_float]
rng = np.random.default_rng(1)


def db(x):
    return 10 * np.log10(np.mean(np.square(x)) + 1e-20)


def fractional_delay(x, d):
    f = np.fft.rfftfreq(len(x))
    return np.fft.irfft(np.fft.rfft(x) * np.exp(-2j * np.pi * f * d), len(x))


OFF, BEAM, SUBTRACT, WIENER, CLEAR, FOCUS = range(6)
NORMAL, DEEP, HIGH, ROBOT, RADIO = range(5)


def run(x1, x2, method=CLEAR, effect=NORMAL, auto=True):
    n = len(x1) // HOP * HOP
    pcm = np.rint(np.clip(np.stack([x1[:n], x2[:n]], 1), -1, 1) * 32767).astype("<i2")
    out, stats = np.zeros(n, "<i2"), np.zeros((n // HOP, 4), "<f4")
    dll.t_init()
    for b in range(n // HOP):
        i = np.ascontiguousarray(pcm[b * HOP:(b + 1) * HOP])
        dll.t_run(i.ctypes.data_as(ctypes.c_void_p),
                  out[b * HOP:].ctypes.data_as(ctypes.c_void_p), method, effect,
                  ctypes.c_float(18), int(auto), ctypes.c_float(20),
                  stats[b].ctypes.data_as(ctypes.c_void_p))
    return out / 32768, stats


def segments_db(x, mask):
    return db(x[mask[:len(x)]])


rate, s = wavfile.read(folder / "speech.wav")
s = resample_poly(s.astype(float) / 32768, FS // np.gcd(FS, rate), rate // np.gcd(FS, rate))
s = np.concatenate([np.zeros(FS), s, np.zeros(FS)])
frame = np.sqrt(np.convolve(s**2, np.ones(1024) / 1024, "same"))
active = frame > 0.05 * frame.max()
silent = np.convolve(frame > 0.002 * frame.max(), np.ones(4096), "same") < 0.5
silent[: FS // 2] = False
s *= 10 ** (-40 / 20) / np.sqrt(np.mean(s[active] ** 2))  # speech as the board records it

ok = True


def check(name, passed, detail):
    global ok
    ok &= bool(passed)
    print(f"{'PASS' if passed else 'FAIL'}  {name}: {detail}")


x = np.geomspace(1e-5, 20, 50)
e = max(abs(dll.t_expint(float(v)) / exp1(np.float32(v)) - 1) for v in x)
check("exponential integral against SciPy", e < 1e-3, f"largest relative error {e:.1e}")

for f in (dll.t_exp, dll.t_log):
    f.restype, f.argtypes = ctypes.c_float, [ctypes.c_float]
x = np.linspace(-87, 88, 20001).astype("<f4")
e = max(abs(dll.t_exp(float(v)) / np.exp(float(v)) - 1) for v in x)
check("fast exp against NumPy", e < 4e-6, f"largest relative error {e:.1e}")
x = np.concatenate([np.geomspace(1e-37, 1e37, 20001), np.linspace(0.5, 2, 20001)]).astype("<f4")
e = max(abs(dll.t_log(float(v)) - np.log(float(v))) / max(1, abs(np.log(float(v)))) for v in x)
check("fast log against NumPy", e < 3e-7, f"largest error {e:.1e}")

# No processing: SciPy's high-pass, then a delay and 20 dB of gain
# The code drops the Nyquist bin, so the test signal stops at 20 kHz
spectrum = np.fft.rfft(0.01 * rng.standard_normal((2, FS)))
spectrum[:, 20000:] = 0
noise = np.fft.irfft(spectrum, FS)
y, _ = run(*noise, OFF, auto=False)
ref = 10 * lfilter(*butter(2, 100, "high", fs=FS), noise.mean(0))[: len(y) - DELAY]
err = np.max(np.abs(y[DELAY + 8192:] - ref[8192:])) / np.max(np.abs(ref))
# Looser than 1e-3: single-precision rounding in the 100 Hz filter leaves about 2e-3,
# below 50 Hz and about 96 dB under full scale, far below the microphones' own noise
check("bypass against SciPy filter, delay 512", err < 5e-3, f"largest relative error {err:.1e}")

for true_delay in (0.0, 3.3, -6.7) if part == "delays" else ():
    for snr in (20, 10, 5):
        level = 10 ** ((-40 - snr) / 20)
        # Pink-like room noise, different at each microphone, plus the speech
        def pink():
            f = np.fft.rfftfreq(len(s), 1 / FS)
            n = np.fft.irfft(np.fft.rfft(rng.standard_normal(len(s))) /
                             np.sqrt(np.maximum(f, 50)), len(s))
            return n / n.std() * level
        n1, n2 = pink(), pink()
        x1, x2 = s + n1, fractional_delay(s, true_delay) + n2
        y, st = run(x1, x2)
        plain, _ = run(x1, x2, OFF, auto=False)
        late = np.zeros(len(s), bool)
        late[2 * FS:] = True
        a = np.roll(active, DELAY) & late
        q = np.roll(silent, DELAY) & late
        before = segments_db(plain, a) - segments_db(plain, q)
        after = segments_db(y, a) - segments_db(y, q)
        d = np.median(st[len(st) // 2:, 0])
        # Shape of the speech: correlation of the clean and enhanced 1/3-octave envelopes
        def env(v):
            m = len(v) // 1024
            p = np.abs(np.fft.rfft(v[: m * 1024].reshape(m, 1024) * np.hanning(1024))) ** 2
            e_ = np.unique(np.geomspace(5, 170, 16).astype(int))
            return np.log10(np.stack([p[:, i:j].sum(1) for i, j in zip(e_[:-1], e_[1:])], 1) + 1e-9)
        clean = np.roll(s, DELAY)[: len(y)]
        m = np.roll(active, DELAY)[: len(y) // 1024 * 1024 : 1024]
        cp = np.mean([np.corrcoef(env(clean)[m, j], env(plain)[m, j])[0, 1] for j in range(12)])
        ce = np.mean([np.corrcoef(env(clean)[m, j], env(y)[m, j])[0, 1] for j in range(12)])
        good = after - before > 6 and abs(d - true_delay) < 0.5 and ce > cp - 0.02
        check(f"delay {true_delay:+.1f}, SNR {snr:2d} dB", good,
              f"speech/noise {before:4.1f} -> {after:4.1f} dB, delay found {d:+.2f}, "
              f"envelope match {cp:.2f} -> {ce:.2f}, level {segments_db(y, a):.1f} dBFS, "
              f"gain {st[-1, 2]:.0f} dB, peak {np.abs(y).max():.2f}")

if part == "delays":
    sys.exit(0 if ok else 1)


# Every method, one case: speech at +2 samples with 10 dB of unrelated noise
def noise_like(level):
    f = np.fft.rfftfreq(len(s), 1 / FS)
    n = np.fft.irfft(np.fft.rfft(rng.standard_normal(len(s))) / np.sqrt(np.maximum(f, 50)), len(s))
    return n / n.std() * 10 ** (level / 20)


def contrast(v):
    late = np.arange(len(s)) > 2 * FS
    return (segments_db(v, np.roll(active, DELAY) & late) -
            segments_db(v, np.roll(silent, DELAY) & late))


x1, x2 = s + noise_like(-50), fractional_delay(s, 2.0) + noise_like(-50)
base = contrast(run(x1, x2, OFF, auto=False)[0])
for name, method, least in (("beam", BEAM, 0), ("subtract", SUBTRACT, 5),
                            ("wiener", WIENER, 5), ("clear", CLEAR, 5), ("focus", FOCUS, 5)):
    y, _ = run(x1, x2, method, auto=False)
    c = contrast(y)
    check(f"method {name}", c - base >= least, f"speech/noise {base:.1f} -> {c:.1f} dB")

# Focus must weaken a second, 10 dB quieter person talking from the side more than Clear does
other = np.roll(s[::-1], 7000) * 10 ** (-10 / 20)
busy = np.convolve(np.abs(other), np.ones(2048) / 2048, "same")
busy = busy > 0.3 * busy.max()
x1, x2 = s + other + noise_like(-65), s + fractional_delay(other, 3.0) + noise_like(-65)
late = np.arange(len(s)) > 3 * FS
mine, theirs = np.roll(active, DELAY) & late, np.roll(silent & busy, DELAY) & late
c = []
for m in (OFF, CLEAR, FOCUS):
    y, st = run(x1, x2, m, auto=False)
    c.append(segments_db(y, mine) - segments_db(y, theirs))
check("focus against a second talker", c[2] > c[1] + 3,
      f"off {c[0]:.1f}, clear {c[1]:.1f}, focus {c[2]:.1f} dB, {theirs.sum() / FS:.1f} s used, "
      f"direction {np.median(st[300:, 0]):+.2f}")

# Voice effects on a steady 200 Hz tone
t = np.arange(4 * FS) / FS
tone = 0.01 * np.sin(2 * np.pi * 200 * t)
for name, effect, hz in (("deep", DEEP, 150), ("high", HIGH, 280)):
    y, _ = run(tone, tone, OFF, effect, auto=False)
    z = np.abs(np.fft.rfft(y[2 * FS:3 * FS] * np.hanning(FS)))
    f = np.arange(len(z))
    centre = (f * z**2).sum() / (z**2).sum()
    check(f"voice {name}", abs(centre / hz - 1) < 0.03, f"200 Hz became {centre:.1f} Hz")
y, _ = run(s, s, OFF, RADIO)
z = np.abs(np.fft.rfft(y)) ** 2
f = np.fft.rfftfreq(len(y), 1 / FS)
out = z[(f < 150) | (f > 6800)].sum() / z.sum()
check("voice radio", out < 0.01, f"{100 * out:.2f} % of the energy outside 150 to 6800 Hz")
y, _ = run(s, s, OFF, ROBOT)
v = y[np.roll(active, DELAY)[: len(y)]]
r = np.fft.irfft(np.abs(np.fft.rfft(v, 2 * len(v))) ** 2)
check("voice robot", r[HOP] / r[0] > 0.6, f"repeats every {HOP} samples, similarity {r[HOP] / r[0]:.2f}")

sys.exit(0 if ok else 1)
