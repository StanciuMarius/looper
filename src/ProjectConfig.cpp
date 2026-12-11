#include "ProjectConfig.h"

#include <cmath>

namespace looper
{
namespace
{
constexpr int schemaVersion = 1;
constexpr int maxManifestBytes = 64 * 1024 * 1024;
static_assert(sizeof(StereoFrame) == 2 * sizeof(float), "The loop archive uses packed stereo float samples");

juce::String loopEntryName(std::size_t index)
{
    return "audio/track-" + juce::String(static_cast<int>(index + 1)) + ".f32le";
}
constexpr std::array<const char*, pedalActionCount> midiActions { "previousTrack", "nextTrack", "record", "undo" };

juce::var object(std::initializer_list<std::pair<const char*, juce::var>> fields)
{
    auto result = std::make_unique<juce::DynamicObject>();
    for (const auto& field : fields)
        result->setProperty(field.first, field.second);
    return juce::var(result.release());
}

bool integer(const juce::var& value, int min, int max, int& out)
{
    if (!value.isInt() && !value.isInt64())
        return false;
    const auto number = static_cast<juce::int64>(value);
    if (number < min || number > max)
        return false;
    out = static_cast<int>(number);
    return true;
}

bool number(const juce::var& value, double min, double max, double& out)
{
    if (!value.isDouble() && !value.isInt() && !value.isInt64())
        return false;
    const auto n = static_cast<double>(value);
    if (!std::isfinite(n) || n < min || n > max)
        return false;
    out = n;
    return true;
}

bool boolean(const juce::var& value, bool& out)
{
    if (!value.isBool())
        return false;
    out = static_cast<bool>(value);
    return true;
}

bool text(const juce::var& value, juce::String& out)
{
    if (!value.isString())
        return false;
    out = value.toString();
    return true;
}

bool channels(const juce::var& value, juce::BigInteger& out)
{
    if (!value.isString())
        return false;
    const auto bits = value.toString();
    if (bits.isEmpty() || bits.length() > 512 || !bits.containsOnly("01"))
        return false;
    out.parseString(bits, 2);
    return true;
}

juce::var effectToJson(const ProjectEffect& effect)
{
    auto fields = std::make_unique<juce::DynamicObject>();
    const auto description = effect.plugin.createXml();
    for (int index = 0; index < description->getNumAttributes(); ++index)
        fields->setProperty(description->getAttributeName(index), description->getAttributeValue(index));
    return object({ { "plugin", juce::var(fields.release()) },
                    { "stateBase64", juce::Base64::toBase64(effect.state.getData(), effect.state.getSize()) } });
}

bool readEffect(const juce::var& entry, ProjectEffect& effect)
{
    const auto fields = entry.getProperty("plugin", {});
    const auto* description = fields.getDynamicObject();
    const auto state = entry.getProperty("stateBase64", {});
    if (description == nullptr || !state.isString())
        return false;
    juce::XmlElement xml("PLUGIN");
    for (const auto& property : description->getProperties())
    {
        if (!property.value.isString())
            return false;
        xml.setAttribute(property.name, property.value.toString());
    }
    if (!effect.plugin.loadFromXml(xml) || effect.plugin.pluginFormatName != "VST3"
        || effect.plugin.fileOrIdentifier.isEmpty())
        return false;

    juce::MemoryOutputStream stream;
    if (!juce::Base64::convertFromBase64(stream, state.toString()))
        return false;
    effect.state = stream.getMemoryBlock();
    return true;
}
}

juce::String ProjectAudio::open(juce::AudioDeviceManager& manager) const
{
    juce::XmlElement xml("DEVICESETUP");
    xml.setAttribute("deviceType", type);
    xml.setAttribute("audioInputDeviceName", setup.inputDeviceName);
    xml.setAttribute("audioOutputDeviceName", setup.outputDeviceName);
    xml.setAttribute("audioDeviceRate", setup.sampleRate);
    xml.setAttribute("audioDeviceBufferSize", setup.bufferSize);
    if (!setup.useDefaultInputChannels)
        xml.setAttribute("audioDeviceInChans", setup.inputChannels.toString(2));
    if (!setup.useDefaultOutputChannels)
        xml.setAttribute("audioDeviceOutChans", setup.outputChannels.toString(2));
    manager.closeAudioDevice();
    return manager.initialise(2, 2, &xml, false);
}

juce::Result ProjectConfig::save(const juce::File& file) const
{
    juce::Array<juce::var> trackList;
    for (const auto& track : tracks)
    {
        juce::Array<juce::var> effects;
        for (const auto& effect : track.effects)
            effects.add(effectToJson(effect));
        auto entry = object({ { "input", track.input },
                              { "mute", track.muted }, { "effects", effects },
                              { "name", track.name }, { "volume", track.volume }, { "pan", track.pan },
                              { "midiInput", object({ { "device", track.midiInput.device },
                                                      { "channel", track.midiInput.channel } }) } });
        if (!track.icon.png.isEmpty())
            entry.getDynamicObject()->setProperty("iconPngBase64",
                juce::Base64::toBase64(track.icon.png.getData(), track.icon.png.getSize()));
        trackList.add(std::move(entry));
    }
    auto midiMappings = std::make_unique<juce::DynamicObject>();
    for (std::size_t index = 0; index < midiActions.size(); ++index)
        midiMappings->setProperty(midiActions[index], static_cast<int>(midi.mapping.get(static_cast<PedalAction>(index))));

    const auto meter = meters[static_cast<std::size_t>(grid.meter)];
    const auto& device = audio.setup;
    const auto document = object({
        { "version", schemaVersion },
        { "grid", object({ { "bpm", grid.bpm }, { "bars", grid.bars },
                           { "beatsPerBar", meter.beats }, { "beatUnit", meter.denominator },
                           { "undoDepth", grid.undoDepth } }) },
        { "selectedTrack", selectedTrack + 1 }, { "tracks", trackList },
        { "audio", object({ { "type", audio.type }, { "inputDevice", device.inputDeviceName },
                            { "outputDevice", device.outputDeviceName }, { "sampleRate", device.sampleRate },
                            { "bufferSize", device.bufferSize }, { "defaultInputs", device.useDefaultInputChannels },
                            { "defaultOutputs", device.useDefaultOutputChannels },
                            { "inputChannels", device.inputChannels.toString(2) },
                            { "outputChannels", device.outputChannels.toString(2) } }) },
        { "midi", object({ { "device", midi.device }, { "mappings", juce::var(midiMappings.release()) } }) },
        { "master", object({ { "volume", masterVolume }, { "mute", masterMuted } }) },
        { "metronome", object({ { "preCountBars", preCountBars }, { "sound", static_cast<int>(clickSound) },
                                { "level", static_cast<double>(clickLevel) }, { "playback", playbackClick } }) }
    });
    if (loopSampleRate > 0.0)
        document.getDynamicObject()->setProperty("loopSampleRate", loopSampleRate);
    const auto json = juce::JSON::toString(document) + "\n";
    if (json.getNumBytesAsUTF8() > maxManifestBytes)
        return juce::Result::fail("The project settings exceed the file size limit.");
    juce::TemporaryFile temporary(file);
    {
        juce::FileOutputStream stream(temporary.getFile());
        juce::ZipFile::Builder archive;
        const auto now = juce::Time::getCurrentTime();
        archive.addEntry(new juce::MemoryInputStream(json.toRawUTF8(), json.getNumBytesAsUTF8(), false),
                         3, "project.json", now);
        for (std::size_t index = 0; index < tracks.size(); ++index)
        {
            const auto& samples = tracks[index].loopAudio;
            if (std::any_of(samples.begin(), samples.end(), [](const StereoFrame& frame)
                { return !std::isfinite(frame.left) || !std::isfinite(frame.right); }))
                return juce::Result::fail("A track contains invalid audio samples.");
            if (!samples.empty())
                archive.addEntry(new juce::MemoryInputStream(samples.data(), samples.size() * sizeof(StereoFrame), false),
                                 0, loopEntryName(index), now);
        }
        if (!stream.openedOk() || !archive.writeToStream(stream, nullptr))
            return juce::Result::fail("Could not write " + file.getFileName() + ".");
        stream.flush();
        if (stream.getStatus().failed())
            return stream.getStatus();
    }
    if (!temporary.overwriteTargetFileWithTemporary())
        return juce::Result::fail("Could not replace " + file.getFileName() + ".");
    return juce::Result::ok();
}

juce::Result ProjectConfig::read(const juce::File& file, ProjectConfig& result)
{
    if (!file.existsAsFile())
        return juce::Result::fail("The project file could not be opened.");
    if (!file.hasFileExtension("looper"))
        return juce::Result::fail("Select a .looper project.");
    juce::ZipFile archive(file);
    const auto* manifest = archive.getEntry("project.json");
    if (manifest == nullptr || manifest->uncompressedSize <= 0 || manifest->uncompressedSize > maxManifestBytes)
        return juce::Result::fail("The Looper archive has an invalid project manifest.");
    const auto manifestSize = static_cast<std::size_t>(manifest->uncompressedSize);
    juce::MemoryBlock manifestBytes;
    {
        std::unique_ptr<juce::InputStream> input(archive.createStreamForEntry(*manifest));
        if (input == nullptr || input->readIntoMemoryBlock(manifestBytes, static_cast<int>(manifestSize) + 1) != manifestSize)
            return juce::Result::fail("The Looper project manifest is incomplete.");
    }
    const auto json = juce::String::fromUTF8(static_cast<const char*>(manifestBytes.getData()), static_cast<int>(manifestSize));

    juce::var document;
    const auto parsed = juce::JSON::parse(json, document);
    if (parsed.failed())
        return parsed;
    int version = 0;
    if (!integer(document["version"], schemaVersion, schemaVersion, version))
        return juce::Result::fail("Unsupported Looper project version.");

    ProjectConfig next;
    const auto grid = document["grid"];
    int beats = 0, unit = 0;
    if (!integer(grid["bpm"], 40, 240, next.grid.bpm) || !integer(grid["bars"], 1, 8, next.grid.bars)
        || !integer(grid["beatsPerBar"], 3, 7, beats) || !integer(grid["beatUnit"], 4, 8, unit))
        return juce::Result::fail("The project has invalid grid settings.");
    const auto depth = grid["undoDepth"];
    if (!integer(depth, 1, maxUndoDepth, next.grid.undoDepth))
        return juce::Result::fail("The project has an invalid undo history depth.");
    const auto meter = std::find_if(meters.begin(), meters.end(), [beats, unit](const Meter& entry)
    {
        return entry.beats == beats && entry.denominator == unit;
    });
    if (meter == meters.end())
        return juce::Result::fail("The project uses an unsupported time signature.");
    next.grid.meter = static_cast<int>(meter - meters.begin());

    const auto trackList = document["tracks"];
    const auto* entries = trackList.getArray();
    int selected = 0;
    if (entries == nullptr || entries->isEmpty() || entries->size() > maxTracks
        || !integer(document["selectedTrack"], 1, entries->size(), selected))
        return juce::Result::fail("The project has an invalid track list.");
    next.selectedTrack = selected - 1;
    next.tracks.clear();
    for (const auto& entry : *entries)
    {
        ProjectTrack track;
        const auto chain = entry["effects"];
        const auto* effects = chain.getArray();
        if (!integer(entry["input"], 1, 4, track.input)
            || !boolean(entry["mute"], track.muted) || effects == nullptr)
            return juce::Result::fail("The project has invalid track settings.");
        const auto name = entry["name"];
        const auto volume = entry["volume"];
        if (!text(name, track.name) || track.name.length() > 60
            || !integer(volume, 0, 200, track.volume))
            return juce::Result::fail("The project has an invalid track name or volume.");
        const auto pan = entry["pan"];
        if (!pan.isVoid() && !integer(pan, -100, 100, track.pan))
            return juce::Result::fail("The project has an invalid track pan position.");
        const auto icon = entry["iconPngBase64"];
        if (!icon.isVoid())
        {
            const auto encoded = icon.toString();
            juce::MemoryOutputStream bytes;
            if (!icon.isString() || static_cast<std::size_t>(encoded.length()) > 4 * ((TrackIcon::maxPngBytes + 2) / 3)
                || !juce::Base64::convertFromBase64(bytes, encoded))
                return juce::Result::fail("The project has an invalid track icon.");
            track.icon = TrackIcon::fromPng(bytes.getMemoryBlock());
            if (!track.icon.image.isValid())
                return juce::Result::fail("The project has an invalid track icon.");
        }
        const auto midiInput = entry["midiInput"];
        if (!text(midiInput["device"], track.midiInput.device)
            || !integer(midiInput["channel"], 0, 16, track.midiInput.channel))
            return juce::Result::fail("The project has invalid track MIDI input settings.");
        for (const auto& effect : *effects)
            if (!readEffect(effect, track.effects.emplace_back()))
                return juce::Result::fail("The project contains an invalid VST3 effect.");
        next.tracks.push_back(std::move(track));
    }

    const auto audio = document["audio"];
    auto& device = next.audio.setup;
    if (!text(audio["type"], next.audio.type) || next.audio.type.isEmpty()
        || !text(audio["inputDevice"], device.inputDeviceName) || !text(audio["outputDevice"], device.outputDeviceName)
        || !number(audio["sampleRate"], 0, 768000, device.sampleRate)
        || !integer(audio["bufferSize"], 0, 1048576, device.bufferSize)
        || !boolean(audio["defaultInputs"], device.useDefaultInputChannels)
        || !boolean(audio["defaultOutputs"], device.useDefaultOutputChannels)
        || !channels(audio["inputChannels"], device.inputChannels)
        || !channels(audio["outputChannels"], device.outputChannels))
        return juce::Result::fail("The project has invalid audio device settings.");

    const auto midi = document["midi"];
    const auto bindings = midi["mappings"];
    if (!text(midi["device"], next.midi.device))
        return juce::Result::fail("The project has invalid MIDI device settings.");
    for (std::size_t index = 0; index < midiActions.size(); ++index)
    {
        int binding = 0;
        const auto value = bindings[midiActions[index]];
        if (!integer(value, 0, 0xffffff, binding))
            return juce::Result::fail("The project has an invalid MIDI mapping.");
        next.midi.mapping.assign(static_cast<PedalAction>(index), static_cast<std::uint32_t>(binding));
    }

    const auto master = document["master"];
    if (!master.isVoid()
        && (!integer(master["volume"], 0, 200, next.masterVolume) || !boolean(master["mute"], next.masterMuted)))
        return juce::Result::fail("The project has invalid master settings.");

    const auto click = document["metronome"];
    int sound = 0;
    double level = 0;
    if (!integer(click["preCountBars"], 0, 4, next.preCountBars)
        || !integer(click["sound"], 0, static_cast<int>(clickSoundNames.size()) - 1, sound)
        || !number(click["level"], 0, maxClickLevel, level) || !boolean(click["playback"], next.playbackClick))
        return juce::Result::fail("The project has invalid metronome settings.");
    next.clickSound = static_cast<ClickSound>(sound);
    next.clickLevel = static_cast<float>(level);
    const auto loopRate = document["loopSampleRate"];
    if (!loopRate.isVoid())
    {
        if (!number(loopRate, 1, 768000, next.loopSampleRate))
            return juce::Result::fail("The project has an invalid loop sample rate.");
        const auto frames = static_cast<std::size_t>(std::llround(next.loopSampleRate * next.grid.seconds()));
        if (frames == 0 || LoopEngine::storageBytes(frames, next.grid.undoDepth) > loopStorageLimit / next.tracks.size())
            return juce::Result::fail("The saved loops exceed the loop memory limit.");
        const auto byteCount = static_cast<int>(frames * sizeof(StereoFrame));
        int audioTracks = 0;
        for (std::size_t index = 0; index < next.tracks.size(); ++index)
        {
            const auto* entry = archive.getEntry(loopEntryName(index));
            if (entry == nullptr)
                continue;
            if (entry->uncompressedSize != byteCount)
                return juce::Result::fail("A saved loop does not match the project grid.");
            std::unique_ptr<juce::InputStream> input(archive.createStreamForEntry(*entry));
            if (input == nullptr)
                return juce::Result::fail("A saved loop could not be opened.");
            auto& samples = next.tracks[index].loopAudio;
            try { samples.resize(frames); }
            catch (const std::bad_alloc&)
            {
                return juce::Result::fail("Could not allocate memory to read the saved loops.");
            }
            auto* destination = reinterpret_cast<char*>(samples.data());
            for (int offset = 0; offset < byteCount;)
            {
                const auto bytesRead = input->read(destination + offset, byteCount - offset);
                if (bytesRead <= 0)
                    return juce::Result::fail("A saved loop is incomplete.");
                offset += bytesRead;
            }
            if (std::any_of(samples.begin(), samples.end(), [](const StereoFrame& frame)
                { return !std::isfinite(frame.left) || !std::isfinite(frame.right); }))
                return juce::Result::fail("A saved loop contains invalid audio samples.");
            ++audioTracks;
        }
        if (audioTracks == 0 || archive.getNumEntries() != audioTracks + 1)
            return juce::Result::fail("The project archive has an invalid loop list.");
    }
    else if (archive.getNumEntries() != 1)
    {
        return juce::Result::fail("The project archive is missing its loop sample rate.");
    }

    result = std::move(next);
    return juce::Result::ok();
}
}
