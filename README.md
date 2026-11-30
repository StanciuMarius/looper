# Looper prototype

A one-track Windows prototype for monitoring an ASIO input and recording a stereo loop. The loop is one bar of 4/4 at 120 BPM. Takes live in memory, and changing the device sample rate starts a fresh loop.

## Build the app

Use a Visual Studio Developer PowerShell with the C++ build tools and Windows SDK installed. CMake fetches the pinned JUCE release on the first configure. Add `-DFETCHCONTENT_SOURCE_DIR_JUCE=C:/path/to/juce` if you already have a local checkout of JUCE 8.0.12.

```powershell
cmake -S . -B build/app
cmake --build build/app --config RelWithDebInfo --parallel 1
& './build/app/looper_artefacts/RelWithDebInfo/Looper.exe'
```

If MSVC reports `D8040` or `C1002` on the first build, set `$env:_CL_ = '/MP1 /Z7'` in that PowerShell session and retry the configure and build. This limits compiler workers and keeps debug information in object files during compilation.

## Try the SSL signal path

1. Connect the interface and select its assigned SSL ASIO driver in **Audio setup**. Enable one or two inputs and two outputs. A single input feeds both stereo channels.
2. Use headphones at a low level. If your SSL has direct monitoring enabled, turn it down to hear the app's monitoring path clearly. Try a 128-sample buffer at 48 kHz if the driver offers it.
3. Choose **Done**, enable **Input monitor**, and check that you can hear your input. Turn Input monitor off to hear only the loop after recording.
4. Tap **Record** and play a phrase. Live input is monitored automatically during the take. Tap **Stop recording** to hear the loop repeat. Recording starts or stops on the next processing block. Holding a take open across the loop boundary keeps recording in the chosen mode.
5. Try **Overdub** to add to the loop, then **Overwrite** to replace the part you record over. **Mute** silences both playback and monitoring while recording can continue.

## Use a VST3 effect

Looper scans `C:\Program Files\Common Files\VST3` recursively at startup. Open **Effect** to select one stereo VST3 effect or choose **None** to remove it. Use **Open editor** to adjust the plugin in its own window, then **Done** to return to the performance view. Restart Looper to pick up newly installed plugins.

The effect processes the live input before monitoring and recording. Recorded audio plays back with the effect already applied. Plugins run in the Looper process, and this prototype does not compensate for latency introduced by an effect.

## Run the engine tests without an audio device

```powershell
cmake -S . -B build/engine -DLOOPER_BUILD_APP=OFF
cmake --build build/engine --config Release
ctest --test-dir build/engine -C Release --output-on-failure
```

This build uses only a C++ compiler and CMake. The tests feed synthetic blocks to the same engine used by the ASIO callback and check stereo capture, playback, loop wrap, overdub, overwrite, and monitoring.
