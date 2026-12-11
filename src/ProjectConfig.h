#pragma once

#include "EffectSlot.h"
#include "LoopEngine.h"
#include "Metronome.h"
#include "MidiSetup.h"
#include "TrackIcon.h"

namespace looper
{
struct Meter { int beats; int denominator; };
constexpr std::array<Meter, 5> meters {{ { 3, 4 }, { 4, 4 }, { 5, 4 }, { 6, 8 }, { 7, 8 } }};

struct Grid
{
    int bpm = 90;
    int meter = 1;
    int bars = 4;
    int undoDepth = defaultUndoDepth;

    int beatsPerBar() const { return meters[static_cast<std::size_t>(meter)].beats; }
    int beats() const { return bars * beatsPerBar(); }
    double seconds() const
    {
        return beats() * (60.0 / bpm) * (4.0 / meters[static_cast<std::size_t>(meter)].denominator);
    }
};

struct ProjectEffect
{
    juce::PluginDescription plugin;
    juce::MemoryBlock state;
};

struct ProjectTrack
{
    int input = 1;
    bool muted = false;
    std::vector<ProjectEffect> effects;
    MidiSetup::TrackInput midiInput;
    juce::String name;
    int volume = 100;
    TrackIcon icon;
    std::vector<StereoFrame> loopAudio {};
    int pan = 0;
};

struct ProjectAudio
{
    juce::String type { "ASIO" };
    juce::AudioDeviceManager::AudioDeviceSetup setup;
    juce::String open(juce::AudioDeviceManager&) const;
};

struct ProjectConfig
{
    Grid grid;
    int selectedTrack = 0;
    std::vector<ProjectTrack> tracks = std::vector<ProjectTrack>(2);
    ProjectAudio audio;
    double loopSampleRate = 0.0;
    MidiSetup::Config midi;
    int preCountBars = 1;
    ClickSound clickSound = ClickSound::tone;
    float clickLevel = 0.35f;
    bool playbackClick = false;
    int masterVolume = 100;
    bool masterMuted = false;

    juce::Result save(const juce::File&) const;
    static juce::Result read(const juce::File&, ProjectConfig&);
};
}
