"""Run from sdk with uv run --with numpy examples/mono/test.py."""

import ctypes as ct
import sys
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "tools"))
import panel

LIB = panel.build("mono")


def pitch(x, hz, tolerance=0.6):
    spectrum = abs(np.fft.rfft(x * np.hanning(len(x)), n=128000))
    measured = spectrum.argmax() / 4
    assert abs(measured - hz) < tolerance, (measured, hz)


class Mono:
    def __init__(self, eeprom=None):
        self.dll = panel.boot(LIB, eeprom)
        self.dll.jt_host_strict(1)
        self.enc = 0
        self.knobs = (4095, 0)
        font = (ct.c_uint8 * 1024).in_dll(self.dll, "font8x8_basic")
        self.glyphs = {bytes(font[i * 8 : i * 8 + 8]): chr(i) for i in range(32, 127)}
        assert not self.audio(150).any()
        self.see("MONO", "IDLE")

    def audio(self, ms):
        pcm = np.empty(ms * 32, dtype=np.int16)
        self.dll.jt_host_audio(pcm.ctypes.data, pcm.size)
        return pcm / 32768

    def see(self, *labels):
        pixels = np.empty((32, 128), np.uint8)
        self.dll.jt_host_display(pixels.ctypes.data)
        rows = np.packbits(pixels, axis=1, bitorder="little").reshape(4, 8, 16)
        text = "\n".join(
            "".join(self.glyphs.get(bytes(c), "?") for c in row.T) for row in rows
        )
        for label in labels:
            assert label in text, (label, text)

    def send(self, status, a, b=0):
        self.dll.jt_host_midi(status, a, b)

    def cc(self, num, value):
        self.send(0xB0, num, value)

    def input(self, buttons="", keys=(), counts=0, ms=60):
        names = buttons.split()
        self.enc += counts
        self.dll.jt_host_input(
            ("osc" in names) | (("settings" in names) << 1),
            sum(panel.KEY_BITS.get(n, 0) for n in names),
            sum(0x8000 >> k for k in keys),
            *self.knobs,
            self.enc,
        )
        return self.audio(ms)

    def tap(self, buttons):
        self.input(buttons)
        self.input()

    def patch(self, index):
        self.input("select")
        self.input("select", [index])
        self.input(keys=[index])
        self.input()


def notes():
    m = Mono()
    m.send(0x90, 45, 127)
    pitch(m.audio(400), 110)
    m.send(0x90, 57, 127)
    pitch(m.audio(320), 220)
    m.send(0x90, 57, 99)
    m.send(0x80, 57)
    pitch(m.audio(320), 220)
    m.cc(64, 127)
    m.send(0x90, 57, 0)
    pitch(m.audio(320), 220)
    m.cc(64, 0)
    pitch(m.audio(320), 110)
    m.send(0x91, 57, 110)
    m.send(0x90, 52, 110)
    pitch(m.audio(320), 164.81)
    for priority, hz in [(64, 110), (127, 220), (0, 164.81)]:
        m.cc(102, priority)
        pitch(m.audio(320), hz)
    m.cc(123, 0)
    assert not m.audio(80)[-640:].any()
    m.input(keys=[10])
    m.send(0x90, 57, 127)
    m.send(0x80, 57)
    pitch(m.audio(320), 220)
    m.input()
    assert not m.audio(400)[-640:].any()
    print("last/low/high, repeat, overlap, sustain, velocity zero, local + MIDI, CC123")


def articulation():
    m = Mono()
    m.cc(17, 0)  # isolate oscillator 1
    m.send(0x90, 45, 127)
    for value, hz in [(0, 27.5), (32, 55), (64, 110), (95, 220), (127, 440)]:
        m.cc(20, value)
        pitch(m.audio(500), hz)
    m.cc(20, 64)
    m.send(0xE0, 127, 127)
    pitch(m.audio(320), 123.47)
    m.send(0xE0, 0, 0)
    pitch(m.audio(320), 98)
    m.send(0xE0, 0, 64)
    m.cc(5, 64)  # 500 ms, linear in semitones
    m.send(0x90, 57, 100)
    slide = m.audio(700)
    for ms in [100, 250, 400, 600]:
        pitch(slide[(ms - 35) * 32 : (ms + 35) * 32], 110 * 2 ** min(ms / 500, 1), 2)
    m.send(0x80, 57)
    m.send(0x80, 45)
    m.audio(400)
    m.send(0x90, 57, 127)
    pitch(m.audio(200), 220)
    m.send(0x80, 57)
    m.cc(65, 127)
    m.audio(400)
    m.send(0x90, 45, 127)
    pitch(m.audio(500)[6400:9600], 155.56, 2)

    # A fast decay to zero makes a second attack unambiguous in the PCM.
    m.cc(82, 42)
    m.cc(83, 0)
    m.audio(400)
    m.send(0x90, 52, 127)
    assert abs(m.audio(100)).max() < 0.001
    m.cc(103, 127)
    m.send(0x90, 55, 127)
    assert abs(m.audio(100)).max() > 0.35
    print("five octaves, +/-2 bend, 500 ms glide, legato/always, single/multi")


