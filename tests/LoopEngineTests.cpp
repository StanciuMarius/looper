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
    Block left {}, right {};

    void process(std::size_t frames, bool recording = false,
                 RecordMode mode = RecordMode::overdub,
                 const float* inputLeft = nullptr, const float* inputRight = nullptr,
                 bool monitor = false, bool muted = false)
    {
        engine.process(inputLeft, inputRight, left.data(), right.data(), frames,
                       recording, mode, monitor, muted);
    }
};

void stereoRecordingAndImmediateEdits()
{
    Harness harness;
    harness.engine.prepare(4);
    const Harness::Block guitar { 1, 2, 3, 4 };
    const Harness::Block otherChannel { 10, 20, 30, 40 };
    harness.process(3);
    expect(harness.engine.position() == 0, "The first take should start at the loop origin");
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
    harness.engine.prepare(4);
    const Harness::Block input { 1, 2, 3, 4 };
    harness.process(4, false, RecordMode::overdub, input.data(), nullptr, true);
    expect(harness.left == input && harness.right == input && harness.engine.position() == 0,
           "Input monitoring should work before recording without advancing the transport");
    harness.process(4, true, RecordMode::overdub, input.data(), nullptr, true, true);
    expect(harness.left == Harness::Block {} && harness.right == Harness::Block {},
           "Mute should silence the loop and live monitor");
    harness.process(4);
    expect(harness.left == input && harness.right == input,
           "Mute should leave the recording intact");
    harness.engine.prepare(8);
    harness.process(4);
    expect(harness.left == Harness::Block {} && harness.right == Harness::Block {},
           "Preparing a new loop should reset the transport and take");
}
}

int main()
{
    stereoRecordingAndImmediateEdits();
    monitoringAndMute();
}
