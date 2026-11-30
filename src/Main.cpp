#include "EffectSlot.h"
#include "LoopEngine.h"
#include "Metronome.h"
#include "MidiSetup.h"

#include <juce_audio_utils/juce_audio_utils.h>

#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <thread>

namespace
{
constexpr int maxTracks = 8;
struct Meter { int beats; int denominator; };
constexpr std::array<Meter, 5> meters {{ { 3, 4 }, { 4, 4 }, { 5, 4 }, { 6, 8 }, { 7, 8 } }};

struct Grid
{
    int bpm = 90;
    int meter = 1;
    int bars = 4;

    int beatsPerBar() const { return meters[static_cast<std::size_t>(meter)].beats; }
    int beats() const { return bars * beatsPerBar(); }
    double seconds() const
    {
        return beats() * (60.0 / bpm) * (4.0 / meters[static_cast<std::size_t>(meter)].denominator);
    }
};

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

class Track final : public juce::Component
{
public:
    explicit Track(int number) : name("Track " + juce::String(number))
    {
        select.setButtonText(name);
        select.setColour(juce::TextButton::buttonOnColourId, juce::Colour(0xff345c63));
        for (auto* control : std::array<juce::Component*, 6> {
                 &select, &monitor, &mute, &mode, &input, &effects })
            addAndMakeVisible(*control);

        monitor.setClickingTogglesState(true);
        monitor.onClick = [this] { monitoring.store(monitor.getToggleState()); };
        mute.setClickingTogglesState(true);
        mute.onClick = [this] { muted.store(mute.getToggleState()); };
        mute.setColour(juce::TextButton::buttonOnColourId, juce::Colour(0xff896136));
        monitor.setColour(juce::TextButton::buttonOnColourId, juce::Colour(0xff345c63));

        mode.addItem("Overdub", 1);
        mode.addItem("Overwrite", 2);
        mode.setSelectedId(1, juce::dontSendNotification);
        mode.onChange = [this]
        {
            recordMode.store(mode.getSelectedId() == 2 ? looper::RecordMode::overwrite
                                                       : looper::RecordMode::overdub);
        };

        input.addItem("ASIO 1+2", 1);
        input.addItem("ASIO 1", 2);
        input.addItem("ASIO 2", 3);
        input.setSelectedId(1, juce::dontSendNotification);
        input.onChange = [this] { inputId.store(input.getSelectedId()); };
    }

    void resized() override
    {
        const auto area = getLocalBounds().toFloat();
        const auto place = [&area](juce::Component& control, float x, float width)
        {
            control.setBounds(juce::roundToInt(area.getWidth() * x),
                              juce::roundToInt(area.getHeight() * 0.07f),
                              juce::roundToInt(area.getWidth() * width),
                              juce::roundToInt(area.getHeight() * 0.86f));
        };
        place(select, 0.00f, 0.29f);
        place(mode, 0.31f, 0.19f);
        place(input, 0.51f, 0.15f);
        place(monitor, 0.67f, 0.13f);
        place(mute, 0.81f, 0.08f);
        place(effects, 0.90f, 0.10f);
    }

    void update(bool selected, bool secondInput, bool counting)
    {
        const auto choice = inputId.load();
        input.setItemEnabled(3, secondInput || choice == 3);
        select.setToggleState(selected, juce::dontSendNotification);
        select.setButtonText(recording.load() ? name + (counting ? "  |  Armed" : "  |  REC") : name);
    }

    looper::LoopEngine engine;
    EffectSlot effect;
    std::atomic<bool> recording { false }, monitoring { false }, muted { false };
    std::atomic<looper::RecordMode> recordMode { looper::RecordMode::overdub };
    std::atomic<int> inputId { 1 };
    std::atomic<std::uint64_t> writtenBeats { 0 };
    int effectId = 1;
    juce::TextButton select;
    juce::TextButton effects { "FX" };

private:
    juce::String name;
    juce::TextButton monitor { "Monitor" }, mute { "Mute" };
    juce::ComboBox mode, input;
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
        preferredDevice.setAttribute("audioDeviceName", "SSL ASIO Driver 1");
        devices.initialise(2, 2, &preferredDevice, false);
        deviceSettings = std::make_unique<juce::AudioDeviceSelectorComponent>(
            devices, 1, 2, 2, 2, false, false, false, false);
        addChildComponent(*deviceSettings);
        addChildComponent(midiSetup);

