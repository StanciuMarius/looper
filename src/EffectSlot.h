#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

class EffectSlot
{
public:
    static juce::Array<juce::PluginDescription> scan();

    // Replace the instance while the audio callback is detached.
    static std::unique_ptr<juce::AudioPluginInstance> load(const juce::PluginDescription&,
                                                            double sampleRate, int blockSize,
                                                            juce::String& error);
    void set(std::unique_ptr<juce::AudioPluginInstance> next) { plugin = std::move(next); }
    juce::AudioPluginInstance* get() const noexcept { return plugin.get(); }

    void prepare(double sampleRate, int blockSize);
    void release();
    bool process(const float*& left, const float*& right, int frames);

private:
    std::unique_ptr<juce::AudioPluginInstance> plugin;
    juce::AudioBuffer<float> scratch;
    juce::MidiBuffer midi;
    bool prepared = false;
};
