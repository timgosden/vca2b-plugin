# Measuring the LCA 2B

Everything the plugin does is driven by a profile. These captures replace the manual's numbers with your unit's.

## What you need

- The LCA 2B, one interface line output and one line input, two cables.
- **VCA2B Capture** (installed to ~/Applications by the plugin's install script).
- Quick set: about 25 minutes (19 passes, channel 1). Full set: about 45 minutes (33 passes, adds channel 2 and its own NAM capture).
- The NAM trainer's standard `input.wav` for the NAM pass (free download from the NAM trainer page).

## Steps

1. Open **VCA2B Capture**. Pick your interface, set it to **48 kHz**.
2. Choose the output that feeds LCA channel 1 in, and the input that LCA channel 1 out comes back on. No preamp gain, no monitoring, no plugins on that input.
3. Enter your interface's output level at 0 dBFS (in the interface spec, e.g. +18, +20 or +24 dBu).
   **RME UCX II (Tim's):** in TotalMix FX, set the line output you use and line inputs 3-8 to **+19 dBu**, with input gain/trim at **0 dB**. Then enter **19** (the app's default). Use a rear line input (3-8), not the front mic/instrument inputs.
4. Press **TEST WIRING**: a quiet 1 kHz tone plays and the return meter should move.
5. Press **START THE PASSES** and follow the screen. Each pass shows every knob with where it should point; the ones that change are ringed in yellow. Set them, press **RECORD**, hands off for 80 seconds. The app checks each take (level, clipping, start marker) and moves on.
   - Pass 00 is a loopback: cable the output straight to the input for that one, then plug the unit back in.
   - Dial positions are 0 = fully left, 5 = straight up, 10 = fully right.
   - Keep LINK off and BYPASS on IN throughout. OUTPUT stays at its 0 dB mark. The limiter on/off switch stays OFF except on the limiter passes, which say "Limiter switch ON".
6. When it says all done, the folder is in ~/Music/VCA2B Captures/. Tell Claude and it will fit the profile.

## What each pass measures

Quick set (enough to fit the model; the schematic fills in between the knob positions):

| Passes | What changes | What's measured |
|---|---|---|
| 00 | loopback, no unit | the interface on its own (removed from the rest) |
| 01 | compressor and limiter off | unit gain, frequency response, round trip delay |
| 02 | NAM pass, same settings | NAM training take: tubes and transformers |
| 03 | centre (all knobs at 5) | reference point for every law |
| 04 | threshold 10 | threshold law |
| 05-06 | ratio 0 / 10 | ratio law |
| 07-08 | attack 0 / 10 | attack law |
| 09-10 | release 0 / 10 | release law |
| 11-16 | presets 1-6 | preset attack and (programme-dependent) release |
| 17-18 | limiter 5 / 10 | limiter threshold law, attack, release |

Full set (optional, any time later):

| Passes | What changes |
|---|---|
| 19-28 | the 2.5 and 7.5 positions of threshold, ratio, attack, release and limiter |
| 29 | output +10 at the centre setting (checks the output knob is outside the loop) |
| 30-31 | channel 2, off and centre (checks the two sides match) |
| 32 | NAM capture of channel 2: each side gets its own colour (load it as the channel 2 capture in SETUP) |

The test signal (`VCA2B-capture-signal.flac`, 80 s): a quiet start marker, a 1 kHz staircase from -48 to -2 dBFS (static curve and harmonics), 1 kHz bursts of 50 ms to 3 s on a quiet carrier (attack and release, and how release depends on programme length), a sweep, low and mid tones, pink noise and drum-like hits.

## Fitting

```
python3 Capture/fit_profile.py "~/Music/VCA2B Captures/<date>" --render build/vca2b-render
```

Writes `VCA2B-profile.json` (load it in the plugin's SETUP), a report, and `VCA2B-fit-checks.txt`: any take that breaks the knob order, falls outside what the circuit can do, or that the model can't match is left out and listed with the pass to redo. The fitter reads the curves directly, then renders every pass through the plugin's own model and nudges the timings until the gain reduction envelopes match. Tested on simulated captures with a known answer (`simulate_captures.py`): thresholds within 0.1 dB, ratios within 2 %, releases within a few %.

## NAM capture (tube colour)

Pass 02 plays the NAM trainer's `input.wav` through the unit with the compressor and limiter off and saves `nam-input.wav` and `nam-output.wav`, lined up using the delay measured on pass 01. Train them with the NAM trainer or TONE3000, load the .nam in SETUP and choose Tube colour: NAM capture. Enter the same interface levels in the trainer so the .nam carries the right level metadata.