        for (int index = 0; index < maxTracks; ++index)
        {
            tracks[static_cast<std::size_t>(index)] = std::make_unique<Track>(index + 1);
            auto& track = trackAt(index);
            addChildComponent(track);
            track.select.onClick = [this, index] { selectTrack(index); };
            track.effects.onClick = [this, index]
            {
                effectTrack = index;
                refreshEffectPanel();
                showPanel(Panel::effects);
            };
        }

        for (auto* control : std::array<juce::Component*, 7> {
                 &status, &settingsButton, &gridButton, &transportButton, &clickButton,
                 &recordButton, &midiButton })
            addAndMakeVisible(*control);
        for (auto* control : std::array<juce::Component*, 13> {
                 &doneButton, &effectTitle, &effectBox, &editorButton, &effectStatus,
                 &tempoLabel, &meterLabel, &barsLabel, &countLabel, &tempoBox, &meterBox, &barsBox, &countBox })
            addChildComponent(*control);
        addChildComponent(gridStatus);
        for (auto* control : clickSettings())
            addChildComponent(*control);

        settingsButton.onClick = [this] { showPanel(Panel::audio); };
        gridButton.onClick = [this] { showPanel(Panel::grid); };
        midiButton.onClick = [this] { showPanel(Panel::midi); };
        recordButton.setEnabled(false);
        recordButton.setColour(juce::TextButton::buttonOnColourId, juce::Colour(0xff9e4051));
        recordButton.onClick = [this] { toggleSelectedRecording(); };
        doneButton.onClick = [this] { showPanel(Panel::live); };
        transportButton.setEnabled(false);
        transportButton.onClick = [this]
        {
            if (transportRunning.load() || countBeat.load() != 0)
            {
                stopRecording();
                playRequested.store(false);
                stopRequested.store(true);
            }
            else
            {
                playRequested.store(true);
            }
        };
        clickButton.setClickingTogglesState(true);
        clickButton.setColour(juce::TextButton::buttonOnColourId, juce::Colour(0xff345c63));
        clickButton.onClick = [this]
        {
            const auto enabled = clickButton.getToggleState();
            playbackClick.store(enabled);
            clickButton.setButtonText(enabled ? "Click on" : "Click off");
        };
        effectBox.setTextWhenNothingSelected("Scanning for VST3 effects...");
        effectBox.setEnabled(false);
        effectBox.onChange = [this] { selectEffect(); };
        editorButton.onClick = [this] { openEffectEditor(); };

        tempoLabel.setText("Tempo (BPM)", juce::dontSendNotification);
        meterLabel.setText("Time signature", juce::dontSendNotification);
        barsLabel.setText("Loop length (bars)", juce::dontSendNotification);
        countLabel.setText("Tracks", juce::dontSendNotification);
        preCountLabel.setText("First-take count-in", juce::dontSendNotification);
        clickSoundLabel.setText("Click sound", juce::dontSendNotification);
        clickLevelLabel.setText("Click level", juce::dontSendNotification);
        preCountBox.addItem("Off", 1);
        for (int bars = 1; bars <= 4; ++bars)
            preCountBox.addItem(juce::String(bars) + (bars == 1 ? " bar" : " bars"), bars + 1);
        preCountBox.setSelectedId(2, juce::dontSendNotification);
        preCountBox.onChange = [this] { preCountBars.store(preCountBox.getSelectedId() - 1); };
        clickSoundBox.addItem("Tone", 1);
        clickSoundBox.addItem("Wood", 2);
        clickSoundBox.addItem("Bright", 3);
        clickSoundBox.setSelectedId(1, juce::dontSendNotification);
        clickSoundBox.onChange = [this]
        {
            if (clickSoundBox.getSelectedId() > 0)
                clickSound.store(static_cast<looper::ClickSound>(clickSoundBox.getSelectedId() - 1));
        };
        clickLevelBox.setRange(0, 100, 1);
        clickLevelBox.setTextValueSuffix("%");
        clickLevelBox.setTextBoxStyle(juce::Slider::TextBoxLeft, false, 58, 32);
        clickLevelBox.setValue(35, juce::dontSendNotification);
        clickLevelBox.onValueChange = [this] { clickLevel.store(static_cast<float>(clickLevelBox.getValue()) / 100.0f); };
        tempoBox.setSliderStyle(juce::Slider::IncDecButtons);
        tempoBox.setTextBoxStyle(juce::Slider::TextBoxLeft, false, 70, 32);
        tempoBox.setRange(40, 240, 1);
        for (std::size_t index = 0; index < meters.size(); ++index)
        {
            const auto meter = meters[index];
            meterBox.addItem(juce::String(meter.beats) + "/" + juce::String(meter.denominator),
                             static_cast<int>(index) + 1);
        }
        for (int value = 1; value <= 8; ++value)
            barsBox.addItem(juce::String(value), value);
        for (int value = 1; value <= maxTracks; ++value)
            countBox.addItem(juce::String(value), value);
        syncGridControls();
        tempoBox.onValueChange = [this] { updateGrid(); };
        meterBox.onChange = barsBox.onChange = countBox.onChange = [this] { updateGrid(); };

