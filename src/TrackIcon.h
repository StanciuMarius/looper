#pragma once

#include <juce_graphics/juce_graphics.h>

#include <cstring>

struct TrackIcon
{
    static constexpr std::size_t maxPngBytes = 4 * 1024 * 1024;

    juce::MemoryBlock png;
    juce::Image image;

    static TrackIcon fromPng(juce::MemoryBlock bytes)
    {
        const auto* header = static_cast<const char*>(bytes.getData());
        if (bytes.getSize() < 24 || bytes.getSize() > maxPngBytes
            || std::memcmp(header, "\x89PNG\r\n\x1a\n", 8) != 0
            || std::memcmp(header + 12, "IHDR", 4) != 0)
            return {};

        const auto width = juce::ByteOrder::bigEndianInt(header + 16);
        const auto height = juce::ByteOrder::bigEndianInt(header + 20);
        if (width == 0 || height == 0 || width > 2048 || height > 2048)
            return {};

        juce::MemoryInputStream input(bytes, false);
        juce::PNGImageFormat format;
        auto image = format.decodeImage(input);
        if (!image.isValid())
            return {};

        const auto edge = juce::jmax(image.getWidth(), image.getHeight());
        if (edge > 256)
        {
            image = image.rescaled(juce::jmax(1, image.getWidth() * 256 / edge),
                                   juce::jmax(1, image.getHeight() * 256 / edge));
            juce::MemoryOutputStream output;
            if (!format.writeImageToStream(image, output))
                return {};
            bytes = output.getMemoryBlock();
        }
        return { std::move(bytes), std::move(image) };
    }
};
