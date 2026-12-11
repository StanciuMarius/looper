#include "EffectSlot.h"

juce::Array<juce::PluginDescription> EffectSlot::scan()
{
    juce::VST3PluginFormat format;
    auto paths = format.getDefaultLocationsToSearch();
   #if JUCE_WINDOWS
    const auto vstPlugins = juce::File::getSpecialLocation(juce::File::globalApplicationsDirectory)
                                .getChildFile("VstPlugins");
    if (vstPlugins.isDirectory())
        paths.addIfNotAlreadyThere(vstPlugins);
   #endif
    juce::Array<juce::PluginDescription> effects;
    for (const auto& path : format.searchPathsForPlugins(paths, true, false))
    {
        juce::OwnedArray<juce::PluginDescription> descriptions;
        format.findAllTypesForFile(descriptions, path);
        for (const auto* description : descriptions)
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
    const auto hasInput = !layout.inputBuses.isEmpty();
    const auto hasOutput = !layout.outputBuses.isEmpty();
    for (auto& bus : layout.inputBuses)
        bus = juce::AudioChannelSet::disabled();
    for (auto& bus : layout.outputBuses)
        bus = juce::AudioChannelSet::disabled();
    if (hasInput)
        layout.inputBuses.set(0, juce::AudioChannelSet::stereo());
    if (hasOutput)
        layout.outputBuses.set(0, juce::AudioChannelSet::stereo());
    if (!instance->setBusesLayout(layout))
    {
        error = "The plugin could not be configured with stereo audio buses.";
        return {};
    }
    if (!hasOutput && !instance->acceptsMidi() && !instance->producesMidi())
    {
        error = "The plugin has no supported audio or MIDI processing.";
        return {};
    }
    return instance;
}

void EffectSlot::prepare(double sampleRate, int blockSize)
{
    if (plugin == nullptr)
        return;

    audioInputs = plugin->getTotalNumInputChannels();
    audioOutputs = plugin->getTotalNumOutputChannels();
    acceptsMidi = plugin->acceptsMidi();
    producesMidi = plugin->producesMidi();
    scratch.setSize(juce::jmax(audioInputs, audioOutputs), blockSize);
    pluginMidi.ensureSize(4096);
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

    if (audioInputs > 0 && left != nullptr)
    {
        scratch.copyFrom(0, 0, left, frames);
        scratch.copyFrom(1, 0, right != nullptr ? right : left, frames);
    }
    else
    {
        scratch.clear(0, frames);
    }

    juce::AudioBuffer<float> block(scratch.getArrayOfWritePointers(), scratch.getNumChannels(), frames);
    if (acceptsMidi && producesMidi)
    {
        plugin->processBlock(block, midi);
    }
    else
    {
        pluginMidi.clear();
        if (acceptsMidi)
            pluginMidi.addEvents(midi, 0, frames, 0);
        plugin->processBlock(block, pluginMidi);
        if (producesMidi)
            midi.addEvents(pluginMidi, 0, frames, 0);
    }

    if (audioOutputs > 0)
    {
        // A generator adds audio without consuming the incoming signal.
        if (audioInputs == 0 && left != nullptr)
        {
            block.addFrom(0, 0, left, frames);
            block.addFrom(1, 0, right != nullptr ? right : left, frames);
        }
        left = block.getReadPointer(0);
        right = block.getReadPointer(1);
    }
    return true;
}
