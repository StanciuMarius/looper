# Looper prototype

A Windows prototype for recording and monitoring up to eight stereo tracks on a shared ASIO master. It starts with two tracks and four bars of 4/4 at 90 BPM. Projects can save recorded track audio.

## Build the app

Use a Visual Studio Developer PowerShell with the C++ build tools and Windows SDK installed. CMake fetches the pinned JUCE release on the first configure. Add `-DFETCHCONTENT_SOURCE_DIR_JUCE=C:/path/to/juce` if you already have a local checkout of JUCE 8.0.12.

```powershell
cmake -S . -B build/app
cmake --build build/app --config RelWithDebInfo --target looper --parallel 1
& './build/app/looper_artefacts/RelWithDebInfo/Looper.exe'
```

If MSVC reports `D8040` or `C1002` on the first build, set `$env:_CL_ = '/MP1 /Z7'` in that PowerShell session and retry the configure and build. This limits compiler workers and keeps debug information in object files during compilation.

## Projects

Use the floppy-disk **Save** button in the live toolbar, or **Save as** under **Setup → Project**, to write a single `.looper` archive. End any active take before saving from the live view. It contains a JSON manifest for the grid, track controls, device settings, MIDI bindings, metronome, and VST3 chains and plugin state. Recorded tracks are stored as lossless stereo float audio at the session sample rate. Loops are saved before track volume and mute, with the recorded effects already applied.

Reopening loads the saved loops at bar one with playback stopped. Each track's saved audio is restored as one undoable take and follows the same undo history limit as new takes. Change the ASIO sample rate to match the saved rate if the app reports a mismatch. Looper reopens the last project you opened or saved after scanning for VST3 plugins at startup.

## Track icons

In **Track Setup**, choose **Open PNG** to add an icon beside the track name in the live view. The file picker starts in the bundled `track-icons` folder and can also open your own PNGs. **Clear** removes the icon. Project JSON embeds the chosen image, so it travels with the project file.

The bundled guitar, keyboards, drums, saxophone, bass guitar, cello, and synth icons are from [Stage Keys by Beennnn, CC BY 4.0](assets/track-icons/ATTRIBUTION.md).

## Try the ASIO signal path

1. Connect the interface before launching. Use **Setup → Audio device** to select a driver or change the channels. Enable one or two inputs and two outputs. A single input feeds both stereo channels.
2. Use headphones at a low level. If your SSL has direct monitoring enabled, turn it down to hear the app's monitoring path clearly. Try a 128-sample buffer at 48 kHz if the driver offers it.
3. Set the tempo, time signature, and loop length in the top left of the live view. Time signature and loop length lock after the first take begins. Stop playback to change BPM. Looper stretches the tracks and their undo history to the new tempo while preserving pitch. You can still increase the track count in **Setup → Grid** while keeping the existing loops. Use **Reset loops** in the live view to clear all takes and undo history, unlock the grid, and restore the first-take count-in. If you change the ASIO sample rate after recording, restore the original sample rate to play the stored loops.
4. Use the cog next to a track to open **Track Setup**. Choose **ASIO 1+2**, **ASIO 1**, **ASIO 2**, or **None** as its audio input. These are the first and second enabled inputs. Close Track Setup and tap a track’s name or timeline to select it and hear its live input, including its FX chain.
5. Tap the single **Record** button in the top bar to record the highlighted track. Reselect the track and tap **End take** to keep its loop playing. Later takes enter at the moving playhead. Other tracks can keep recording while monitoring follows the highlight.
6. Name each track in **Track Setup**. In the live view, drag across its speaker button to set playback and monitoring volume from **0%** to **200%**. The default **100%** is at the midpoint. Tap the speaker button to mute or unmute. Drag the **Pan** button in the live track row to balance playback and monitoring left or right. Double-click it to centre the track. Projects save track names, volume, and pan.
7. Tap **Stop** to end active takes and rewind all loops. Tap **Play** to restart playback at bar one, or **Record** to start a new take there. The highlighted track still passes live input while playback is stopped.

## Metronome and count-in

