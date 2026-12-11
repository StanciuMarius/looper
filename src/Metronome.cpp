#include "Metronome.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace looper
{
namespace
{
constexpr double tau = 6.283185307179586;
struct ClickVoice
{
    double frequency, overtoneRatio, overtoneLevel, decay, duration, noiseLevel;
};

constexpr std::array<ClickVoice, clickSoundNames.size()> voices {{
    {  920.0, 1.71, 0.00, 145.0, 0.034, 0.00 }, // Tone
    { 1450.0, 1.71, 0.38, 230.0, 0.034, 0.00 }, // Wood
    { 2250.0, 1.71, 0.22, 145.0, 0.034, 0.00 }, // Bright
    { 1750.0, 2.17, 0.32, 235.0, 0.022, 0.55 }, // Rimshot
    {  820.0, 1.51, 0.85,  86.0, 0.055, 0.00 }, // Cowbell
    { 2800.0, 2.00, 0.24,  92.0, 0.046, 0.00 }  // Digital
}};
}

void Metronome::prepare(double sampleRate, std::size_t frames, int bars, int meter)
{
    loopFrames = frames;
    loopBars = bars;
    beatsPerBar = meter;
    cancelCountIn();
    for (std::size_t sound = 0; sound < clicks.size(); ++sound)
        for (std::size_t accent = 0; accent < clicks[sound].size(); ++accent)
        {
            const auto& voice = voices[sound];
            const auto samples = static_cast<std::size_t>(std::ceil(sampleRate * voice.duration));
            auto& click = clicks[sound][accent];
            click.resize(samples);
            const auto frequency = std::min(sampleRate * 0.45, voice.frequency * (accent == 1 ? 1.35 : 1.0));
            const auto overtone = std::min(sampleRate * 0.45, frequency * voice.overtoneRatio);
            std::uint32_t noiseState = 1;
            double previousNoise = 0.0;
            const auto gain = accent == 1 ? 0.72 : 0.48;
            for (std::size_t i = 0; i < click.size(); ++i)
            {
                const auto time = static_cast<double>(i) / sampleRate;
                const auto phase = tau * frequency * time;
                const auto envelope = std::exp(-time * voice.decay)
                                    * (1.0 - static_cast<double>(i) / static_cast<double>(samples));
                noiseState = noiseState * 1664525u + 1013904223u;
                const auto noise = static_cast<double>(noiseState >> 16) / 32768.0 - 1.0;
                const auto wave = std::sin(phase) + voice.overtoneLevel * std::sin(tau * overtone * time)
                    + voice.noiseLevel * (noise - previousNoise) * std::exp(-time * 450.0);
                previousNoise = noise;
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