        showPanel(Panel::live);
        devices.addAudioCallback(this);
        startTimerHz(60);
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
        if (panel != Panel::live)
            return;

        const auto area = performanceArea();
        const auto rulerHeight = area.getHeight() * 0.12f;
        const auto rowHeight = (area.getHeight() - rulerHeight) / trackCount;
        auto timeline = area;
        timeline.removeFromLeft(area.getWidth() * 0.57f);
        const auto beatWidth = timeline.getWidth() / grid.beats();
        graphics.setColour(juce::Colour(0xff20262e));
        graphics.fillRect(timeline);
        for (int row = 0; row < trackCount; ++row)
        {
            auto& track = trackAt(row);
            const auto y = timeline.getY() + rulerHeight + rowHeight * row;
            const auto mask = track.writtenBeats.load(std::memory_order_relaxed);
            const auto colour = track.muted.load() ? 0xff4c5863
                              : track.recording.load() ? 0xffa44b5e : 0xff327e7c;
            for (int beat = 0; beat < grid.beats(); ++beat)
                if ((mask & (std::uint64_t{1} << beat)) != 0)
                {
                    graphics.setColour(juce::Colour(colour));
                    graphics.fillRect(juce::Rectangle<float>(
                        timeline.getX() + beatWidth * beat, y + 2, beatWidth, rowHeight - 4));
                }
            if (row == selectedTrack)
            {
                graphics.setColour(juce::Colour(0xff68b9b6));
                graphics.drawRect(juce::Rectangle<float>(timeline.getX() + 1, y + 2,
                                  timeline.getWidth() - 2, rowHeight - 4), 2.0f);
            }
            graphics.setColour(juce::Colour(0xff15171c));
            graphics.drawHorizontalLine(juce::roundToInt(y), area.getX(), timeline.getRight());
        }

        const bool labelBeats = beatWidth >= 31.0f;
        for (int beat = 0; beat <= grid.beats(); ++beat)
        {
            const auto x = timeline.getX() + beatWidth * beat;
            const auto isBar = beat % grid.beatsPerBar() == 0;
            graphics.setColour(juce::Colour(isBar ? 0xff62717e : 0xff3b4855));
            graphics.drawVerticalLine(juce::roundToInt(x), timeline.getY(), timeline.getBottom());
            if (beat < grid.beats() && (isBar || labelBeats))
            {
                const auto bar = beat / grid.beatsPerBar() + 1;
                const auto withinBar = beat % grid.beatsPerBar() + 1;
                const auto label = labelBeats ? juce::String(bar) + "." + juce::String(withinBar)
                                              : juce::String(bar);
                graphics.setColour(juce::Colour(0xffd0dade));
                graphics.drawText(label, juce::Rectangle<float>(x, timeline.getY(),
                    beatWidth * (labelBeats ? 1 : grid.beatsPerBar()), rulerHeight),
                    juce::Justification::centred);
            }
        }
        const auto x = timeline.getX() + timeline.getWidth() * playheadFraction.load(std::memory_order_relaxed);
        graphics.setColour(juce::Colour(0xffa0f2eb));
        graphics.drawLine(x, timeline.getY(), x, timeline.getBottom(), 2.0f);
    }

