#include "LoopEngine.h"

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
}

int main()
{
    stereoRecordingAndImmediateEdits();
    monitoringAndMute();
    tracksShareTheTransportAndMaster();
    stoppingRewindsAndKeepsTheTake();
}
