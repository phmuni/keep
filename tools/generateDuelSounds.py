#!/usr/bin/env python3
"""Makes the sounds of the duel (examples/assets/games/duel/sounds): a swing, a hit, a blow on a shield, a guard
that breaks, a slam on the ground and a roar; and its music (examples/assets/games/duel/music): the boss's, in three
layers of eight bars at 90 beats a minute, and the piece of its defeat. Synthesized here, so they are original.
Standard library only; the music needs macOS's afconvert, to be written as FLAC.

  python3 tools/generateDuelSounds.py
"""
import array
import math
import os
import random
import subprocess
import tempfile
import wave

RATE = 44100
OUT = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "examples", "assets", "games", "duel", "sounds")


def noise(seconds, cutoff):
    """White noise through a one-pole low-pass whose cutoff (Hz) follows cutoff(share of the sound)."""
    count, low, out = int(seconds * RATE), 0.0, []
    for i in range(count):
        low += (random.uniform(-1, 1) - low) * min(1.0, 2 * math.pi * cutoff(i / count) / RATE)
        out.append(low)
    return out


def ring(seconds, partials, decay):
    """A struck piece of metal: partials (Hz, level), the higher ones dying sooner."""
    return [sum(level * math.sin(2 * math.pi * hz * i / RATE) * math.exp(-i / RATE * decay * (1 + hz / 3000))
                for hz, level in partials) for i in range(int(seconds * RATE))]


def shaped(samples, envelope):
    return [s * envelope(i / RATE) for i, s in enumerate(samples)]


def mix(*tracks):
    return [sum(t[i] for t in tracks if i < len(t)) for i in range(max(map(len, tracks)))]


def write(name, samples, level, rate=RATE, out=OUT):
    peak = max(map(abs, samples))
    data = array.array("h", (int(32767 * level * s / peak) for s in samples))
    with wave.open(os.path.join(out, name + ".wav"), "wb") as f:
        f.setnchannels(1)
        f.setsampwidth(2)
        f.setframerate(rate)
        f.writeframes(data.tobytes())


# --- The music: D minor, 90 beats a minute, eight bars that start over -----------------------------------------------

MUSIC = os.path.join(os.path.dirname(OUT), "music")
SLOW = 22050             # frames a second: nothing in it is high
BEAT = SLOW * 60 // 90   # whole, so a bar is too
BAR, BARS = 4 * BEAT, 8
CHORDS = [(38, 50, 57, 62, 65)] * 2 + [(34, 46, 58, 62, 65)] * 2 + [(31, 43, 58, 62, 67)] * 2 + [(33, 45, 57, 61, 64)] * 2


def hertz(note):
    return 440 * 2 ** ((note - 69) / 12)


def add(track, start, count, note, partials, envelope, detune=0.0, vibrato=0.0):
    """A held note laid over the track; what goes past its end is heard at its start, for the loop."""
    phase, step, size = random.random() * 2 * math.pi, 2 * math.pi * hertz(note + detune) / SLOW, len(track)
    wobble = 2 * math.pi * 5.2 / SLOW
    sin = math.sin
    for i in range(count):
        phase += step * (1 + vibrato * sin(wobble * i))
        track[(start + i) % size] += envelope(i / count) * sum(level * sin(k * phase) for k, level in partials)


def swell(rise, fall):
    return lambda t: min(1.0, t / rise, (1 - t) / fall)