    void resized() override
    {
        const auto width = static_cast<float>(getWidth());
        const auto height = static_cast<float>(getHeight());
        const auto bounds = [width, height](float x, float y, float w, float h)
        {
            return juce::Rectangle<float>(x * width, y * height, w * width, h * height).toNearestInt();
        };
        status.setBounds(bounds(0.025f, 0.025f, 0.235f, 0.105f));
        recordButton.setBounds(bounds(0.27f, 0.025f, 0.17f, 0.105f));
        transportButton.setBounds(bounds(0.45f, 0.025f, 0.09f, 0.105f));
        clickButton.setBounds(bounds(0.55f, 0.025f, 0.09f, 0.105f));
        gridButton.setBounds(bounds(0.65f, 0.025f, 0.10f, 0.105f));
        midiButton.setBounds(bounds(0.76f, 0.025f, 0.10f, 0.105f));
        settingsButton.setBounds(bounds(0.87f, 0.025f, 0.105f, 0.105f));
        doneButton.setBounds(bounds(0.80f, 0.025f, 0.175f, 0.105f));
        deviceSettings->setBounds(bounds(0.05f, 0.16f, 0.90f, 0.81f));
        midiSetup.setBounds(bounds(0.05f, 0.16f, 0.90f, 0.81f));

        const auto area = performanceArea();
        const auto rulerHeight = area.getHeight() * 0.12f;
        const auto rowHeight = (area.getHeight() - rulerHeight) / trackCount;
        for (int row = 0; row < trackCount; ++row)
            trackAt(row).setBounds(juce::Rectangle<float>(area.getX(),
                area.getY() + rulerHeight + rowHeight * row, area.getWidth() * 0.56f, rowHeight).toNearestInt());

        effectTitle.setBounds(bounds(0.05f, 0.19f, 0.90f, 0.10f));
        effectBox.setBounds(bounds(0.05f, 0.31f, 0.63f, 0.12f));
        editorButton.setBounds(bounds(0.70f, 0.31f, 0.25f, 0.12f));
        effectStatus.setBounds(bounds(0.05f, 0.46f, 0.90f, 0.10f));

        std::array<juce::Component*, 4> labels { &tempoLabel, &meterLabel, &barsLabel, &countLabel };
        std::array<juce::Component*, 4> controls { &tempoBox, &meterBox, &barsBox, &countBox };
        for (std::size_t index = 0; index < labels.size(); ++index)
        {
            const auto y = 0.21f + 0.13f * static_cast<float>(index);
            labels[index]->setBounds(bounds(0.04f, y, 0.16f, 0.10f));
            controls[index]->setBounds(bounds(0.20f, y, 0.27f, 0.10f));
        }
        const auto clickControls = clickSettings();
        for (std::size_t index = 0; index < clickControls.size(); index += 2)
        {
            const auto y = 0.21f + 0.13f * static_cast<float>(index / 2);
            clickControls[index]->setBounds(bounds(0.53f, y, 0.16f, 0.10f));
            clickControls[index + 1]->setBounds(bounds(0.69f, y, 0.27f, 0.10f));
        }
        gridStatus.setBounds(bounds(0.05f, 0.76f, 0.90f, 0.12f));
    }

private:
    enum class AudioState { disconnected, needsAsio, needsChannels, ready, error, effectError, rateChanged };
    enum class Panel { live, audio, grid, effects, midi };

    Track& trackAt(int index) const { return *tracks[static_cast<std::size_t>(index)]; }

    void selectTrack(int index)
    {
        selectedTrack = (index + trackCount) % trackCount;
    }

    bool canRecord(const Track& track) const
    {
        return state.load() == AudioState::ready && streaming.load()
            && (track.inputId.load() != 3 || secondInput.load());
    }

    void toggleSelectedRecording()
    {
        auto& track = trackAt(selectedTrack);
        if (panel == Panel::live && canRecord(track))
            track.recording.store(!track.recording.load());
    }

    std::array<juce::Component*, 6> clickSettings()
    {
        return { &preCountLabel, &preCountBox, &clickSoundLabel, &clickSoundBox,
                 &clickLevelLabel, &clickLevelBox };
    }

    juce::Rectangle<float> performanceArea() const
    {
        const auto width = static_cast<float>(getWidth());
        const auto height = static_cast<float>(getHeight());
        return { width * 0.025f, height * 0.16f, width * 0.95f, height * 0.81f };
    }

    void stopRecording()
    {
        for (auto& track : tracks)
            track->recording.store(false);
    }

