#include "LoopEngine.h"

namespace looper
{
void LoopEngine::prepare(std::size_t loopFrames)
{
    loop.assign(loopFrames, StereoFrame{});
    playhead = 0;
    started = false;
}

void LoopEngine::process(const float* inputLeft, const float* inputRight,
                         float* outputLeft, float* outputRight, std::size_t frames,
                         bool recording, RecordMode mode, bool monitor, bool muted) noexcept
{
    started |= recording && !loop.empty();

    for (std::size_t i = 0; i < frames; ++i)
    {
        const auto left = inputLeft ? inputLeft[i] : 0.0f;
        const StereoFrame input { left, inputRight ? inputRight[i] : left };
        StereoFrame playback;

        if (started)
        {
            auto& stored = loop[playhead];
            playback = stored;
            if (recording)
            {
                if (mode == RecordMode::overwrite)
                    playback = {};

                stored = { playback.left + input.left, playback.right + input.right };
            }

            if (++playhead == loop.size())
                playhead = 0;
        }

        const auto live = recording || monitor ? input : StereoFrame{};
        if (outputLeft)
            outputLeft[i] = muted ? 0.0f : playback.left + live.left;
        if (outputRight)
            outputRight[i] = muted ? 0.0f : playback.right + live.right;
    }
}
}
