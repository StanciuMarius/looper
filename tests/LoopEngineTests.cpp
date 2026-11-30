#include "LoopEngine.h"
#include "Metronome.h"
#include "MidiMapping.h"

#include <array>
#include <cstdlib>
#include <iostream>

namespace
{
using looper::RecordMode;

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
                 RecordMode mode = RecordMode::overdub,
                 const float* inputLeft = nullptr, const float* inputRight = nullptr,
                 bool monitor = false, bool muted = false)
    {
        left.fill(0.0f);
        right.fill(0.0f);
        engine.mix(inputLeft, inputRight, left.data(), right.data(), frames, transport.position(),
                   transport.isRunning(), recording, mode, monitor, muted);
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
    harness.process(4, true, RecordMode::overdub, guitar.data(), otherChannel.data());
    expect(harness.left == guitar && harness.right == otherChannel,
           "Recording should monitor the stereo input once");
    harness.process(4);
    expect(harness.left == guitar && harness.right == otherChannel,
           "Playback should repeat the recorded stereo take");

    harness.process(3);
    const Harness::Block extra { 5, 6, 0, 0 };
    harness.process(2, true, RecordMode::overdub, extra.data());
    expect(harness.left[0] == 9 && harness.left[1] == 7 && harness.right[0] == 45,
           "Overdub should start mid-loop, wrap and duplicate mono input");
    harness.process(1, true, RecordMode::overwrite);
    expect(harness.left[0] == 0 && harness.right[0] == 0,
           "Overwrite should replace the current frame, including with silence");
    harness.process(4);
    expect(harness.left == Harness::Block { 3, 9, 7, 0 }
           && harness.right == Harness::Block { 30, 45, 16, 0 },
           "Playback should preserve untouched frames and include both edits");
}

void monitoringAndMute()
{
    Harness harness;
    harness.prepare(4);
    const Harness::Block input { 1, 2, 3, 4 };
    harness.process(4, false, RecordMode::overdub, input.data(), nullptr, true);
    expect(harness.left == input && harness.right == input && harness.transport.position() == 0,
           "Input monitoring should work before recording without advancing the transport");
    harness.process(4, true, RecordMode::overdub, input.data(), nullptr, true, true);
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
    first.process(4, true, RecordMode::overdub, original.data());
    first.process(2);

    const auto lateStart = first.transport.position();
    second.mix(lateTake.data(), nullptr, first.left.data(), first.right.data(), 3, lateStart,
               true, true, RecordMode::overdub, false, false);
    first.transport.advance(3, true);
    expect(first.transport.position() == 1, "The shared transport should wrap once for all tracks");

    const auto playbackStart = first.transport.position();
    first.process(4);
    second.mix(nullptr, nullptr, first.left.data(), first.right.data(), 4, playbackStart,
               true, false, RecordMode::overdub, false, false);
    expect(first.left == Harness::Block { 2, 13, 24, 31 } && first.left == first.right,
           "A late take should align with the first track across the wrap and sum to stereo");

    first.process(4);
    second.mix(nullptr, nullptr, first.left.data(), first.right.data(), 4, playbackStart,
               true, false, RecordMode::overdub, false, true);
    expect(first.left == Harness::Block { 2, 3, 4, 1 } && first.left == first.right,
           "Muting the second track should leave the first track on the master");
}

void stoppingRewindsAndKeepsTheTake()
{
    Harness harness;
    harness.prepare(4);
    const Harness::Block input { 1, 2, 3, 4 };
    harness.process(4, true, RecordMode::overdub, input.data());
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
    countInEndsInsideTheCallback();
    playbackClickFollowsTheLoopAcrossBlockBoundaries();
    pedalMappingMatchesPressesAndKeepsBindingsUnique();
}
