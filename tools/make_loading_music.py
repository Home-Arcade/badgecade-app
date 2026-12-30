#!/usr/bin/env python3
"""Make romfs/loading.wav: the app's loading-screen tune.

Our own little loop in the spirit of a console's "please wait" music: soft marimba
chords, a light bell tune on top and a tick. It loops with no seam (note tails wrap
round to the start). Written as 16 kHz mono 16-bit, then ffmpeg makes it IMA ADPCM,
which is what music.c reads.

    python3 tools/make_loading_music.py            # writes romfs/loading.wav
"""
import math
import os
import struct
import subprocess
import sys
import tempfile
import wave

RATE = 16000
BPM = 112
BEAT = 60 / BPM
BARS = 8
LENGTH = int(round(BARS * 4 * BEAT * RATE))  # one loop, in samples


def freq(note):
    return 440 * 2 ** ((note - 69) / 12)


buf = [0.0] * LENGTH


def add(start_beats, note, beats, volume, voice):
    start = int(round(start_beats * BEAT * RATE))
    f = freq(note)
    n = int((beats * BEAT + voice["tail"]) * RATE)
    for i in range(n):
        t = i / RATE
        attack = min(1.0, t / voice["attack"])
        env = attack * math.exp(-t * voice["decay"])
        s = 0.0
        for h, amp in voice["partials"]:
            s += amp * math.sin(2 * math.pi * f * h * t)
        buf[(start + i) % LENGTH] += volume * env * s  # wraps: the loop has no seam


MARIMBA = {"attack": 0.004, "decay": 6.0, "tail": 0.6, "partials": [(1, 1.0), (4, 0.18), (10, 0.04)]}
BELL = {"attack": 0.003, "decay": 3.2, "tail": 1.2, "partials": [(1, 1.0), (2.76, 0.25), (5.4, 0.08)]}
BASS = {"attack": 0.01, "decay": 2.5, "tail": 0.4, "partials": [(1, 1.0), (2, 0.3)]}

# chords (MIDI notes), one bar each: F maj7, E m7, D m7, G sus, F maj7, E m7, D m9, G7
CHORDS = [
    (53, [65, 69, 72, 76]), (52, [64, 67, 71, 74]), (50, [62, 65, 69, 72]), (55, [67, 72, 74, 79]),
    (53, [65, 69, 72, 76]), (52, [64, 67, 71, 74]), (50, [62, 65, 69, 76]), (55, [67, 71, 74, 77]),
]
for bar, (root, notes) in enumerate(CHORDS):
    b = bar * 4
    add(b, root - 12, 1.5, 0.30, BASS)
    add(b + 2, root - 12, 1.0, 0.22, BASS)
    # a bouncy arpeggio in eighths: up and back down
    order = [0, 1, 2, 3, 2, 1, 2, 3]
    for k, idx in enumerate(order):
        add(b + k * 0.5, notes[idx], 0.5, 0.13 if k % 2 == 0 else 0.10, MARIMBA)

# the bell tune: (beat, note, length)
TUNE = [
    (0, 81, 1), (1, 79, 0.5), (1.5, 76, 1.5), (3.5, 77, 0.5),
    (4, 79, 1), (5, 76, 0.5), (5.5, 74, 2.5),
    (8, 77, 1), (9, 76, 0.5), (9.5, 72, 1.5), (11, 74, 0.5), (11.5, 76, 0.5),
    (12, 74, 3), (15, 71, 1),
    (16, 81, 1), (17, 84, 0.5), (17.5, 81, 1.5), (19, 79, 1),
    (20, 79, 1), (21, 76, 0.5), (21.5, 79, 2.5),
    (24, 77, 1), (25, 76, 1), (26, 74, 1), (27, 72, 1),
    (28, 74, 2), (30, 77, 1), (31, 79, 1),
]
for beat, note, length in TUNE:
    add(beat, note, length, 0.16, BELL)

# a soft tick on the off-beats
for beat in range(BARS * 4):
    start = int(round((beat + 0.5) * BEAT * RATE))
    for i in range(int(0.03 * RATE)):
        t = i / RATE
        noise = math.sin(i * 12.9898) * 43758.5453
        noise = (noise - math.floor(noise)) * 2 - 1
        buf[(start + i) % LENGTH] += 0.035 * math.exp(-t * 160) * noise

peak = max(abs(x) for x in buf)
scale = 0.85 / peak
pcm = struct.pack("<%dh" % LENGTH, *(int(max(-1, min(1, x * scale)) * 32767) for x in buf))

here = os.path.dirname(os.path.abspath(__file__))
out = sys.argv[1] if len(sys.argv) > 1 else os.path.join(here, "..", "romfs", "loading.wav")
with tempfile.TemporaryDirectory() as tmp:
    raw = os.path.join(tmp, "loading-pcm.wav")
    with wave.open(raw, "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(RATE)
        w.writeframes(pcm)
    subprocess.run(["ffmpeg", "-loglevel", "error", "-y", "-i", raw, "-c:a", "adpcm_ima_wav", "-ar", str(RATE),
                    "-ac", "1", "-map_metadata", "-1", out], check=True)
print(f"{out}: {LENGTH} samples, {LENGTH / RATE:.1f} s loop")
