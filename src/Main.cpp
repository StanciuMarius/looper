#include "EffectSlot.h"
#include "LoopEngine.h"
#include "LoopTranspose.h"
#include "Metronome.h"
#include "MidiSetup.h"
#include "PerformanceButton.h"
#include "ProjectConfig.h"

#include <juce_audio_utils/juce_audio_utils.h>

#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <thread>

namespace
{
using looper::Grid;
using looper::maxTracks;
using looper::meters;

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

class ProjectLoadSpinner final : public juce::Component
{
public:
    void paint(juce::Graphics& graphics) override
    {
        const auto bounds = getLocalBounds().withSizeKeepingCentre(36, 36);
        getLookAndFeel().drawSpinningWaitAnimation(graphics, juce::Colour(0xffa0f2eb),
            bounds.getX(), bounds.getY(), bounds.getWidth(), bounds.getHeight());
    }
};

class SetupWindow final : public juce::DocumentWindow
{
public:
    SetupWindow(const juce::String& title, juce::Component& content, std::function<void()> layout,
                std::function<void()> close)
        : DocumentWindow(title, juce::Colour(0xff15171c), closeButton),
          layoutContent(std::move(layout)), closeSetup(std::move(close))
    {
        setUsingNativeTitleBar(true);
        setContentNonOwned(&content, false);
        setResizable(true, false);
        const auto* display = juce::Desktop::getInstance().getDisplays().getPrimaryDisplay();
        const auto area = display != nullptr ? display->userArea : juce::Rectangle<int>(900, 660);
        setResizeLimits(juce::jmin(670, area.getWidth()), juce::jmin(540, area.getHeight()), 8192, 8192);
        centreWithSize(juce::jmin(930, area.getWidth()), juce::jmin(690, area.getHeight()));
    }

    void resized() override
    {
        DocumentWindow::resized();
        layoutContent();
    }

    void closeButtonPressed() override { closeSetup(); }

private:
    std::function<void()> layoutContent, closeSetup;
};

class GridStepper final : public juce::Component
{
public:
    GridStepper(const juce::String& name, const juce::String& units, int minimum, int maximum, int stepSize = 1)
        : suffix(units), limits(minimum, maximum + 1), step(stepSize), value(minimum)
    {
        decrease.setTitle("Decrease " + name);
        increase.setTitle("Increase " + name);
        display.setTitle(name);
        display.setJustificationType(juce::Justification::centred);
        display.setEditable(false, true);
        display.setTooltip("Double-click to enter " + name.toLowerCase());
        addAndMakeVisible(decrease);
        addAndMakeVisible(display);
        addAndMakeVisible(increase);
        decrease.onClick = [this] { editValue(value - step); };
        increase.onClick = [this] { editValue(value + step); };
        display.onTextChange = [this]
        {
            const auto digits = display.getText().upToFirstOccurrenceOf(suffix, false, false).trim();
            const auto magnitude = digits.startsWithChar('-') || digits.startsWithChar('+') ? digits.substring(1) : digits;
            editValue(magnitude.isNotEmpty() && magnitude.containsOnly("0123456789") ? digits.getIntValue() : value);
        };
        setValue(value);
    }

    int getValue() const noexcept { return value; }

    void setValue(int next)
    {
        value = juce::jlimit(limits.getStart(), limits.getEnd() - 1, next);
        display.setText(juce::String(value) + suffix, juce::dontSendNotification);
        decrease.setEnabled(value > limits.getStart());
        increase.setEnabled(value < limits.getEnd() - 1);
    }

    void resized() override
    {
        auto area = getLocalBounds();
        const auto buttonWidth = juce::roundToInt(area.getWidth() * 0.26f);
        decrease.setBounds(area.removeFromLeft(buttonWidth));
        increase.setBounds(area.removeFromRight(buttonWidth));
        display.setBounds(area);
    }

    std::function<void()> onValueChange;

private:
    void editValue(int next)
    {
        const auto previous = value;
        setValue(next);
        if (previous != value && onValueChange)
            onValueChange();
    }

    const juce::String suffix;
    const juce::Range<int> limits;
    const int step;
    int value;
    juce::TextButton decrease { juce::String::charToString(0x2212) }, increase { "+" };
    juce::Label display;
};

struct TrackEffect
{
    looper::ProjectEffect config;
    std::unique_ptr<EffectSlot> slot;
};

class Track final : public juce::Component
{
public:
    explicit Track(int number) : defaultName("Track " + juce::String(number))
    {
        setTitle(defaultName);
        setWantsKeyboardFocus(true);
        for (auto* control : std::array<juce::Component*, 4> { &mute, &panButton, &undoButton, &setup })
            addAndMakeVisible(*control);

        mute.setClickingTogglesState(true);
        mute.onClick = [this]
        {
            const auto isMuted = mute.getToggleState();
            muted.store(isMuted);
            mute.setActionLabel(isMuted ? "Unmute" : "Mute");
        };
        mute.setColour(juce::TextButton::buttonOnColourId, juce::Colour(0xff896136));
        undoButton.onClick = [this] { requestUndo(); };
        undoButton.setTooltip("Cancel the active pass or remove the newest completed pass");

        setup.setTooltip("Configure " + defaultName);
        mute.onLevelDrag = [this](float level) { setVolume(juce::roundToInt(level * 200.0f)); };
        setVolume(volume.load());
        panButton.onLevelDrag = [this](float level) { setPan(juce::roundToInt(level * 200.0f) - 100); };
        setPan(pan.load());
        clearHistory();
    }

    void setRowBounds(juce::Rectangle<int> bounds, int controlWidth)
    {
        const auto controlsChanged = controlsWidth != controlWidth;
        controlsWidth = controlWidth;
        if (getBounds() != bounds)
            setBounds(bounds);
        else if (controlsChanged)
            resized();
    }

    void paint(juce::Graphics& graphics) override
    {
        auto header = getLocalBounds().withWidth(controlsWidth).removeFromTop(headerHeight()).reduced(3, 1);
        if (icon.image.isValid())
        {
            const auto size = juce::jmax(0, header.getHeight() - 3);
            const auto iconBounds = header.removeFromLeft(size).withSizeKeepingCentre(size, size);
            graphics.setImageResamplingQuality(juce::Graphics::highResamplingQuality);
            graphics.drawImageWithin(icon.image, iconBounds.getX(), iconBounds.getY(), size, size,
                                     juce::RectanglePlacement::centred);
            header.removeFromLeft(6);
        }

        graphics.setFont(juce::FontOptions(juce::jlimit(11.0f, 16.0f, header.getHeight() * 0.63f), juce::Font::bold));
        graphics.setColour(juce::Colour(armedDisplay ? 0xffffb3bd : 0xffe6f2f3));
        const auto title = displayName() + (armedDisplay ? (countingDisplay ? "  |  Armed" : "  |  REC") : "");
        graphics.drawFittedText(title, header, juce::Justification::centredLeft, 1);
    }

    void resized() override
    {
        auto row = getLocalBounds().withWidth(controlsWidth);
        row.removeFromTop(headerHeight() + 2);
        row.removeFromBottom(5);
        row = row.withSizeKeepingCentre(row.getWidth(), juce::jmin(72, row.getHeight()));
        const auto gap = juce::jmax(2, row.getWidth() / 50);
        const auto available = row.getWidth() - 3 * gap;
        mute.setBounds(row.removeFromLeft(available * 32 / 100));
        row.removeFromLeft(gap);
        panButton.setBounds(row.removeFromLeft(available * 28 / 100));
        row.removeFromLeft(gap);
        undoButton.setBounds(row.removeFromLeft(available * 20 / 100));
        row.removeFromLeft(gap);
        setup.setBounds(row);
    }

    void mouseDown(const juce::MouseEvent& event) override
    {
        if (event.mods.isLeftButtonDown() && onSelect)
            onSelect();
    }

    bool keyPressed(const juce::KeyPress& key) override
    {
        if (onSelect && (key == juce::KeyPress::returnKey || key == juce::KeyPress::spaceKey))
        {
            onSelect();
            return true;
        }
        return false;
    }

    void update(bool counting, bool streamReady)
    {
        const auto armed = isRecording();
        if (armed != armedDisplay || (armed && counting != countingDisplay))
        {
            armedDisplay = armed;
            countingDisplay = counting;
            repaint(0, 0, controlsWidth, headerHeight());
        }
        undoButton.setEnabled(streamReady && (armed || activeRange.load() != 0 || completedRanges[0].load() != 0));
    }

    juce::String displayName() const { return customName.isNotEmpty() ? customName : defaultName; }

    void rename(const juce::String& name)
    {
        customName = name.trim();
        setup.setTooltip("Configure " + displayName());
        setTitle(displayName());
        repaint(0, 0, controlsWidth, headerHeight());
    }

    void setIcon(TrackIcon next)
    {
        icon = std::move(next);
        repaint(0, 0, controlsWidth, headerHeight());
    }

    float outputGain() const noexcept { return static_cast<float>(volume.load(std::memory_order_relaxed)) / 100.0f; }

    bool isRecording() const noexcept { return (commands.load() & recordBit) != 0; }
    void toggleRecording() noexcept
    {
        transposeOriginal.reset();
        commands.fetch_xor(recordBit);
    }
    void stopRecording() noexcept { commands.fetch_and(~recordBit); }

    void requestUndo() noexcept
    {
        transposeOriginal.reset();
        auto current = commands.load();
        unsigned next;
        do
        {
            next = (current & recordBit) != 0 ? (current & ~recordBit) | cancelBit
                                              : current + undoStep;
        }
        while (!commands.compare_exchange_weak(current, next));
    }

    bool consumeCommands(bool stopped) noexcept
    {
        const auto pending = commands.fetch_and(recordBit);
        if ((pending & cancelBit) != 0)
            engine.undo(true);
        const auto undoCount = juce::jmin(pending / undoStep, static_cast<unsigned>(looper::maxUndoDepth + 1));
        for (unsigned count = undoCount; count > 0; --count)
            engine.undo(false);
        if (stopped)
            engine.finishTake();
        return (pending & recordBit) != 0;
    }

    void clearHistory() noexcept
    {
        commands.store(0);
        displayedWaveBins.store(0, std::memory_order_relaxed);
        lastWaveRevision = 0;
        publishHistory({});
    }

    void requestWaveform() noexcept { waveRequested.store(true, std::memory_order_relaxed); }

    void publishWaveform() noexcept
    {
        if (!waveRequested.exchange(false, std::memory_order_relaxed)
            || lastWaveRevision == engine.waveformRevision())
            return;
        lastWaveRevision = engine.waveformRevision();
        const auto bins = engine.waveformBinCount();
        const auto& peaks = engine.waveformPeaks();
        for (std::size_t lane = 0; lane < displayWaveforms.size(); ++lane)
            for (std::size_t bin = 0; bin < bins; ++bin)
                displayWaveforms[lane][bin].store(static_cast<std::uint16_t>(
                    std::min(peaks[lane][bin], 1.0f) * 65535.0f + 0.5f), std::memory_order_relaxed);
        displayedWaveBins.store(bins, std::memory_order_release);
    }

