#pragma once

#include <array>
#include <cstddef>
#include <vector>

namespace looper
{
enum class ClickSound { tone, wood, bright, rimshot, cowbell, digital };
constexpr std::array clickSoundNames { "Tone", "Wood", "Bright", "Rimshot", "Cowbell", "Digital" };
constexpr float maxClickLevel = 2.0f;

class Metronome
{
public:
    struct CountInBlock
    {
        std::size_t frames = 0;
        int beat = 0;
    };

    void prepare(double sampleRate, std::size_t loopFrames, int bars, int beatsPerBar);
    void cancelCountIn() noexcept;
    CountInBlock renderCountIn(float* left, float* right, std::size_t frames, int bars,
                               ClickSound sound, float level) noexcept;
    void renderPlayback(float* left, float* right, std::size_t frames, std::size_t position,
                        ClickSound sound, float level) const noexcept;

private:
    void render(float* left, float* right, std::size_t frames, std::size_t position,
                std::size_t cycleFrames, int beats, ClickSound sound, float level) const noexcept;

    std::array<std::array<std::vector<float>, 2>, clickSoundNames.size()> clicks;
    std::size_t loopFrames = 0;
    std::size_t countFrames = 0;
    std::size_t countPosition = 0;
    int loopBars = 0;
    int beatsPerBar = 0;
    int countBeats = 0;
};
}
