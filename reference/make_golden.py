#!/usr/bin/env python3
"""Regenerates tests/data/golden.json from the reference implementation.

    python3 reference/make_golden.py

The C++ engine tests (tests/EngineReference.cpp) compare the plug-in's engine with
these numbers: frequency responses (the static curve of the lift), and short stretches of
output for a known input: noise, with a tone sticking out of it or chopped into decaying
bursts (so that the crush has transients to work on).
Needs numpy and scipy.
"""
import json
import os
import sys

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import creme_reference as ref  # noqa: E402

SAMPLE_RATES = [44100, 48000, 88200, 96000, 176400, 192000]

# creme (0..1), low edge, high edge
SETTINGS = [
    (1.0, 6000.0, 20000.0),     # defaults at full amount: open top
    (0.4, 6000.0, 20000.0),     # defaults
    (0.7, 3000.0, 12000.0),     # closed band
    (1.0, 1000.0, 2000.0),      # lowest, narrow band
    (1.0, 12000.0, 20000.0),    # high shelf in the top octave
    (1.0, 8000.0, 19000.0),     # top half closed
    (0.5, 16000.0, 20000.0),    # highest low edge
    (1.0, 2000.0, 18000.0),     # widest closed band
]

FREQUENCIES = [100.0, 1000.0, 2000.0, 4000.0, 6000.0, 8000.0, 10000.0, 12000.0,
               14000.0, 16000.0, 18000.0, 19000.0]


def noise(count, amplitude, seed=1):
    """The same deterministic noise as test::noise in tests/Measure.h."""
    state = (seed * 2654435761 + 12345) & 0xFFFFFFFF
    out = np.empty(count, dtype=np.float32)
    for i in range(count):
        state = (state * 1664525 + 1013904223) & 0xFFFFFFFF
        out[i] = np.float32(amplitude * ((state >> 8) / 8388608.0 - 1.0))
    return out


def tone(count, sr, frequency, amplitude):
    """The same sine as test::sine in tests/Measure.h."""
    step = 2.0 * np.pi * frequency / sr
    return np.array([np.float32(amplitude * np.sin(step * i)) for i in range(count)], dtype=np.float32)


def params(creme, low, high, mix=1.0, output_db=0.0, bypass=False, delta=False, smooth=False):
    p = dict(creme=creme, lowHz=low, highHz=high, mix=mix, outputDb=output_db, bypass=bypass)
    if delta:   # left out when off, so the cases without Delta read exactly as they always have
        p['delta'] = True
    if smooth:  # the same for Smooth
        p['smooth'] = True
    return p


def response_cases():
    cases = []
    for sr in SAMPLE_RATES:
        designer = ref.SectionDesigner(sr)
        for creme, low, high in SETTINGS:
            f = np.array(FREQUENCIES)
            digital = 20.0 * np.log10(np.abs(ref.digital_response(designer, creme, low, high, f)))
            analog = ref.analog_response_db(creme, low, high, f)
            cases.append(dict(sampleRate=sr, creme=creme, lowHz=low, highHz=high,
                              frequencies=FREQUENCIES,
                              digitalDb=[round(float(v), 5) for v in digital],
                              analogDb=[round(float(v), 5) for v in analog]))
    return cases


def waveform_case(name, sr, channels, count, amplitude, first, start, stride, switch_at=-1, second=None,
                  tone_hz=0.0, tone_amplitude=0.0, burst_period=0, burst_decay=0.0):
    x = noise(count, amplitude)
    if burst_period > 0:    # decaying bursts: the same envelope as tests/EngineReference.cpp builds
        i = np.arange(count)
        x = (x.astype(np.float64) * np.exp(-(i % burst_period) / burst_decay)).astype(np.float32)
    if tone_hz > 0.0:   # a narrow component sticking out of the noise, for Smooth (or the sheen) to find
        x = x + tone(count, sr, tone_hz, tone_amplitude)
    x = x.astype(np.float64)
    x = np.tile(x, (channels, 1))
    engine = ref.Engine(sr, channels, dtype=np.float32)
    engine.set_params(first, snap=True)
    if switch_at >= 0:
        y = np.concatenate([engine.process_block(x[:, :switch_at]),
                            (engine.set_params(second), engine.process_block(x[:, switch_at:]))[1]], axis=1)
    else:
        y = engine.process_block(x)
    case = dict(name=name, sampleRate=sr, channels=channels, numSamples=count, noiseAmplitude=amplitude,
                first=first, switchAt=switch_at, start=start, stride=stride,
                samples=[round(float(v), 7) for v in y[0, start::stride]])
    if second is not None:
        case['second'] = second
    if tone_hz > 0.0:
        case['toneHz'] = tone_hz
        case['toneAmplitude'] = tone_amplitude
    if burst_period > 0:
        case['burstPeriod'] = burst_period
        case['burstDecay'] = burst_decay
    return case


