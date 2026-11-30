#include "MidiSetup.h"

namespace
{
using looper::PedalAction;
constexpr std::array<const char*, looper::pedalActionCount> actionNames { "Previous track", "Next track", "Record", "Undo" };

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

MidiSetup::MidiSetup()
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

void MidiSetup::setConfig(const Config& config)
{
    {
        const juce::ScopedLock lock(routingLock);
        selectedDevice = config.device;
        mapping = config.mapping;
    }
    refreshDevices();
}

MidiSetup::~MidiSetup()
{
    for (auto& input : inputs)
        input->stop();
    inputs.clear();
}

void MidiSetup::setTrackInputs(const std::array<TrackInput, looper::maxTracks>& routes)
{
    {
        const juce::ScopedLock lock(routingLock);
        for (std::size_t index = 0; index < routes.size(); ++index)
        {
            if (trackInputs[index].device != routes[index].device || trackInputs[index].channel != routes[index].channel)
                trackQueues[index].generation.fetch_add(1);
            trackInputs[index] = routes[index];
        }
    }
    devices = juce::MidiInput::getAvailableDevices();
    reconcileInputs();
}

bool MidiSetup::isInputOpen(const juce::String& identifier) const
{
    return std::any_of(inputs.begin(), inputs.end(), [&identifier](const auto& input)
    {
        return input->getIdentifier() == identifier;
    });
}

void MidiSetup::reconcileInputs()
{
    juce::StringArray wanted;
    wanted.addIfNotAlreadyThere(selectedDevice);
    for (const auto& route : trackInputs)
        wanted.addIfNotAlreadyThere(route.device);
    wanted.removeEmptyStrings();

    const auto needed = [&wanted, this](const juce::String& identifier)
    {
        return wanted.contains(identifier) && std::any_of(devices.begin(), devices.end(), [&identifier](const auto& info)
        {
            return info.identifier == identifier;
        });
    };
    inputs.erase(std::remove_if(inputs.begin(), inputs.end(), [&needed](const auto& input)
    {
        if (needed(input->getIdentifier()))
            return false;
        input->stop();
        return true;
    }), inputs.end());
    for (const auto& id : wanted)
        if (needed(id) && !isInputOpen(id))
            if (auto input = juce::MidiInput::openDevice(id, this))
            {
                input->start();
                inputs.push_back(std::move(input));
            }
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
        const auto y = 0.23f + 0.145f * static_cast<float>(index);
        actions[index].setBounds(bounds(0, y, 0.22f, 0.115f));
        bindings[index].setBounds(bounds(0.23f, y, 0.32f, 0.115f));
        learnButtons[index].setBounds(bounds(0.57f, y, 0.22f, 0.115f));
        clearButtons[index].setBounds(bounds(0.81f, y, 0.19f, 0.115f));
    }
    status.setBounds(bounds(0, 0.83f, 1.0f, 0.12f));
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
    {
        const juce::ScopedLock lock(routingLock);
        selectedDevice = identifier;
        (void) queue.read(queue.getNumReady());
    }
    reconcileInputs();
    updateMappings();
}

void MidiSetup::updateMappings()
{
    const auto connected = isInputOpen(selectedDevice);
    for (std::size_t index = 0; index < actions.size(); ++index)
    {
        const auto action = static_cast<PedalAction>(index);
        const auto trigger = mapping.get(action);
        bindings[index].setText(describe(trigger), juce::dontSendNotification);
        learnButtons[index].setButtonText(learning == action ? "Cancel learn" : "Learn");
        learnButtons[index].setEnabled(connected);
        clearButtons[index].setEnabled(trigger != 0);
    }
    juce::String message;
    if (learning != PedalAction::none)
        message = "Press the pedal switch for " + juce::String(actionNames[static_cast<std::size_t>(learning)]) + ".";
    else if (connected)
        message = "Tap Learn, then press a pedal switch.";
    else if (selectedDevice.isNotEmpty())
        message = "Could not open the selected MIDI input. Check the connection and refresh.";
    else
        message = "Select a MIDI input to learn your pedal switches.";
    status.setText(message, juce::dontSendNotification);
}

void MidiSetup::assign(PedalAction action, std::uint32_t trigger)
{
    {
        const juce::ScopedLock lock(routingLock);
        mapping.assign(action, trigger);
    }
    updateMappings();
}

void MidiSetup::handleIncomingMidiMessage(juce::MidiInput* source, const juce::MidiMessage& message)
{
    const juce::ScopedLock lock(routingLock);
    const auto& identifier = source->getIdentifier();
    const auto* bytes = message.getRawData();
    const auto size = message.getRawDataSize();
    if (identifier == selectedDevice)
    {
        if (const auto trigger = looper::pedalTrigger(bytes, size); trigger != 0)
        {
            const auto write = queue.write(1);
            if (write.blockSize1 != 0)
                pending[static_cast<std::size_t>(write.startIndex1)] = trigger;
        }
        if (mapping.reserves(bytes, size))
            return;
    }

    const auto channel = message.getChannel();
    if (channel == 0 || size < 2 || size > 3)
        return;
    for (std::size_t index = 0; index < trackInputs.size(); ++index)
    {
        const auto& route = trackInputs[index];
        if (route.device != identifier || (route.channel != 0 && route.channel != channel))
            continue;
        auto& target = trackQueues[index];
        const auto write = target.queue.write(1);
        if (write.blockSize1 == 0)
            continue;
        auto& event = target.pending[static_cast<std::size_t>(write.startIndex1)];
        std::copy_n(bytes, size, event.bytes.begin());
        event.size = size;
        event.generation = target.generation.load();
    }
}

void MidiSetup::collectTrackMidi(int track, juce::MidiBuffer& buffer)
{
    buffer.clear();
    auto& source = trackQueues[static_cast<std::size_t>(track)];
    const auto generation = source.generation.load();
    const auto read = source.queue.read(source.queue.getNumReady());
    const auto collect = [&source, &buffer, generation](int start, int count)
    {
        for (int i = 0; i < count; ++i)
        {
            const auto& event = source.pending[static_cast<std::size_t>(start + i)];
            if (event.generation == generation)
                buffer.addEvent(event.bytes.data(), event.size, 0);
        }
    };
    collect(read.startIndex1, read.blockSize1);
    collect(read.startIndex2, read.blockSize2);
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
