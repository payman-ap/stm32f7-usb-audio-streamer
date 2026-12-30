"""Makes the sounds of the soundboard, 4 bits per sample (IMA ADPCM), 12 or 16 kHz, mono.

Usage: python tools/make_sounds.py

Src/sounds.c        three sounds calculated here, free to use
Inc/sounds_local.h  your own recordings from the folder sounds/ (mp3, m4a, wav), if there are
                    any. Git ignores both. The file name is the label of the button; a number
                    in front sets the order: "1 Cheering.mp3".
"""
import re
import subprocess
import sys
import tempfile
from pathlib import Path

import numpy as np
from scipy.io import wavfile
from scipy.signal import butter, resample_poly, sosfilt

ROOT = Path(__file__).resolve().parent.parent
FS = 48000
MAX_SECONDS = 5.0
MAX_SOUNDS = 8  # as in soundboard.h
rng = np.random.default_rng(1)

STEPS = [7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73,
         80, 88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494,
         544, 598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499,
         2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487,
         12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767]
CHANGE = [-1, -1, -1, -1, 2, 4, 6, 8]


def encode(x):
    """int16 samples to bytes, the first sample in the low half. Also returns the decoded sound."""
    value = index = 0
    codes, decoded = [], []
    for s in x.tolist():
        step = STEPS[index]
        d = s - value
        code = 8 if d < 0 else 0
        d = abs(d)
        change = step >> 3
        for bit, part in ((4, step), (2, step >> 1), (1, step >> 2)):
            if d >= part:
                code |= bit
                d -= part
                change += part
        value = max(-32768, min(32767, value - change if code & 8 else value + change))
        index = max(0, min(88, index + CHANGE[code & 7]))
        codes.append(code)
        decoded.append(value)
    codes += [0] * (len(codes) % 2)
    c = np.array(codes, np.uint8)
    return c[::2] | c[1::2] << 4, np.array(decoded)