def strings():
    track = [0.0] * (BAR * BARS)
    bowed = [(k, 1 / k ** 1.3) for k in range(1, 7)]
    for bar, chord in enumerate(CHORDS):
        for note in chord[1:4]:
            add(track, bar * BAR, BAR + BEAT // 2, note, bowed, swell(0.18, 0.25), random.uniform(-0.06, 0.06), 0.002)
        for eighth in range(8):  # the low ones push on
            note = chord[0] + (12 if eighth in (3, 6) else 0)
            add(track, bar * BAR + eighth * BEAT // 2, BEAT // 2, note, bowed,
                lambda t, loud=1.7 if eighth % 4 == 0 else 1.1: loud * min(1, t * 40) * math.exp(-t * 3.5) * (1 - t))
    return track


def drums():
    track = [0.0] * (BAR * BARS)
    size = len(track)

    def strike(at, hz, loud, seconds, hiss):
        low = phase = 0.0
        for i in range(int(seconds * SLOW)):
            t = i / SLOW
            phase += 2 * math.pi * hz * (1 + 0.8 * math.exp(-t * 40)) / SLOW
            low += (random.uniform(-1, 1) - low) * 0.25
            track[(at + i) % size] += loud * (math.sin(phase) * math.exp(-t * 7) + hiss * low * math.exp(-t * 22))

    for bar in range(BARS):
        for beat, hz, loud in ((0, 48, 1.0), (1.5, 62, 0.6), (2, 48, 0.85), (3, 70, 0.5), (3.5, 62, 0.6)):
            strike(int((bar * 4 + beat) * BEAT), hz, loud, 0.7, 1.2)
        for sixteenth in range(16):
            strike(bar * BAR + sixteenth * BEAT // 4, 180, 0.10 if sixteenth % 4 else 0.18, 0.12, 3.0)
    for k in range(8):  # into the start
        strike((BARS * 4 - 2) * BEAT + k * BEAT // 4, 70 + 6 * k, 0.35 + 0.07 * k, 0.4, 1.0)
    return track


def choir():
    track = [0.0] * (BAR * BARS)
    tune = [74, 77, 77, 74, 74, 79, 76, 73]

    def voice(note):  # an "ah": what of it is near 700 and 1150 Hz is loud
        hz = hertz(note)
        return [(k, (0.12 + math.exp(-((k * hz - 700) / 220) ** 2) + 0.6 * math.exp(-((k * hz - 1150) / 260) ** 2)) / k ** 0.4)
                for k in range(1, 9) if k * hz < 4000]

    for bar, chord in enumerate(CHORDS):
        for note in chord[2:] + (tune[bar],):
            for _ in range(2):
                add(track, bar * BAR, BAR + BEAT // 2, note, voice(note), swell(0.12, 0.2), random.uniform(-0.09, 0.09), 0.004)
    return track


def victory():
    track = [0.0] * (BEAT * 9)
    brass = [(k, 1 / k) for k in range(1, 8)]
    for start, length, notes in ((0, 1, (50, 57, 62)), (1, 1, (55, 62, 67)), (2, 6, (38, 50, 57, 62, 66, 69, 74))):
        for note in notes:
            add(track, start * BEAT, int(length * BEAT * 1.1), note, brass,
                lambda t, last=length > 1: min(1, t * 25) * (1 - t) ** (1.5 if last else 0.5), random.uniform(-0.05, 0.05), 0.002)
    return track


def music():
    os.makedirs(MUSIC, exist_ok=True)
    with tempfile.TemporaryDirectory() as folder:
        for name, made, level in (("boss", strings(), 0.5), ("boss_drums", drums(), 0.6), ("boss_choir", choir(), 0.45),
                                  ("victory", victory(), 0.7)):
            write(name, made, level, SLOW, folder)
            subprocess.run(["afconvert", "-f", "flac", "-d", "flac", os.path.join(folder, name + ".wav"),
                            os.path.join(MUSIC, name + ".flac")], check=True)


def main():
    random.seed(3)
    os.makedirs(OUT, exist_ok=True)
    write("swing", shaped(noise(0.28, lambda t: 500 + 2500 * math.sin(math.pi * t)), lambda t: math.sin(math.pi * t / 0.28) ** 2), 0.5)
    thud = shaped([math.sin(2 * math.pi * (55 * t + 6 * (1 - math.exp(-t * 30)))) for t in (i / RATE for i in range(RATE // 4))],
                  lambda t: math.exp(-t * 22))
    write("hit", mix(thud, shaped(noise(0.2, lambda t: 2200 * (1 - t) + 200), lambda t: 1.6 * math.exp(-t * 30))), 0.8)
    clang = [(523, 1), (1187, .8), (1893, .6), (2741, .5), (3967, .3)]
    write("block", mix(ring(0.6, clang, 9), shaped(noise(0.08, lambda t: 6000), lambda t: 2 * math.exp(-t * 60))), 0.7)
    low = [(197, 1), (431, .9), (887, .7), (1613, .5), (2503, .3)]
    write("guard_break", mix(ring(1.0, low, 5), thud, shaped(noise(0.3, lambda t: 5000 * (1 - t) + 300), lambda t: 2 * math.exp(-t * 14))), 0.9)
    boom = shaped([math.sin(2 * math.pi * (34 * t + 5 * (1 - math.exp(-t * 18)))) for t in (i / RATE for i in range(RATE))], lambda t: math.exp(-t * 6))
    write("slam", mix(boom, shaped(noise(0.7, lambda t: 1800 * (1 - t) + 120), lambda t: 1.8 * math.exp(-t * 9))), 0.95)
    growl = [math.copysign(abs(math.sin(math.pi * (62 + 14 * math.sin(2 * math.pi * t / 1.4)) * t)) ** 0.5, math.sin(2 * math.pi * 31 * t))
             * (0.7 + 0.3 * math.sin(2 * math.pi * 23 * t)) for t in (i / RATE for i in range(int(1.4 * RATE)))]
    write("roar", shaped(mix(growl, noise(1.4, lambda t: 900)), lambda t: math.sin(math.pi * min(t / 1.4, 1)) ** 0.7), 0.85)
    music()


if __name__ == "__main__":
    main()