def filter_response():
    m = Mono()
    m.cc(48, 0)  # no tracking
    m.cc(47, 64)  # no envelope
    m.cc(71, 127)
    m.send(0x90, 45, 127)
    m.audio(100)
    # Let the ladder ring by itself, with all oscillators and noise muted.
    m.cc(16, 0)
    m.cc(17, 0)
    for value, hz in [(75, 874.32), (0, 20), (127, 12000)]:
        m.cc(74, value)
        tone = m.audio(1500)[-32000:]
        assert 0.05 < abs(tone).max() < 0.5
        pitch(tone, hz, max(0.6, hz * 0.001))
    m.cc(71, 0)
    assert not m.audio(300)[-640:].any()

    # In analog mode the host exposes the actual control position, so
    # retriggering the filter can be checked independently of the VCA.
    m.cc(49, 127)
    m.cc(74, 32)
    m.cc(47, 127)
    m.cc(87, 0)
    m.cc(86, 64)
    m.audio(500)
    base = m.dll.jt_host_filter(0)
    m.send(0x90, 57, 127)
    m.audio(20)
    assert abs(m.dll.jt_host_filter(0) - base) < 3
    m.cc(103, 127)
    m.send(0x90, 52, 127)
    m.audio(20)
    assert m.dll.jt_host_filter(0) > base + 250
    print("ladder self-oscillation at 20, 874 and 12000 Hz, filter trigger modes")


def controls():
    m = Mono()
    m.input(keys=[10])
    m.input("select arp", keys=[10])
    m.input()
    m.see("A3", "LATCH")
    m.input(keys=[1])
    m.input()
    pitch(m.audio(300), 130.81)
    m.send(0x90, 45, 127)
    m.send(0x90, 45, 0)
    for button, item in zip(
        panel.BUTTONS, ["Osc", "Wave", "Cutoff", "Attack", "Latch", "Patch"]
    ):
        m.tap(button)
        m.see("PLAY" if button == "arp" else button.upper(), ">" + item, "LATCH", "A2")
        pitch(m.audio(200), 110)
    m.tap("select arp")
    assert not m.audio(400)[-640:].any()
    m.input(keys=[3])
    m.input("select arp", keys=[3])
    m.input(keys=[3])
    m.input("select arp", keys=[3])
    m.input(keys=[3])
    m.see("GATE", "D3")
    m.input("select osc", keys=[3])
    assert not m.input(keys=[3]).any()
    m.input(ms=800)
    m.input("select", ms=600)
    m.input()
    m.see(">Patch")
    m.input(counts=3)
    m.see(">Patch")
    m.input(counts=5)
    m.see(">MIDI ch", "OMNI")
    m.tap("select")
    m.input(counts=16)
    m.see("*MIDI ch", "2")
    m.send(0x90, 45, 127)
    assert not m.audio(120).any()
    m.send(0x91, 45, 127)
    pitch(m.audio(250), 110)
    m.cc(120, 0)
    pitch(m.audio(250), 110)
    m.send(0xB1, 120, 0)
    assert not m.audio(80)[-640:].any()
    print(
        "six pages, latch, held-key panic, SELECT tap/hold, encoder remainder, receive channel"
    )


def persistence():
    m = Mono()
    m.patch(3)
    m.see("FAT SAW", "IDLE", ">Osc")
    m.tap("filter")
    m.input(counts=8)
    m.see(">Reso", "25")
    m.cc(71, 109)
    m.knobs = (4095, 80)
    m.input()
    m.see("109")
    m.knobs = (4095, 2000)
    m.input()
    m.see("64")
    m.patch(1)
    m.see("ROUND BASS", "21")
    m.cc(71, 93)
    m.cc(7, 71)
    m.input("select settings", ms=600)
    m.see("HOLD TO SAVE")
    m.input()
    blank = bytes(panel.eeprom_of(m.dll))
    assert blank == bytes([255]) * len(blank)
    m.input("select settings", ms=1200)
    m.input()
    m.see("SAVED")
    saved = panel.eeprom_of(m.dll)
    assert (
        bytes(saved[:0x4000]) == blank[:0x4000]
        and bytes(saved[0x4440:]) == blank[0x4440:]
    )
    m = Mono(saved)
    m.see("ROUND BASS")
    m.tap("filter")
    m.input(counts=8)
    m.see("93")
    m.tap("settings")
    m.input(counts=24)
    m.see("56%")
    saved[0x4048] ^= 1
    m = Mono(saved)
    m.tap("filter")
    m.input(counts=8)
    m.see("ROUND BASS", "21")
    print("patch recall, pickup, CC7/71, save cancellation, power cycle, bad checksum")


def stress():
    m = Mono()
    m.patch(10)
    m.send(0x90, 45, 127)
    m.cc(30, 127)
    m.cc(71, 127)
    m.cc(72, 127)
    m.cc(28, 127)
    m.cc(29, 127)
    m.cc(1, 127)
    for i in range(500):
        m.cc(74, 127 * (i % 2))
        m.cc(71, min(127, i))
        m.cc(47, (7 * i) % 128)
        x = m.audio(6)
        assert abs(x).max() < 1
    assert abs(m.audio(100)).max() > 0.1
    m.cc(49, 127)
    m.audio(200)
    assert m.dll.jt_host_filter(1) == 1000
    m.cc(120, 0)
    assert not m.audio(100)[-640:].any()
    m.cc(49, 0)
    m.audio(20)
    assert [m.dll.jt_host_filter(i) for i in range(2)] == [1000, 0]
    print("500 filter sweeps, full drive, PWM, analog/digital, CC120")


if __name__ == "__main__":
    notes()
    articulation()
    filter_response()
    controls()
    persistence()
    stress()
