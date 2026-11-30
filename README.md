# Looper prototype

A Windows prototype for recording and monitoring up to eight stereo tracks on a shared ASIO master. It starts with two tracks and four bars of 4/4 at 90 BPM. Takes live in memory.

## Build the app

Use a Visual Studio Developer PowerShell with the C++ build tools and Windows SDK installed. CMake fetches the pinned JUCE release on the first configure. Add `-DFETCHCONTENT_SOURCE_DIR_JUCE=C:/path/to/juce` if you already have a local checkout of JUCE 8.0.12.

```powershell
cmake -S . -B build/app
cmake --build build/app --config RelWithDebInfo --parallel 1
& './build/app/looper_artefacts/RelWithDebInfo/Looper.exe'
```

If MSVC reports `D8040` or `C1002` on the first build, set `$env:_CL_ = '/MP1 /Z7'` in that PowerShell session and retry the configure and build. This limits compiler workers and keeps debug information in object files during compilation.

## Try the SSL signal path

1. Connect the interface before launching. Looper opens **SSL ASIO Driver 1** at startup. Use **Audio setup** to select another driver or change the channels. Enable one or two inputs and two outputs. A single input feeds both stereo channels.
2. Use headphones at a low level. If your SSL has direct monitoring enabled, turn it down to hear the app's monitoring path clearly. Try a 128-sample buffer at 48 kHz if the driver offers it.
3. In **Grid setup**, choose tempo, time signature, one to eight bars, and one to eight tracks. These settings lock after the first take begins. If you change the ASIO sample rate after recording, restore the original sample rate to play the stored loops.
4. Choose a track's input from **ASIO 1+2**, **ASIO 1**, or **ASIO 2**. These are the first and second enabled inputs. Enable **Monitor** to hear the track's input before recording.
5. Tap a track name to highlight it, then tap the single **Record** button in the top bar. Live input is monitored automatically during the take. Reselect the track and tap **End take** to keep the loop playing. Later takes enter at the moving playhead, and multiple tracks can record together. The grid shows bar and beat lines, the shared playhead, and the beats each track has recorded into.
6. Try **Overdub** to add to a track, then **Overwrite** to replace the part you record over. A track's **Mute** silences its playback and monitoring while recording can continue.
7. Tap **Stop** to end active takes and rewind all loops. Tap **Play** to restart playback at bar one, or **Record** to start a new take there. Tracks with **Monitor** enabled still pass live input while playback is stopped.

## Metronome and count-in

The first **Record** starts a one-bar count-in by default. The armed tracks are monitored during the count and start writing on the next downbeat. Use **Stop** or cancel the armed tracks to cancel the count-in. Once the first take starts, later recordings enter at the current playhead without another count-in.

In **Grid setup**, set the first-take count-in to **Off** or **1–4 bars**, and choose the **Tone**, **Wood**, or **Bright** click and its level. The live **Click** button controls playback clicks independently of the count-in. The click accents each bar's downbeat and goes to the stereo master without being written into any track.

## MIDI pedal setup

Open **MIDI setup**, select the pedal's MIDI input, then tap **Learn** and press the switch for **Previous track**, **Next track**, or **Record**. Tap **Done** to use the mappings. Navigation wraps at the first and last tracks, and the Record switch acts on the highlighted track. Looper remembers the device and mappings across launches. Use **Refresh** after connecting a device and **Clear** to remove a binding.

MIDI learn accepts Note On, Program Change, and nonzero Control Change values. CC bindings match the value learned on the press. Note releases and CC value zero are ignored.

## Use a VST3 effect

Looper scans `C:\Program Files\Common Files\VST3` recursively at startup. Open a track's **FX** panel to select one stereo VST3 effect or choose **None** to remove it. Use **Open editor** to adjust the plugin in its own window, then **Done** to return to the performance view. Restart Looper to pick up newly installed plugins.

The effect processes the live input before monitoring and recording. Recorded audio plays back with the effect already applied. Plugins run in the Looper process, and this prototype does not compensate for latency introduced by an effect.

## Run the engine tests without an audio device

```powershell
cmake -S . -B build/engine -DLOOPER_BUILD_APP=OFF
cmake --build build/engine --config Release
ctest --test-dir build/engine -C Release --output-on-failure
```

This build uses only a C++ compiler and CMake. The tests feed synthetic blocks to the same engine used by the ASIO callback and check stereo capture, playback, loop wrap, overdub, overwrite, monitoring, and metronome timing.
