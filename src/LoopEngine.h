#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

namespace looper
{
constexpr int maxTracks = 8;
constexpr std::size_t loopStorageLimit = 512u * 1024u * 1024u;
constexpr int maxUndoDepth = 4;
constexpr int defaultUndoDepth = 3;
constexpr std::size_t waveformBins = 192;
constexpr std::size_t activeWaveformLane = maxUndoDepth + 1;

struct StereoFrame
{
    float left = 0.0f;
    float right = 0.0f;
};

class LoopTransport
{
public:
    void prepare(std::size_t frames) noexcept;
    void advance(std::size_t frames, bool start) noexcept;
    void stop() noexcept;
    std::size_t position() const noexcept { return playhead; }
    bool isRunning() const noexcept { return running; }

private:
    std::size_t length = 0;
    std::size_t playhead = 0;
    bool running = false;
};

class LoopEngine
{
public:
    struct PassRange
    {
        std::size_t begin = 0, end = 0;
    };

    struct History
    {
        std::uint64_t baseBeats = 0;
        std::array<PassRange, maxUndoDepth> completed {};
        PassRange active;
    };
    using Waveform = std::array<float, waveformBins>;
    using Waveforms = std::array<Waveform, activeWaveformLane + 1>;

    // Call while processing is stopped. All storage is allocated here.
    void prepare(std::size_t loopFrames, float initialGain = 1.0f,
                 int undoDepth = defaultUndoDepth, int beats = 4);
    static std::size_t storageBytes(std::size_t loopFrames, int undoDepth) noexcept;

    // Snapshot and restore while the audio callback is detached.
    std::vector<StereoFrame> snapshotAudio() const;
    // Restore into a freshly prepared engine as one undoable take.
    void restoreAudio(const std::vector<StereoFrame>&);
    using LoopRenderer = std::function<std::vector<StereoFrame>(const std::vector<StereoFrame>&)>;
    LoopEngine retimed(std::size_t newLength, float gain, const LoopRenderer& render) const;

    // Called by the audio thread at a block boundary.
    void finishTake() noexcept;
    void undo(bool cancelRecording) noexcept;
    History history() const noexcept;
    const Waveforms& waveformPeaks() const noexcept { return peaks; }
    std::size_t waveformBinCount() const noexcept { return peakBinCount; }
    std::uint64_t waveformRevision() const noexcept { return peakRevision; }
    // Mix this track into a stereo master at the shared block start position.
    void mix(const float* inputLeft, const float* inputRight,
             float* outputLeft, float* outputRight, std::size_t frames, std::size_t position,
             bool playing, bool recording, bool monitor, bool muted,
             float outputGain = 1.0f, float pan = 0.0f) noexcept;

private:
    static constexpr int tileFrames = 128;
    static constexpr int none = -1;
    enum class PassState { active, staged, fold, discard };

    struct Page
    {
        std::array<StereoFrame, tileFrames> frames;
        int tile = none, pass = none;
        int previousInTile = none, nextInTile = none;
        int previousInPass = none, nextInPass = none;
        int first = 0, end = 0;
    };

    struct Pass
    {
        PassState state = PassState::active;
        PassRange range;
        int firstPage = none, previousDeferred = none, nextDeferred = none;
    };

    void retire(int pass, PassState state) noexcept;
    void reclaimPage(int index) noexcept;
    void reclaimDeferredPage() noexcept;
    int allocatePage(int tile, int offset) noexcept;
    void recordFrame(std::size_t position, StereoFrame frame) noexcept;
    StereoFrame playbackFrame(std::size_t position) const noexcept;
    void updateBasePeak(std::size_t tile) noexcept;

    std::vector<StereoFrame> base;
    std::vector<int> tileHeads, freePages, freePasses;
    std::vector<Page> pages;
    std::vector<Pass> passes;
    std::array<int, maxUndoDepth> staged {};
    int activePass = none, activePage = none;
    int deferredHead = none, deferredTail = none;
    int stagedCount = 0, depth = defaultUndoDepth, beatCount = 4;
    std::uint64_t baseBeats = 0;
    Waveforms peaks {};
    std::vector<float> basePeakTree;
    std::size_t peakLeafCount = 1, peakBinCount = 0;
    std::uint64_t peakRevision = 0;
    StereoFrame channelGain { 1.0f, 1.0f };
};
}