    void showPanel(Panel next)
    {
        panel = next;
        if (panel != Panel::live)
            stopRecording();
        if (panel != Panel::effects)
            editorWindow.reset();
        settingsButton.setVisible(panel == Panel::live);
        gridButton.setVisible(panel == Panel::live);
        transportButton.setVisible(panel == Panel::live);
        clickButton.setVisible(panel == Panel::live);
        recordButton.setVisible(panel == Panel::live);
        midiButton.setVisible(panel == Panel::live);
        midiSetup.setVisible(panel == Panel::midi);
        doneButton.setVisible(panel != Panel::live);
        deviceSettings->setVisible(panel == Panel::audio);
        for (int index = 0; index < maxTracks; ++index)
            trackAt(index).setVisible(panel == Panel::live && index < trackCount);
        for (auto* control : std::array<juce::Component*, 4> {
                 &effectTitle, &effectBox, &editorButton, &effectStatus })
            control->setVisible(panel == Panel::effects);
        for (auto* control : std::array<juce::Component*, 9> {
                 &tempoLabel, &meterLabel, &barsLabel, &countLabel,
                 &tempoBox, &meterBox, &barsBox, &countBox, &gridStatus })
            control->setVisible(panel == Panel::grid);
        for (auto* control : clickSettings())
            control->setVisible(panel == Panel::grid);
        resized();
        repaint();
    }

    void syncGridControls()
    {
        tempoBox.setValue(grid.bpm, juce::dontSendNotification);
        meterBox.setSelectedId(grid.meter + 1, juce::dontSendNotification);
        barsBox.setSelectedId(grid.bars, juce::dontSendNotification);
        countBox.setSelectedId(trackCount, juce::dontSendNotification);
    }

    void updateGrid()
    {
        const Grid next { static_cast<int>(tempoBox.getValue()), meterBox.getSelectedId() - 1,
                          barsBox.getSelectedId() };
        const auto nextCount = countBox.getSelectedId();
        devices.removeAudioCallback(this);
        if (!gridLocked.load() && next.meter >= 0 && next.bars > 0 && nextCount > 0)
        {
            grid = next;
            trackCount = nextCount;
            selectedTrack = juce::jmin(selectedTrack, trackCount - 1);
            preparedSampleRate = 0.0;
        }
        devices.addAudioCallback(this);
        syncGridControls();
    }

    void refreshEffectPanel()
    {
        auto& track = trackAt(effectTrack);
        effectTitle.setText("Track " + juce::String(effectTrack + 1) + " effect", juce::dontSendNotification);
        effectBox.setSelectedId(pluginsListed ? track.effectId : 0, juce::dontSendNotification);
        editorButton.setEnabled(track.effect.get() != nullptr && track.effect.get()->hasEditor());
        juce::String message;
        if (pluginsListed && scannedEffects.isEmpty())
            message = scanFailed ? "The VST3 scan failed." : "No VST3 effects found.";
        effectStatus.setText(message, juce::dontSendNotification);
    }

