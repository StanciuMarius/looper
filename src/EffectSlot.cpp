#include "EffectSlot.h"

juce::Array<juce::PluginDescription> EffectSlot::scan()
{
    juce::VST3PluginFormat format;
    const auto paths = format.getDefaultLocationsToSearch();
    juce::Array<juce::PluginDescription> effects;
    for (const auto& path : format.searchPathsForPlugins(paths, true, false))
    {
        juce::OwnedArray<juce::PluginDescription> descriptions;
        format.findAllTypesForFile(descriptions, path);
        for (const auto* description : descriptions)
            if (!description->isInstrument && description->numInputChannels > 0
                && description->numOutputChannels > 0)
                effects.add(*description);
    }
    return effects;
}

std::unique_ptr<juce::AudioPluginInstance> EffectSlot::load(
    const juce::PluginDescription& description, double sampleRate, int blockSize, juce::String& error)
{
    juce::AudioPluginFormatManager formats;
    formats.addFormat(std::make_unique<juce::VST3PluginFormat>());
    auto instance = formats.createPluginInstance(description, sampleRate, blockSize, error);
    if (instance == nullptr)
        return {};

    auto layout = instance->getBusesLayout();
    for (auto& bus : layout.inputBuses)
        bus = juce::AudioChannelSet::disabled();
    for (auto& bus : layout.outputBuses)
        bus = juce::AudioChannelSet::disabled();
    layout.inputBuses.set(0, juce::AudioChannelSet::stereo());
    layout.outputBuses.set(0, juce::AudioChannelSet::stereo());
    if (!instance->setBusesLayout(layout))
    {
        error = "This effect does not support stereo input and output.";
        return {};
    }
    return instance;
}

void EffectSlot::prepare(double sampleRate, int blockSize)
{
    if (plugin == nullptr)
        return;

    scratch.setSize(2, blockSize);
    plugin->setRateAndBufferSizeDetails(sampleRate, blockSize);
    plugin->prepareToPlay(sampleRate, blockSize);
    prepared = true;
}

void EffectSlot::release()
{
    if (prepared)
    {
        prepared = false;
        plugin->releaseResources();
    }
}

bool EffectSlot::process(const float*& left, const float*& right, int frames, juce::MidiBuffer& midi)
{
    if (plugin == nullptr)
        return true;
    if (!prepared || frames > scratch.getNumSamples() || plugin->isSuspended())
        return false;

    if (left != nullptr)
    {
        scratch.copyFrom(0, 0, left, frames);
        scratch.copyFrom(1, 0, right != nullptr ? right : left, frames);
    }
    else
    {
        scratch.clear(0, frames);
    }
    juce::AudioBuffer<float> block(scratch.getArrayOfWritePointers(), 2, frames);
    plugin->processBlock(block, midi);
    left = block.getReadPointer(0);
    right = block.getReadPointer(1);
    return true;
}
