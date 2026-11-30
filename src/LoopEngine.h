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

class LoopEngine
{
public:
    // Call while processing is stopped. All storage is allocated here.
    void prepare(std::size_t loopFrames);
    void process(const float* inputLeft, const float* inputRight,
                 float* outputLeft, float* outputRight, std::size_t frames,
                 bool recording, RecordMode mode, bool monitor, bool muted) noexcept;

    std::size_t position() const noexcept { return playhead; }

private:
    std::vector<StereoFrame> loop;
    std::size_t playhead = 0;
    bool started = false;
};
}
