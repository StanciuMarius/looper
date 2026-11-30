# Touch looper specification

Draft v0.4

## Live setup

The first version targets Windows, an SSL audio interface using ASIO, and a four-switch MIDI pedal. The dark performance view runs in a resizable window and supports fullscreen. All live track controls fit in the performance view with no scrolling or overlapping windows. VST3 effect editing happens outside the live view in a separate editor window.

## Projects and timing

- Choose tempo, time signature, and loop length in bars when creating a project. All tracks share that grid and loop length. These settings are locked once recording begins.
- Track count is configurable per project and saved with it.
- Use a configurable metronome pre-count on the first recording only. Choose from built-in click sounds with distinct accents that can cut through the monitor mix. The first take starts on the grid when the pre-count finishes.
- Save and reopen projects with recorded stereo loops, grid settings, track input selections and states needed for playback, and VST3 instruments, effect chains, and plugin settings. The draft assumes click settings are saved with the project and hardware and pedal settings are saved on the device.

## Tracks and signal flow

- Each track has a selectable input type. **Audio** takes its source from a selected ASIO input. **MIDI** routes a selected MIDI input to a hosted VST3 instrument on the track and uses the instrument's audio output as the source.
- The source passes through the track's VST3 effect chain. The recorder captures the processed stereo audio, committing the instrument sound and effects to the take. Existing loop audio bypasses the effect chain and is excluded from the record feed. Overdub adds the processed input to the stored loop.
- Each track sends stereo audio to one stereo master. Monitor the processed live input through the master while recording. Route the master to the selected SSL ASIO output pair.

## Recording and undo

- Each track is either playing or recording during live operation. Mute is a separate control. An empty track can be selected and recorded.
- After the first pre-count, the Record control switches between playing and recording immediately at the current loop position. The selected mode determines what gets written. Changing mode during a take takes effect immediately.
- **Overdub** adds the incoming audio to the existing loop region as the playhead passes it. **Overwrite** replaces the region covered by the recording, including captured silence. The draft assumes untouched regions keep their previous audio and recording continues across loop boundaries until toggled off.
- The draft assumes one undo per track, restoring the loop as it was before the most recent recording gesture, even if that gesture ran across several loop passes. Confirm what Undo should do if pressed during an active take.

## Touch and MIDI pedal

- Keep track selection, recording state, record mode, mute state, and loop position visible during performance. Provide large touch targets for Record, Mute, and Undo, and make the selected track easy to identify while using the pedal.
- Map the four footswitches to Previous Track, Next Track, Record for the selected track, and Undo for the selected track. The draft treats the Record switch as a toggle. On the first take it starts the pre-count.
- Size and position the transport and track areas proportionally to the available window content area. Recalculate the track grid and control sizes when the window resizes or enters fullscreen.
- Keep all configured tracks and their live controls visible together. Use a minimum window size that accounts for the track count and keeps controls readable and usable by touch. Verify the layout at multiple window sizes and Windows display scaling settings.

## Errors and hardware verification

- On an operational error, stop playback and recording and show the cause on screen. Previously completed takes should remain recoverable. The draft assumes a recording interrupted by an error can be discarded without losing the prior take.
- Test the live workflow on Windows with the SSL ASIO driver and the actual MIDI pedal. Verify ASIO input and output routing, MIDI input through a hosted VST3 instrument, post-effects stereo capture for both input types, and recorded audio playing back without acquiring a second pass through the effects. Also verify monitoring during recording, first-take pre-count, mid-loop recording and mode changes, mute, undo, save and reopen, and playback stopping on errors.

## Decisions for the next revision

1. **Live controls.** During an active take, should Undo cancel the take and return to playback? Can several tracks record at once, or should recording a second track end the first take? Should a muted track still accept recording?
2. **First-take behavior.** Which pre-count lengths should be offered, and should clearing all loops or reopening an empty project reset the first-take pre-count?
3. **Test setup.** Which SSL model, instrument or plugin, and MIDI pedal model should the first hardware pass cover?
4. **Track count.** Should the count be adjustable after project creation? What is the largest track count you expect to use live?
