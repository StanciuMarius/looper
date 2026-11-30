#include "EffectSlot.h"
#include "LoopEngine.h"

#include <juce_audio_utils/juce_audio_utils.h>

#include <array>
#include <atomic>
#include <cmath>
#include <thread>

namespace
{
constexpr double loopSeconds = 2.0; // One bar of 4/4 at 120 BPM.

class EffectWindow final : public juce::DocumentWindow
{
public:
    EffectWindow(const juce::String& name, juce::AudioProcessorEditor* editor)
        : DocumentWindow(name, juce::Colour(0xff15171c), closeButton)
    {
        setUsingNativeTitleBar(true);
        setContentOwned(editor, true);
        setResizable(editor->isResizable(), false);
        centreWithSize(editor->getWidth(), editor->getHeight());
    }

    void closeButtonPressed() override { setVisible(false); }
};

class PerformanceView final : public juce::Component,
                              private juce::AudioIODeviceCallback,
                              private juce::Timer
{
public:
    PerformanceView()
    {
        juce::XmlElement preferredDevice("DEVICESETUP");
        preferredDevice.setAttribute("deviceType", "ASIO");
        devices.initialise(2, 2, &preferredDevice, false);
        devices.addAudioCallback(this);

        deviceSettings = std::make_unique<juce::AudioDeviceSelectorComponent>(
            devices, 1, 2, 2, 2, false, false, false, false);
        addChildComponent(*deviceSettings);

        for (auto* button : { &recordButton, &monitorButton, &muteButton, &settingsButton,
                              &effectsButton })
            addAndMakeVisible(*button);

        recordButton.onClick = [this] { recording.store(!recording.load()); };
        monitorButton.setClickingTogglesState(true);
        monitorButton.onClick = [this] { monitor.store(monitorButton.getToggleState()); };
        muteButton.setClickingTogglesState(true);
        muteButton.onClick = [this] { muted.store(muteButton.getToggleState()); };
        settingsButton.onClick = [this] { showPanel(panel == Panel::audio ? Panel::live : Panel::audio); };
        effectsButton.onClick = [this] { showPanel(panel == Panel::effects ? Panel::live : Panel::effects); };

        effectBox.setTextWhenNothingSelected("Scanning for VST3 effects...");
        effectBox.setEnabled(false);
        effectBox.onChange = [this] { selectEffect(); };
        editorButton.setEnabled(false);
        editorButton.onClick = [this] { openEffectEditor(); };
        for (auto* control : std::array<juce::Component*, 3> { &effectBox, &editorButton, &effectStatus })
            addChildComponent(*control);

        modeBox.addItem("Overdub", 1);
        modeBox.addItem("Overwrite", 2);
        modeBox.setSelectedId(1, juce::dontSendNotification);
        modeBox.onChange = [this]
        {
            mode.store(modeBox.getSelectedId() == 2 ? looper::RecordMode::overwrite
                                                    : looper::RecordMode::overdub);
        };
        addAndMakeVisible(modeBox);
        addAndMakeVisible(status);
        status.setMinimumHorizontalScale(0.8f);
        timerCallback();
        startTimerHz(15);
        scanner = std::thread([this]
        {
            try { scannedEffects = EffectSlot::scan(); }
            catch (...) { scanFailed = true; }
            scanFinished.store(true, std::memory_order_release);
        });
    }

    ~PerformanceView() override
    {
        stopTimer();
        editorWindow.reset();
        devices.removeAudioCallback(this);
        if (scanner.joinable())
            scanner.join();
    }

    void paint(juce::Graphics& graphics) override
    {
        graphics.fillAll(juce::Colour(0xff15171c));
    }

    void resized() override
    {
        const auto area = getLocalBounds().toFloat();
        const auto bounds = [&area](float x, float y, float width, float height)
        {
            return juce::Rectangle<float>(area.getWidth() * x, area.getHeight() * y,
                                          area.getWidth() * width, area.getHeight() * height)
                .toNearestInt();
        };
        status.setBounds(bounds(0.05f, 0.04f, 0.51f, 0.15f));
        effectsButton.setBounds(bounds(0.58f, 0.04f, 0.16f, 0.15f));
        settingsButton.setBounds(bounds(0.76f, 0.04f, 0.19f, 0.15f));
        deviceSettings->setBounds(bounds(0.05f, 0.22f, 0.90f, 0.73f));
        effectBox.setBounds(bounds(0.05f, 0.28f, 0.63f, 0.18f));
        editorButton.setBounds(bounds(0.71f, 0.28f, 0.24f, 0.18f));
        effectStatus.setBounds(bounds(0.05f, 0.49f, 0.90f, 0.14f));
        recordButton.setBounds(bounds(0.05f, 0.26f, 0.57f, 0.40f));
        modeBox.setBounds(bounds(0.65f, 0.26f, 0.30f, 0.40f));
        monitorButton.setBounds(bounds(0.05f, 0.71f, 0.43f, 0.23f));
        muteButton.setBounds(bounds(0.52f, 0.71f, 0.43f, 0.23f));
    }

private:
    enum class AudioState { disconnected, needsAsio, needsChannels, ready, error, effectError };
    enum class Panel { live, audio, effects };

    void showPanel(Panel next)
    {
        panel = next;
        if (panel != Panel::live)
            recording.store(false);
        if (panel != Panel::effects && editorWindow != nullptr)
            editorWindow->setVisible(false);
        deviceSettings->setVisible(panel == Panel::audio);
        for (auto* control : std::array<juce::Component*, 4> {
                 &recordButton, &monitorButton, &muteButton, &modeBox })
            control->setVisible(panel == Panel::live);
        for (auto* control : std::array<juce::Component*, 3> { &effectBox, &editorButton, &effectStatus })
            control->setVisible(panel == Panel::effects);
        settingsButton.setButtonText(panel == Panel::audio ? "Done" : "Audio setup");
        effectsButton.setButtonText(panel == Panel::effects ? "Done" : "Effect");
    }

    void selectEffect()
    {
        const auto selectedId = effectBox.getSelectedId();
        juce::String error;
        std::unique_ptr<juce::AudioPluginInstance> next;
        if (selectedId > 1)
        {
            auto* device = devices.getCurrentAudioDevice();
            const auto rate = device != nullptr ? device->getCurrentSampleRate() : 48000.0;
            const auto size = device != nullptr ? device->getCurrentBufferSizeSamples() : 512;
            try { next = EffectSlot::load(scannedEffects.getReference(selectedId - 2), rate, size, error); }
            catch (...) { error = "The VST3 effect failed to load."; }
            if (next == nullptr)
            {
                effectBox.setSelectedId(activeEffectId, juce::dontSendNotification);
                effectStatus.setText(error.isNotEmpty() ? error : "The VST3 effect failed to load.",
                                     juce::dontSendNotification);
                return;
            }
        }

        editorWindow.reset();
        devices.removeAudioCallback(this);
        effect.set(std::move(next));
        activeEffectId = selectedId;
        editorButton.setEnabled(effect.get() != nullptr && effect.get()->hasEditor());
        effectStatus.setText({}, juce::dontSendNotification);
        devices.addAudioCallback(this);
    }

    void openEffectEditor()
    {
        if (editorWindow == nullptr)
        {
            auto* plugin = effect.get();
            if (plugin == nullptr)
                return;
            if (auto* editor = plugin->createEditorIfNeeded())
                editorWindow = std::make_unique<EffectWindow>(plugin->getName(), editor);
        }
        if (editorWindow != nullptr)
        {
            editorWindow->setVisible(true);
            editorWindow->toFront(true);
        }
    }

    void audioDeviceAboutToStart(juce::AudioIODevice* device) override
    {
        recording.store(false);
        streaming.store(false, std::memory_order_relaxed);
        if (device->getTypeName() != "ASIO")
        {
            state.store(AudioState::needsAsio);
            return;
        }

        if (device->getActiveInputChannels().countNumberOfSetBits() < 1
            || device->getActiveOutputChannels().countNumberOfSetBits() != 2)
        {
            state.store(AudioState::needsChannels);
            return;
        }

        const auto sampleRate = device->getCurrentSampleRate();
        if (!std::isfinite(sampleRate) || sampleRate < 1.0 || sampleRate > 768000.0)
        {
            state.store(AudioState::error);
            return;
        }

        if (sampleRate != preparedSampleRate)
        {
            engine.prepare(static_cast<std::size_t>(std::llround(sampleRate * loopSeconds)));
            preparedSampleRate = sampleRate;
        }
        try
        {
            effect.prepare(sampleRate, device->getCurrentBufferSizeSamples());
            state.store(AudioState::ready);
        }
        catch (...)
        {
            state.store(AudioState::effectError);
        }
    }

    void audioDeviceStopped() override
    {
        recording.store(false);
        effect.release();
        auto previous = AudioState::ready;
        state.compare_exchange_strong(previous, AudioState::disconnected);
    }

    void audioDeviceError(const juce::String&) override
    {
        state.store(AudioState::error);
        recording.store(false);
    }

    void audioDeviceIOCallbackWithContext(const float* const* inputs, int inputCount,
                                          float* const* outputs, int outputCount,
                                          int frames,
                                          const juce::AudioIODeviceCallbackContext&) override
    {
        if (state.load() != AudioState::ready)
        {
            for (int channel = 0; channel < outputCount; ++channel)
                if (outputs[channel] != nullptr)
                    juce::FloatVectorOperations::clear(outputs[channel], frames);
            return;
        }

        // Channel arrays can contain holes when hardware channels are disabled.
        const float* inputLeft = nullptr;
        const float* inputRight = nullptr;
        for (int channel = 0; channel < inputCount; ++channel)
        {
            if (inputs[channel] == nullptr)
                continue;
            if (inputLeft == nullptr)
                inputLeft = inputs[channel];
            else
            {
                inputRight = inputs[channel];
                break;
            }
        }

        float* outputLeft = nullptr;
        float* outputRight = nullptr;
        for (int channel = 0; channel < outputCount; ++channel)
        {
            if (outputs[channel] == nullptr)
                continue;
            if (outputLeft == nullptr)
                outputLeft = outputs[channel];
            else if (outputRight == nullptr)
                outputRight = outputs[channel];
            else
                juce::FloatVectorOperations::clear(outputs[channel], frames);
        }

        if (inputLeft == nullptr || outputRight == nullptr)
        {
            audioDeviceError({});
            if (outputLeft != nullptr)
                juce::FloatVectorOperations::clear(outputLeft, frames);
            if (outputRight != nullptr)
                juce::FloatVectorOperations::clear(outputRight, frames);
            return;
        }

        bool effectOk = false;
        try { effectOk = effect.process(inputLeft, inputRight, frames); }
        catch (...) {}
        if (!effectOk)
        {
            state.store(AudioState::effectError);
            recording.store(false);
            juce::FloatVectorOperations::clear(outputLeft, frames);
            juce::FloatVectorOperations::clear(outputRight, frames);
            return;
        }

        engine.process(inputLeft, inputRight, outputLeft, outputRight,
                       static_cast<std::size_t>(frames), recording.load(), mode.load(),
                       monitor.load(), muted.load());
        streaming.store(true, std::memory_order_relaxed);

        // Allow headroom in the stored loop. Limit only the hardware output.
        juce::FloatVectorOperations::clip(outputLeft, outputLeft, -1.0f, 1.0f, frames);
        juce::FloatVectorOperations::clip(outputRight, outputRight, -1.0f, 1.0f, frames);
    }

    void timerCallback() override
    {
        if (scanner.joinable() && scanFinished.load(std::memory_order_acquire))
        {
            scanner.join();
            effectBox.addItem("None", 1);
            for (int index = 0; index < scannedEffects.size(); ++index)
                effectBox.addItem(scannedEffects.getReference(index).name, index + 2);
            effectBox.setSelectedId(1, juce::dontSendNotification);
            effectBox.setEnabled(true);
            if (scanFailed || scannedEffects.isEmpty())
                effectStatus.setText(scanFailed ? "The VST3 scan failed." : "No VST3 effects found.",
                                     juce::dontSendNotification);
        }
        const auto audioState = state.load();
        const auto streamReady = audioState == AudioState::ready
                              && streaming.load(std::memory_order_relaxed);
        juce::String message;
        switch (audioState)
        {
            case AudioState::disconnected: message = "Open Audio setup and select your SSL ASIO device."; break;
            case AudioState::needsAsio: message = "Select ASIO in Audio setup."; break;
            case AudioState::needsChannels: message = "Enable one or two inputs and two outputs."; break;
            case AudioState::ready: message = streamReady ? "ASIO active  |  120 BPM  |  4/4  |  1 bar"
                                                          : "Waiting for the ASIO stream."; break;
            case AudioState::error: message = "Audio stopped. Check the ASIO device in Audio setup."; break;
            case AudioState::effectError: message = "Audio stopped. Remove or change the effect."; break;
        }
        status.setText(message, juce::dontSendNotification);
        recordButton.setEnabled(streamReady);
        const auto isRecording = recording.load();
        recordButton.setButtonText(isRecording ? "Stop recording" : "Record");
        recordButton.setToggleState(isRecording, juce::dontSendNotification);
    }

    looper::LoopEngine engine;
    EffectSlot effect;
    double preparedSampleRate = 0.0;
    std::atomic<AudioState> state { AudioState::disconnected };
    std::atomic<bool> streaming { false };
    std::atomic<bool> recording { false }, monitor { false }, muted { false };
    std::atomic<looper::RecordMode> mode { looper::RecordMode::overdub };

    juce::AudioDeviceManager devices;
    std::unique_ptr<juce::AudioDeviceSelectorComponent> deviceSettings;
    juce::TextButton recordButton { "Record" }, monitorButton { "Input monitor" };
    juce::TextButton muteButton { "Mute" }, settingsButton { "Audio setup" };
    juce::TextButton effectsButton { "Effect" }, editorButton { "Open editor" };
    juce::ComboBox modeBox;
    juce::ComboBox effectBox;
    juce::Label status;
    juce::Label effectStatus;
    std::unique_ptr<EffectWindow> editorWindow;
    juce::Array<juce::PluginDescription> scannedEffects;
    std::atomic<bool> scanFinished { false };
    std::thread scanner;
    bool scanFailed = false;
    int activeEffectId = 1;
    Panel panel = Panel::live;
};

class MainWindow final : public juce::DocumentWindow
{
public:
    MainWindow() : DocumentWindow("Looper", juce::Colour(0xff15171c), allButtons)
    {
        setUsingNativeTitleBar(true);
        setContentOwned(new PerformanceView, false);
        setResizable(true, false);
        setResizeLimits(480, 320, 8192, 8192);
        centreWithSize(820, 500);
        setVisible(true);
    }

    void closeButtonPressed() override { juce::JUCEApplication::getInstance()->systemRequestedQuit(); }
};

class LooperApplication final : public juce::JUCEApplication
{
public:
    const juce::String getApplicationName() override { return "Looper"; }
    const juce::String getApplicationVersion() override { return "0.1.0"; }
    void initialise(const juce::String&) override { window = std::make_unique<MainWindow>(); }
    void shutdown() override { window.reset(); }

private:
    std::unique_ptr<MainWindow> window;
};
}

START_JUCE_APPLICATION(LooperApplication)