    void selectEffect()
    {
        auto& track = trackAt(effectTrack);
        const auto selectedId = effectBox.getSelectedId();
        if (selectedId == track.effectId || selectedId < 1)
            return;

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
                effectBox.setSelectedId(track.effectId, juce::dontSendNotification);
                effectStatus.setText(error.isNotEmpty() ? error : "The VST3 effect failed to load.",
                                     juce::dontSendNotification);
                return;
            }
        }

        editorWindow.reset();
        devices.removeAudioCallback(this);
        track.effect.set(std::move(next));
        track.effectId = selectedId;
        devices.addAudioCallback(this);
        refreshEffectPanel();
    }

    void openEffectEditor()
    {
        if (editorWindow == nullptr)
        {
            auto* plugin = trackAt(effectTrack).effect.get();
            if (plugin != nullptr)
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
        stopRecording();
        metronome.cancelCountIn();
        countBeat.store(0);
        streaming.store(false);
        if (device->getTypeName() != "ASIO")
        {
            state.store(AudioState::needsAsio);
            return;
        }

        const auto inputs = device->getActiveInputChannels().countNumberOfSetBits();
        secondInput.store(inputs > 1);
        if (inputs < 1 || device->getActiveOutputChannels().countNumberOfSetBits() != 2)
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
        if (gridLocked.load() && sampleRate != preparedSampleRate)
        {
            state.store(AudioState::rateChanged);
            return;
        }

        try
        {
            if (sampleRate != preparedSampleRate)
            {
                loopFrames = static_cast<std::size_t>(std::llround(sampleRate * grid.seconds()));
                transport.prepare(loopFrames);
                metronome.prepare(sampleRate, loopFrames, grid.bars, grid.beatsPerBar());
                transportRunning.store(false);
                playheadFraction.store(0.0f);
                for (int index = 0; index < trackCount; ++index)
                {
                    auto& track = trackAt(index);
                    track.engine.prepare(loopFrames);
                    track.writtenBeats.store(0);
                }
                preparedSampleRate = sampleRate;
            }
            const auto blockSize = device->getCurrentBufferSizeSamples();
            master.setSize(2, blockSize);
            for (int index = 0; index < trackCount; ++index)
                trackAt(index).effect.prepare(sampleRate, blockSize);
            state.store(AudioState::ready);
        }
        catch (...)
        {
            state.store(AudioState::effectError);
        }
    }

    void audioDeviceStopped() override
    {
        stopRecording();
        countBeat.store(0);
        for (int index = 0; index < trackCount; ++index)
            trackAt(index).effect.release();
        auto previous = AudioState::ready;
        state.compare_exchange_strong(previous, AudioState::disconnected);
    }

    void audioDeviceError(const juce::String&) override
    {
        state.store(AudioState::error);
        stopRecording();
        countBeat.store(0);
    }

    static void clearOutputs(float* const* outputs, int outputCount, int frames)
    {
        for (int channel = 0; channel < outputCount; ++channel)
            if (outputs[channel] != nullptr)
                juce::FloatVectorOperations::clear(outputs[channel], frames);
    }

    void markRecordedBeats(Track& track, std::size_t start, std::size_t frames) const
    {
        const auto beats = static_cast<std::size_t>(grid.beats());
        // Match the beat boundaries of the normalized timeline, including loop wrap.
        const auto first = start * beats / loopFrames;
        const auto last = (start + frames - 1) * beats / loopFrames;
        auto mask = track.writtenBeats.load(std::memory_order_relaxed);
        for (auto beat = first; beat <= last; ++beat)
            mask |= std::uint64_t{1} << (beat % beats);
        track.writtenBeats.store(mask, std::memory_order_relaxed);
    }

    void audioDeviceIOCallbackWithContext(const float* const* inputs, int inputCount,
                                          float* const* outputs, int outputCount, int frames,
                                          const juce::AudioIODeviceCallbackContext&) override
    {
        if (state.load() != AudioState::ready || frames == 0)
        {
            clearOutputs(outputs, outputCount, frames);
            return;
        }

        std::array<const float*, 2> source {};
        std::array<float*, 2> destination {};
        int foundInputs = 0, foundOutputs = 0;
        for (int channel = 0; channel < inputCount && foundInputs < 2; ++channel)
            if (inputs[channel] != nullptr)
                source[static_cast<std::size_t>(foundInputs++)] = inputs[channel];
        for (int channel = 0; channel < outputCount && foundOutputs < 2; ++channel)
            if (outputs[channel] != nullptr)
                destination[static_cast<std::size_t>(foundOutputs++)] = outputs[channel];

        if (foundInputs == 0 || foundOutputs != 2 || frames > master.getNumSamples())
        {
            audioDeviceError({});
            clearOutputs(outputs, outputCount, frames);
            return;
        }

        struct TrackBlock
        {
            const float* left = nullptr;
            const float* right = nullptr;
            bool recording = false;
            bool monitor = false;
        };
        std::array<TrackBlock, maxTracks> blocks {};
        if (stopRequested.exchange(false))
        {
            transport.stop();
            metronome.cancelCountIn();
        }
        const auto play = playRequested.exchange(false);
        bool anyRecording = false;
        bool effectsOk = true;
        try
        {
            for (int index = 0; index < trackCount; ++index)
            {
                auto& track = trackAt(index);
                auto& block = blocks[static_cast<std::size_t>(index)];
                const auto input = track.inputId.load();
                block.left = source[input == 3 ? 1 : 0];
                block.right = input == 1 ? source[1] : nullptr;
                block.recording = block.left != nullptr && track.recording.load();
                block.monitor = block.left != nullptr && track.monitoring.load();
                if ((block.recording || block.monitor) && !track.effect.process(block.left, block.right, frames))
                {
                    effectsOk = false;
                    break;
                }
                anyRecording |= block.recording;
            }
        }
        catch (...) { effectsOk = false; }
        if (!effectsOk)
        {
            state.store(AudioState::effectError);
            stopRecording();
            countBeat.store(0);
            clearOutputs(outputs, outputCount, frames);
            return;
        }

        master.clear(0, frames);
        const auto frameCount = static_cast<std::size_t>(frames);
        auto* left = master.getWritePointer(0);
        auto* right = master.getWritePointer(1);
        const auto sound = clickSound.load();
        const auto level = clickLevel.load();
        looper::Metronome::CountInBlock count;
        if (anyRecording && !gridLocked.load())
            count = metronome.renderCountIn(left, right, frameCount, preCountBars.load(), sound, level);
        else
            metronome.cancelCountIn();

        const auto liveFrames = frameCount - count.frames;
        const auto startPlayback = liveFrames != 0 && (play || anyRecording);
        const auto playing = transport.isRunning() || startPlayback;
        const auto position = transport.position();
        for (int index = 0; index < trackCount; ++index)
        {
            auto& track = trackAt(index);
            const auto& block = blocks[static_cast<std::size_t>(index)];
            const auto mode = track.recordMode.load();
            const auto muted = track.muted.load();
            if (count.frames != 0)
                track.engine.mix(block.left, block.right, left, right, count.frames, position,
                                 false, false, mode, block.monitor || block.recording, muted);
            if (liveFrames != 0)
            {
                track.engine.mix(block.left != nullptr ? block.left + count.frames : nullptr,
                                 block.right != nullptr ? block.right + count.frames : nullptr,
                                 left + count.frames, right + count.frames, liveFrames, position,
                                 playing, block.recording, mode, block.monitor, muted);
                if (block.recording)
                    markRecordedBeats(track, position, liveFrames);
            }
        }
        if (playing && playbackClick.load())
            metronome.renderPlayback(left + count.frames, right + count.frames, liveFrames, position, sound, level);

        transport.advance(liveFrames, startPlayback);
        transportRunning.store(transport.isRunning(), std::memory_order_relaxed);
        if (anyRecording && liveFrames != 0)
            gridLocked.store(true);
        countBeat.store(liveFrames == 0 ? count.beat : 0);
        playheadFraction.store(static_cast<float>(transport.position()) / static_cast<float>(loopFrames),
                               std::memory_order_relaxed);
        streaming.store(true, std::memory_order_relaxed);
        clearOutputs(outputs, outputCount, frames);
        for (std::size_t channel = 0; channel < destination.size(); ++channel)
            juce::FloatVectorOperations::clip(destination[channel], master.getReadPointer(static_cast<int>(channel)),
                                              -1.0f, 1.0f, frames);
    }

    void timerCallback() override
    {
        using looper::PedalAction;
        for (int event = 0; event < 128; ++event)
        {
            const auto action = midiSetup.poll(panel == Panel::live);
            if (action == PedalAction::none)
                break;
            switch (action)
            {
                case PedalAction::previous: selectTrack(selectedTrack - 1); break;
                case PedalAction::next: selectTrack(selectedTrack + 1); break;
                case PedalAction::record: toggleSelectedRecording(); break;
                case PedalAction::none: break;
            }
        }
        if (scanner.joinable() && scanFinished.load(std::memory_order_acquire))
        {
            scanner.join();
            effectBox.addItem("None", 1);
            for (int index = 0; index < scannedEffects.size(); ++index)
                effectBox.addItem(scannedEffects.getReference(index).name, index + 2);
            pluginsListed = true;
            effectBox.setEnabled(true);
            refreshEffectPanel();
        }

        const auto audioState = state.load();
        const auto ready = audioState == AudioState::ready && streaming.load();
        juce::String message;
        switch (audioState)
        {
            case AudioState::disconnected: message = "Select your SSL ASIO device in Audio setup."; break;
            case AudioState::needsAsio: message = "Select ASIO in Audio setup."; break;
            case AudioState::needsChannels: message = "Enable one or two inputs and two outputs."; break;
            case AudioState::ready:
            {
                const auto meter = meters[static_cast<std::size_t>(grid.meter)];
                message = ready ? "ASIO active  |  " + juce::String(grid.bpm) + " BPM  |  "
                    + juce::String(meter.beats) + "/" + juce::String(meter.denominator)
                    + "  |  " + juce::String(grid.bars) + (grid.bars == 1 ? " bar" : " bars")
                    : "Waiting for the ASIO stream.";
                break;
            }
            case AudioState::error: message = "Audio stopped. Check the ASIO device in Audio setup."; break;
            case AudioState::effectError: message = "Audio stopped. Check the track effects."; break;
            case AudioState::rateChanged: message = "Restore the original sample rate to play the loops."; break;
        }
        const auto beat = countBeat.load();
        if (ready && beat > 0)
        {
            const auto bar = (beat - 1) / grid.beatsPerBar() + 1;
            const auto withinBar = (beat - 1) % grid.beatsPerBar() + 1;
            message = "Count-in  |  Bar " + juce::String(bar) + "  |  Beat " + juce::String(withinBar);
        }
        status.setText(message, juce::dontSendNotification);
        const auto locked = gridLocked.load();
        transportButton.setEnabled(ready && (locked || beat != 0));
        transportButton.setButtonText(transportRunning.load() || beat != 0 ? "Stop" : "Play");
        preCountBox.setEnabled(!locked);
        for (auto* control : std::array<juce::Component*, 4> { &tempoBox, &meterBox, &barsBox, &countBox })
            control->setEnabled(!locked);
        gridStatus.setText(locked ? "Grid and track count are locked for this session." : "",
                           juce::dontSendNotification);
        for (int index = 0; index < trackCount; ++index)
            trackAt(index).update(index == selectedTrack, secondInput.load(), beat != 0);
        const auto& track = trackAt(selectedTrack);
        const auto recording = track.recording.load();
        recordButton.setEnabled(canRecord(track));
        recordButton.setToggleState(recording, juce::dontSendNotification);
        recordButton.setButtonText(juce::String(recording ? (beat != 0 ? "Cancel T" : "End take T") : "Record T")
                                 + juce::String(selectedTrack + 1));
        if (panel == Panel::live)
            repaint();
    }

    juce::AudioDeviceManager devices;
    std::unique_ptr<juce::AudioDeviceSelectorComponent> deviceSettings;
    std::array<std::unique_ptr<Track>, maxTracks> tracks;
    Grid grid;
    int trackCount = 2;
    int selectedTrack = 0;
    MidiSetup midiSetup;
    looper::LoopTransport transport;
    looper::Metronome metronome;
    juce::AudioBuffer<float> master;
    std::size_t loopFrames = 0;
    double preparedSampleRate = 0.0;
    std::atomic<AudioState> state { AudioState::disconnected };
    std::atomic<bool> streaming { false }, gridLocked { false }, secondInput { false };
    std::atomic<bool> transportRunning { false }, stopRequested { false }, playRequested { false };
    std::atomic<float> playheadFraction { 0.0f };
    std::atomic<bool> playbackClick { false };
    std::atomic<int> preCountBars { 1 }, countBeat { 0 };
    std::atomic<looper::ClickSound> clickSound { looper::ClickSound::tone };
    std::atomic<float> clickLevel { 0.35f };

    juce::TextButton settingsButton { "Audio setup" }, gridButton { "Grid setup" }, doneButton { "Done" };
    juce::TextButton transportButton { "Play" };
    juce::TextButton clickButton { "Click off" };
    juce::TextButton recordButton { "Record T1" }, midiButton { "MIDI setup" };
    juce::TextButton editorButton { "Open editor" };
    juce::ComboBox effectBox, meterBox, barsBox, countBox;
    juce::Slider tempoBox;
    juce::ComboBox preCountBox, clickSoundBox;
    juce::Slider clickLevelBox;
    juce::Label preCountLabel, clickSoundLabel, clickLevelLabel;
    juce::Label status, effectTitle, effectStatus, tempoLabel, meterLabel, barsLabel, countLabel, gridStatus;
    std::unique_ptr<EffectWindow> editorWindow;
    juce::Array<juce::PluginDescription> scannedEffects;
    std::atomic<bool> scanFinished { false };
    std::thread scanner;
    bool scanFailed = false;
    bool pluginsListed = false;
    int effectTrack = 0;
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
        const auto desktop = juce::Desktop::getInstance().getDisplays().getPrimaryDisplay();
        const auto available = desktop != nullptr ? desktop->userArea : juce::Rectangle<int>(1200, 720);
        setResizeLimits(juce::jmin(1080, available.getWidth()), juce::jmin(600, available.getHeight()), 8192, 8192);
        centreWithSize(juce::jmin(1320, available.getWidth()), juce::jmin(720, available.getHeight()));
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
