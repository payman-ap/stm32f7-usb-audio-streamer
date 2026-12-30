"""PC test of the playback effects against SciPy. Usage: test_play_fx.py <folder with play.dll>"""
import ctypes as C
import sys
from pathlib import Path

import numpy as np
from scipy.signal import freqz, lfilter

FS = 48000
BANDS = 31.25 * 2.0 ** np.arange(10)
dll = C.CDLL(str(Path(sys.argv[1]) / "play.dll"))
dll.p_response.restype = C.c_float
rng = np.random.default_rng(2)
ok = True


def check(name, passed, detail):
    global ok
    ok &= bool(passed)
    print(f"{'PASS' if passed else 'FAIL'}  {name}: {detail}")


def ptr(a):
    return a.ctypes.data_as(C.c_void_p)


def config(eq=(0,) * 10, pre=0.0, width=1.0, cross=0.0, reverb=0.0, night=0, mode=0):
    e = np.array(eq, "<f4")
    dll.p_config(ptr(e), C.c_float(pre), C.c_float(width), C.c_float(cross),
                 C.c_float(reverb), night, mode)


def run(x, blocks=(96,), duck=0):
    x = np.ascontiguousarray(x, "<i2")
    y = np.zeros_like(x)
    i = k = 0
    while i < len(x):
        n = min(blocks[k % len(blocks)], len(x) - i)
        dll.p_run(ptr(x[i:]), ptr(y[i:]), n, duck)
        i, k = i + n, k + 1
    return y


def noise(seconds, rms):
    return np.rint(np.clip(rng.standard_normal((int(seconds * FS), 2)) * rms, -1, 1) * 32767)


def biquads(eq):
    """Peaking filters from the RBJ Audio EQ Cookbook, Q = sqrt(2)"""
    for f0, g in zip(BANDS, eq):
        w, a = 2 * np.pi * f0 / FS, 10 ** (g / 40)
        al = np.sin(w) / (2 * np.sqrt(2))
        yield ([1 + al * a, -2 * np.cos(w), 1 - al * a], [1 + al / a, -2 * np.cos(w), 1 - al / a])


def level(v):
    return 20 * np.log10(np.abs(v).max() / 32768)


dll.p_init()
x = noise(1, 0.3)
x[:4] = [[32767, -32768], [-32768, 32767], [32767, 32767], [0, 1]]
y = run(x)
# -32768 is the one value the limiter changes, to -32767
check("neutral settings", np.abs(y - x).max() <= 1, f"{np.count_nonzero(y != x)} samples differ")
config(mode=2)
check("swap", np.abs(run(x) - x[:, ::-1]).max() <= 1, "left and right exchanged")
config(mode=1)
y = run(x)
check("mono", np.array_equal(y[:, 0], y[:, 1]) and np.abs(y[:, 0] - x.mean(1)).max() <= 1, "both equal")

eq = [6, 4, -3, 0, 5, -8, 2, 12, -12, 3]
dll.p_init()
config(eq, pre=-9)
x = noise(4, 0.02)
y = run(x)
ref = x * 10 ** (-9 / 20)
f = np.geomspace(20, 20000, 200)
h = np.zeros(len(f))
for b, a in biquads(eq):
    ref = lfilter(b, a, ref, axis=0)
    h += 20 * np.log10(np.abs(freqz(b, a, f, fs=FS)[1]))
e = np.abs(y - ref)[2 * FS:].max()
check("equaliser against SciPy", e < 1.0, f"largest difference {e:.2f} steps of 16 bit")
g = np.array(eq, "<f4")
e = max(abs(dll.p_response(ptr(g), C.c_float(v)) - w) for v, w in zip(f, h))
check("drawn curve against SciPy", e < 0.01, f"largest difference {e:.4f} dB")

dll.p_init()
config([12] * 10)
y = run(noise(2, 0.3))
check("limiter", np.abs(y.astype(int)).max() <= 32767 and level(y) > -0.1, f"peak {level(y):.2f} dBFS")

dll.p_init()
config(width=0.0)
y = run(noise(1, 0.1))[FS // 2:]
check("width 0", np.abs(y[:, 0].astype(int) - y[:, 1]).max() <= 1, "mono")
config(width=2.0)
x = noise(1, 0.1)
y = run(x)[FS // 2:]
r = (y[:, 0].astype(float) - y[:, 1]).std() / (x[FS // 2:, 0] - x[FS // 2:, 1]).std()
check("width 2", abs(r - 2) < 0.02, f"difference signal times {r:.3f}")

dll.p_init()
config(cross=1.0)
t = np.arange(FS) / FS
for hz, low, high in ((60, -7.5, -5), (8000, -45, -22)):
    x = np.zeros((FS, 2))
    x[:, 0] = 8000 * np.sin(2 * np.pi * hz * t)
    y = run(x)[FS // 2:]
    d = level(y[:, 1]) - level(x[:, 0])
    check(f"crossfeed {hz} Hz", low < d < high, f"other ear {d:.1f} dB")

dll.p_init()
config(reverb=1.0)
run(np.zeros((FS, 2)))
x = noise(5, 0.2)
x[2 * FS:] = 0
y = run(x).astype(float) / 32768
rms = lambda a, b: 20 * np.log10(y[int(a * FS):int(b * FS)].std() + 1e-9)
drop = rms(2.1, 2.2) - rms(2.6, 2.7)
check("reverb tail", 60 * 0.5 / drop > 0.8 and 60 * 0.5 / drop < 4,
      f"-60 dB after about {60 * 0.5 / drop:.1f} s; direct {rms(1, 2):.0f}, tail {rms(2.1, 2.2):.0f} dBFS")
config()
run(np.zeros((FS, 2)))
x = noise(1, 0.1)
check("exact again after reverb off", np.array_equal(run(x), x), "output equals input")

config(night=1)
t = np.arange(2 * FS) / FS
for dbfs, want in ((-40, -31), (-10, -14.3)):
    x = np.repeat((32767 * 10 ** (dbfs / 20) * np.sin(2 * np.pi * 1000 * t))[:, None], 2, 1)
    y = run(np.rint(x))[FS:]
    check(f"night mode at {dbfs} dBFS", abs(level(y) - want) < 1, f"became {level(y):.1f}, expected {want}")

config()
run(np.zeros((FS, 2)))
y = run(np.rint(x), duck=1)[FS:]
check("lowered while talking", abs(level(y) - level(x) + 15) < 0.2, f"{level(y) - level(x):.1f} dB")

out = []
x = noise(3, 0.1)
for blocks in ((96,), (1, 17, 96, 48, 5)):
    dll.p_init()
    config(eq, -9, 1.5, 0.5, 0.3)
    run(np.zeros((2 * FS, 2)))
    out.append(run(x, blocks).astype(int))
e = np.abs(out[0] - out[1]).max()
check("block size does not matter", e <= 1, f"largest difference {e} steps")
sys.exit(0 if ok else 1)