def prepare(x):
    """Trims silence, evens the level and lowers the sampling rate. x: mono at 48 kHz."""
    n = FS // 50
    level = np.sqrt(np.mean(x[: len(x) // n * n].reshape(-1, n) ** 2, 1))
    loud = np.flatnonzero(level > 0.02 * level.max())  # -34 dB
    x = x[loud[0] * n: (loud[-1] + 1) * n][: int(MAX_SECONDS * FS)].copy()
    fade = np.linspace(1, 0, FS // 10)
    x[: 96] *= np.linspace(0, 1, 96)
    x[-len(fade):] *= fade
    power = np.abs(np.fft.rfft(x)) ** 2
    edge = np.searchsorted(np.cumsum(power) / power.sum(), 0.99) * FS / len(x)
    factor = 4 if edge < 5000 else 3
    x = resample_poly(x, 1, factor)
    level = np.sqrt(np.mean(x[: len(x) // 200 * 200].reshape(-1, 200) ** 2, 1))
    gain = min(10 ** (-17 / 20) / np.sqrt(np.mean(level[level > 0.3 * level.max()] ** 2)),
               0.8 / np.abs(x).max())
    return factor, np.rint(x * gain * 32767).astype(int)


# ---- Own sounds ----

def at(out, start, x):
    i = int(start * FS)
    n = min(len(x), len(out) - i)
    out[i: i + n] += x[:n]


def drum(hz, decay, seconds=0.4):
    t = np.arange(int(seconds * FS)) / FS
    sweep = 2 * np.pi * hz * (t + 0.5 * 0.03 * (1 - np.exp(-t / 0.03)))
    return np.sin(sweep) * np.exp(-t / decay)


def noise(low, high, decay, seconds):
    t = np.arange(int(seconds * FS)) / FS
    x = sosfilt(butter(2, [low, high], "bandpass", fs=FS, output="sos"), rng.standard_normal(len(t)))
    return x * np.exp(-t / decay)


def cymbal(decay, seconds):
    t = np.arange(int(seconds * FS)) / FS
    x = sum(np.sign(np.sin(2 * np.pi * f * t)) for f in (2113, 2871, 3319, 4177, 5381, 6143))
    x = sosfilt(butter(4, 2500, "highpass", fs=FS, output="sos"), x) * np.exp(-t / decay)
    return 0.12 * x + noise(3000, 7800, decay, seconds)


def ba_dum_tss():
    out = np.zeros(int(1.5 * FS))
    at(out, 0.00, 0.8 * drum(190, 0.07, 0.3) + 0.5 * noise(900, 7000, 0.04, 0.3))
    at(out, 0.17, 1.0 * drum(120, 0.09, 0.3) + 0.3 * noise(600, 5000, 0.03, 0.3))
    at(out, 0.45, 0.9 * drum(65, 0.10, 1.05) + 0.6 * cymbal(0.28, 1.05))
    return out


def drum_roll():
    out = np.zeros(int(2.5 * FS))
    t, left = 0.0, 0
    while t < 1.65:
        size = (0.12 + 0.6 * (t / 1.65) ** 1.5) * (1.0 if left else 0.85) * rng.uniform(0.85, 1.1)
        at(out, t, size * (0.35 * drum(185, 0.05, 0.2) + 0.8 * noise(700, 7000, 0.035, 0.2)))
        t += rng.uniform(0.031, 0.037)
        left ^= 1
    at(out, 1.72, 0.9 * drum(65, 0.12, 0.78) + 0.8 * cymbal(0.25, 0.78))
    return out


def crickets():
    out = np.zeros(int(2.2 * FS))
    t = np.arange(int(0.017 * FS)) / FS
    for hz, start, every, size in ((4150, 0.05, 0.52, 1.0), (4480, 0.29, 0.61, 0.45)):
        while start < 2.05:
            for pulse in range(4):
                at(out, start + 0.026 * pulse,
                   size * (0.6 + 0.13 * pulse) * np.sin(2 * np.pi * hz * t) * np.sin(np.pi * t / t[-1]) ** 2)
            start += every
    return out


# ---- Files ----

def decode(path, folder):
    subprocess.run(["powershell", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File",
                    str(ROOT / "tools/decode_audio.ps1"), str(path), str(folder), "out.wav"],
                   check=True, stdout=subprocess.DEVNULL)
    fs, x = wavfile.read(Path(folder) / "out.wav")
    x = x.astype(float) / 32768
    x = x.mean(1) if x.ndim == 2 else x
    return x if fs == FS else resample_poly(x, FS, fs)


def c_code(name, x):
    factor, pcm = prepare(x)
    data, decoded = encode(pcm)
    snr = 10 * np.log10(np.mean(pcm ** 2.0) / np.mean((pcm - decoded) ** 2.0))
    symbol = "pcm_" + re.sub(r"\W+", "_", name.lower())
    print(f"{name:12s} {len(pcm) * factor / FS:.2f} s, {FS // factor} Hz, {len(data) / 1024:.1f} KB, "
          f"coding noise {snr:.0f} dB below the sound")
    rows = "\n".join("  " + "".join(f"{b}," for b in data[i: i + 32]) for i in range(0, len(data), 32))
    return (f"static const uint8_t {symbol}[] = {{\n{rows}\n}};\n",
            f'{{"{name}", {symbol}, {len(pcm)}U, {factor}U}}', len(data))


def main():
    own = [c_code(n, f()) for n, f in (("Ba-dum-tss", ba_dum_tss), ("Drum roll", drum_roll),
                                       ("Crickets", crickets))]
    (ROOT / "Src/sounds.c").write_text(
        "/* Made by tools/make_sounds.py: do not edit. IMA ADPCM. */\n#include \"soundboard.h\"\n\n"
        "#if defined(__has_include) && !defined(NO_LOCAL_SOUNDS)\n#if __has_include(\"sounds_local.h\")\n"
        "#include \"sounds_local.h\"\n#endif\n#endif\n\n" + "\n".join(c for c, _, _ in own) +
        "\nconst sound_t sounds[] = {\n#ifdef LOCAL_SOUNDS\n  LOCAL_SOUNDS,\n#endif\n" +
        "".join(f"  {e},\n" for _, e, _ in own) +
        "};\nconst uint32_t sound_count = sizeof sounds / sizeof sounds[0];\n", newline="\n")

    files = sorted(p for p in (ROOT / "sounds").glob("*") if p.suffix.lower() in (".mp3", ".m4a", ".wav"))
    if len(files) > MAX_SOUNDS - len(own):
        sys.exit(f"At most {MAX_SOUNDS - len(own)} files in sounds/")
    local = []
    with tempfile.TemporaryDirectory() as folder:
        for p in files:
            local.append(c_code(re.sub(r"^\d+\s*", "", p.stem), decode(p, folder)))
    header = ROOT / "Inc/sounds_local.h"
    if local:
        header.write_text("/* Made by tools/make_sounds.py from the folder sounds/. Not in Git. */\n" +
                          "\n".join(c for c, _, _ in local) + "\n#define LOCAL_SOUNDS \\\n  " +
                          ", \\\n  ".join(e for _, e, _ in local) + "\n", newline="\n")
    elif header.exists():
        header.unlink()
    print(f"{(sum(b for *_, b in own + local)) / 1024:.0f} KB in total")


if __name__ == "__main__":
    main()
