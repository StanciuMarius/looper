#include "MidiSetup.h"

namespace
{
using looper::PedalAction;
constexpr std::array<const char*, 3> actionNames { "Previous track", "Next track", "Record" };
constexpr std::array<const char*, 3> keys { "previousTrack", "nextTrack", "record" };

juce::PropertiesFile::Options midiPreferences()
{
    juce::PropertiesFile::Options options;
    options.applicationName = "Looper";
    options.folderName = "Looper";
    options.filenameSuffix = ".settings";
    return options;
}

juce::String describe(std::uint32_t trigger)
{
    if (trigger == 0)
        return "Unassigned";
    const auto channel = static_cast<int>((trigger >> 16) & 0x0f) + 1;
    const auto number = static_cast<int>((trigger >> 8) & 0x7f);
    const auto type = (trigger >> 16) & 0xf0;
    const auto prefix = type == 0xb0 ? "CC " : type == 0xc0 ? "Program " : "Note ";
    return "Ch " + juce::String(channel) + "  |  " + prefix + juce::String(number)
         + (type == 0xb0 ? "  |  Value " + juce::String(static_cast<int>(trigger & 0x7f)) : "");
}
}

MidiSetup::MidiSetup() : preferences(midiPreferences()), selectedDevice(preferences.getValue("midiDevice"))
{
    deviceLabel.setText("MIDI input", juce::dontSendNotification);
    for (auto* control : std::array<juce::Component*, 4> { &deviceLabel, &deviceBox, &refreshButton, &status })
        addAndMakeVisible(*control);
    deviceBox.onChange = [this]
    {
        const auto id = deviceBox.getSelectedId();
        selectDevice(id > 1 ? devices.getReference(id - 2).identifier : juce::String{});
    };
    refreshButton.onClick = [this] { refreshDevices(); };
    for (std::size_t index = 0; index < actions.size(); ++index)
    {
        const auto action = static_cast<PedalAction>(index);
        mapping.assign(action, static_cast<std::uint32_t>(preferences.getIntValue(keys[index])));
        actions[index].setText(actionNames[index], juce::dontSendNotification);
        learnButtons[index].onClick = [this, action]
        {
            (void) queue.read(queue.getNumReady());
            learning = learning == action ? PedalAction::none : action;
            updateMappings();
        };
        clearButtons[index].setButtonText("Clear");
        clearButtons[index].onClick = [this, action] { learning = PedalAction::none; assign(action, 0); };
        for (auto* control : std::array<juce::Component*, 4> {
                 &actions[index], &bindings[index], &learnButtons[index], &clearButtons[index] })
            addAndMakeVisible(*control);
    }
    refreshDevices();
}

MidiSetup::~MidiSetup()
{
    if (input != nullptr)
        input->stop();
    input.reset();
}

void MidiSetup::resized()
{
    const auto width = static_cast<float>(getWidth());
    const auto height = static_cast<float>(getHeight());
    const auto bounds = [width, height](float x, float y, float w, float h)
    {
        return juce::Rectangle<float>(x * width, y * height, w * width, h * height).toNearestInt();
    };
    deviceLabel.setBounds(bounds(0, 0.05f, 0.22f, 0.12f));
    deviceBox.setBounds(bounds(0.23f, 0.05f, 0.56f, 0.12f));
    refreshButton.setBounds(bounds(0.81f, 0.05f, 0.19f, 0.12f));
    for (std::size_t index = 0; index < actions.size(); ++index)
    {
        const auto y = 0.26f + 0.17f * static_cast<float>(index);
        actions[index].setBounds(bounds(0, y, 0.22f, 0.13f));
        bindings[index].setBounds(bounds(0.23f, y, 0.32f, 0.13f));
        learnButtons[index].setBounds(bounds(0.57f, y, 0.22f, 0.13f));
        clearButtons[index].setBounds(bounds(0.81f, y, 0.19f, 0.13f));
    }
    status.setBounds(bounds(0, 0.80f, 1.0f, 0.12f));
}

