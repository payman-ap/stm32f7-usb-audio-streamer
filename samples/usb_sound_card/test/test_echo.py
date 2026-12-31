"""PC test of the echo cancellation in simulated rooms.
Usage: test_echo.py <folder with speech.wav and host.dll> <learn | talk | call> [seed for the rooms]
"""
import ctypes
import sys
from pathlib import Path

import numpy as np
from scipy.io import wavfile
from scipy.signal import fftconvolve, resample_poly

FS, HOP = 48000, 512
OFF, BEAM, SUBTRACT, WIENER, CLEAR, FOCUS = range(6)
folder, part = Path(sys.argv[1]), sys.argv[2]
dll = ctypes.CDLL(str(folder / "host.dll"))
rng = np.random.default_rng(int(sys.argv[3]) if len(sys.argv) > 3 else 5)
ok = True


def check(name, passed, detail):
    global ok
    ok &= bool(passed)
    print(f"{'PASS' if passed else 'FAIL'}  echo, {name}: {detail}")


def db(x):
    return 10 * np.log10(np.mean(np.square(x)) + 1e-20)


rate, s = wavfile.read(folder / "speech.wav")
s = resample_poly(s.astype(float) / 32768, FS // np.gcd(FS, rate), rate // np.gcd(FS, rate))
T = 20 * FS
near_voice = np.resize(s, T)
far_voice = np.resize(np.roll(s, len(s) // 2), T)  # the other speaker at the same time
loud = lambda x, level: x * 10 ** (level / 20) / np.sqrt(np.mean(x[np.abs(x) > 0.01] ** 2))
far = loud(far_voice, -20)


def room(t60=0.3, direct=100, reverb_db=-6):
    """Loudspeaker to both microphones: direct sound, then fading reflections. The
    loudspeaker also colours the sound, mostly by losing the bass."""
    n = int(FS * t60)
    t = np.arange(n) / FS
    h = rng.standard_normal((2, n)) * 10 ** (-3 * t / t60)
    h[:, : direct + 40] = 0
    h *= 10 ** (reverb_db / 20) / np.sqrt((h**2).sum(1, keepdims=True))
    h[0, direct] = 1
    h[1, direct + 2] = 0.95
    bass = np.fft.irfft(1 / (1 + 150 / (1j * np.maximum(np.fft.rfftfreq(256, 1 / FS), 1))))
    return np.stack([np.convolve(v, np.roll(bass, 8) * np.hanning(256).clip(0) ** 0)[:n] for v in h])


def echo_of(x, h, level):
    y = np.stack([fftconvolve(x, v)[: len(x)] for v in h])
    return y * 10 ** (level / 20) / np.sqrt(np.mean(y[:, np.abs(x) > 0.01] ** 2))


def run(played, mics, echo=1, method=CLEAR, auto=0):
    n = len(played) // HOP * HOP
    noise = rng_noise[:, :n] * 10 ** (-72 / 20)
    pcm = np.rint(np.clip(mics[:, :n] + noise, -1, 1) * 32767).astype("<i2").T.copy(order="C")
    ref, out = played[:n].astype("<f4"), np.zeros(n, "<i2")
    stats = np.zeros((n // HOP, 2), "<f4")
    dll.t_init()
    dll.t_echo_init()
    p = lambda a: a.ctypes.data_as(ctypes.c_void_p)
    for b in range(n // HOP):
        i = b * HOP
        dll.t_echo_run(p(ref[i:]), p(pcm[i:]), p(out[i:]), echo, method, auto,
                       ctypes.c_float(20), p(stats[b]))
    return out / 32768, pcm / 32768, stats


rng_noise = rng.standard_normal((2, T))
near = loud(near_voice, -40)
near2 = np.stack([near, np.roll(near, 1)])
zero = np.zeros(T)
nothing = np.zeros((2, T))


def reduction(e, clean, a, b):
    """Echo before and after, in the microphone signal, between a and b seconds"""
    i = slice(int(a * FS), int(b * FS))
    return db(e[:, i]) - db(clean.T[:, i])


if part == "learn":
    # Nothing played: not one bit may change
    a, pa, _ = run(zero, near2)
    b, pb, _ = run(zero, near2, echo=0)
    check("nothing played", np.array_equal(a, b) and np.array_equal(pa, pb), "microphones unchanged")

    dll.t_atan2.restype = ctypes.c_float
    own = np.random.default_rng(6)
    p = own.standard_normal((20000, 2)) * 10 ** own.uniform(-6, 3, (20000, 1))
    p[:8] = [[0, 1], [1, 0], [0, -1], [-1, 0], [1, 1], [-1, -1], [1e-9, 1], [0, 0]]
    got = np.array([dll.t_atan2(ctypes.c_float(a), ctypes.c_float(b)) for a, b in p])
    err = np.abs(np.angle(np.exp(1j * (got - np.arctan2(p[:, 0], p[:, 1]))))).max()
    check("fast atan2 against NumPy", err < 2e-5, f"largest error {err:.1e}")

    # Echo alone, louder than a talker
    # The filter is 128 ms long. In the hard room, sound that arrives later is only
    # 60 * 128 / 600 = 13 dB weaker, which limits what the filter alone can reach.
    for name, h, least, least_total in (("small room", room(0.2), 20, 40), ("living room", room(0.35), 18, 40),
                                        ("hard room", room(0.6, 200, 0), 11, 30)):
        e = echo_of(far, h, -34)
        y, clean, st = run(far, e)
        raw, _, _ = run(far, e, echo=0, method=BEAM)
        r1, r2 = reduction(e, clean, 1, 2), reduction(e, clean, 8, 19)
        total = db(raw[8 * FS:19 * FS]) - db(y[8 * FS:19 * FS])
        check(name, r2 > least and total > least_total,
              f"filter {r1:.0f} dB after 1 s, {r2:.0f} dB later; with noise reduction {total:.0f} dB, "
              f"taken for speech {100 * np.mean(st[800:, 1] > 0.6):.0f} % of the time")

    # Loud amplifier close to the board: the echo is 12 dB stronger than what is played
    quiet = far * 10 ** (-26 / 20)
    e = echo_of(far, room(0.3, 20), -34)
    y, clean, st = run(quiet, e)
    r2 = reduction(e, clean, 8, 19)
    check("loud amplifier, close", r2 > 14, f"filter {reduction(e, clean, 1, 2):.0f} dB after 1 s, {r2:.0f} dB later")

    # Under full load, the board leaves out steps in some blocks
    e = echo_of(far, room(0.35), -34)
    y, clean, st = run(far, e, echo=2)
    r2 = reduction(e, clean, 8, 19)
    check("two of three blocks in a hurry", r2 > 18, f"filter {r2:.0f} dB later")

    # The loudspeaker is moved after 10 s
    e1, e2 = echo_of(far, room(0.3), -34), echo_of(far, room(0.3, 160), -34)
    e = np.where(np.arange(T) < 10 * FS, e1, e2)
    y, clean, st = run(far, e)
    r = [reduction(e, clean, *t) for t in ((8, 10), (10.2, 11), (13, 14), (17, 19))]
    raw, _, _ = run(far, e, echo=0, method=BEAM)
    total = db(raw[17 * FS:19 * FS]) - db(y[17 * FS:19 * FS])
    check("loudspeaker moved", r[3] > 12, f"filter {r[0]:.0f} dB before, then {r[1]:.0f}, {r[2]:.0f} and "
          f"{r[3]:.0f} dB; with noise reduction {total:.0f} dB at the end")
elif part == "call":
    # A call as the others hear it, with automatic level: the user talks for 5 s, then only the
    # other side. Their echo is compared with the user's own voice, in blocks of 0.1 s.
    WIN = FS // 10

    def loudness(v, a, b):
        return 10 * np.log10(np.mean(v[int(a * FS):int(b * FS)].reshape(-1, WIN) ** 2, 1) + 1e-12)

    def mean(q):
        return 10 * np.log10(np.mean(10 ** (q / 10)))

    t = np.arange(T)
    first = near2 * (t < 5 * FS)
    other = far * (t >= 5.5 * FS)
    own = loudness(run(zero, near2, auto=1)[0], 3, 20)
    own = mean(own[own > own.max() - 20])
    late = lambda x, ms: np.r_[np.zeros(48 * ms), x][:T]

    def small_loudspeaker(x, drive):
        u = x / np.abs(x).max() * drive
        return np.tanh(u + 0.15 * u * u)

    h = room(0.35)
    knob = echo_of(other, h, -40) * np.where(t < 12 * FS, 1, 4)
    moved = np.where(t < 12 * FS, echo_of(other, h, -34), echo_of(other, room(0.35, 160), -34))
    # Limits in dB for the first second and for the time after 4 s
    for name, e, start, most in (
            ("normal", echo_of(other, h, -34), 5.5, (-40, -38)),
            ("very loud", echo_of(other, h, -22), 5.5, (-28, -28)),
            ("loudspeaker distorts by 4 %", echo_of(small_loudspeaker(other, 1), h, -28), 5.5, (-30, -28)),
            ("loudspeaker 80 ms late", echo_of(late(other, 80), h, -34), 5.5, (-15, -32)),
            ("loudspeaker 200 ms late", echo_of(late(other, 200), h, -34), 5.5, (-12, -28)),
            ("loudspeaker 12 dB louder at 12 s", knob, 12, (-18, -32)),
            ("loudspeaker moved at 12 s", moved, 12, (-16, -30))):
        y, _, _ = run(other, first + e, auto=1)
        q = [mean(loudness(y, a, b)) - own for a, b in ((start, start + 1), (start + 4, 20))]
        check(f"call, {name}", q[0] < most[0] and q[1] < most[1],
              f"echo against own voice: {q[0]:.0f} dB in the first second, {q[1]:.0f} dB after 4 s")
else:
    # What the listener should hear of the near talker: the same without any echo
    want, _, _ = run(zero, near2)
    e_ = np.unique(np.geomspace(5, 170, 16).astype(int))

    def env(v):
        m = len(v) // 1024
        q = np.abs(np.fft.rfft(v[: m * 1024].reshape(m, 1024) * np.hanning(1024))) ** 2
        return np.log10(np.stack([q[:, i:j].sum(1) for i, j in zip(e_[:-1], e_[1:])], 1) + 1e-7)

    frame = np.sqrt(np.mean(want[: len(want) // 1024 * 1024].reshape(-1, 1024) ** 2, 1))
    talk = (frame > 0.1 * frame.max()) & (np.arange(len(frame)) > 5 * FS / 1024)
    match = lambda v: np.mean([np.corrcoef(env(want)[talk, j], env(v)[talk, j])[0, 1] for j in range(12)])
    level = lambda v: 20 * np.log10(np.sqrt(np.mean(v[: len(frame) * 1024].reshape(-1, 1024) ** 2, 1))[talk].mean()
                                    / frame[talk].mean())

    # Headphones: something plays, but no echo reaches the microphones
    y, clean, _ = run(far, near2)
    check("headphones", match(y) > 0.97 and abs(level(y)) < 1,
          f"own voice: level {level(y):+.1f} dB, similarity {match(y):.3f}")

    # Both talk at the same time
    for name, lev in (("quiet", -46), ("equal", -40), ("loud", -34)):
        e = echo_of(far, room(0.3), lev)
        y, clean, _ = run(far, near2 + e)
        off, _, _ = run(far, near2 + e, echo=0)
        # Echo filter alone: what is left besides the voice
        i = slice(6 * FS, len(clean))
        rest = clean.T[:, i] - near2[:, i]
        r = db(e[:, i]) - db(rest[:, : clean.shape[0] - 6 * FS])
        check(f"both talk, {name} echo", match(y) > match(off) + 0.02 and match(y) > 0.8 and level(y) > -3,
              f"own voice: level {level(y):+.1f} dB, similarity {match(off):.2f} -> {match(y):.2f}; "
              f"filter removes {r:.0f} dB of echo")

    # Stereo music, more difficult: only the mean of left and right is known
    t = np.arange(T) / FS
    music = sum(np.sin(2 * np.pi * f0 * t + ph) * (0.6 + 0.4 * np.sin(2 * np.pi * r * t))
                for f0, ph, r in zip((110, 220, 330, 554, 880, 1320, 2640), range(7), (1, 1.3, 2, 0.7, 1.1, 3, 2.3)))
    left, right = music + rng.standard_normal(T) * 0.5, music + rng.standard_normal(T) * 0.5
    left, right = 0.03 * left, 0.03 * right
    e = echo_of(left, room(0.3), -37) + echo_of(right, room(0.3), -37)
    y, clean, _ = run((left + right) / 2, e)
    raw, _, _ = run(zero, e, echo=0, method=BEAM)
    total = db(raw[8 * FS:]) - db(y[8 * FS:])
    check("stereo music", total > 10, f"filter {reduction(e, clean, 8, 19):.0f} dB, with noise reduction {total:.0f} dB")
sys.exit(0 if ok else 1)
