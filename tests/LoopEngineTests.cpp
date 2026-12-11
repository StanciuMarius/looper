#include "LoopEngine.h"
#include "Metronome.h"
#include "MidiMapping.h"

#include <array>
#include <cstdlib>
#include <iostream>

namespace
{
void expect(bool condition, const char* message)
{
    if (!condition)
    {
        std::cerr << message << '\n';
        std::exit(EXIT_FAILURE);
    }
}

struct Harness
{
    using Block = std::array<float, 4>;
    looper::LoopEngine engine;
    looper::LoopTransport transport;
    Block left {}, right {};

    void prepare(std::size_t frames)
    {
        engine.prepare(frames);
        transport.prepare(frames);
    }

    void process(std::size_t frames, bool recording = false,
                 const float* inputLeft = nullptr, const float* inputRight = nullptr,
                 bool monitor = false, bool muted = false)
    {
        left.fill(0.0f);
        right.fill(0.0f);
        engine.mix(inputLeft, inputRight, left.data(), right.data(), frames, transport.position(),
                   transport.isRunning(), recording, monitor || recording, muted);
        transport.advance(frames, recording);
    }
};

void stereoRecordingAndImmediateEdits()
{
    Harness harness;
    harness.prepare(4);
    const Harness::Block guitar { 1, 2, 3, 4 };
    const Harness::Block otherChannel { 10, 20, 30, 40 };
    harness.process(3);
    expect(harness.transport.position() == 0, "The first take should start at the loop origin");
    harness.process(4, true, guitar.data(), otherChannel.data());
    expect(harness.left == guitar && harness.right == otherChannel,
           "Recording should monitor the stereo input once");
    harness.process(4);
    expect(harness.left == guitar && harness.right == otherChannel,
           "Playback should repeat the recorded stereo take");

    harness.process(3);
    const Harness::Block extra { 5, 6, 0, 0 };
    harness.process(2, true, extra.data());
    expect(harness.left[0] == 9 && harness.left[1] == 7 && harness.right[0] == 45,
           "Overdub should start mid-loop, wrap and duplicate mono input");
    harness.process(1, true);
    expect(harness.left[0] == 2 && harness.right[0] == 20,
           "Overdubbing silence should leave the current frame intact");
    harness.process(4);
    expect(harness.left == Harness::Block { 3, 9, 7, 2 }
           && harness.right == Harness::Block { 30, 45, 16, 20 },
           "Playback should preserve untouched frames and include the overdub");
}

void monitoringAndMute()
{
    Harness harness;
    harness.prepare(4);
    const Harness::Block input { 1, 2, 3, 4 };
    harness.process(4, false, input.data(), nullptr, true);
    expect(harness.left == input && harness.right == input && harness.transport.position() == 0,
           "Input monitoring should work before recording without advancing the transport");
    harness.process(4, true, input.data(), nullptr, true, true);
    expect(harness.left == Harness::Block {} && harness.right == Harness::Block {},
           "Mute should silence the loop and live monitor");
    harness.process(4);
    expect(harness.left == input && harness.right == input,
           "Mute should leave the recording intact");
    harness.prepare(8);
    harness.process(4);
    expect(harness.left == Harness::Block {} && harness.right == Harness::Block {},
           "Preparing a new loop should reset the transport and take");
}

void tracksShareTheTransportAndMaster()
{
    Harness first;
    first.prepare(4);
    looper::LoopEngine second;
    second.prepare(4);
    const Harness::Block original { 1, 2, 3, 4 };
    const Harness::Block lateTake { 10, 20, 30, 0 };
    first.process(4, true, original.data());
    first.process(2);
    const auto priorMaster = first.left;

    const auto lateStart = first.transport.position();
    second.mix(lateTake.data(), nullptr, first.left.data(), first.right.data(), 3, lateStart,
               true, true, false, false);
    expect(first.left == priorMaster, "An unmonitored track should record without adding its live input to the master");
    first.transport.advance(3, true);
    expect(first.transport.position() == 1, "The shared transport should wrap once for all tracks");

    const auto playbackStart = first.transport.position();
    first.process(4);
    second.mix(nullptr, nullptr, first.left.data(), first.right.data(), 4, playbackStart,
               true, false, false, false);
    expect(first.left == Harness::Block { 2, 13, 24, 31 } && first.left == first.right,
           "A late take should align with the first track across the wrap and sum to stereo");

    first.process(4);
    second.mix(nullptr, nullptr, first.left.data(), first.right.data(), 4, playbackStart,
               true, false, false, true);
    expect(first.left == Harness::Block { 2, 3, 4, 1 } && first.left == first.right,
           "Muting the second track should leave the first track on the master");
}

void stoppingRewindsAndKeepsTheTake()
{
    Harness harness;
    harness.prepare(4);
    const Harness::Block input { 1, 2, 3, 4 };
    harness.process(4, true, input.data());
    harness.process(2);
    harness.transport.stop();
    harness.process(2);
    expect(harness.transport.position() == 0 && harness.left[0] == 0 && harness.right[1] == 0,
           "Stop should rewind the playhead and silence the stored loop");

    harness.transport.advance(0, true);
    harness.process(4);
    expect(harness.left == input && harness.right == input,
           "Play should resume the stored take from the start");
}

void trackVolumeDoesNotChangeRecordedAudio()
{
    looper::LoopEngine track;
    track.prepare(4, 2.0f);
    const std::array<float, 4> input { 0.125f, 0.25f, 0.375f, 0.5f };
    std::array<float, 4> left {}, right {};
    track.mix(input.data(), nullptr, left.data(), right.data(), input.size(), 0,
              true, true, true, false, 2.0f);
    expect(left == std::array<float, 4> { 0.25f, 0.5f, 0.75f, 1.0f } && left == right,
           "A track at 200 percent should double the stereo monitor signal");

    left.fill(0);
    right.fill(0);
    track.mix(nullptr, nullptr, left.data(), right.data(), input.size(), 0,
              true, false, false, false, 0.0f);
    expect(left == std::array<float, 4> { 0.25f, 0.375f, 0.375f, 0.25f },
           "A live gain change should ramp across the block");

    left.fill(0);
    right.fill(0);
    track.mix(nullptr, nullptr, left.data(), right.data(), input.size(), 0,
              true, false, false, false, 0.0f);
    expect(left == std::array<float, 4> {} && right == left,
           "Zero track gain should silence playback");

    track.mix(nullptr, nullptr, nullptr, nullptr, input.size(), 0,
              true, false, false, false, 1.0f);
    track.mix(nullptr, nullptr, left.data(), right.data(), input.size(), 0,
              true, false, false, false, 1.0f);
    expect(left == input && right == input, "Changing track gain should leave the stored take intact");
}

void retimingPreservesFoldedAudioAndUndoHistory()
{
    looper::LoopEngine track;
    track.prepare(4, 1.0f, 1);
    const float base[] { 1, 2, 3, 4 };
    const float staged[] { 4, 8 };
    track.mix(base, nullptr, nullptr, nullptr, 4, 0, true, true, false, false);
    track.mix(staged, nullptr, nullptr, nullptr, 2, 1, true, true, false, false);
    track.finishTake();

    auto retimed = track.retimed(8, 1.0f, [](const auto& layer)
    {
        std::vector<looper::StereoFrame> doubled;
        for (const auto& sample : layer)
        {
            doubled.push_back(sample);
            doubled.push_back(sample);
        }
        return doubled;
    });
    const auto history = retimed.history();
    expect(history.baseBeats == 0x0f && history.completed[0].begin == 2 && history.completed[0].end == 6,
           "Tempo changes should keep folded beats and scale staged ranges");
    const auto mixed = retimed.snapshotAudio();
    expect(mixed.size() == 8 && mixed[2].left == 6 && mixed[5].right == 11,
           "The retimed loop should include folded audio and retained passes");
    retimed.undo(false);
    const auto remaining = retimed.snapshotAudio();
    expect(remaining[2].left == 2 && remaining[5].right == 3,
           "Undo should remove the retimed pass while keeping the folded audio");
}

void trackPanOnlyAffectsTheMix()
{
    looper::LoopEngine track;
    track.prepare(4);
    const std::array<float, 4> leftInput { 1, 1, 1, 1 }, rightInput { 2, 2, 2, 2 };
    track.mix(leftInput.data(), rightInput.data(), nullptr, nullptr, 4, 0, true, true, true, false, 1.0f, -1.0f);
    std::array<float, 4> left {}, right {};
    track.mix(nullptr, nullptr, left.data(), right.data(), 4, 0, true, false, false, false, 1.0f, -1.0f);
    expect(left == leftInput && right == std::array<float, 4> {}, "Left pan should silence the right output");

    track.mix(nullptr, nullptr, nullptr, nullptr, 4, 0, false, false, false, false, 1.0f, 1.0f);
    left.fill(0);
    track.mix(nullptr, nullptr, left.data(), right.data(), 4, 0, true, false, false, false, 1.0f, 1.0f);
    expect(left == std::array<float, 4> {} && right == rightInput,
           "Right pan should reveal the original recorded right channel");
}

void undoRemovesRestoredAudio()
{
    looper::LoopEngine track;
    const std::vector<looper::StereoFrame> saved { { 0.25f, -0.5f }, { 0.125f, -0.25f } };
    track.prepare(saved.size());
    track.restoreAudio(saved);
    expect(track.history().completed[0].end == saved.size(),
           "Restored audio should appear as one completed take");

    const float overdub[] { 0.25f, 0.25f };
    track.mix(overdub, overdub, nullptr, nullptr, saved.size(), 0, true, true, false, false);
    track.undo(false);
    const auto remaining = track.snapshotAudio();
    expect(remaining.size() == saved.size() && remaining[0].left == saved[0].left
           && remaining[0].right == saved[0].right,
           "Undo should remove a new overdub before the restored audio");

    track.undo(false);
    expect(track.history().completed[0].end == 0 && track.snapshotAudio().empty(),
           "Undo should clear the restored take");
    std::array<float, 2> left {}, right {};
    track.mix(nullptr, nullptr, left.data(), right.data(), left.size(), 0, true, false, false, false);
    expect(left == std::array<float, 2> {} && right == left,
           "The removed audio should no longer play");
}

void undoCancelsOnlyTheCurrentPass()
{
    Harness harness;
    harness.prepare(4);
    const Harness::Block first { 1, 2, 3, 4 };
    const Harness::Block second { 8, 8, 8, 8 };
    harness.process(4, true, first.data());
    harness.engine.undo(true);
    expect(harness.engine.history().completed[0].end == 4,
           "Cancelling immediately after a wrap must keep the completed pass");

    harness.process(2, true, second.data());
    expect(harness.engine.history().active.end == 2, "The active lane should report its exact captured range");
    const auto position = harness.transport.position();
    harness.engine.undo(true);
    expect(harness.transport.position() == position && harness.engine.history().active.end == 0,
           "Undo should discard the active pass without moving the shared playhead");
    harness.process(4);
    expect(harness.left == Harness::Block { 3, 4, 1, 2 }, "Undo should leave the earlier pass audible");

    harness.process(1, true, second.data());
    harness.process(1);
    expect(harness.engine.history().completed[1].begin == 2 && harness.engine.history().completed[1].end == 3,
           "Ending a take mid-loop should save only its recorded range");
    harness.engine.undo(false);
    harness.process(4);
    expect(harness.left == first && harness.right == first, "Playback Undo should remove the newest completed pass");
}

void foldingPreservesAudioAndLimitsUndoDepth()
{
    constexpr std::size_t frames = 401;
    looper::LoopEngine track;
    track.prepare(frames, 1.0f, 2, 4);
    std::array<float, frames> input {}, output {};
    for (int value : { 1, 2, 4, 8 })
    {
        input.fill(static_cast<float>(value));
        track.mix(input.data(), nullptr, nullptr, nullptr, frames, 0, true, true, false, false);
    }
    expect(track.history().baseBeats == 0b1111 && track.history().completed[1].end == frames,
           "The oldest passes should join the base at the configured depth");
    track.mix(nullptr, nullptr, output.data(), nullptr, frames, 0, true, false, false, false);
    for (float value : output)
        expect(value == 15.0f, "Partially folded base and retained passes should play without duplication or gaps");

    track.undo(false);
    track.undo(false);
    track.undo(false);
    output.fill(0);
    track.mix(nullptr, nullptr, output.data(), nullptr, frames, 0, true, false, false, false);
    for (float value : output)
        expect(value == 3.0f, "Undo should retain the audio that was folded into the base");

    const float sample = 1.0f;
    for (int pass = 0; pass < 1000; ++pass)
    {
        const auto position = static_cast<std::size_t>(pass) % frames;
        track.mix(&sample, nullptr, nullptr, nullptr, 1, position, true, true, false, false);
        if (position != frames - 1)
            track.undo(true);
    }
    output.fill(0);
    track.mix(nullptr, nullptr, output.data(), nullptr, frames, 0, true, false, false, false);
    expect(output[0] == 3.0f && output[frames - 1] == 5.0f,
           "Repeatedly cancelling short takes should recycle history pages and keep only completed audio");
}

void waveformPeaksFollowTheStagingAudio()
{
    looper::LoopEngine track;
    track.prepare(384, 1.0f, 1);
    const float quiet = 0.125f, peak = -0.5f, opposite = 0.5f, third = 0.25f;
    track.mix(&quiet, &peak, nullptr, nullptr, 1, 150, true, true, false, false);
    expect(track.waveformBinCount() == 3 && track.waveformPeaks()[looper::activeWaveformLane][1] == 0.5f,
           "An active waveform should show the largest absolute peak across both channels");
    track.finishTake();
    expect(track.waveformPeaks()[1][1] == 0.5f && track.waveformPeaks()[looper::activeWaveformLane][1] == 0.0f,
           "Finishing a pass should move its waveform into the retained lane");

    track.mix(nullptr, &opposite, nullptr, nullptr, 1, 150, true, true, false, false);
    track.finishTake();
    track.mix(nullptr, nullptr, nullptr, nullptr, 1, 0, true, false, false, false);
    expect(track.waveformPeaks()[0][1] == 0.5f, "Folding should move the actual audio peak into the base waveform");

    track.mix(&third, nullptr, nullptr, nullptr, 1, 256, true, true, false, false);
    track.finishTake();
    track.mix(nullptr, nullptr, nullptr, nullptr, 1, 0, true, false, false, false);
    expect(track.waveformPeaks()[0][1] == 0.125f && track.waveformPeaks()[1][2] == 0.25f,
           "The base waveform should reflect cancellation between folded passes");
    track.undo(false);
    expect(track.waveformPeaks()[1][2] == 0.0f && track.waveformPeaks()[0][1] == 0.125f,
           "Undo should remove the retained waveform while keeping the base peak");
}

void countInEndsInsideTheCallback()
{
    looper::Metronome metronome;
    metronome.prepare(48000, 8000, 2, 4);
    std::array<float, 4010> left {}, right {};
    const auto first = metronome.renderCountIn(left.data(), right.data(), 3010, 1,
                                               looper::ClickSound::tone, 0.5f);
    const auto last = metronome.renderCountIn(left.data() + 3010, right.data() + 3010, 1000, 1,
                                              looper::ClickSound::tone, 0.5f);
    expect(first.frames == 3010 && first.beat == 4 && last.frames == 990 && last.beat == 4,
           "One count-in bar should end at the exact sample even inside a callback");
    expect(left == right && left[1] != 0.0f && left[4001] == 0.0f,
           "The count-in should add stereo click audio only before the take starts");
    expect(metronome.renderCountIn(left.data(), right.data(), 10, 1,
                                   looper::ClickSound::tone, 0.5f).frames == 0,
           "A count-in ending at a block boundary should not automatically restart");
    metronome.cancelCountIn();
    expect(metronome.renderCountIn(left.data(), right.data(), 10, 1,
                                   looper::ClickSound::wood, 0.0f).beat == 1,
           "A cancelled count-in should start again from the first beat");
}

void playbackClickFollowsTheLoopAcrossBlockBoundaries()
{
    looper::Metronome metronome;
    metronome.prepare(48000, 8001, 2, 4);
    std::array<float, 50> left {}, right {}, splitLeft {}, splitRight {};
    metronome.renderPlayback(left.data(), right.data(), 50, 7981, looper::ClickSound::bright, 0.35f);
    metronome.renderPlayback(splitLeft.data(), splitRight.data(), 23, 7981, looper::ClickSound::bright, 0.35f);
    metronome.renderPlayback(splitLeft.data() + 23, splitRight.data() + 23, 27, 3,
                             looper::ClickSound::bright, 0.35f);
    expect(left == splitLeft && right == splitRight && left[21] != 0.0f,
           "The click should wrap to the downbeat and remain continuous across callback splits");
}

void pedalMappingMatchesPressesAndKeepsBindingsUnique()
{
    using looper::PedalAction;
    using looper::pedalTrigger;
    const std::uint8_t note[] { 0x92, 60, 100 }, quietNote[] { 0x92, 60, 20 };
    const std::uint8_t zeroVelocity[] { 0x92, 60, 0 }, noteOff[] { 0x82, 60, 100 };
    const std::uint8_t cc[] { 0xb2, 64, 127 }, ccRelease[] { 0xb2, 64, 0 };
    const std::uint8_t ccOtherValue[] { 0xb2, 64, 64 }, program[] { 0xc2, 7 };
    const std::uint8_t otherChannel[] { 0x93, 60, 100 };
    looper::PedalMapping mapping;
    mapping.assign(PedalAction::previous, pedalTrigger(note, 3));
    mapping.assign(PedalAction::next, pedalTrigger(cc, 3));
    mapping.assign(PedalAction::record, pedalTrigger(program, 2));
    expect(mapping.find(pedalTrigger(quietNote, 3)) == PedalAction::previous
           && mapping.find(pedalTrigger(cc, 3)) == PedalAction::next
           && mapping.find(pedalTrigger(program, 2)) == PedalAction::record,
           "Pedal mappings should handle Note On, CC and Program Change");
    expect(mapping.find(pedalTrigger(noteOff, 3)) == PedalAction::none
           && mapping.find(pedalTrigger(zeroVelocity, 3)) == PedalAction::none
           && mapping.find(pedalTrigger(ccRelease, 3)) == PedalAction::none
           && mapping.find(pedalTrigger(ccOtherValue, 3)) == PedalAction::none
           && mapping.find(pedalTrigger(otherChannel, 3)) == PedalAction::none,
           "Releases, other CC values and other channels should not trigger a binding");
    expect(mapping.reserves(ccRelease, 3) && mapping.reserves(noteOff, 3)
           && mapping.reserves(ccOtherValue, 3) && !mapping.reserves(otherChannel, 3),
           "Mapped controls should stay out of the effect MIDI stream, including releases");
    const std::uint8_t expressionMinimum[] { 0xb2, 11, 0 }, expressionMaximum[] { 0xb2, 11, 127 };
    expect(!mapping.reserves(expressionMinimum, 3) && !mapping.reserves(expressionMaximum, 3),
           "An unmapped expression control should pass through at both ends of its range");
    mapping.assign(PedalAction::record, pedalTrigger(note, 3));
    expect(mapping.get(PedalAction::previous) == 0
           && mapping.find(pedalTrigger(note, 3)) == PedalAction::record,
           "Learning a used trigger should move it to the newly selected action");
    mapping.assign(PedalAction::record, 0);
    expect(mapping.find(pedalTrigger(note, 3)) == PedalAction::none,
           "A cleared mapping should stop matching its trigger");
}
}

int main()
{
    stereoRecordingAndImmediateEdits();
    monitoringAndMute();
    tracksShareTheTransportAndMaster();
    stoppingRewindsAndKeepsTheTake();
    trackVolumeDoesNotChangeRecordedAudio();
    retimingPreservesFoldedAudioAndUndoHistory();
    trackPanOnlyAffectsTheMix();
    undoRemovesRestoredAudio();
    undoCancelsOnlyTheCurrentPass();
    foldingPreservesAudioAndLimitsUndoDepth();
    waveformPeaksFollowTheStagingAudio();
    countInEndsInsideTheCallback();
    playbackClickFollowsTheLoopAcrossBlockBoundaries();
    pedalMappingMatchesPressesAndKeepsBindingsUnique();
}
