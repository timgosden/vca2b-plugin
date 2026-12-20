# Measuring the LCA 2B

Everything the plugin does is driven by a profile. These captures replace the manual's numbers with your unit's.

## What you need

- The LCA 2B, one interface line output and one line input, two cables.
- **VCA2B Capture** (installed to ~/Applications by the plugin's install script).
- About 45 minutes. Channel 1 only.

## Steps

1. Open **VCA2B Capture**. Pick your interface, set it to **48 kHz**.
2. Choose the output that feeds LCA channel 1 in, and the input that LCA channel 1 out comes back on. No preamp gain, no monitoring, no plugins on that input.
3. Enter your interface's output level at 0 dBFS (in the interface spec, e.g. +18, +20 or +24 dBu).
4. Press **TEST WIRING**: a quiet 1 kHz tone plays and the return meter should move.
5. Press **START THE PASSES** and follow the screen. Each pass shows every knob with where it should point; the ones that change are ringed in yellow. Set them, press **RECORD**, hands off for 80 seconds. The app checks each take (level, clipping, start marker) and moves on.
   - Pass 00 is a loopback: cable the output straight to the input for that one, then plug the unit back in.
   - Dial positions are 0 = fully left, 5 = straight up, 10 = fully right.
   - Keep LINK off and BYPASS on IN throughout. OUTPUT stays at its 0 dB mark.
6. When it says all done, the folder is in ~/Music/VCA2B Captures/. Tell Claude and it will fit the profile.

## What each pass measures

| Passes | What changes | What's measured |
|---|---|---|
| 00 | loopback, no unit | the interface on its own (removed from the rest) |
| 01 | compressor and limiter off | unit gain, frequency response, tube colour |
| 02-05 | threshold 2.5 / 5 / 7.5 / 10 | threshold law, knee |
| 06-09 | ratio 0 / 2.5 / 7.5 / 10 | ratio law |
| 10-13 | attack 0 / 2.5 / 7.5 / 10 | attack law |
| 14-17 | release 0 / 2.5 / 7.5 / 10 | release law |
| 18-23 | presets 1-6 | preset attack and (programme-dependent) release |
| 24-27 | limiter 2.5 / 5 / 7.5 / 10 | limiter threshold law, attack, release |

The test signal (`VCA2B-capture-signal.flac`, 80 s): a quiet start marker, a 1 kHz staircase from -48 to -2 dBFS (static curve and harmonics), 1 kHz bursts of 50 ms to 3 s on a quiet carrier (attack and release, and how release depends on programme length), a sweep, low and mid tones, pink noise and drum-like hits.

## Fitting

```
python3 Capture/fit_profile.py "~/Music/VCA2B Captures/<date>" --render build/vca2b-render
```

Writes `VCA2B-profile.json` (load it in the plugin's SETUP) and a report. The fitter reads the curves directly, then renders every pass through the plugin's own model and nudges the timings until the gain reduction envelopes match. Tested on simulated captures with a known answer (`simulate_captures.py`): thresholds within 0.1 dB, ratios within 5 %, attack and release within a few %, presets including the multi-stage releases.

## NAM capture (tube colour)

With the compressor and limiter off (pass 01 settings), re-amp the standard NAM training input through the unit and train a model (TONE3000 or the NAM trainer). Load the .nam in SETUP and choose Tube colour: NAM capture. The plugin uses the .nam file's level metadata, so record it with the same interface levels.