void MidiSetup::visibilityChanged()
{
    learning = PedalAction::none;
    (void) queue.read(queue.getNumReady());
    if (isVisible())
        refreshDevices();
}

void MidiSetup::refreshDevices()
{
    devices = juce::MidiInput::getAvailableDevices();
    deviceBox.clear(juce::dontSendNotification);
    deviceBox.addItem("None", 1);
    int selectedId = 1;
    for (int index = 0; index < devices.size(); ++index)
    {
        const auto& device = devices.getReference(index);
        deviceBox.addItem(device.name, index + 2);
        if (device.identifier == selectedDevice)
            selectedId = index + 2;
    }
    if (selectedId == 1 && selectedDevice.isNotEmpty())
    {
        deviceBox.setTextWhenNothingSelected("Saved MIDI input unavailable");
        deviceBox.setSelectedId(0, juce::dontSendNotification);
    }
    else
    {
        deviceBox.setSelectedId(selectedId, juce::dontSendNotification);
    }
    selectDevice(selectedDevice);
}

void MidiSetup::selectDevice(const juce::String& identifier)
{
    learning = PedalAction::none;
    if (input != nullptr)
        input->stop();
    input.reset();
    queue.reset();
    selectedDevice = identifier;
    preferences.setValue("midiDevice", selectedDevice);
    const auto available = std::any_of(devices.begin(), devices.end(), [this](const auto& device)
    {
        return device.identifier == selectedDevice;
    });
    if (available)
        input = juce::MidiInput::openDevice(selectedDevice, this);
    if (input != nullptr)
        input->start();
    updateMappings();
}

void MidiSetup::updateMappings()
{
    for (std::size_t index = 0; index < actions.size(); ++index)
    {
        const auto action = static_cast<PedalAction>(index);
        const auto trigger = mapping.get(action);
        bindings[index].setText(describe(trigger), juce::dontSendNotification);
        learnButtons[index].setButtonText(learning == action ? "Cancel learn" : "Learn");
        learnButtons[index].setEnabled(input != nullptr);
        clearButtons[index].setEnabled(trigger != 0);
    }
    juce::String message;
    if (learning != PedalAction::none)
        message = "Press the pedal switch for " + juce::String(actionNames[static_cast<std::size_t>(learning)]) + ".";
    else if (input != nullptr)
        message = "Tap Learn, then press a pedal switch.";
    else if (selectedDevice.isNotEmpty())
        message = "Could not open the selected MIDI input. Check the connection and refresh.";
    else
        message = "Select a MIDI input to learn your pedal switches.";
    status.setText(message, juce::dontSendNotification);
}

void MidiSetup::assign(PedalAction action, std::uint32_t trigger)
{
    mapping.assign(action, trigger);
    for (std::size_t index = 0; index < keys.size(); ++index)
        preferences.setValue(keys[index], static_cast<int>(mapping.get(static_cast<PedalAction>(index))));
    updateMappings();
}

void MidiSetup::handleIncomingMidiMessage(juce::MidiInput*, const juce::MidiMessage& message)
{
    const auto trigger = looper::pedalTrigger(message.getRawData(), message.getRawDataSize());
    if (trigger != 0)
    {
        const auto write = queue.write(1);
        if (write.blockSize1 != 0)
            pending[static_cast<std::size_t>(write.startIndex1)] = trigger;
    }
}

PedalAction MidiSetup::poll(bool live)
{
    while (queue.getNumReady() != 0)
    {
        std::uint32_t trigger = 0;
        {
            const auto read = queue.read(1);
            if (read.blockSize1 != 0)
                trigger = pending[static_cast<std::size_t>(read.startIndex1)];
        }
        if (isVisible() && learning != PedalAction::none)
        {
            const auto action = learning;
            learning = PedalAction::none;
            assign(action, trigger);
        }
        if (live)
        {
            const auto action = mapping.find(trigger);
            if (action != PedalAction::none)
                return action;
        }
    }
    return PedalAction::none;
}