def waveform_cases():
    return [
        # Loud, bright input at full amount.
        waveform_case('loud', 48000, 1, 4800, 0.5, params(1.0, 6000.0, 20000.0), 4000, 1),
        # Closed band with partial mix and output trim, stereo.
        waveform_case('band', 44100, 2, 4410, 0.25, params(0.7, 3000.0, 12000.0, 0.6, -3.0), 3000, 2),
        # Every parameter jumps at once: smoothing and coefficient interpolation.
        waveform_case('jump', 96000, 2, 5760, 0.1, params(0.2, 2000.0, 20000.0), 1920, 8,
                      switch_at=1920, second=params(1.0, 9000.0, 15000.0, 0.5, 6.0)),
        # Bypass switched in: the crossfade.
        waveform_case('bypass', 48000, 1, 2400, 0.25, params(1.0, 6000.0, 20000.0), 960, 2,
                      switch_at=960, second=params(1.0, 6000.0, 20000.0, bypass=True)),
        # Delta switched in, with partial mix and output trim: the dry signal fades out smoothly.
        waveform_case('deltaSwitch', 48000, 2, 2880, 0.25, params(0.8, 5000.0, 20000.0, 0.7, -2.0), 960, 2,
                      switch_at=960, second=params(0.8, 5000.0, 20000.0, 0.7, -2.0, delta=True)),
        # Delta on from the start, loud input: only the added signal.
        waveform_case('delta', 44100, 1, 4410, 0.5, params(1.0, 6000.0, 20000.0, 0.8, 3.0, delta=True), 3000, 2),
        # Smooth on from the start. White noise is bright, and a 5 kHz tone sticks out of it:
        # the lift is withheld around the tone and, less, across the top.
        waveform_case('smooth', 48000, 1, 9600, 0.1, params(1.0, 3000.0, 20000.0, smooth=True), 7200, 4,
                      tone_hz=5000.0, tone_amplitude=0.08),
        # Smooth switched on part-way, stereo, with partial mix and output trim: its depth
        # fades in while its detector starts from nothing.
        waveform_case('smoothSwitch', 44100, 2, 9600, 0.1, params(0.8, 2000.0, 20000.0, 0.7, -2.0), 4800, 8,
                      switch_at=4800, second=params(0.8, 2000.0, 20000.0, 0.7, -2.0, smooth=True),
                      tone_hz=7000.0, tone_amplitude=0.1),
        # Smooth with Delta, at a high sample rate: only what is added, with the harsh part of it withheld.
        waveform_case('smoothDelta', 96000, 1, 19200, 0.4, params(1.0, 6000.0, 18000.0, 0.9, 1.5, delta=True, smooth=True),
                      14400, 8, tone_hz=9000.0, tone_amplitude=0.15),
        # Smooth switched off again while the amount and the range move: everything glides.
        waveform_case('smoothOff', 48000, 2, 9600, 0.1, params(0.9, 4000.0, 20000.0, smooth=True), 4800, 8,
                      switch_at=4800, second=params(0.5, 2500.0, 14000.0), tone_hz=6000.0, tone_amplitude=0.1),
        # Smooth for a second: white noise is far brighter than a pink balance, so the pink ceiling takes most
        # of the lift; a tone sticking out at 8 kHz is withheld as well.
        waveform_case('smoothCeiling', 48000, 1, 48000, 0.05, params(0.5, 6000.0, 20000.0, smooth=True), 36000, 16,
                      tone_hz=8000.0, tone_amplitude=0.02),
        # ... and in a closed band low down, stereo, with partial mix, at 44.1 kHz.
        waveform_case('smoothBand', 44100, 2, 33075, 0.05, params(0.8, 2000.0, 6300.0, 0.7, -1.0, smooth=True), 22050, 16,
                      tone_hz=3500.0, tone_amplitude=0.03),
        # The sheen: a tone in the octave below the range over quiet noise, stereo, at a rate where the
        # generator runs at twice the sample rate ...
        waveform_case('sheen', 44100, 2, 8820, 0.002, params(1.0, 8000.0, 20000.0), 6000, 2,
                      tone_hz=4500.0, tone_amplitude=0.25),
        # ... and at one where it runs at the sample rate, with the amount coming up from zero.
        waveform_case('sheenHigh', 192000, 1, 19200, 0.002, params(0.0, 10000.0, 20000.0), 9600, 8,
                      switch_at=4800, second=params(0.9, 10000.0, 20000.0), tone_hz=6000.0, tone_amplitude=0.25),
        # The crush: decaying bursts of noise (10 ms, ten a second), stereo, at the new default range ...
        waveform_case('crush', 48000, 2, 14400, 0.4, params(0.7, 4000.0, 16000.0), 9600, 2,
                      burst_period=4800, burst_decay=480.0),
        # ... in a closed band low down, with Delta (the crushed band alone), partial mix and output trim ...
        waveform_case('crushDelta', 44100, 1, 13230, 0.5, params(1.0, 2000.0, 6300.0, 0.8, -1.5, delta=True), 8820, 2,
                      burst_period=2205, burst_decay=300.0),
        # ... with Smooth and a tone sticking out, at a high sample rate ...
        waveform_case('crushSmooth', 96000, 1, 19200, 0.3, params(0.6, 3000.0, 20000.0, smooth=True), 14400, 4,
                      tone_hz=7000.0, tone_amplitude=0.05, burst_period=4800, burst_decay=1200.0),
        # ... and while Creme comes up from 0 and the range moves.
        waveform_case('crushMove', 48000, 1, 14400, 0.4, params(0.0, 6000.0, 20000.0), 9600, 2,
                      switch_at=4800, second=params(0.8, 4000.0, 12000.0), burst_period=2400, burst_decay=360.0),
        # ... and while Creme rides up from 30 % with the range where it is: the crush keeps working.
        waveform_case('crushRide', 48000, 2, 14400, 0.4, params(0.3, 4000.0, 16000.0), 7200, 2,
                      switch_at=4800, second=params(0.9, 4000.0, 16000.0), burst_period=2400, burst_decay=360.0),
    ]


def main():
    golden = dict(description='Generated by reference/make_golden.py; do not edit by hand.',
                  response=response_cases(), waveform=waveform_cases())
    path = os.path.join(HERE, '..', 'tests', 'data', 'golden.json')
    with open(path, 'w') as f:
        json.dump(golden, f, separators=(',', ':'))
        f.write('\n')
    print('wrote', os.path.normpath(path), os.path.getsize(path), 'bytes')


if __name__ == '__main__':
    main()
