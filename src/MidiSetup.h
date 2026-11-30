#pragma once

#include "MidiMapping.h"
#include "LoopEngine.h"

#include <juce_audio_utils/juce_audio_utils.h>

class MidiSetup final : public juce::Component, private juce::MidiInputCallback
{
public:
    struct Config
    {
        juce::String device;
        looper::PedalMapping mapping;
    };

    struct TrackInput
    {
        juce::String device;
        int channel = 0;
    };

    MidiSetup();
    ~MidiSetup() override;

    void resized() override;
    void visibilityChanged() override;
    looper::PedalAction poll(bool live);
    Config getConfig() const { return { selectedDevice, mapping }; }
    void setConfig(const Config&);
    void setTrackInputs(const std::array<TrackInput, looper::maxTracks>&);
    void collectTrackMidi(int track, juce::MidiBuffer& buffer);
    bool isInputOpen(const juce::String& identifier) const;

private:
    void handleIncomingMidiMessage(juce::MidiInput*, const juce::MidiMessage&) override;
    void refreshDevices();
    void selectDevice(const juce::String& identifier);
    void updateMappings();
    void assign(looper::PedalAction, std::uint32_t trigger);
    void reconcileInputs();

    struct TrackMidiQueue
    {
        struct Event
        {
            std::array<std::uint8_t, 3> bytes {};
            int size = 0;
            unsigned generation = 0;
        };
        std::array<Event, 128> pending;
        juce::AbstractFifo queue { static_cast<int>(pending.size()) };
        std::atomic<unsigned> generation { 0 };
    };

    juce::Array<juce::MidiDeviceInfo> devices;
    juce::String selectedDevice;
    std::vector<std::unique_ptr<juce::MidiInput>> inputs;
    std::array<TrackInput, looper::maxTracks> trackInputs;
    std::array<TrackMidiQueue, looper::maxTracks> trackQueues;
    looper::PedalMapping mapping;
    // Serialize MIDI producers and routing updates. The audio consumer never takes this lock.
    juce::CriticalSection routingLock;
    looper::PedalAction learning = looper::PedalAction::none;
    std::array<std::uint32_t, 128> pending {};
    juce::AbstractFifo queue { static_cast<int>(pending.size()) };

    juce::Label deviceLabel, status;
    juce::ComboBox deviceBox;
    juce::TextButton refreshButton { "Refresh" };
    std::array<juce::Label, looper::pedalActionCount> actions, bindings;
    std::array<juce::TextButton, looper::pedalActionCount> learnButtons, clearButtons;
};
