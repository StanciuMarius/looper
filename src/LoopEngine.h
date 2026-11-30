#pragma once

#include <cstddef>
#include <vector>

namespace looper
{
struct StereoFrame
{
    float left = 0.0f;
    float right = 0.0f;
};

enum class RecordMode { overdub, overwrite };

class LoopTransport
{
public:
    void prepare(std::size_t frames) noexcept;
    void advance(std::size_t frames, bool start) noexcept;
    void stop() noexcept;
    std::size_t position() const noexcept { return playhead; }
    bool isRunning() const noexcept { return running; }

private:
    std::size_t length = 0;
    std::size_t playhead = 0;
    bool running = false;
};

class LoopEngine
{
public:
    // Call while processing is stopped. All storage is allocated here.
    void prepare(std::size_t loopFrames);
    // Mix this track into a stereo master at the shared block start position.
    void mix(const float* inputLeft, const float* inputRight,
             float* outputLeft, float* outputRight, std::size_t frames, std::size_t position,
             bool playing, bool recording, RecordMode mode, bool monitor, bool muted) noexcept;

private:
    std::vector<StereoFrame> loop;
};
}