    void drawWaveform(juce::Graphics& graphics, std::size_t lane, juce::Rectangle<float> timeline,
                      juce::Rectangle<float> clip, juce::Colour color) const
    {
        const auto bins = displayedWaveBins.load(std::memory_order_acquire);
        if (bins == 0 || clip.isEmpty())
            return;
        const auto binWidth = timeline.getWidth() / static_cast<float>(bins);
        const auto centre = timeline.getCentreY();
        const auto maxHeight = timeline.getHeight() * 0.42f;
        const auto stroke = juce::jlimit(1.0f, 3.0f, binWidth * 0.72f);
        const juce::Graphics::ScopedSaveState saved(graphics);
        graphics.reduceClipRegion(clip.toNearestInt());
        graphics.setColour(color);
        for (std::size_t bin = 0; bin < bins; ++bin)
        {
            const auto peak = displayWaveforms[lane][bin].load(std::memory_order_relaxed);
            if (peak == 0)
                continue;
            const auto binStart = timeline.getX() + static_cast<float>(bin) * binWidth;
            const auto visibleStart = juce::jmax(binStart, clip.getX());
            const auto visibleEnd = juce::jmin(binStart + binWidth, clip.getRight());
            if (visibleEnd <= visibleStart)
                continue;
            const auto x = (visibleStart + visibleEnd) * 0.5f;
            const auto width = juce::jmin(stroke, visibleEnd - visibleStart);
            const auto height = juce::jmax(0.5f, std::sqrt(static_cast<float>(peak) / 65535.0f) * maxHeight);
            graphics.fillRect(x - width * 0.5f, centre - height, width, 2.0f * height);
        }
    }

    void publishHistory(const looper::LoopEngine::History& history) noexcept
    {
        const auto pack = [](looper::LoopEngine::PassRange range)
        {
            return (static_cast<std::uint64_t>(range.begin) << 32) | range.end;
        };
        baseBeats.store(history.baseBeats, std::memory_order_relaxed);
        for (std::size_t index = 0; index < completedRanges.size(); ++index)
            completedRanges[index].store(pack(history.completed[index]), std::memory_order_relaxed);
        activeRange.store(pack(history.active), std::memory_order_relaxed);
    }

    void configure(const looper::ProjectTrack& config)
    {
        inputId.store(config.input);
        muted.store(config.muted);
        mute.setToggleState(config.muted, juce::dontSendNotification);
        mute.setActionLabel(config.muted ? "Unmute" : "Mute");
        midiInput = config.midiInput;
        rename(config.name);
        setVolume(config.volume);
        setPan(config.pan);
        setIcon(config.icon);
    }

    looper::ProjectTrack configuration() const
    {
        looper::ProjectTrack config { inputId.load(), muted.load(), {}, midiInput,
                                      customName, volume.load(), icon };
        config.pan = pan.load();
        for (const auto& effect : effects)
        {
            auto& saved = config.effects.emplace_back(effect.config);
            if (effect.slot != nullptr)
                effect.slot->get()->getStateInformation(saved.state);
        }
        return config;
    }

    looper::LoopEngine engine;
    std::unique_ptr<looper::LoopEngine> transposeOriginal;
    int transposeSemitones = 0;
    std::vector<TrackEffect> effects;
    std::atomic<bool> muted { false };
    std::atomic<int> inputId { 1 };
    std::atomic<int> pan { 0 };
    std::atomic<std::uint64_t> baseBeats { 0 }, activeRange { 0 };
    std::array<std::atomic<std::uint64_t>, looper::maxUndoDepth> completedRanges {};
    std::function<void()> onSelect;
    TrackIcon icon;
    PerformanceButton setup { PerformanceButton::Icon::settings, "Track setup" };
    MidiSetup::TrackInput midiInput;

private:
    int headerHeight() const noexcept { return juce::jlimit(14, 32, getHeight() / 4); }

    int controlsWidth = 0;
    bool armedDisplay = false, countingDisplay = false;
    static constexpr unsigned recordBit = 1, cancelBit = 2, undoStep = 4;
    std::atomic<unsigned> commands { 0 };
    std::atomic<bool> waveRequested { false };
    std::atomic<std::size_t> displayedWaveBins { 0 };
    std::uint64_t lastWaveRevision = 0;
    std::array<std::array<std::atomic<std::uint16_t>, looper::waveformBins>, looper::activeWaveformLane + 1>
        displayWaveforms {};
    juce::String defaultName, customName;
    std::atomic<int> volume { 100 };
    void setVolume(int percentage)
    {
        volume.store(percentage);
        mute.setLevel(static_cast<float>(percentage) / 200.0f);
    }
    void setPan(int position)
    {
        pan.store(position, std::memory_order_relaxed);
        panButton.setLevel((position + 100.0f) / 200.0f);
    }

