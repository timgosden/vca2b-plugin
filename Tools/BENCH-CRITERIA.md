# Norcoast plugin bench: test criteria

These are the checks `Tools/bench.py` runs on every Norcoast plugin, in the spirit of DDMF Plugin
Doctor (linear, harmonic, sweep, Hammerstein, dynamics and performance analysis), plus the host and
robustness checks that pro plugin makers run before a release.

Each check scores **pass** (1), **warn** (0.5) or **fail** (0). A plugin's score is the average over
the checks that apply to it. **Pending** checks need something we don't have yet (usually a
hardware capture) and **n/a** checks don't apply; neither counts towards the score, but both are
listed so nothing is hidden.

The bench runs the real plugin processor the way a host does (`Tools/BenchRun.cpp`), at 44.1, 48,
96 and 192 kHz and at every quality setting. 192 kHz is the reference for "the same at every
sample rate".

## A. Frequency response (linear)

| ID | Check | Pass | Warn |
|----|-------|------|------|
| A1 | **No cramping.** Small-signal frequency response at 44.1/48k matches 192k from 10 to 20 kHz | within 0.5 dB | 1.5 dB |
| A2 | Response below 10 kHz is the same at every sample rate | 0.2 dB | 0.5 dB |
| A3 | Phase below 10 kHz is the same at every sample rate | 5 deg | 15 deg |
| A4 | No DC at the output, even with a driven, lopsided input | below -80 dBFS | -60 dBFS |
| A5 | No low-end bump (20 Hz vs 100 Hz) | +0.5 dB | +1.5 dB |

## B. Harmonics and aliasing (non-linear)

| ID | Check | Pass | Warn |
|----|-------|------|------|
| B1 | **Aliasing** at the default quality, hot input (0 dBFS sines from 2 to 19 kHz): worst non-harmonic peak | -90 dBc | -75 dBc |
| B2 | Aliasing at the best quality setting | -100 dBc | -85 dBc |
| B3 | 2D sweep picture (aliases show as lines bending back from Nyquist) | picture, read with B1 | |
| B4 | THD at 1 kHz is the same at every sample rate (-18, -6, 0 dBFS) | 1 dB | 3 dB |
| B5 | SMPTE IMD (60 Hz + 7 kHz, 4:1) is the same at every sample rate | 2 dB | 6 dB |
| B6 | Hammerstein-style harmonic responses (exponential sweep, Farina/Novak): 2nd and 3rd order at 1 kHz agree between rates | 1.5 dB | 4 dB |
| B7 | Aliasing when driven hard into clipping | -70 dBc | -50 dBc |

## C. Dynamics (compressors)

| ID | Check | Pass | Warn |
|----|-------|------|------|
| C1 | Static curve (1 kHz, -60 to 0 dBFS) is the same at every rate | 0.5 dB | 1.5 dB |
| C2 | Attack and release times are the same at every rate | 5 % | 15 % |
| C3 | Release moves smoothly, no stepping (largest change in 1 ms) | 0.3 dB | 1 dB |
| C4 | Gain-reduction overshoot on attack is the same at every rate | 0.5 dB | 1.5 dB |
| C5 | Kick, snare and 1 kHz burst: output true peaks the same at every rate | 0.5 dB | 1.5 dB |

## D. Host, timing and robustness (all plugins)

| ID | Check | Pass | Warn |
|----|-------|------|------|
| D1 | **Latency** reported to the host matches the measured delay, every rate and quality. What is left over must be the same time at every rate (the modelled circuit's own delay), measured in samples at the highest rate | 0.25 sample | 1 sample |
| D2 | Bypass nulls against the dry signal | -120 dB | -90 dB |
| D3 | Same output at any buffer size (64, 1, 4096, random sizes) | -100 dB | -60 dB |
| D4 | Mono track layout works (and matches stereo) | -80 dB | -40 dB |
| D5 | Offline bounce matches real time (or differs only where meant to, e.g. higher quality on bounce, same latency) | -100 dB | -60 dB |
| D6 | State recall: every parameter comes back exactly in a fresh instance | all | |
| D7 | No zipper noise when a control is automated | +3 dB | +10 dB |
| D8 | Extreme settings: no NaN, no blow-ups (stays under +24 dBFS) | all | |
| D9 | No denormal CPU spikes on silence (CPU on silence vs on signal) | 1.3x | 2x |
| D10 | CPU per instance within budget (one core, 48k) | budget | 2x budget |
| D11 | Noise floor with silence in (no modelled hiss, by Tim's rule) | -130 dBFS | -110 dBFS |
| D12 | Stereo channels match | -80 dB | -40 dB |
| D13 | M/S: a centred signal leaves the side empty | -40 dB | -25 dB |
| D14 | Stereo link behaves (reserved) | | |
| D15 | Gain staging: -18 dBFS in at neutral settings comes out at the expected level | 1 dB | 3 dB |
| D16 | Inter-sample peaks: true peak over sample peak | 0.5 dB | 1.5 dB |
| D17 | Works at every sample rate, re-prepared each time | runs | |

## E. Synths (soft synth engines)

| ID | Check | Pass | Warn |
|----|-------|------|------|
| E1 | Oscillator aliasing, saw from C1 to C8 at 44.1k: worst non-harmonic peak | -70 dBc | -50 dBc |
| E2 | Pitch tracking across the keyboard (slop off) | 1 cent | 5 cents |
| E3 | **Filter cramping**: noise through the filter at several cutoffs, 44.1/48k vs 192k from 2 to 18 kHz | 1.5 dB | 4 dB |
| E4 | Voice stealing without clicks (HF burst level vs no stealing) | +6 dB | +15 dB |
| E5 | Sample-accurate MIDI: note starts land on the same sample at any block size | 1 sample | 16 samples |
| E6 | No hanging notes after a busy passage with random block sizes | -100 dBFS | -80 dBFS |
| E7 | Envelope times the same at every rate | 5 % | 15 % |

## H. Hardware match (needs captures from Tim's units)

| ID | Check |
|----|-------|
| H1 | Plugin matches the hardware capture: frequency response, harmonics, static curve, attack and release |
| H2 | NAM capture colour matches the hardware |
| H3 | Soft synth matches the CALIBRATE recordings |

## Notes

- Aliasing is measured as the worst spectral peak up to 20 kHz that is not a harmonic of the test
  tone, relative to the fundamental, with a Blackman-Harris window and bin-centred tones. What folds
  into 20-22 kHz from a half-band filter's transition isn't counted, as nobody hears it.
- "Cramping" is measured against the plugin's own 192 kHz result, so filters that model real
  analogue roll-off aren't counted as errors; only the change with sample rate is.
- CPU figures come from the Linux test machine and are for comparison between settings and builds,
  not a promise about Tim's Mac.