The first **Record** starts a one-bar count-in by default. You can hear the highlighted track during the count, and armed tracks start writing on the next downbeat. Use **Stop** or cancel the armed tracks to cancel the count-in. Once the first take starts, later recordings enter at the current playhead without another count-in.

In **Setup → Grid**, set the first-take count-in to **Off** or **1–4 bars**, and choose **Tone**, **Wood**, **Bright**, **Rimshot**, **Cowbell**, or **Digital** and set the click level up to **200%**. Tap the live metronome button to toggle playback clicks independently of the count-in, or drag horizontally across it to adjust the click level. Right-click the button to choose the click sound. The click accents each bar's downbeat and goes to the stereo master without being written into any track.

The speaker button in the live toolbar controls the master output, including the metronome. Tap to mute or unmute and drag horizontally for **0–200%** volume. The master starts at **100%**, and its settings are saved with the project.

## Undo and staging lanes

Each track shows its folded base on top, then its retained passes from oldest to newest. The active pass appears underneath as it records. Each lane shows a waveform preview of its recorded audio, using the larger peak of the two stereo channels. The first partial pass ends at the loop boundary, and each subsequent wrap completes another pass. Ending a take early keeps the partial pass you just recorded.

Tap a track's **Undo** during recording to stop and discard the active pass. If the loop just wrapped and the next pass is empty, Undo only stops recording. During playback, Undo removes the newest retained pass. Playback stays in sync. **Setup → Grid → Undo passes** controls how many completed passes each track keeps, from **1–4** with a default of **3**. Older passes fold into the base as the history fills, and Undo can reach the retained passes.

## MIDI pedal setup

Open global **Setup → Pedal MIDI Learn**, select the pedal's MIDI input, then tap **Learn** and press the switch for **Previous track**, **Next track**, **Record**, or **Undo**. Tap **Done** to use the mappings. Navigation wraps at the first and last tracks. Record and Undo act on the highlighted track. Save the project to keep the device and mappings. Use **Refresh** after connecting a device and **Clear** to remove a binding.

MIDI learn accepts Note On, Program Change, and nonzero Control Change values. CC bindings match the value learned on the press. Note releases and CC value zero are ignored.

## Build a VST3 FX chain

At startup, Looper scans the standard Windows VST3 locations, including `C:\Program Files\Common Files\VST3`, and also checks `C:\Program Files\VstPlugins`. In **Track Setup**, choose a plugin and select **Add** to append it. Select a numbered entry in **FX chain** to move it **Up** or **Down**, remove it, or open its editor. Restart Looper to pick up newly installed plugins.

Select the track's audio and MIDI inputs in the same window. For example, route guitar audio and an expression pedal into the chain, or set audio input to **None** and use a MIDI keyboard with a VST3 instrument. When a device is shared with Looper's transport controls, the learned Looper switches are reserved for navigation and recording.

The chain runs from top to bottom. Audio passes through plugins with no audio output, and MIDI passes through plugins with no MIDI output, including audio effects that use MIDI CC. Plugins with MIDI input and output forward their resulting MIDI. An instrument with no audio input adds its sound to any incoming audio. Looper captures the final stereo output, so recorded takes already include the chain. Plugin latency is uncompensated.

## Transpose a track

In **Track Setup**, select a shift from **−12** to **+12** semitones and tap **Transpose**. This stops playback and renders only the selected track at the same loop length and tempo. Set the shift to **0** and tap **Transpose** to restore the original take history. This option is available until you record or undo on that track, reset the loops, or reopen a project. Saving stores the rendered audio.

Pitch shifting uses [Signalsmith Stretch](https://github.com/Signalsmith-Audio/signalsmith-stretch).

## Run the engine tests without an audio device

```powershell
cmake -S . -B build/engine -DLOOPER_BUILD_APP=OFF
cmake --build build/engine --config Release
ctest --test-dir build/engine -C Release --output-on-failure
```

This build uses only a C++ compiler and CMake. The tests feed synthetic blocks to the same engine used by the ASIO callback and check stereo capture, playback, loop wrap, overdub, monitoring, and metronome timing.
