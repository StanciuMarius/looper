#include "Metronome.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace looper
{
namespace
{
constexpr double tau = 6.283185307179586;
constexpr std::array<double, 3> frequencies { 920.0, 1450.0, 2250.0 };
constexpr std::array<double, 3> overtones { 0.0, 0.38, 0.22 };
}

void Metronome::prepare(double sampleRate, std::size_t frames, int bars, int meter)
{
    loopFrames = frames;
    loopBars = bars;
    beatsPerBar = meter;
    cancelCountIn();
    const auto samples = static_cast<std::size_t>(std::ceil(sampleRate * 0.034));
    for (std::size_t sound = 0; sound < clicks.size(); ++sound)
        for (std::size_t accent = 0; accent < clicks[sound].size(); ++accent)
        {
            auto& click = clicks[sound][accent];
            click.resize(samples);
            const auto frequency = frequencies[sound] * (accent == 1 ? 1.35 : 1.0);
            const auto gain = accent == 1 ? 0.72 : 0.48;
            for (std::size_t i = 0; i < click.size(); ++i)
            {
                const auto time = static_cast<double>(i) / sampleRate;
                const auto phase = tau * frequency * time;
                const auto envelope = std::exp(-time * (sound == 1 ? 230.0 : 145.0))
                                    * (1.0 - static_cast<double>(i) / static_cast<double>(samples));
                const auto wave = std::sin(phase) + overtones[sound] * std::sin(phase * 1.71);
                click[i] = static_cast<float>(gain * envelope * wave);
            }
        }
}

void Metronome::cancelCountIn() noexcept
{
    countFrames = 0;
    countPosition = 0;
    countBeats = 0;
}

Metronome::CountInBlock Metronome::renderCountIn(float* left, float* right, std::size_t frames,
                                                int bars, ClickSound sound, float level) noexcept
{
    if (bars <= 0 || loopFrames == 0)
        return {};
    if (countFrames == 0)
    {
        countBeats = bars * beatsPerBar;
        countFrames = (static_cast<std::uint64_t>(loopFrames) * bars + loopBars / 2) / loopBars;
    }
    const auto length = std::min(frames, countFrames - countPosition);
    if (length == 0)
        return {};
    render(left, right, length, countPosition, countFrames, countBeats, sound, level);
    countPosition += length;
    const auto lastBeat = (static_cast<std::uint64_t>(countPosition - 1) * countBeats) / countFrames;
    return { length, static_cast<int>(lastBeat) + 1 };
}

void Metronome::renderPlayback(float* left, float* right, std::size_t frames, std::size_t position,
                               ClickSound sound, float level) const noexcept
{
    if (loopFrames != 0)
        render(left, right, frames, position, loopFrames, loopBars * beatsPerBar, sound, level);
}

void Metronome::render(float* left, float* right, std::size_t frames, std::size_t position,
                       std::size_t cycleFrames, int beats, ClickSound sound, float level) const noexcept
{
    if (level == 0.0f)
        return;
    const auto& pair = clicks[static_cast<std::size_t>(sound)];
    std::size_t offset = 0;
    while (offset < frames)
    {
        const auto beat = static_cast<std::uint64_t>(position) * beats / cycleFrames;
        const auto start = (beat * cycleFrames + beats - 1) / beats;
        const auto end = ((beat + 1) * cycleFrames + beats - 1) / beats;
        const auto span = std::min(frames - offset, static_cast<std::size_t>(end - position));
        const auto& click = pair[beat % beatsPerBar == 0 ? 1 : 0];
        const auto clickOffset = static_cast<std::size_t>(position - start);
        for (std::size_t i = 0; i < span && clickOffset + i < click.size(); ++i)
        {
            const auto sample = click[clickOffset + i] * level;
            left[offset + i] += sample;
            right[offset + i] += sample;
        }
        position += span;
        if (position == cycleFrames)
            position = 0;
        offset += span;
    }
}
}
