# tools/sounds: render and measure the UI sounds

`veyra_sfx_render` renders every event (click, tab open, ... drop, toggle) of every sound pack (Veyra, Soft clicks,
Glass, Wood, Minimal tones) to 16-bit mono WAV files at 48 kHz, through the same synthesizer the browser plays them
with (`app/features/sounds/core/sfx_synth.cc`), and prints one line of measurements per sound. It is for listening to
the packs and reviewing changes to them; it is not part of the app.

**Where the sounds come from:** synthesized by Veyra's own code, original, no samples, no third-party audio. Every
sound is a few decaying sine partials plus a short filtered noise tap, computed when it plays.

## Build

Built with the unit tests (`tests/unit/CMakeLists.txt` adds this folder), so `tools\win\wt_build.ps1` builds it.
Output: `<build folder>\tools_sounds\veyra_sfx_render.exe`. Only CEF-free sources: the sound model and synthesizer and
the ambient DSP helpers.

## Run

```powershell
# Every pack and event at 100 / 100 (master / event volume), into a folder on E: (never the repo, never C:):
E:\veyra_wt\<build>\tools_sounds\veyra_sfx_render.exe E:\veyra_wt\redesign-shots\sounds
# At the default volumes (master 70, each event's own), files named *_default.wav:
E:\veyra_wt\<build>\tools_sounds\veyra_sfx_render.exe E:\veyra_wt\redesign-shots\sounds --defaults
# One pack only:
E:\veyra_wt\<build>\tools_sounds\veyra_sfx_render.exe E:\veyra_wt\redesign-shots\sounds --pack veyra
```

Files: `<pack>_<event>.wav` (20 ms of silence before and after). Each event has a fixed seed, the same in every pack,
so the numbers repeat from run to run and packs compare fairly (the synthesizer adds up to 12 cents and 0.5 dB of
random variation per sound).

## Columns

| Column | What |
|---|---|
| peak dBFS | the largest sample |
| length ms | until the last sample above -60 dB of the peak |
| >3k % | share of the sound's energy above 3 kHz (FFT) |
| centroid | magnitude-weighted spectral centroid, Hz |
| onset dB | the largest sample of the first millisecond, under the peak (a click shows as near 0 dB) |
| rms50 dB | RMS of the loudest 50 ms |
| loud dB | loudness: RMS of the loudest 100 ms after ITU-R BS.1770 K-weighting (LUFS-like) |
| start ms | the first sample above -60 dBFS (how soon the sound starts) |

The measurements are in `sfx_measure.h`, shared with `tests/unit/sounds_veyra_test.cc`, which keeps the Veyra pack
inside the targets of `docs/design/REDESIGN.md` section 6.
