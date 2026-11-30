#pragma once

#include "MidiMapping.h"

#include <juce_audio_utils/juce_audio_utils.h>

class MidiSetup final : public juce::Component, private juce::MidiInputCallback
{
public:
    MidiSetup();
    ~MidiSetup() override;

    void resized() override;
    void visibilityChanged() override;
    looper::PedalAction poll(bool live);

private:
    void handleIncomingMidiMessage(juce::MidiInput*, const juce::MidiMessage&) override;
    void refreshDevices();
    void selectDevice(const juce::String& identifier);
    void updateMappings();
    void assign(looper::PedalAction, std::uint32_t trigger);

    juce::PropertiesFile preferences;
    juce::Array<juce::MidiDeviceInfo> devices;
    juce::String selectedDevice;
    std::unique_ptr<juce::MidiInput> input;
    looper::PedalMapping mapping;
    looper::PedalAction learning = looper::PedalAction::none;
    std::array<std::uint32_t, 128> pending {};
    juce::AbstractFifo queue { static_cast<int>(pending.size()) };

    juce::Label deviceLabel, status;
    juce::ComboBox deviceBox;
    juce::TextButton refreshButton { "Refresh" };
    std::array<juce::Label, 3> actions, bindings;
    std::array<juce::TextButton, 3> learnButtons, clearButtons;
};