    PerformanceButton panButton { PerformanceButton::Icon::pan, "Track pan" };
    PerformanceButton mute { PerformanceButton::Icon::speaker, "Mute" };
    PerformanceButton undoButton { PerformanceButton::Icon::undo, "Undo" };
};

class PerformanceView final : public juce::Component,
                              private juce::AudioIODeviceCallback,
                              private juce::Timer
{
public:
    PerformanceView()
    {
        looper::ProjectAudio{}.open(devices);
        deviceSettings = std::make_unique<juce::AudioDeviceSelectorComponent>(
            devices, 1, 2, 2, 2, false, false, false, false);
        setupContent.addChildComponent(*deviceSettings);
        setupContent.addChildComponent(midiSetup);

        for (int index = 0; index < maxTracks; ++index)
        {
            tracks[static_cast<std::size_t>(index)] = std::make_unique<Track>(index + 1);
            auto& track = trackAt(index);
            addChildComponent(track);
            track.onSelect = [this, index] { selectTrack(index); };
            track.setup.onClick = [this, index]
            {
                effectTrack = index;
                effectIndex = 0;
                showPanel(Panel::effects);
            };
        }

        for (auto* control : std::array<juce::Component*, 12> {
                 &status, &liveNotice, &liveSaveButton, &settingsButton, &transportButton, &clickButton, &recordButton,
                 &tempoBox, &meterBox, &barsBox, &resetLoopsButton, &masterButton })
            addAndMakeVisible(*control);
        for (auto* control : std::array<juce::Component*, 10> {
                 &doneButton, &gridButton, &audioButton, &projectButton, &midiButton,
                 &countLabel, &countBox, &gridStatus, &undoDepthLabel, &undoDepthBox })
            setupContent.addChildComponent(*control);
        for (auto* control : std::array<juce::Component*, 24> {
                 &trackDoneButton, &trackPicker, &trackPickerLabel,
                 &trackAudioBox, &trackAudioLabel,
                 &effectTitle, &effectBox, &chainBox, &addEffectButton, &removeEffectButton,
                 &moveEffectUpButton, &moveEffectDownButton, &editorButton, &effectStatus, &trackNameBox, &trackNameLabel,
                 &trackIconLabel, &trackIconPreview, &openIconButton, &clearIconButton, &trackIconStatus,
                 &transposeBox, &transposeButton, &transposeStatus })
            trackSetupContent.addChildComponent(*control);
        for (auto* control : clickSettings())
            setupContent.addChildComponent(*control);
        for (auto* control : trackMidiControls())
            trackSetupContent.addChildComponent(*control);
        for (auto* control : projectControls())
            setupContent.addChildComponent(*control);

        settingsButton.onClick = [this]
        {
            if (setupWindow != nullptr && setupWindow->isVisible())
                setupWindow->toFront(true);
            else
                showPanel(Panel::audio);
        };
        audioButton.onClick = [this] { showPanel(Panel::audio); };
        gridButton.onClick = [this] { showPanel(Panel::grid); };
        midiButton.onClick = [this] { showPanel(Panel::midi); };
        projectButton.onClick = [this] { showPanel(Panel::project); };
        transposeButton.setTooltip("Render the track at this pitch. Set 0 to restore the original before editing the take.");
        transposeButton.onClick = [this] { transposeSelectedTrack(); };
        resetLoopsButton.onClick = [this] { confirmResetLoops(); };
        newProjectButton.onClick = [this] { replaceProject({}, {}); };
        openProjectButton.setEnabled(false);
        openProjectButton.onClick = [this] { chooseProjectFile(false); };
        liveNotice.setJustificationType(juce::Justification::centredRight);
        liveSaveButton.setTooltip("Save the current project and its recorded loops");
        liveSaveButton.onClick = saveProjectButton.onClick = [this]
        {
            if (projectFile == juce::File{})
                chooseProjectFile(true);
            else
                saveProject(projectFile);
        };
        saveAsButton.onClick = [this] { chooseProjectFile(true); };
        recordButton.setEnabled(false);
        recordButton.setColour(juce::TextButton::buttonOnColourId, juce::Colour(0xff9e4051));
        recordButton.onClick = [this] { toggleSelectedRecording(); };
        doneButton.onClick = trackDoneButton.onClick = [this] { showPanel(Panel::live); };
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
        masterButton.setClickingTogglesState(true);
        masterButton.setColour(juce::TextButton::buttonOnColourId, juce::Colour(0xff896136));
        masterButton.onClick = [this] { setMasterMute(masterButton.getToggleState()); };
        masterButton.onLevelDrag = [this](float level) { setMasterVolume(juce::roundToInt(level * 200.0f)); };
        setMasterVolume(masterVolume.load());

        clickButton.onContextMenu = [this] { showClickSoundMenu(); };
        clickButton.setClickingTogglesState(true);
        clickButton.setColour(juce::TextButton::buttonOnColourId, juce::Colour(0xff345c63));
        clickButton.onClick = [this]
        {
            const auto enabled = clickButton.getToggleState();
            playbackClick.store(enabled);
            clickButton.setActionLabel(enabled ? "Turn off metronome" : "Turn on metronome");
        };
        effectBox.setTextWhenNothingSelected("Scanning for VST3 effects...");
        effectBox.setEnabled(false);
        effectBox.onChange = [this] { refreshEffectButtons(); };
        chainBox.onChange = [this]
        {
            editorWindow.reset();
            effectIndex = chainBox.getSelectedId() - 1;
            refreshEffectButtons();
        };
        addEffectButton.onClick = [this] { addEffect(); };
        removeEffectButton.onClick = [this] { changeEffect(0); };
        moveEffectUpButton.onClick = [this] { changeEffect(-1); };
        moveEffectDownButton.onClick = [this] { changeEffect(1); };
        editorButton.onClick = [this] { openEffectEditor(); };
        trackPickerLabel.setText("Track", juce::dontSendNotification);
        trackNameLabel.setText("Track name", juce::dontSendNotification);
        trackIconLabel.setText("Icon", juce::dontSendNotification);
        openIconButton.onClick = [this] { chooseTrackIcon(); };
        clearIconButton.onClick = [this]
        {
            trackAt(effectTrack).setIcon({});
            refreshTrackIcon();
        };
        trackNameBox.setInputRestrictions(60);
        trackNameBox.setSelectAllWhenFocused(true);
        trackNameBox.setJustification(juce::Justification::centredLeft);
        trackNameBox.setIndents(8, 0);
        trackNameBox.onTextChange = [this]
        {
            auto& track = trackAt(effectTrack);
            track.rename(trackNameBox.getText());
            trackPicker.changeItemText(effectTrack + 1, track.displayName());
            trackPicker.setSelectedId(effectTrack + 1, juce::dontSendNotification);
        };
        trackPicker.onChange = [this]
        {
            if (const auto id = trackPicker.getSelectedId(); id > 0 && id <= trackCount)
            {
                editorWindow.reset();
                editorWindow.reset();
                effectTrack = id - 1;
                effectIndex = 0;
                refreshEffectPanel();
                refreshTrackMidiPanel();
            }
        };
        trackAudioLabel.setText("ASIO input", juce::dontSendNotification);
        trackAudioBox.addItem("ASIO 1+2", 1);
        trackAudioBox.addItem("ASIO 1", 2);
        trackAudioBox.addItem("ASIO 2", 3);
        trackAudioBox.addItem("None", 4);
        trackAudioBox.onChange = [this]
        {
            if (const auto id = trackAudioBox.getSelectedId(); id > 0)
                trackAt(effectTrack).inputId.store(id);
        };
        trackMidiLabel.setText("MIDI input", juce::dontSendNotification);
        trackChannelLabel.setText("MIDI channel", juce::dontSendNotification);
        trackChannelBox.addItem("All channels", 1);
        for (int channel = 1; channel <= 16; ++channel)
            trackChannelBox.addItem(juce::String(channel), channel + 1);
        trackMidiBox.onChange = [this]
        {
            const auto id = trackMidiBox.getSelectedId();
            if (id < 1)
                return;
            trackAt(effectTrack).midiInput.device = id > 1
                ? trackMidiDevices.getReference(id - 2).identifier : juce::String{};
            updateTrackMidiRouting();
            refreshTrackMidiPanel();
        };
        trackChannelBox.onChange = [this]
        {
            trackAt(effectTrack).midiInput.channel = trackChannelBox.getSelectedId() - 1;
            updateTrackMidiRouting();
        };

        meterBox.setTitle("Time signature");
        meterBox.setTooltip("Time signature");
        resetLoopsButton.setTooltip("Clear all takes and unlock the grid");
        countLabel.setText("Tracks", juce::dontSendNotification);
        undoDepthLabel.setText("Undo passes", juce::dontSendNotification);
        for (int depth = 1; depth <= looper::maxUndoDepth; ++depth)
            undoDepthBox.addItem(juce::String(depth), depth);
        preCountLabel.setText("First-take count-in", juce::dontSendNotification);
        clickSoundLabel.setText("Click sound", juce::dontSendNotification);
        clickLevelLabel.setText("Click level", juce::dontSendNotification);
        preCountBox.addItem("Off", 1);
        for (int bars = 1; bars <= 4; ++bars)
            preCountBox.addItem(juce::String(bars) + (bars == 1 ? " bar" : " bars"), bars + 1);
        preCountBox.setSelectedId(2, juce::dontSendNotification);
        preCountBox.onChange = [this] { preCountBars.store(preCountBox.getSelectedId() - 1); };
        for (std::size_t index = 0; index < looper::clickSoundNames.size(); ++index)
            clickSoundBox.addItem(looper::clickSoundNames[index], static_cast<int>(index + 1));
        clickSoundBox.setSelectedId(1, juce::dontSendNotification);
        clickSoundBox.onChange = [this]
        {
            if (const auto id = clickSoundBox.getSelectedId(); id > 0)
                setClickSound(static_cast<looper::ClickSound>(id - 1));
        };
        clickLevelBox.setRange(0, looper::maxClickLevel * 100.0f, 1);
        clickLevelBox.setTextValueSuffix("%");
        clickLevelBox.setTextBoxStyle(juce::Slider::TextBoxLeft, false, 58, 32);
        clickLevelBox.setValue(35, juce::dontSendNotification);
        clickLevelBox.onValueChange = [this] { setClickLevel(static_cast<float>(clickLevelBox.getValue()) / 100.0f); };
        clickButton.onLevelDrag = [this](float level) { setClickLevel(std::round(level * looper::maxClickLevel * 100.0f) / 100.0f); };
        setClickLevel(clickLevel.load());
        for (std::size_t index = 0; index < meters.size(); ++index)
        {
            const auto meter = meters[index];
            meterBox.addItem(juce::String(meter.beats) + "/" + juce::String(meter.denominator),
                             static_cast<int>(index) + 1);
        }
        for (int value = 1; value <= maxTracks; ++value)
            countBox.addItem(juce::String(value), value);
        syncGridControls();
        tempoBox.onValueChange = [this] { updateTempo(); };
        barsBox.onValueChange = [this] { updateGrid(); };
        meterBox.onChange = undoDepthBox.onChange = [this] { updateGrid(); };
        countBox.onChange = [this] { updateTrackCount(); };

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
        closeLoadingDialog();
        editorWindow.reset();
        trackSetupWindow.reset();
        setupWindow.reset();
        devices.removeAudioCallback(this);
        if (scanner.joinable())
            scanner.join();
    }

    void paint(juce::Graphics& graphics) override
    {
        graphics.fillAll(juce::Colour(0xff15171c));
        const auto area = performanceArea();
        const auto rulerHeight = area.getHeight() * 0.12f;
        const auto rowHeight = (area.getHeight() - rulerHeight) / trackCount;
        auto timeline = area;
        timeline.removeFromLeft(trackControlsWidth());
        const auto beatWidth = timeline.getWidth() / grid.beats();
        graphics.setColour(juce::Colour(0xff20262e));
        graphics.fillRect(timeline);
        const auto frames = displayLoopFrames.load(std::memory_order_relaxed);
        for (int row = 0; row < trackCount; ++row)
        {
            auto& track = trackAt(row);
            const auto y = timeline.getY() + rulerHeight + rowHeight * row;
            const auto mask = track.baseBeats.load(std::memory_order_relaxed);
            const auto active = track.activeRange.load(std::memory_order_relaxed);
            std::array<std::uint64_t, looper::maxUndoDepth + 1> ranges {};
            int passes = 0;
            for (const auto& source : track.completedRanges)
                if (const auto range = source.load(std::memory_order_relaxed); range != 0)
                    ranges[static_cast<std::size_t>(passes++)] = range;
            if (active != 0)
                ranges[static_cast<std::size_t>(passes++)] = active;
            const auto laneHeight = rowHeight / (passes + 1);
            const auto muted = track.muted.load();
            graphics.setColour(juce::Colour(0xff272f39));
            graphics.fillRect(juce::Rectangle<float>(timeline.getX(), y + 1, timeline.getWidth(), laneHeight - 2));
            for (int beat = 0; beat < grid.beats(); ++beat)
                if ((mask & (std::uint64_t{1} << beat)) != 0)
                {
                    graphics.setColour(juce::Colour(muted ? 0xff4c5863 : 0xff345e66));
                    graphics.fillRect(juce::Rectangle<float>(
                        timeline.getX() + beatWidth * beat, y + 1, beatWidth, laneHeight - 2));
                }
            const auto baseLane = juce::Rectangle<float>(timeline.getX(), y + 1, timeline.getWidth(), laneHeight - 2);
            track.drawWaveform(graphics, 0, baseLane, baseLane, juce::Colour(muted ? 0xff82909a : 0xff98bcc5));
            if (frames != 0)
                for (int index = 0; index < passes; ++index)
                {
                    const auto range = ranges[static_cast<std::size_t>(index)];
                    const auto start = static_cast<float>(range >> 32) / static_cast<float>(frames);
                    const auto end = static_cast<float>(range & 0xffffffffu) / static_cast<float>(frames);
                    const auto laneY = y + laneHeight * (index + 1);
                    const auto isActive = active != 0 && index + 1 == passes;
                    graphics.setColour(juce::Colour(0xff15171c));
                    graphics.drawHorizontalLine(juce::roundToInt(laneY), timeline.getX(), timeline.getRight());
                    graphics.setColour(juce::Colour(muted ? 0xff4c5863 : isActive ? 0xffbb566b : 0xff327e7c));
                    const auto lane = juce::Rectangle<float>(timeline.getX(), laneY + 1, timeline.getWidth(), laneHeight - 2);
                    const auto rangeBounds = juce::Rectangle<float>(timeline.getX() + start * timeline.getWidth(),
                        laneY + 1, (end - start) * timeline.getWidth(), laneHeight - 2);
                    graphics.fillRect(rangeBounds);
                    const auto waveLane = isActive ? looper::activeWaveformLane : static_cast<std::size_t>(index + 1);
                    track.drawWaveform(graphics, waveLane, lane, rangeBounds,
                        juce::Colour(muted ? 0xffadb9c2 : isActive ? 0xffffc1cb : 0xffb0e9e3));
                }
            graphics.setColour(juce::Colour(row == selectedTrack ? 0xff202b31 : 0xff1b2027));
            graphics.fillRect(juce::Rectangle<float>(area.getX() + 1.0f, y + 2.0f,
                              trackControlsWidth() - 1.0f, rowHeight - 4.0f));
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

        for (int row = 0; row < trackCount; ++row)
        {
            const auto y = area.getY() + rulerHeight + rowHeight * row;
            const auto selected = row == selectedTrack;
            graphics.setColour(juce::Colour(selected ? 0xff68b9b6 : 0xff46515d));
            const auto outline = juce::Rectangle<float>(area.getX() + 1.0f, y + 2.0f,
                                                        area.getWidth() - 2.0f, rowHeight - 4.0f);
            graphics.drawRoundedRectangle(outline, 5.0f, selected ? 2.0f : 1.0f);
        }
    }

    void resized() override
    {
        const auto width = static_cast<float>(getWidth());
        const auto height = static_cast<float>(getHeight());
        const auto bounds = [width, height](float x, float y, float w, float h)
        {
            return juce::Rectangle<float>(x * width, y * height, w * width, h * height).toNearestInt();
        };
        status.setBounds(bounds(0.025f, 0.014f, 0.45f, 0.036f));
        liveNotice.setBounds(bounds(0.48f, 0.014f, 0.495f, 0.036f));

        juce::FlexBox toolbar;
        const auto gap = width * 0.008f;
        const std::array<std::pair<juce::Component*, float>, 10> controls {{
            { &tempoBox, 12.0f }, { &meterBox, 7.0f }, { &barsBox, 11.0f },
            { &resetLoopsButton, 11.0f }, { &recordButton, 13.0f }, { &transportButton, 9.0f },
            { &clickButton, 12.0f }, { &masterButton, 10.0f },
            { &liveSaveButton, 7.0f }, { &settingsButton, 8.0f }
        }};
        for (std::size_t index = 0; index < controls.size(); ++index)
        {
            const auto [control, weight] = controls[index];
            toolbar.items.add(juce::FlexItem(*control).withFlex(weight)
                .withMargin(juce::FlexItem::Margin(0.0f, index + 1 == controls.size() ? 0.0f : gap, 0.0f, 0.0f)));
        }
        toolbar.performLayout(bounds(0.025f, 0.056f, 0.95f, 0.078f));

        const auto area = performanceArea();
        const auto rulerHeight = area.getHeight() * 0.12f;
        const auto rowHeight = (area.getHeight() - rulerHeight) / trackCount;
        const auto controlsWidth = trackControlsWidth() - static_cast<float>(getWidth()) * 0.01f;
        for (int row = 0; row < trackCount; ++row)
            trackAt(row).setRowBounds(juce::Rectangle<float>(area.getX() + 6.0f,
                area.getY() + rulerHeight + rowHeight * row, area.getWidth() - 12.0f, rowHeight).toNearestInt(),
                juce::roundToInt(controlsWidth - 6.0f));
    }

private:
    void layoutSetup(bool tracksWindow)
    {
        const auto& content = tracksWindow ? trackSetupContent : setupContent;
        const auto width = static_cast<float>(content.getWidth());
        const auto height = static_cast<float>(content.getHeight());
        const auto bounds = [width, height](float x, float y, float w, float h)
        {
            return juce::Rectangle<float>(x * width, y * height, w * width, h * height).toNearestInt();
        };
        if (tracksWindow)
        {
            transposeBox.setBounds(bounds(0.04f, 0.045f, 0.17f, 0.08f));
            transposeButton.setBounds(bounds(0.23f, 0.035f, 0.21f, 0.10f));
            transposeStatus.setBounds(bounds(0.45f, 0.035f, 0.34f, 0.10f));
            trackDoneButton.setBounds(bounds(0.80f, 0.035f, 0.16f, 0.10f));
            trackPickerLabel.setBounds(bounds(0.04f, 0.19f, 0.13f, 0.10f));
            trackPicker.setBounds(bounds(0.18f, 0.19f, 0.32f, 0.10f));
            trackAudioLabel.setBounds(bounds(0.53f, 0.19f, 0.16f, 0.10f));
            trackAudioBox.setBounds(bounds(0.70f, 0.19f, 0.26f, 0.10f));
            trackNameLabel.setBounds(bounds(0.04f, 0.33f, 0.13f, 0.10f));
            trackNameBox.setBounds(bounds(0.18f, 0.33f, 0.32f, 0.10f));
            trackIconLabel.setBounds(bounds(0.53f, 0.33f, 0.07f, 0.10f));
            trackIconPreview.setBounds(bounds(0.60f, 0.345f, 0.07f, 0.07f));
            openIconButton.setBounds(bounds(0.68f, 0.33f, 0.17f, 0.10f));
            clearIconButton.setBounds(bounds(0.87f, 0.33f, 0.09f, 0.10f));
            trackIconStatus.setBounds(bounds(0.53f, 0.434f, 0.43f, 0.037f));
            effectTitle.setBounds(bounds(0.04f, 0.61f, 0.13f, 0.08f));
            chainBox.setBounds(bounds(0.18f, 0.61f, 0.32f, 0.08f));
            moveEffectUpButton.setBounds(bounds(0.52f, 0.61f, 0.09f, 0.08f));
            moveEffectDownButton.setBounds(bounds(0.62f, 0.61f, 0.09f, 0.08f));
            removeEffectButton.setBounds(bounds(0.72f, 0.61f, 0.11f, 0.08f));
            editorButton.setBounds(bounds(0.84f, 0.61f, 0.12f, 0.08f));
            effectBox.setBounds(bounds(0.18f, 0.72f, 0.65f, 0.08f));
            addEffectButton.setBounds(bounds(0.84f, 0.72f, 0.12f, 0.08f));
            effectStatus.setBounds(bounds(0.18f, 0.83f, 0.78f, 0.12f));
            trackMidiLabel.setBounds(bounds(0.04f, 0.47f, 0.13f, 0.08f));
            trackMidiBox.setBounds(bounds(0.18f, 0.47f, 0.32f, 0.08f));
            trackChannelLabel.setBounds(bounds(0.53f, 0.47f, 0.16f, 0.08f));
            trackChannelBox.setBounds(bounds(0.70f, 0.47f, 0.26f, 0.08f));
            trackMidiStatus.setBounds(bounds(0.18f, 0.55f, 0.78f, 0.05f));
            return;
        }
        audioButton.setBounds(bounds(0.04f, 0.035f, 0.17f, 0.10f));
        gridButton.setBounds(bounds(0.23f, 0.035f, 0.13f, 0.10f));
        midiButton.setBounds(bounds(0.38f, 0.035f, 0.23f, 0.10f));
        projectButton.setBounds(bounds(0.63f, 0.035f, 0.16f, 0.10f));
        doneButton.setBounds(bounds(0.81f, 0.035f, 0.15f, 0.10f));
        midiSetup.setBounds(bounds(0.04f, 0.16f, 0.92f, 0.80f));
        deviceSettings->setBounds(bounds(0.04f, 0.16f, 0.92f, 0.81f));
        projectName.setBounds(bounds(0.05f, 0.18f, 0.90f, 0.10f));
        newProjectButton.setBounds(bounds(0.05f, 0.32f, 0.21f, 0.13f));
        openProjectButton.setBounds(bounds(0.28f, 0.32f, 0.21f, 0.13f));
        saveProjectButton.setBounds(bounds(0.51f, 0.32f, 0.21f, 0.13f));
        saveAsButton.setBounds(bounds(0.74f, 0.32f, 0.21f, 0.13f));
        projectStatus.setBounds(bounds(0.05f, 0.50f, 0.90f, 0.20f));

        countLabel.setBounds(bounds(0.04f, 0.21f, 0.16f, 0.10f));
        countBox.setBounds(bounds(0.20f, 0.21f, 0.27f, 0.10f));
        const auto clickControls = clickSettings();
        for (std::size_t index = 0; index < clickControls.size(); index += 2)
        {
            const auto y = 0.21f + 0.13f * static_cast<float>(index / 2);
            clickControls[index]->setBounds(bounds(0.53f, y, 0.16f, 0.10f));
            clickControls[index + 1]->setBounds(bounds(0.69f, y, 0.27f, 0.10f));
        }
        gridStatus.setBounds(bounds(0.05f, 0.76f, 0.63f, 0.12f));
        undoDepthLabel.setBounds(bounds(0.04f, 0.34f, 0.16f, 0.10f));
        undoDepthBox.setBounds(bounds(0.20f, 0.34f, 0.27f, 0.10f));
    }

    enum class AudioState { disconnected, needsAsio, needsChannels, ready, error, effectError, rateChanged, storageLimit };
    enum class Panel { live, audio, grid, effects, midi, project };

    Track& trackAt(int index) const { return *tracks[static_cast<std::size_t>(index)]; }

    std::array<juce::Component*, 6> projectControls()
    {
        return { &projectName, &projectStatus, &newProjectButton, &openProjectButton,
                 &saveProjectButton, &saveAsButton };
    }

    std::array<juce::Component*, 5> trackMidiControls()
    {
        return { &trackMidiLabel, &trackMidiBox, &trackChannelLabel, &trackChannelBox, &trackMidiStatus };
    }

    void updateTrackMidiRouting()
    {
        std::array<MidiSetup::TrackInput, maxTracks> routes;
        for (int index = 0; index < trackCount; ++index)
            routes[static_cast<std::size_t>(index)] = trackAt(index).midiInput;
        midiSetup.setTrackInputs(routes);
    }

    void refreshTrackMidiPanel()
    {
        trackMidiDevices = juce::MidiInput::getAvailableDevices();
        const auto& route = trackAt(effectTrack).midiInput;
        trackMidiBox.clear(juce::dontSendNotification);
        trackMidiBox.addItem("None", 1);
        int selected = route.device.isEmpty() ? 1 : 0;
        for (int index = 0; index < trackMidiDevices.size(); ++index)
        {
            const auto& device = trackMidiDevices.getReference(index);
            trackMidiBox.addItem(device.name, index + 2);
            if (device.identifier == route.device)
                selected = index + 2;
        }
        trackMidiBox.setTextWhenNothingSelected("Saved MIDI input unavailable");
        trackMidiBox.setSelectedId(selected, juce::dontSendNotification);
        trackChannelBox.setSelectedId(route.channel + 1, juce::dontSendNotification);
        trackMidiStatus.setText(route.device.isNotEmpty() && !midiSetup.isInputOpen(route.device)
            ? "Could not open the track MIDI input. Check the connection and reopen this panel."
            : "Track MIDI and audio are routed through the FX chain.", juce::dontSendNotification);
    }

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
            track.toggleRecording();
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

    float trackControlsWidth() const noexcept { return static_cast<float>(getWidth()) * 0.30f; }

    void stopRecording()
    {
        for (auto& track : tracks)
            track->stopRecording();
    }

    void showPanel(Panel next)
    {
        if (panel == Panel::audio && devices.getCurrentAudioDevice() != nullptr)
            unavailableAudio.reset();
        panel = next;
        if (panel == Panel::grid)
            syncGridControls();
        if (panel != Panel::live)
            stopRecording();
        if (panel != Panel::effects)
            editorWindow.reset();
        const auto live = panel == Panel::live;
        const auto trackSetup = panel == Panel::effects;
        clickButton.setEnabled(live);
        masterButton.setEnabled(live);
        const auto globalSetup = !live && !trackSetup;
        if (globalSetup && setupWindow == nullptr)
            setupWindow = std::make_unique<SetupWindow>("Looper Setup", setupContent,
                [this] { layoutSetup(false); }, [this] { showPanel(Panel::live); });
        if (trackSetup && trackSetupWindow == nullptr)
            trackSetupWindow = std::make_unique<SetupWindow>("Track Setup", trackSetupContent,
                [this] { layoutSetup(true); }, [this] { showPanel(Panel::live); });
        for (auto* button : { &gridButton, &audioButton, &midiButton, &projectButton, &doneButton })
            button->setVisible(globalSetup);
        gridButton.setToggleState(panel == Panel::grid, juce::dontSendNotification);
        audioButton.setToggleState(panel == Panel::audio, juce::dontSendNotification);
        projectButton.setToggleState(panel == Panel::project, juce::dontSendNotification);
        trackDoneButton.setVisible(trackSetup);
        midiButton.setToggleState(panel == Panel::midi, juce::dontSendNotification);
        for (auto* control : projectControls())
            control->setVisible(panel == Panel::project);
        if (panel == Panel::project)
            projectName.setText(projectFile == juce::File{} ? "Untitled project" : projectFile.getFileName(),
                                juce::dontSendNotification);
        midiSetup.setVisible(panel == Panel::midi);
        deviceSettings->setVisible(panel == Panel::audio);
        for (int index = 0; index < maxTracks; ++index)
        {
            trackAt(index).setVisible(index < trackCount);
            trackAt(index).setEnabled(live);
        }
        for (auto* control : std::array<juce::Component*, 23> {
                 &trackPicker, &trackPickerLabel, &trackAudioBox, &trackAudioLabel,
                 &effectTitle, &effectBox, &chainBox, &addEffectButton, &removeEffectButton,
                 &moveEffectUpButton, &moveEffectDownButton, &editorButton, &effectStatus,
                 &trackNameBox, &trackNameLabel, &trackIconLabel, &trackIconPreview,
                 &openIconButton, &clearIconButton, &trackIconStatus, &transposeBox, &transposeButton, &transposeStatus })
            control->setVisible(panel == Panel::effects);
        for (auto* control : trackMidiControls())
            control->setVisible(panel == Panel::effects);
        for (auto* control : std::array<juce::Component*, 5> {
                 &countLabel, &countBox, &gridStatus, &undoDepthLabel, &undoDepthBox })
            control->setVisible(panel == Panel::grid);
        for (auto* control : clickSettings())
            control->setVisible(panel == Panel::grid);
        if (panel == Panel::effects)
        {
            trackPicker.clear(juce::dontSendNotification);
            for (int index = 0; index < trackCount; ++index)
                trackPicker.addItem(trackAt(index).displayName(), index + 1);
            trackPicker.setSelectedId(effectTrack + 1, juce::dontSendNotification);
            updateTrackMidiRouting();
            refreshEffectPanel();
            refreshTrackMidiPanel();
        }
        if (setupWindow != nullptr)
        {
            setupWindow->setVisible(globalSetup);
            if (globalSetup)
                setupWindow->toFront(true);
        }
        if (trackSetupWindow != nullptr)
        {
            trackSetupWindow->setVisible(trackSetup);
            if (trackSetup)
                trackSetupWindow->toFront(true);
        }
        resized();
        repaint();
    }

    void setClickSound(looper::ClickSound sound)
    {
        clickSound.store(sound);
        clickSoundBox.setSelectedId(static_cast<int>(sound) + 1, juce::dontSendNotification);
    }

    void showClickSoundMenu()
    {
        juce::PopupMenu menu;
        const auto current = static_cast<std::size_t>(clickSound.load());
        for (std::size_t index = 0; index < looper::clickSoundNames.size(); ++index)
            menu.addItem(static_cast<int>(index + 1), looper::clickSoundNames[index], true, index == current);

        menu.showMenuAsync(juce::PopupMenu::Options{}.withTargetComponent(&clickButton),
            [safe = juce::Component::SafePointer<PerformanceView>(this)](int id)
            {
                if (safe != nullptr && id > 0)
                    safe->setClickSound(static_cast<looper::ClickSound>(id - 1));
            });
    }

    void setMasterVolume(int percentage)
    {
        masterVolume.store(percentage);
        masterButton.setLevel(static_cast<float>(percentage) / 200.0f);
    }

    void setMasterMute(bool muted)
    {
        masterMuted.store(muted);
        masterButton.setToggleState(muted, juce::dontSendNotification);
        masterButton.setActionLabel(muted ? "Unmute master" : "Mute master");
    }

    float masterGain() const noexcept
    {
        return masterMuted.load() ? 0.0f : static_cast<float>(masterVolume.load()) / 100.0f;
    }

    void setClickLevel(float level)
    {
        clickLevel.store(level);
        clickButton.setLevel(level / looper::maxClickLevel);
        clickLevelBox.setValue(level * 100.0f, juce::dontSendNotification);
    }

    void syncGridControls()
    {
        tempoBox.setValue(grid.bpm);
        meterBox.setSelectedId(grid.meter + 1, juce::dontSendNotification);
        barsBox.setValue(grid.bars);
        for (int count = 1; count <= maxTracks; ++count)
            countBox.setItemEnabled(count, !gridLocked.load() || count >= trackCount);
        countBox.setSelectedId(trackCount, juce::dontSendNotification);
        undoDepthBox.setSelectedId(grid.undoDepth, juce::dontSendNotification);
    }

    static juce::PropertiesFile::Options projectPreferencesOptions()
    {
        juce::PropertiesFile::Options options;
        options.applicationName = "Looper";
        options.folderName = "Looper";
        options.filenameSuffix = ".settings";
        return options;
    }

    void rememberProject(const juce::File& file)
    {
        if (file == juce::File{})
            projectPreferences.removeValue("lastProject");
        else
            projectPreferences.setValue("lastProject", file.getFullPathName());
        projectPreferences.saveIfNeeded();
    }

    void restoreLastProject()
    {
        const auto path = projectPreferences.getValue("lastProject");
        if (path.isEmpty() || projectFile != juce::File{} || gridLocked.load() || countBeat.load() != 0)
            return;

        const juce::File file(path);
        looper::ProjectConfig config;
        const auto result = looper::ProjectConfig::read(file, config);
        if (result.wasOk())
        {
            applyProject(std::move(config), file, true);
            return;
        }

        projectStatus.setText("Could not reopen " + file.getFileName() + ". " + result.getErrorMessage(),
                              juce::dontSendNotification);
        showPanel(Panel::project);
    }

    void chooseProjectFile(bool saving)
    {
        const auto initial = projectFile == juce::File{}
            ? juce::File::getSpecialLocation(juce::File::userDocumentsDirectory)
            : projectFile;
        chooser = std::make_unique<juce::FileChooser>(saving ? "Save Looper project" : "Open Looper project",
                                                       initial, "*.looper");
        const auto chooserFlags = juce::FileBrowserComponent::canSelectFiles
            | (saving ? juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::warnAboutOverwriting
                      : juce::FileBrowserComponent::openMode);
        chooser->launchAsync(chooserFlags, [safe = juce::Component::SafePointer<PerformanceView>(this), saving]
                                    (const juce::FileChooser& dialog)
        {
            if (safe == nullptr || dialog.getResults().isEmpty())
                return;
            const auto file = dialog.getResult();
            if (saving)
                safe->saveProject(file.withFileExtension("looper"));
            else
            {
                looper::ProjectConfig config;
                const auto result = looper::ProjectConfig::read(file, config);
                if (result.failed())
                    safe->projectStatus.setText(result.getErrorMessage(), juce::dontSendNotification);
                else
                    safe->replaceProject(std::move(config), file);
            }
        });
    }

    bool isAnyTrackArmed() const
    {
        return std::any_of(tracks.begin(), tracks.begin() + trackCount, [](const auto& track)
        {
            return track->isRecording();
        });
    }

    void saveProject(const juce::File& file)
    {
        if (panel == Panel::live && (isAnyTrackArmed() || countBeat.load() != 0))
        {
            showLiveNotice("End the take before saving.");
            return;
        }

        looper::ProjectConfig config;
        config.grid = grid;
        config.selectedTrack = selectedTrack;
        config.midi = midiSetup.getConfig();
        config.preCountBars = preCountBars.load();
        config.clickSound = clickSound.load();
        config.clickLevel = clickLevel.load();
        config.playbackClick = playbackClick.load();
        config.masterVolume = masterVolume.load();
        config.masterMuted = masterMuted.load();
        config.audio = unavailableAudio.value_or(looper::ProjectAudio {
            devices.getCurrentAudioDeviceType(), devices.getAudioDeviceSetup() });
        if (config.audio.type.isEmpty())
            config.audio.type = "ASIO";

        devices.removeAudioCallback(this);
        auto result = juce::Result::ok();
        try
        {
            config.tracks.clear();
            for (int index = 0; index < trackCount; ++index)
            {
                const auto& track = trackAt(index);
                auto& saved = config.tracks.emplace_back(track.configuration());
                saved.loopAudio = track.engine.snapshotAudio();
                if (!saved.loopAudio.empty())
                    config.loopSampleRate = preparedSampleRate;
            }
        }
        catch (...)
        {
            result = juce::Result::fail("Could not capture the project settings or loop audio.");
        }
        devices.addAudioCallback(this);
        if (result.wasOk())
            result = config.save(file);
        if (result.wasOk())
        {
            projectFile = file;
            rememberProject(file);
            projectName.setText(file.getFileName(), juce::dontSendNotification);
        }
        projectStatus.setText(result.wasOk() ? "Project saved with its loop audio."
                                             : result.getErrorMessage(), juce::dontSendNotification);
        if (panel == Panel::live)
            showLiveNotice(result.wasOk() ? "Saved " + file.getFileName() : result.getErrorMessage());
    }

    void showLiveNotice(const juce::String& message)
    {
        liveNotice.setText(message, juce::dontSendNotification);
        liveNoticeUntil = juce::Time::getMillisecondCounterHiRes() + 6000.0;
    }

    void confirmResetLoops()
    {
        if (!gridLocked.load())
            return;

        auto* dialog = new juce::AlertWindow("Reset all loops?",
            "This permanently clears all recorded takes and undo history. Your project settings are kept.",
            juce::MessageBoxIconType::WarningIcon, this);
        dialog->addButton("Reset loops", 1);
        dialog->addButton("Cancel", 0, juce::KeyPress(juce::KeyPress::escapeKey));
        auto* callback = juce::ModalCallbackFunction::create(
            [safe = juce::Component::SafePointer<PerformanceView>(this)](int choice)
        {
            if (safe == nullptr || choice != 1)
                return;
            safe->devices.removeAudioCallback(safe.getComponent());
            safe->clearLoopSession();
            safe->devices.addAudioCallback(safe.getComponent());
            safe->repaint();
        });
        dialog->enterModalState(true, callback, true);
    }

    // The audio callback must be detached while clearing the session.
    void clearLoopSession()
    {
        transport.stop();
        metronome.cancelCountIn();
        preparedSampleRate = 0.0;
        gridChangeError.clear();
        displayLoopFrames.store(0);
        gridLocked.store(false);
        streaming.store(false);
        transportRunning.store(false);
        playRequested.store(false);
        stopRequested.store(false);
        countBeat.store(0);
        playheadFraction.store(0.0f);
        state.store(AudioState::disconnected);
        for (auto& track : tracks)
        {
            track->clearHistory();
            track->engine = looper::LoopEngine{};
            track->transposeOriginal.reset();
        }
    }

    void replaceProject(looper::ProjectConfig config, juce::File file)
    {
        if (!gridLocked.load())
        {
            applyProject(std::move(config), file);
            return;
        }
        auto* dialog = new juce::AlertWindow("Replace the current project?",
            "Replacing this project discards any changes since your last save.",
            juce::MessageBoxIconType::WarningIcon, &setupContent);
        dialog->addButton("Continue", 1);
        dialog->addButton("Cancel", 0, juce::KeyPress(juce::KeyPress::escapeKey));
        auto* callback = juce::ModalCallbackFunction::create(
            [safe = juce::Component::SafePointer<PerformanceView>(this),
             config = std::move(config), file = std::move(file)](int choice) mutable
        {
            if (safe != nullptr && choice == 1)
                safe->applyProject(std::move(config), file);
        });
        dialog->enterModalState(true, callback, true);
    }

    struct ProjectLoad
    {
        looper::ProjectConfig config;
        juce::File file;
        bool atStartup;
        std::size_t trackIndex = 0, effectIndex = 0;
        juce::StringArray warnings;
        std::array<std::vector<TrackEffect>, maxTracks> chains {};
    };

    void applyProject(looper::ProjectConfig config, const juce::File& file, bool atStartup = false)
    {
        if (pendingProject != nullptr)
            return;

        if (file == juce::File{})
        {
            ProjectLoad empty { std::move(config), file, atStartup };
            finishProjectLoad(empty);
            return;
        }

        pendingProject = std::make_unique<ProjectLoad>(ProjectLoad{ std::move(config), file, atStartup });
        auto* anchor = setupWindow != nullptr && setupWindow->isVisible()
            ? static_cast<juce::Component*>(setupWindow.get()) : this;
        loadingDialog = std::make_unique<juce::AlertWindow>("Loading project", file.getFileName(),
            juce::MessageBoxIconType::NoIcon, anchor);
        loadingSpinner.setSize(150, 44);
        loadingDialog->addCustomComponent(&loadingSpinner);
        loadingDialog->setEscapeKeyCancels(false);
        loadingDialog->enterModalState(true);
        nextLoadStep = juce::Time::getMillisecondCounterHiRes() + 70.0;
    }

    void closeLoadingDialog()
    {
        if (loadingDialog != nullptr)
        {
            loadingDialog->exitModalState(0);
            loadingDialog.reset();
        }
    }

    void advanceProjectLoad()
    {
        if (loadingStepRunning)
            return;

        loadingSpinner.repaint();
        if (juce::Time::getMillisecondCounterHiRes() < nextLoadStep)
            return;

        const juce::ScopedValueSetter<bool> loadingGuard(loadingStepRunning, true);
        auto& load = *pendingProject;
        while (load.trackIndex < load.config.tracks.size())
        {
            auto& effects = load.config.tracks[load.trackIndex].effects;
            if (load.effectIndex < effects.size())
            {
                auto& saved = effects[load.effectIndex++];
                loadProjectEffect(load, saved);
                // Let the message thread paint between VST3 calls.
                nextLoadStep = juce::Time::getMillisecondCounterHiRes() + 40.0;
                return;
            }
            effects.clear();
            ++load.trackIndex;
            load.effectIndex = 0;
        }

        finishProjectLoad(load);
        pendingProject.reset();
        closeLoadingDialog();
    }

    void loadProjectEffect(ProjectLoad& load, looper::ProjectEffect& saved)
    {
        const auto& audio = load.config.audio.setup;
        const auto rate = audio.sampleRate > 0 ? audio.sampleRate : 48000.0;
        const auto size = audio.bufferSize > 0 ? audio.bufferSize : 512;
        std::unique_ptr<EffectSlot> slot;
        juce::String error;
        try
        {
            const auto found = std::find_if(scannedEffects.begin(), scannedEffects.end(), [&saved](const auto& plugin)
            {
                return plugin.isDuplicateOf(saved.plugin)
                    || (plugin.uniqueId == saved.plugin.uniqueId && plugin.name == saved.plugin.name
                        && plugin.manufacturerName == saved.plugin.manufacturerName);
            });
            if (found != scannedEffects.end())
            {
                if (auto plugin = EffectSlot::load(*found, rate, size, error))
                {
                    if (saved.state.getSize() > 0)
                        plugin->setStateInformation(saved.state.getData(), static_cast<int>(saved.state.getSize()));
                    saved.plugin = *found;
                    slot = std::make_unique<EffectSlot>(std::move(plugin));
                }
            }
        }
        catch (...) {}
        if (slot == nullptr)
            load.warnings.add("Track " + juce::String(static_cast<int>(load.trackIndex) + 1) + ": "
                              + saved.plugin.name + " could not be loaded.");
        load.chains[load.trackIndex].push_back({ std::move(saved), std::move(slot) });
    }

    void finishProjectLoad(ProjectLoad& load)
    {
        auto& config = load.config;
        auto& warnings = load.warnings;
        std::array<looper::LoopEngine, maxTracks> savedEngines;
        const auto hasAudio = config.loopSampleRate > 0.0;
        const auto savedFrames = hasAudio
            ? static_cast<std::size_t>(std::llround(config.loopSampleRate * config.grid.seconds())) : 0;
        if (hasAudio)
        {
            try
            {
                for (std::size_t index = 0; index < config.tracks.size(); ++index)
                {
                    const auto& saved = config.tracks[index];
                    auto& engine = savedEngines[index];
                    engine.prepare(savedFrames, saved.volume / 100.0f, config.grid.undoDepth, config.grid.beats());
                    if (!saved.loopAudio.empty())
                        engine.restoreAudio(saved.loopAudio);
                }
            }
            catch (...)
            {
                projectStatus.setText("Could not allocate memory for the saved loops.", juce::dontSendNotification);
                showPanel(Panel::project);
                return;
            }
        }

        editorWindow.reset();
        devices.removeAudioCallback(this);
        clearLoopSession();
        grid = config.grid;
        trackCount = static_cast<int>(config.tracks.size());
        selectedTrack = config.selectedTrack;
        effectTrack = selectedTrack;
        effectIndex = 0;
        const looper::ProjectTrack defaultTrack;
        for (int index = 0; index < maxTracks; ++index)
        {
            auto& track = trackAt(index);
            track.effects = std::move(load.chains[static_cast<std::size_t>(index)]);
            track.configure(index < trackCount ? config.tracks[static_cast<std::size_t>(index)] : defaultTrack);
        }
        if (hasAudio)
        {
            loopFrames = savedFrames;
            preparedSampleRate = config.loopSampleRate;
            displayLoopFrames.store(savedFrames);
            gridLocked.store(true);
            transport.prepare(savedFrames);
            metronome.prepare(preparedSampleRate, savedFrames, grid.bars, grid.beatsPerBar());
            for (int index = 0; index < trackCount; ++index)
            {
                auto& track = trackAt(index);
                track.engine = std::move(savedEngines[static_cast<std::size_t>(index)]);
                track.publishHistory(track.engine.history());
                track.requestWaveform();
                track.publishWaveform();
            }
        }
        preCountBars.store(config.preCountBars);
        setClickSound(config.clickSound);
        setClickLevel(config.clickLevel);
        setMasterVolume(config.masterVolume);
        setMasterMute(config.masterMuted);
        playbackClick.store(config.playbackClick);
        preCountBox.setSelectedId(config.preCountBars + 1, juce::dontSendNotification);
        clickButton.setToggleState(config.playbackClick, juce::dontSendNotification);
        clickButton.setActionLabel(config.playbackClick ? "Turn off metronome" : "Turn on metronome");
        syncGridControls();
        midiSetup.setConfig(config.midi);
        updateTrackMidiRouting();
        const auto audioError = config.audio.open(devices);
        unavailableAudio.reset();
        if (audioError.isNotEmpty())
        {
            unavailableAudio = config.audio;
            warnings.add("Audio device: " + audioError);
        }
        devices.addAudioCallback(this);
        liveNotice.setText({}, juce::dontSendNotification);
        projectFile = load.file;
        rememberProject(load.file);
        projectStatus.setText(warnings.isEmpty() ? (hasAudio ? "Saved loops loaded." : "Project ready. Start a take to record new loops.")
                                                 : warnings.joinIntoString("\n"), juce::dontSendNotification);
        refreshEffectPanel();
        showPanel(load.atStartup && warnings.isEmpty() ? Panel::live : Panel::project);
    }

    static bool trackStorageFits(std::size_t frames, int undoDepth, int count) noexcept
    {
        return looper::LoopEngine::storageBytes(frames, undoDepth)
            <= looper::loopStorageLimit / static_cast<std::size_t>(count);
    }

    void updateTrackCount()
    {
        const auto nextCount = countBox.getSelectedId();
        const auto locked = gridLocked.load();
        if (nextCount < 1 || nextCount > maxTracks || nextCount == trackCount
            || (locked && nextCount < trackCount))
        {
            syncGridControls();
            return;
        }

        gridChangeError.clear();
        std::array<looper::LoopEngine, maxTracks> newEngines;
        if (locked)
        {
            const auto frames = displayLoopFrames.load();
            if (!trackStorageFits(frames, grid.undoDepth, nextCount + transposeBackupCount()))
            {
                gridChangeError = "Adding these tracks would exceed the loop memory limit.";
                syncGridControls();
                return;
            }

            try
            {
                for (int index = trackCount; index < nextCount; ++index)
                    newEngines[static_cast<std::size_t>(index)].prepare(
                        frames, trackAt(index).outputGain(), grid.undoDepth, grid.beats());
            }
            catch (...)
            {
                gridChangeError = "There was not enough memory to add these tracks.";
                syncGridControls();
                return;
            }
        }

        devices.removeAudioCallback(this);
        if (!locked && gridLocked.load())
        {
            devices.addAudioCallback(this);
            syncGridControls();
            return;
        }
        if (locked)
        {
            for (int index = trackCount; index < nextCount; ++index)
            {
                auto& track = trackAt(index);
                track.engine = std::move(newEngines[static_cast<std::size_t>(index)]);
                track.clearHistory();
            }
        }
        else
        {
            preparedSampleRate = 0.0;
        }
        trackCount = nextCount;
        selectedTrack.store(juce::jmin(selectedTrack.load(), trackCount - 1));
        updateTrackMidiRouting();
        devices.addAudioCallback(this);
        syncGridControls();
        resized();
        repaint();
    }

    void updateTempo()
    {
        const auto bpm = tempoBox.getValue();
        if (bpm == grid.bpm)
            return;

        if (!gridLocked.load())
        {
            updateGrid();
            return;
        }

        if (transportRunning.load() || isAnyTrackArmed() || countBeat.load() != 0)
        {
            syncGridControls();
            showLiveNotice("Stop playback and end any take before changing tempo.");
            return;
        }

        auto next = grid;
        next.bpm = bpm;
        const auto frames = static_cast<std::size_t>(std::llround(preparedSampleRate * next.seconds()));
        if (frames == 0 || !trackStorageFits(frames, grid.undoDepth, trackCount + transposeBackupCount()))
        {
            syncGridControls();
            showLiveNotice("The new tempo would exceed the loop memory limit.");
            return;
        }

        devices.removeAudioCallback(this);
        juce::String message;
        try
        {
            std::array<looper::LoopEngine, maxTracks> rendered;
            std::array<std::unique_ptr<looper::LoopEngine>, maxTracks> originals;
            const auto render = [frames, rate = preparedSampleRate](const auto& audio)
            {
                return looper::stretchLoop(audio, rate, frames);
            };
            for (int index = 0; index < trackCount; ++index)
            {
                const auto& track = trackAt(index);
                const auto slot = static_cast<std::size_t>(index);
                rendered[slot] = track.engine.retimed(frames, track.outputGain(), render);
                if (track.transposeOriginal != nullptr)
                    originals[slot] = std::make_unique<looper::LoopEngine>(
                        track.transposeOriginal->retimed(frames, track.outputGain(), render));
            }
            looper::Metronome nextMetronome;
            nextMetronome.prepare(preparedSampleRate, frames, next.bars, next.beatsPerBar());

            grid = next;
            loopFrames = frames;
            displayLoopFrames.store(frames);
            transport.prepare(frames);
            metronome = std::move(nextMetronome);
            transportRunning.store(false);
            playRequested.store(false);
            stopRequested.store(false);
            playheadFraction.store(0.0f);
            for (int index = 0; index < trackCount; ++index)
            {
                auto& track = trackAt(index);
                const auto slot = static_cast<std::size_t>(index);
                track.engine = std::move(rendered[slot]);
                track.transposeOriginal = std::move(originals[slot]);
                track.clearHistory();
                track.publishHistory(track.engine.history());
                track.requestWaveform();
                track.publishWaveform();
            }
            message = "Tempo changed to " + juce::String(bpm) + " BPM.";
        }
        catch (...)
        {
            message = "Could not stretch the loops. Tempo was kept.";
        }
        devices.addAudioCallback(this);
        syncGridControls();
        showLiveNotice(message);
        repaint();
    }

    void updateGrid()
    {
        const Grid next { tempoBox.getValue(), meterBox.getSelectedId() - 1,
                          barsBox.getValue(), undoDepthBox.getSelectedId() };
        devices.removeAudioCallback(this);
        if (!gridLocked.load() && next.meter >= 0 && next.bars > 0 && next.undoDepth > 0)
        {
            grid = next;
            preparedSampleRate = 0.0;
            gridChangeError.clear();
        }
        devices.addAudioCallback(this);
        syncGridControls();
    }

    int transposeBackupCount() const
    {
        return static_cast<int>(std::count_if(tracks.begin(), tracks.end(), [](const auto& track)
        {
            return track->transposeOriginal != nullptr;
        }));
    }

    void transposeSelectedTrack()
    {
        auto& track = trackAt(effectTrack);
        const auto semitones = transposeBox.getValue();
        const auto current = track.transposeOriginal != nullptr ? track.transposeSemitones : 0;
        if (semitones == current)
            return;

        devices.removeAudioCallback(this);
        transport.stop();
        metronome.cancelCountIn();
        transportRunning.store(false);
        playRequested.store(false);
        stopRequested.store(false);
        countBeat.store(0);
        playheadFraction.store(0.0f);

        juce::String message;
        try
        {
            if (semitones == 0)
            {
                track.engine = std::move(*track.transposeOriginal);
                track.transposeOriginal.reset();
                message = "Original pitch restored.";
            }
            else
            {
                const auto& original = track.transposeOriginal != nullptr ? *track.transposeOriginal : track.engine;
                if (original.history().baseBeats == 0 && original.history().completed[0].end == 0
                    && original.history().active.end == 0)
                {
                    message = "Record a take first.";
                }
                else if (!trackStorageFits(loopFrames, grid.undoDepth, trackCount + transposeBackupCount() + 1))
                {
                    message = "Not enough loop memory to transpose this track.";
                }
                else
                {
                    const auto audio = looper::transposeLoop(original.snapshotAudio(), preparedSampleRate, semitones);
                    looper::LoopEngine rendered;
                    rendered.prepare(audio.size(), track.outputGain(), grid.undoDepth, grid.beats());
                    rendered.restoreAudio(audio);
                    if (track.transposeOriginal == nullptr)
                        track.transposeOriginal = std::make_unique<looper::LoopEngine>(std::move(track.engine));
                    track.engine = std::move(rendered);
                    track.transposeSemitones = semitones;
                    message = "Track transposed.";
                }
            }
        }
        catch (...)
        {
            message = "Could not transpose this track.";
        }

        track.clearHistory();
        track.publishHistory(track.engine.history());
        track.requestWaveform();
        track.publishWaveform();
        devices.addAudioCallback(this);
        transposeBox.setValue(track.transposeOriginal != nullptr ? track.transposeSemitones : 0);
        transposeStatus.setText(message, juce::dontSendNotification);
        repaint();
    }

    void refreshEffectPanel()
    {
        auto& track = trackAt(effectTrack);
        effectTitle.setText("FX chain", juce::dontSendNotification);
        transposeBox.setValue(track.transposeOriginal != nullptr ? track.transposeSemitones : 0);
        transposeStatus.setText({}, juce::dontSendNotification);
        const auto trackName = track.displayName();
        trackNameBox.setText(trackName, false);
        refreshTrackIcon();
        const auto input = track.inputId.load();
        trackAudioBox.setSelectedId(input, juce::dontSendNotification);
        trackAudioBox.setItemEnabled(3, secondInput.load() || input == 3);
        chainBox.clear(juce::dontSendNotification);
        chainBox.setTextWhenNothingSelected("Empty chain");
        const auto count = static_cast<int>(track.effects.size());
        for (int index = 0; index < count; ++index)
        {
            const auto& effect = track.effects[static_cast<std::size_t>(index)];
            chainBox.addItem(juce::String(index + 1) + ". " + effect.config.plugin.name
                             + (effect.slot == nullptr ? " (unavailable)" : ""), index + 1);
        }
        effectIndex = count > 0 ? juce::jlimit(0, count - 1, effectIndex) : -1;
        chainBox.setSelectedId(effectIndex + 1, juce::dontSendNotification);
        refreshEffectButtons();
        effectStatus.setText(pluginsListed && scannedEffects.isEmpty()
            ? (scanFailed ? "The VST3 scan failed." : "No VST3 plugins found.")
            : "", juce::dontSendNotification);
    }

    juce::AudioPluginInstance* selectedPlugin() const
    {
        const auto& chain = trackAt(effectTrack).effects;
        if (effectIndex < 0 || effectIndex >= static_cast<int>(chain.size()))
            return nullptr;
        const auto& slot = chain[static_cast<std::size_t>(effectIndex)].slot;
        return slot != nullptr ? slot->get() : nullptr;
    }

    void refreshEffectButtons()
    {
        const auto count = static_cast<int>(trackAt(effectTrack).effects.size());
        const auto selected = effectIndex >= 0 && effectIndex < count;
        moveEffectUpButton.setEnabled(selected && effectIndex > 0);
        moveEffectDownButton.setEnabled(selected && effectIndex + 1 < count);
        removeEffectButton.setEnabled(selected);
        const auto* plugin = selectedPlugin();
        editorButton.setEnabled(plugin != nullptr && plugin->hasEditor());
        addEffectButton.setEnabled(pluginsListed && effectBox.getSelectedId() > 0);
    }

    void refreshTrackIcon()
    {
        const auto& icon = trackAt(effectTrack).icon.image;
        trackIconPreview.setImage(icon, juce::RectanglePlacement::centred);
        clearIconButton.setEnabled(icon.isValid());
        trackIconStatus.setText({}, juce::dontSendNotification);
    }

    void chooseTrackIcon()
    {
        auto folder = juce::File::getSpecialLocation(juce::File::currentExecutableFile).getSiblingFile("track-icons");
        if (!folder.isDirectory())
            folder = juce::File::getSpecialLocation(juce::File::userDocumentsDirectory);
        const auto index = effectTrack;
        chooser = std::make_unique<juce::FileChooser>("Open track icon PNG", folder, "*.png");
        chooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
            [safe = juce::Component::SafePointer<PerformanceView>(this), index](const juce::FileChooser& dialog)
            {
                if (safe == nullptr || dialog.getResults().isEmpty())
                    return;
                const auto file = dialog.getResult();
                juce::MemoryBlock bytes;
                auto icon = file.getSize() <= static_cast<juce::int64>(TrackIcon::maxPngBytes)
                    && file.loadFileAsData(bytes) ? TrackIcon::fromPng(std::move(bytes)) : TrackIcon{};
                if (!icon.image.isValid())
                {
                    safe->trackIconStatus.setText("Choose a PNG up to 2048 x 2048 and 4 MB.",
                                                  juce::dontSendNotification);
                    return;
                }
                safe->trackAt(index).setIcon(std::move(icon));
                safe->refreshTrackIcon();
            });
    }

    void addEffect()
    {
        const auto id = effectBox.getSelectedId();
        if (!pluginsListed || id < 1 || id > scannedEffects.size())
            return;

        juce::String error;
        auto& chain = trackAt(effectTrack).effects;
        TrackEffect next;
        try
        {
            auto* device = devices.getCurrentAudioDevice();
            const auto rate = device != nullptr ? device->getCurrentSampleRate() : 48000.0;
            const auto size = device != nullptr ? device->getCurrentBufferSizeSamples() : 512;
            next.config.plugin = scannedEffects.getReference(id - 1);
            if (auto plugin = EffectSlot::load(next.config.plugin, rate, size, error))
                next.slot = std::make_unique<EffectSlot>(std::move(plugin));
        }
        catch (...) { error = "The VST3 plugin failed to load."; }
        if (next.slot == nullptr)
        {
            effectStatus.setText(error.isNotEmpty() ? error : "The VST3 plugin failed to load.",
                                 juce::dontSendNotification);
            return;
        }

        editorWindow.reset();
        devices.removeAudioCallback(this);
        try
        {
            chain.push_back(std::move(next));
            effectIndex = static_cast<int>(chain.size()) - 1;
        }
        catch (...) { error = "The plugin could not be added to the chain."; }
        devices.addAudioCallback(this);
        refreshEffectPanel();
        if (error.isNotEmpty())
            effectStatus.setText(error, juce::dontSendNotification);
    }

    void changeEffect(int direction)
    {
        auto& chain = trackAt(effectTrack).effects;
        const auto count = static_cast<int>(chain.size());
        const auto next = effectIndex + direction;
        if (effectIndex < 0 || effectIndex >= count || next < 0 || next >= count)
            return;

        editorWindow.reset();
        devices.removeAudioCallback(this);
        if (direction == 0)
            chain.erase(chain.begin() + effectIndex);
        else
        {
            std::swap(chain[static_cast<std::size_t>(effectIndex)], chain[static_cast<std::size_t>(next)]);
            effectIndex = next;
        }
        devices.addAudioCallback(this);
        refreshEffectPanel();
    }

    void openEffectEditor()
    {
        if (editorWindow == nullptr)
        {
            auto* plugin = selectedPlugin();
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
                if (!trackStorageFits(loopFrames, grid.undoDepth, trackCount))
                {
                    state.store(AudioState::storageLimit);
                    return;
                }
                transport.prepare(loopFrames);
                displayLoopFrames.store(loopFrames);
                metronome.prepare(sampleRate, loopFrames, grid.bars, grid.beatsPerBar());
                transportRunning.store(false);
                playheadFraction.store(0.0f);
                for (auto& track : tracks)
                    track->engine = looper::LoopEngine{};
                for (int index = 0; index < trackCount; ++index)
                {
                    auto& track = trackAt(index);
                    track.engine.prepare(loopFrames, track.outputGain(), grid.undoDepth, grid.beats());
                    track.clearHistory();
                }
                preparedSampleRate = sampleRate;
            }
            const auto blockSize = device->getCurrentBufferSizeSamples();
            master.setSize(2, blockSize);
            previousMasterGain = masterGain();
            trackMidi.ensureSize(4096);
            for (int index = 0; index < trackCount; ++index)
                for (auto& effect : trackAt(index).effects)
                    if (effect.slot != nullptr)
                        effect.slot->prepare(sampleRate, blockSize);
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
            for (auto& effect : trackAt(index).effects)
                if (effect.slot != nullptr)
                    effect.slot->release();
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
        const auto stopped = stopRequested.exchange(false);
        if (stopped)
        {
            transport.stop();
            metronome.cancelCountIn();
        }
        const auto play = playRequested.exchange(false);
        bool anyRecording = false;
        bool effectsOk = true;
        const auto monitoredTrack = selectedTrack.load();
        try
        {
            for (int index = 0; index < trackCount; ++index)
            {
                auto& track = trackAt(index);
                auto& block = blocks[static_cast<std::size_t>(index)];
                const auto input = track.inputId.load();
                block.left = input == 4 ? nullptr : source[input == 3 ? 1 : 0];
                block.right = input == 1 ? source[1] : nullptr;
                const auto armed = track.consumeCommands(stopped);
                const auto monitoring = index == monitoredTrack;
                midiSetup.collectTrackMidi(index, trackMidi);
                if (armed || monitoring || !trackMidi.isEmpty())
                {
                    for (auto& effect : track.effects)
                    {
                        if (effect.slot != nullptr && !effect.slot->process(block.left, block.right, frames, trackMidi))
                        {
                            effectsOk = false;
                            break;
                        }
                    }
                }
                if (!effectsOk)
                    break;
                block.recording = block.left != nullptr && armed;
                block.monitor = block.left != nullptr && monitoring;
                anyRecording |= block.recording;
            }
        }
        catch (...) { effectsOk = false; }
        if (!effectsOk)
        {
            state.store(AudioState::effectError);
            transport.stop();
            transportRunning.store(false);
            metronome.cancelCountIn();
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
            const auto muted = track.muted.load();
            const auto gain = track.outputGain();
            const auto pan = static_cast<float>(track.pan.load(std::memory_order_relaxed)) / 100.0f;
            if (count.frames != 0)
                track.engine.mix(block.left, block.right, left, right, count.frames, position,
                                 false, false, block.monitor, muted, gain, pan);
            if (liveFrames != 0)
            {
                track.engine.mix(block.left != nullptr ? block.left + count.frames : nullptr,
                                 block.right != nullptr ? block.right + count.frames : nullptr,
                                 left + count.frames, right + count.frames, liveFrames, position,
                                 playing, block.recording, block.monitor, muted, gain, pan);
            }
            track.publishHistory(track.engine.history());
            track.publishWaveform();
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
        const auto gain = masterGain();
        master.applyGainRamp(0, frames, previousMasterGain, gain);
        previousMasterGain = gain;
        clearOutputs(outputs, outputCount, frames);
        for (std::size_t channel = 0; channel < destination.size(); ++channel)
            juce::FloatVectorOperations::clip(destination[channel], master.getReadPointer(static_cast<int>(channel)),
                                              -1.0f, 1.0f, frames);
    }

    void timerCallback() override
    {
        if (pendingProject != nullptr)
        {
            advanceProjectLoad();
            return;
        }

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
                case PedalAction::undo:
                    if (state.load() == AudioState::ready && streaming.load())
                        trackAt(selectedTrack).requestUndo();
                    break;
                case PedalAction::none: break;
            }
        }
        if (scanner.joinable() && scanFinished.load(std::memory_order_acquire))
        {
            scanner.join();
            pluginsListed = true;
            for (int index = 0; index < scannedEffects.size(); ++index)
                effectBox.addItem(scannedEffects.getReference(index).name, index + 1);
            effectBox.setTextWhenNothingSelected("Choose a VST3 plugin");
            effectBox.setEnabled(!scannedEffects.isEmpty());
            openProjectButton.setEnabled(true);
            refreshEffectPanel();
            restoreLastProject();
        }

        const auto audioState = state.load();
        const auto ready = audioState == AudioState::ready && streaming.load();
        juce::String message;
        switch (audioState)
        {
            case AudioState::disconnected: message = "Select an ASIO device in Setup."; break;
            case AudioState::needsAsio: message = "Select ASIO in Setup."; break;
            case AudioState::needsChannels: message = "Enable one or two inputs and two outputs."; break;
            case AudioState::ready: message = ready ? "ASIO active" : "Waiting for the ASIO stream."; break;
            case AudioState::error: message = "Audio stopped. Check the device in Setup."; break;
            case AudioState::effectError: message = "Audio stopped. Check the track effects."; break;
            case AudioState::rateChanged: message = "Restore the original sample rate to play the loops."; break;
            case AudioState::storageLimit: message = "Reduce loop length, track count, or undo passes."; break;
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
        transportButton.setEnabled(panel == Panel::live && ready && (locked || beat != 0));
        const auto playing = transportRunning.load() || beat != 0;
        transportButton.setIcon(playing ? PerformanceButton::Icon::stop : PerformanceButton::Icon::play);
        transportButton.setActionLabel(playing ? "Stop" : "Play");
        resetLoopsButton.setEnabled(panel == Panel::live && locked);
        liveSaveButton.setEnabled(panel == Panel::live && beat == 0 && !isAnyTrackArmed());
        if (liveNoticeUntil != 0.0 && juce::Time::getMillisecondCounterHiRes() >= liveNoticeUntil)
        {
            liveNoticeUntil = 0.0;
            liveNotice.setText({}, juce::dontSendNotification);
        }
        preCountBox.setEnabled(!locked);
        const auto canEditGrid = beat == 0 && panel == Panel::live;
        tempoBox.setEnabled(canEditGrid && (!locked || (!playing && !isAnyTrackArmed())));
        meterBox.setEnabled(!locked && canEditGrid);
        barsBox.setEnabled(!locked && canEditGrid);
        undoDepthBox.setEnabled(!locked);
        gridStatus.setText(gridChangeError.isNotEmpty() ? gridChangeError
            : locked ? "You can add tracks while the grid is locked." : "", juce::dontSendNotification);
        for (int index = 0; index < trackCount; ++index)
        {
            auto& track = trackAt(index);
            track.update(beat != 0, ready);
            if (panel == Panel::live)
                track.requestWaveform();
        }
        const auto& track = trackAt(selectedTrack);
        const auto recording = track.isRecording();
        recordButton.setEnabled(panel == Panel::live && canRecord(track));
        recordButton.setToggleState(recording, juce::dontSendNotification);
        recordButton.setActionLabel(juce::String(recording ? (beat != 0 ? "Cancel T" : "End take T") : "Record T")
                                    + juce::String(selectedTrack + 1));
        repaint();
    }

    juce::AudioDeviceManager devices;
    std::unique_ptr<juce::AudioDeviceSelectorComponent> deviceSettings;
    std::array<std::unique_ptr<Track>, maxTracks> tracks;
    Grid grid;
    int trackCount = 2;
    std::atomic<int> selectedTrack { 0 };
    MidiSetup midiSetup;
    looper::LoopTransport transport;
    looper::Metronome metronome;
    juce::AudioBuffer<float> master;
    juce::MidiBuffer trackMidi;
    std::size_t loopFrames = 0;
    std::atomic<std::size_t> displayLoopFrames { 0 };
    double preparedSampleRate = 0.0;
    std::atomic<AudioState> state { AudioState::disconnected };
    std::atomic<bool> streaming { false }, gridLocked { false }, secondInput { false };
    std::atomic<bool> transportRunning { false }, stopRequested { false }, playRequested { false };
    std::atomic<float> playheadFraction { 0.0f };
    std::atomic<bool> playbackClick { false };
    std::atomic<int> preCountBars { 1 }, countBeat { 0 };
    std::atomic<looper::ClickSound> clickSound { looper::ClickSound::tone };
    std::atomic<float> clickLevel { 0.35f };

    juce::Component setupContent, trackSetupContent;
    std::unique_ptr<SetupWindow> setupWindow, trackSetupWindow;
    PerformanceButton settingsButton { PerformanceButton::Icon::settings, "Setup" };
    juce::TextButton gridButton { "Grid" }, doneButton { "Done" };
    juce::TextButton audioButton { "Audio device" }, trackDoneButton { "Done" };
    PerformanceButton transportButton { PerformanceButton::Icon::play, "Play" };
    std::atomic<int> masterVolume { 100 };
    std::atomic<bool> masterMuted { false };
    float previousMasterGain = 1.0f;
    PerformanceButton masterButton { PerformanceButton::Icon::speaker, "Mute master" };
    PerformanceButton clickButton { PerformanceButton::Icon::metronome, "Turn on metronome" };
    PerformanceButton recordButton { PerformanceButton::Icon::record, "Record T1" };
    juce::TextButton midiButton { "Pedal MIDI Learn" };
    juce::TextButton editorButton { "Open editor" };
    juce::TextButton addEffectButton { "Add" }, removeEffectButton { "Remove" },
        moveEffectUpButton { "Up" }, moveEffectDownButton { "Down" };
    juce::ComboBox chainBox, effectBox, meterBox, countBox, undoDepthBox;
    juce::Label undoDepthLabel;
    juce::ComboBox trackMidiBox, trackChannelBox;
    juce::ComboBox trackPicker, trackAudioBox;
    juce::Label trackPickerLabel, trackAudioLabel, trackNameLabel;
    juce::TextEditor trackNameBox;
    GridStepper transposeBox { "Semitones", " st", -12, 12 };
    juce::TextButton transposeButton { "Transpose" };
    juce::Label transposeStatus;
    juce::Label trackIconLabel, trackIconStatus;
    juce::ImageComponent trackIconPreview;
    juce::TextButton openIconButton { "Open PNG..." }, clearIconButton { "Clear" };
    juce::Label trackMidiLabel, trackChannelLabel, trackMidiStatus;
    juce::Array<juce::MidiDeviceInfo> trackMidiDevices;
    GridStepper tempoBox { "Tempo", " BPM", 40, 240, 5 }, barsBox { "Loop length", " bars", 1, 8 };
    juce::ComboBox preCountBox, clickSoundBox;
    juce::Slider clickLevelBox;
    juce::Label preCountLabel, clickSoundLabel, clickLevelLabel;
    juce::Label status, effectTitle, effectStatus, countLabel, gridStatus;
    std::unique_ptr<EffectWindow> editorWindow;
    juce::Array<juce::PluginDescription> scannedEffects;
    std::atomic<bool> scanFinished { false };
    std::thread scanner;
    bool scanFailed = false;
    bool pluginsListed = false;
    int effectTrack = 0, effectIndex = -1;
    Panel panel = Panel::live;
    juce::PropertiesFile projectPreferences { projectPreferencesOptions() };
    juce::File projectFile;
    std::optional<looper::ProjectAudio> unavailableAudio;
    std::unique_ptr<juce::FileChooser> chooser;
    juce::TextButton projectButton { "Project" }, newProjectButton { "New" }, openProjectButton { "Open..." };
    PerformanceButton liveSaveButton { PerformanceButton::Icon::save, "Save" };
    juce::Label liveNotice;
    double liveNoticeUntil = 0.0;
    juce::TextButton saveProjectButton { "Save" }, saveAsButton { "Save as..." };
    juce::TextButton resetLoopsButton { "Reset loops..." };
    juce::Label projectName, projectStatus;
    juce::String gridChangeError;
    ProjectLoadSpinner loadingSpinner;
    std::unique_ptr<juce::AlertWindow> loadingDialog;
    std::unique_ptr<ProjectLoad> pendingProject;
    double nextLoadStep = 0.0;
    bool loadingStepRunning = false;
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
