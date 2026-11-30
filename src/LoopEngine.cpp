#include "LoopEngine.h"

namespace looper
{
void LoopTransport::prepare(std::size_t frames) noexcept
{
    length = frames;
    stop();
}

void LoopTransport::stop() noexcept
{
    playhead = 0;
    running = false;
}

void LoopTransport::advance(std::size_t frames, bool start) noexcept
{
    running |= start && length != 0;
    if (running)
        playhead = (playhead + frames) % length;
}

void LoopEngine::prepare(std::size_t loopFrames)
{
    loop.assign(loopFrames, StereoFrame{});
}

void LoopEngine::mix(const float* inputLeft, const float* inputRight,
                     float* outputLeft, float* outputRight, std::size_t frames,
                     std::size_t position, bool playing, bool recording, RecordMode mode,
                     bool monitor, bool muted) noexcept
{
    for (std::size_t i = 0; i < frames; ++i)
    {
        const auto left = inputLeft ? inputLeft[i] : 0.0f;
        const StereoFrame input { left, inputRight ? inputRight[i] : left };
        StereoFrame playback;

        if ((playing || recording) && !loop.empty())
        {
            auto& stored = loop[position];
            playback = stored;
            if (recording)
            {
                if (mode == RecordMode::overwrite)
                    playback = {};

                stored = { playback.left + input.left, playback.right + input.right };
            }

            if (++position == loop.size())
                position = 0;
        }

        const auto live = recording || monitor ? input : StereoFrame{};
        if (!muted && outputLeft)
            outputLeft[i] += playback.left + live.left;
        if (!muted && outputRight)
            outputRight[i] += playback.right + live.right;
    }
}
}
