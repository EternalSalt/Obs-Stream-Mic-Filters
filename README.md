# PodMic Stream Chain: OBS audio filter

One OBS audio filter that replaces your whole mic chain:

**High-pass → 3-band EQ → Noise gate → Compressor → Limiter**

Tuned for a Rode PodMic through a PreSonus AudioBox USB 96, but every value is adjustable in the filter's settings.

| Stage | Defaults |
|---|---|
| High-pass | 90 Hz, 12 dB/oct (removes rumble and proximity bass) |
| EQ | -2.5 dB @ 300 Hz (boxiness), +2 dB @ 4 kHz (presence), +1 dB shelf @ 10 kHz (air) |
| Noise gate | open -32 dB, close -40 dB, attack 25 ms, hold 200 ms, release 150 ms |
| Compressor | -18 dB threshold, 4:1, attack 6 ms, release 60 ms, 0 dB output gain |
| Limiter | -6 dB, release 60 ms (instant attack, so the output never exceeds the threshold) |

Each stage has its own checkbox, so you can switch any of them off.

## 1. Build it (no tools to install, about 2 minutes)

1. Create a new **empty repository** on GitHub (private is fine).
2. Upload everything from this folder, **including the hidden `.github` folder** (or use `git init`, `git add .`, `git commit`, `git push`).
3. In the repo go to **Actions → "Build PodMic Chain plugin" → Run workflow**.
   - **Important:** open OBS → *Help → About* and type your OBS version (e.g. `33.0.3`) into the box. The plugin must be built against the same OBS version you run. Leaving it blank builds against the newest stable release.
4. When the run finishes, download the **podmic-chain-windows-x64** artifact at the bottom of the run page.

The build runs the DSP tests first and fails if the audio math is wrong.

## 2. Install

1. Close OBS.
2. Unzip the artifact. You get a folder named `podmic-chain`.
3. Copy that whole folder into `C:\ProgramData\obs-studio\plugins\`
   (create `obs-studio\plugins` if it doesn't exist). The final file should be:
   `C:\ProgramData\obs-studio\plugins\podmic-chain\bin\64bit\podmic-chain.dll`
4. Start OBS.

## 3. Use it

1. **Remove your old filters** on the mic (gate, ReaEQ, compressor, limiter) so the sound isn't processed twice.
2. Right-click your mic source → **Filters** → **+** under *Audio Filters* → **PodMic Stream Chain**.
3. Set your gain so your normal speaking voice peaks around -12 to -6 dB on the OBS meter.
4. Tune the gate thresholds to your room: it should close in silence and never clip the start of words.

To reuse it on other sources: right-click the source → **Copy Filters**, then **Paste Filters** on the others.
If your mic is set under *Settings → Audio → Mic/Auxiliary*, it's a single source shared by every scene, so you only add the filter once.

## Troubleshooting

- **The filter isn't in the list:** open OBS → *Help → Log Files → View Current Log* and search for `podmic`. If you see a "version" or "incompatible" message, rebuild with your exact OBS version (step 1.3). If you see nothing, check the folder path in step 2.3.
- **Voice sounds thin:** lower the high-pass cutoff (try 70 Hz) or set the boxiness cut to -1 dB.
- **Words get clipped at the start:** lower the gate's open threshold by 2-3 dB or shorten the attack.
- **Fan or hiss still audible:** raise the gate's close threshold a little.

## Files

- `src/dsp.h`: all the audio processing (no OBS dependencies, unit tested)
- `src/plugin.c`: OBS filter registration, settings UI, audio callback
- `test/dsp_test.c`: DSP tests (filter responses, gate behaviour, compressor ratio, limiter ceiling)
- `build.sh`: cross-compiles the Windows DLL with MinGW-w64
- `.github/workflows/build.yml`: runs `build.sh` on GitHub
