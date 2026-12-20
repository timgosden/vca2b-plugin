# Tube-Tone VCA-2B

A Norcoast Audio AU (and VST3) compressor modelled on Tim's Tube-Tech LCA 2B stereo tube VCA compressor/limiter.

## How the model works

The LCA 2B uses one ECC81 dual triode as its gain cell (a tube VCA), in a **feedback** design: the side chain listens after the gain cell, so the threshold is referenced to the output, and the compressor and limiter control signals are summed before they drive the cell. The plugin follows the same signal path:

input transformer -> tube gain cell -> output gain -> tube output stage -> output transformer

- **Compression** (`Source/Vca2bModel.*`): plain C++ behavioural model. Peak rectifier on the gain cell output, soft-knee feedback curve (the threshold dial is the 1 dB gain reduction point, as in the manual), attack and release in the gain reduction domain, the six Fairchild-style presets with programme-dependent release, and the 20:1 limiter. Link buses 1 and 2 behave like the hardware: the most-compressing channel wins.
- **Measured profile**: every knob law, the knee, the preset timings and the tube colour constants come from a JSON profile. Defaults are from the manual; `Capture/fit_profile.py` replaces them with values measured from re-amp captures of the real unit. Load it in SETUP.
- **Tube colour**: either the built-in model (2nd harmonic that grows with gain reduction, transformer low-end saturation, output stage), or a **NAM capture** of the unit with the compressor off, run by the built-in [Neural Amp Modeler core](https://github.com/sdatkinson/NeuralAmpModelerCore) (MIT). The .nam file's level metadata is used for calibration and it is resampled if the session rate differs from the capture.
- Runs at 2x oversampling.

## Panel

Two channels, each with OUTPUT, RATIO, THRESHOLD, ATTACK, RELEASE, PRESET ATT/REL, the manual/preset switch, the limiter THRESHOLD, LINK (off, link 1, link 2) and BYPASS. Knobs show their value while touched. Fully anticlockwise threshold = off. The power switch bypasses the whole plugin.

SETUP (bottom right): the level that equals 0 dBu (default -18 dBFS), tube colour (Modelled, NAM capture, Clean), load a profile or a .nam file, and "channel 2 follows channel 1" for stereo use.

## Measuring the unit

See `Capture/CAPTURE-PLAN.md`.

## Building

GitHub Actions builds a universal Mac binary on every push to `main` (Releases > Latest build) and for each pull request (release `pr-N`). Locally: `cmake -S . -B build -G Xcode && cmake --build build --config Release`. On Linux, `-DVCA2B_BUILD_TOOLS=ON` builds `VCA2BShot` (renders the panel to PNG under `xvfb-run`) and `vca2b-render` (offline render used by the fitter).

Built with [JUCE](https://juce.com). Not affiliated with Tube-Tech; this is a personal model of one unit.
