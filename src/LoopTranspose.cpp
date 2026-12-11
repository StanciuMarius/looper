#include "LoopTranspose.h"

#include <signalsmith-stretch/signalsmith-stretch.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>

namespace looper
{
std::vector<StereoFrame> transposeLoop(const std::vector<StereoFrame>& source, double sampleRate, int semitones)
{
    if (source.empty() || semitones == 0)
        return source;

    signalsmith::stretch::SignalsmithStretch<float> stretch;
    stretch.presetDefault(2, static_cast<float>(sampleRate));
    stretch.setTransposeSemitones(static_cast<float>(semitones));

    // Prime the shifter with audio from the end of the loop and discard its delay.
    // Feed the start again when rendering the tail so the processor sees a continuous loop.
    const auto length = source.size();
    const auto warmup = static_cast<std::size_t>(stretch.blockSamples() + stretch.intervalSamples());
    const auto delay = static_cast<std::size_t>(stretch.inputLatency() + stretch.outputLatency());
    const auto firstOutput = warmup + delay;
    const auto seam = std::min(length / 4, static_cast<std::size_t>(std::llround(sampleRate * 0.005)));
    const auto total = firstOutput + length + seam;
    auto readPosition = (length - warmup % length) % length;

    constexpr int blockSize = 4096;
    std::array<float, blockSize> inLeft {}, inRight {}, outLeft {}, outRight {};
    const float* input[] { inLeft.data(), inRight.data() };
    float* output[] { outLeft.data(), outRight.data() };
    std::vector<StereoFrame> rendered(length);
    for (std::size_t offset = 0; offset < total;)
    {
        const auto count = static_cast<int>(std::min(total - offset, static_cast<std::size_t>(blockSize)));
        for (int i = 0; i < count; ++i)
        {
            const auto frame = source[readPosition];
            inLeft[i] = frame.left;
            inRight[i] = frame.right;
            if (++readPosition == length)
                readPosition = 0;
        }
        stretch.process(input, count, output, count);
        for (int i = 0; i < count; ++i)
        {
            if (offset + i < firstOutput)
                continue;
            const auto position = offset + i - firstOutput;
            const StereoFrame frame { outLeft[i], outRight[i] };
            if (!std::isfinite(frame.left) || !std::isfinite(frame.right))
                throw std::runtime_error("Pitch shifter produced invalid audio");
            if (position < length)
                rendered[position] = frame;
            else
            {
                const auto index = position - length;
                const auto blend = static_cast<float>(index) / static_cast<float>(seam);
                auto& start = rendered[index];
                start.left = frame.left + (start.left - frame.left) * blend;
                start.right = frame.right + (start.right - frame.right) * blend;
            }
        }
        offset += count;
    }
    return rendered;
}
std::vector<StereoFrame> stretchLoop(const std::vector<StereoFrame>& source, double sampleRate, std::size_t newLength)
{
    if (source.size() == newLength)
        return source;
    if (source.empty() || newLength == 0)
        throw std::invalid_argument("Invalid loop duration");

    signalsmith::stretch::SignalsmithStretch<float> stretch;
    stretch.presetDefault(2, static_cast<float>(sampleRate));
    const auto rate = static_cast<double>(source.size()) / static_cast<double>(newLength);
    const auto outputPadding = static_cast<std::size_t>(
        std::ceil((stretch.seekLength() + stretch.inputLatency()) / rate)) + stretch.outputLatency();
    const auto inputPadding = static_cast<std::size_t>(std::llround(outputPadding * rate));

    // Tile the signal on both sides so the time stretch sees the loop boundary.
    struct PeriodicInput
    {
        struct Channel
        {
            const std::vector<StereoFrame>& frames;
            std::size_t start;
            float StereoFrame::* sample;

            float operator[](int index) const
            {
                return frames[(start + static_cast<std::size_t>(index)) % frames.size()].*sample;
            }
        };
        const std::vector<StereoFrame>& frames;
        std::size_t start;
        Channel operator[](int channel) const
        {
            return { frames, start, channel == 0 ? &StereoFrame::left : &StereoFrame::right };
        }
    };
    const PeriodicInput input { source, (source.size() - inputPadding % source.size()) % source.size() };

    struct StereoOutput
    {
        struct Channel
        {
            StereoFrame* frames;
            float StereoFrame::* sample;
            float& operator[](int index) const { return frames[index].*sample; }
        };
        StereoFrame* frames;
        Channel operator[](int channel) const
        {
            return { frames, channel == 0 ? &StereoFrame::left : &StereoFrame::right };
        }
    };

    std::vector<StereoFrame> padded(newLength + 2 * outputPadding);
    const StereoOutput output { padded.data() };
    if (!stretch.exact(input, static_cast<int>(source.size() + 2 * inputPadding),
                       output, static_cast<int>(padded.size())))
        throw std::runtime_error("Could not stretch the loop");
    std::vector<StereoFrame> rendered(padded.begin() + outputPadding, padded.begin() + outputPadding + newLength);
    const auto seam = std::min(newLength / 4, static_cast<std::size_t>(std::llround(sampleRate * 0.005)));
    for (std::size_t index = 0; index < seam; ++index)
    {
        const auto continuation = padded[outputPadding + newLength + index];
        const auto blend = static_cast<float>(index) / static_cast<float>(seam);
        auto& start = rendered[index];
        start.left = continuation.left + (start.left - continuation.left) * blend;
        start.right = continuation.right + (start.right - continuation.right) * blend;
    }
    if (std::any_of(rendered.begin(), rendered.end(), [](const StereoFrame& frame)
        { return !std::isfinite(frame.left) || !std::isfinite(frame.right); }))
        throw std::runtime_error("Time stretch produced invalid audio");
    return rendered;
}

}
