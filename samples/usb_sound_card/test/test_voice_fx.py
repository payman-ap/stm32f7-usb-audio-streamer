"""PC test of the voice effects that change the sound over time, and of whispering.
Usage: test_voice_fx.py <folder with speech.wav and host.dll>
"""
import ctypes
import sys
from pathlib import Path

import numpy as np
from scipy.io import wavfile
from scipy.signal import resample_poly

FS, HOP = 48000, 512
NORMAL, DEEP, HIGH, ROBOT, RADIO, WHISPER, ALIEN, MONSTER, CHOIR, CAVE, ANONYMOUS, PAD = range(12)
folder = Path(sys.argv[1])
dll = ctypes.CDLL(str(folder / "host.dll"))
ptr = lambda a: a.ctypes.data_as(ctypes.c_void_p)
ok = True


def check(name, passed, detail):
    global ok
    ok &= bool(passed)
    print(f"{'PASS' if passed else 'FAIL'}  voice {name}: {detail}")


def effect(e, x, init=True):
    y = np.asarray(x, "<f4")[: len(x) // HOP * HOP].copy()
    if init:
        dll.t_voice_init()
    for b in range(0, len(y), HOP):
        dll.t_voice(e, ptr(y[b:]))
    return y.astype(float)


def whole(e, x):
    """Through the complete microphone path, without noise reduction"""
    n = len(x) // HOP * HOP
    pcm = np.repeat(np.rint(x[:n] * 32767).astype("<i2")[:, None], 2, 1).copy(order="C")
    out, st = np.zeros(n, "<i2"), np.zeros(4, "<f4")
    dll.t_init()
    for b in range(0, n, HOP):
        dll.t_run(ptr(pcm[b:]), ptr(out[b:]), 0, e, ctypes.c_float(18), 0, ctypes.c_float(20), ptr(st))
    return out / 32768


def lines(y):
    """Spectrum of the last whole second, 1 Hz per bin"""
    return np.abs(np.fft.rfft(y[-FS:] * np.hanning(FS))) ** 2


t = np.arange(4 * FS) / FS
tone = lambda hz: 0.01 * np.sin(2 * np.pi * hz * t)

z = lines(effect(ALIEN, tone(1000)))
top = sorted(np.argsort(z)[-40:][[abs(np.argsort(z)[-40:] - f).argmin() for f in (930, 1070)]])
check("alien", list(top) == [930, 1070] and z[1000] < 1e-4 * z[930],
      f"1000 Hz became {top[0]} and {top[1]} Hz, {10 * np.log10(z[1000] / z[930] + 1e-12):.0f} dB left at 1000 Hz")

# 240 Hz: the two copies in the pitch change, 12.5 ms apart, are in phase
z = lines(effect(MONSTER, tone(240)))
f = np.arange(len(z))
peak = f[:400][np.argmax(z[:400])]
sides = 10 * np.log10(z[peak + 27 - 2: peak + 27 + 3].max() / z[peak])
check("monster", abs(peak - 144) <= 3 and sides > -25, f"240 Hz became {peak} Hz, growl 27 Hz beside it at {sides:.0f} dB")

z = lines(effect(CHOIR, tone(1000)))
near = z[960:1041].sum() / z.sum()
spread = np.sqrt((z[960:1041] * (f[960:1041] - 1000.0) ** 2).sum() / z[960:1041].sum())
check("choir", near > 0.99 and 3 < spread < 20, f"1000 Hz is spread by {spread:.1f} Hz, {100 * near:.1f} % within 40 Hz")

click = np.zeros(4 * FS)
click[100] = 0.1
y = effect(CAVE, click)
e = lambda a, b: 10 * np.log10(np.sum(y[int(a * FS):int(b * FS)] ** 2) + 1e-20)
at = 100 + np.argmax(np.abs(y[100 + 9000:100 + 14000])) + 9000 - 100
check("cave", abs(at - 11040) < 20 and e(0.1, 1) > e(0, 0.01) - 15 and e(3, 4) < e(0, 0.01) - 35,
      f"first long echo after {1000 * at / FS:.0f} ms, echoes {e(0.1, 1) - e(0, 0.01):.0f} dB, "
      f"after 3 s {e(3, 4) - e(0, 0.01):.0f} dB")
effect(CAVE, click[:HOP * 20])
mixed = effect(CHOIR, np.zeros(FS), init=False)
check("change", not np.any(mixed), "no sound of the previous effect is left after a change")

z = lines(effect(ANONYMOUS, tone(240)))
level = [10 * np.log10(z[f0 - 1:f0 + 2].max() / z[:400].max()) for f0 in (120, 168, 176)]
deep = lines(effect(DEEP, tone(240)))
alone = 10 * np.log10(deep[119:122].max() / deep[:400].max())
check("anonymous", min(level) > -15 and alone < -40,
      "240 Hz became 120, 168 and 176 Hz (" + ", ".join(f"{v:.0f}" for v in level) + f" dB); Deep has {alone:.0f} dB at 120 Hz")
y = effect(ANONYMOUS, np.r_[tone(240), np.zeros(5 * FS)])
check("anonymous, long pause", np.all(np.isfinite(y)) and np.abs(y[-FS:]).max() < 1e-6, "gets silent")

def on_pad(x, ratio, strength):
    dll.t_voice_init()
    dll.t_pad(ctypes.c_float(ratio), ctypes.c_float(strength))
    return effect(PAD, x, init=False)


f = np.arange(100, 4000, 80)
chord = sum(0.002 * np.sin(2 * np.pi * v * t + v) for v in f)
a, b = lines(chord), lines(on_pad(chord, 1, 0))
flat = 10 * np.log10(b[f] / a[f])
check("pad, centre", np.abs(flat).max() < 0.2, f"every frequency within {np.abs(flat).max():.2f} dB: not hollow")
for ratio in (0.5, 2.0):
    z = lines(on_pad(tone(480), ratio, 0))
    top = np.average(np.arange(100, 2000), weights=z[100:2000])
    check(f"pad, pitch {ratio}", abs(top / (480 * ratio) - 1) < 0.02, f"480 Hz became {top:.0f} Hz")
click = np.zeros(2 * FS)
click[4800:4848] = 0.1
y = np.abs(on_pad(click, 1, 1))
size = [y[4800 + 12000 * i: 4800 + 12000 * i + 2400].max() for i in range(4)]
check("pad, echo", np.allclose(np.array(size[1:]) / size[:-1], 0.6, atol=0.05), "repeats every 250 ms at 60 %")
# Moving the finger must not click
dll.t_voice_init()
y = []
for i in range(300):
    dll.t_pad(ctypes.c_float(2 ** np.sin(i / 9)), ctypes.c_float(np.sin(i / 13)))
    y.append(effect(PAD, 0.1 * np.sin(2 * np.pi * 200 * (np.arange(HOP) + i * HOP) / FS), init=False))
y = np.concatenate(y)[4800:]
jump = np.abs(np.diff(y)).max()
check("pad, moving", np.isfinite(y).all() and jump < 0.02, f"largest step {jump:.4f}, a sine of 200 Hz has 0.0026")

rate, s = wavfile.read(folder / "speech.wav")
s = resample_poly(s.astype(float) / 32768, FS // np.gcd(FS, rate), rate // np.gcd(FS, rate))
s *= 0.01 / np.sqrt(np.mean(s**2))


def frames(v, size=2048):
    m = len(v) // size
    return v[: m * size].reshape(m, size)


def periodic(v):
    """Median over the loud frames of the highest autocorrelation between 70 and 400 Hz"""
    a = frames(v)
    a = a[np.mean(a**2, 1) > 0.3 * np.mean(a**2)] * np.hanning(2048)
    use = slice(0, FS // 70)
    r = np.fft.irfft(np.abs(np.fft.rfft(a, 4096)) ** 2)[:, use]
    w = np.fft.irfft(np.abs(np.fft.rfft(np.hanning(2048), 4096)) ** 2)[use]
    r = r / r[:, :1] / (w / w[0])
    return np.median(r[:, FS // 400: FS // 70].max(1))


def bands(v):
    q = np.abs(np.fft.rfft(frames(v) * np.hanning(2048))) ** 2
    edge = np.unique(np.geomspace(25, 340, 13).astype(int))
    return np.log10(np.stack([q[:, a:b].sum(1) for a, b in zip(edge[:-1], edge[1:])], 1) + 1e-6)


normal, y = whole(NORMAL, s), whole(WHISPER, s)
a, b = bands(normal), bands(y)
loud = a.mean(1) > np.median(a.mean(1))
match = np.mean([np.corrcoef(a[loud, i], b[loud, i])[0, 1] for i in range(a.shape[1])])
check("whisper", periodic(y) < 0.6 * periodic(normal) and match > 0.7,
      f"pitch strength {periodic(normal):.2f} became {periodic(y):.2f}, vowels similar by {match:.2f}")

# Speech through every effect: level and limits
base = np.sqrt(np.mean(normal**2))
for name, e in (("deep", DEEP), ("high", HIGH), ("robot", ROBOT), ("radio", RADIO), ("whisper", WHISPER), ("alien", ALIEN),
                ("monster", MONSTER), ("choir", CHOIR), ("cave", CAVE), ("anonymous", ANONYMOUS)):
    y = whole(e, s)
    level = 20 * np.log10(np.sqrt(np.mean(y**2)) / base)
    check(f"{name}, speech", np.all(np.isfinite(y)) and abs(level) < 16, f"level {level:+.0f} dB before the level control")
sys.exit(0 if ok else 1)
