#include "LoopEngine.h"

#include <stdexcept>

#include <algorithm>
#include <cassert>
#include <cmath>

namespace looper
{
void LoopTransport::prepare(std::size_t frames) noexcept
{
    length = frames;
    stop();
}

void LoopTransport::stop() noexcept
{
    playhead = 0;
    running = false;
}

void LoopTransport::advance(std::size_t frames, bool start) noexcept
{
    running |= start && length != 0;
    if (running)
        playhead = (playhead + frames) % length;
}

std::size_t LoopEngine::storageBytes(std::size_t loopFrames, int undoDepth) noexcept
{
    const auto tiles = (loopFrames + tileFrames - 1) / tileFrames;
    const auto poolSize = tiles * static_cast<std::size_t>(undoDepth + 2);
    return loopFrames * sizeof(StereoFrame) + tiles * sizeof(int)
         + poolSize * (sizeof(Page) + sizeof(Pass) + 2 * sizeof(int)) + sizeof(Pass) + sizeof(int)
         + 4 * tiles * sizeof(float);
}

void LoopEngine::prepare(std::size_t loopFrames, float initialGain, int undoDepth, int beats)
{
    depth = std::clamp(undoDepth, 1, maxUndoDepth);
    beatCount = std::clamp(beats, 1, 64);
    base.assign(loopFrames, StereoFrame{});
    const auto tiles = (loopFrames + tileFrames - 1) / tileFrames;
    const auto poolSize = tiles * static_cast<std::size_t>(depth + 2);
    tileHeads.assign(tiles, none);
    pages.resize(poolSize);
    passes.resize(poolSize + 1);
    freePages.resize(pages.size());
    freePasses.resize(passes.size());
    for (std::size_t i = 0; i < freePages.size(); ++i)
        freePages[i] = static_cast<int>(i);
    for (std::size_t i = 0; i < freePasses.size(); ++i)
        freePasses[i] = static_cast<int>(i);
    activePass = activePage = deferredHead = deferredTail = none;
    stagedCount = 0;
    baseBeats = 0;
    peaks = {};
    peakBinCount = std::min(waveformBins, tiles);
    peakLeafCount = 1;
    while (peakLeafCount < tiles)
        peakLeafCount *= 2;
    basePeakTree.assign(2 * peakLeafCount, 0.0f);
    ++peakRevision;
    channelGain = { initialGain, initialGain };
}

void LoopEngine::retire(int index, PassState state) noexcept
{
    auto& pass = passes[static_cast<std::size_t>(index)];
    pass.state = state;
    if (state == PassState::fold)
    {
        const auto first = static_cast<std::uint64_t>(pass.range.begin) * beatCount / base.size();
        const auto last = static_cast<std::uint64_t>(pass.range.end - 1) * beatCount / base.size();
        for (auto beat = first; beat <= last; ++beat)
            baseBeats |= std::uint64_t { 1 } << beat;
    }
    pass.previousDeferred = deferredTail;
    if (deferredTail != none)
        passes[static_cast<std::size_t>(deferredTail)].nextDeferred = index;
    else
        deferredHead = index;
    deferredTail = index;
}

void LoopEngine::finishTake() noexcept
{
    if (activePass == none)
        return;
    if (stagedCount == depth)
    {
        retire(staged.front(), PassState::fold);
        for (int i = 1; i < stagedCount; ++i)
        {
            staged[static_cast<std::size_t>(i - 1)] = staged[static_cast<std::size_t>(i)];
            peaks[static_cast<std::size_t>(i)] = peaks[static_cast<std::size_t>(i + 1)];
        }
        --stagedCount;
    }
    passes[static_cast<std::size_t>(activePass)].state = PassState::staged;
    staged[static_cast<std::size_t>(stagedCount++)] = activePass;
    peaks[static_cast<std::size_t>(stagedCount)] = peaks[activeWaveformLane];
    peaks[activeWaveformLane].fill(0.0f);
    ++peakRevision;
    activePass = activePage = none;
}

void LoopEngine::undo(bool cancelRecording) noexcept
{
    // A stop followed quickly by Undo can reach the same audio callback.
    if (activePass != none)
    {
        retire(activePass, PassState::discard);
        activePass = activePage = none;
        peaks[activeWaveformLane].fill(0.0f);
        ++peakRevision;
    }
    else if (!cancelRecording && stagedCount > 0)
    {
        peaks[static_cast<std::size_t>(stagedCount)].fill(0.0f);
        retire(staged[static_cast<std::size_t>(--stagedCount)], PassState::discard);
        ++peakRevision;
    }
}

LoopEngine::History LoopEngine::history() const noexcept
{
    History result;
    result.baseBeats = baseBeats;
    for (int i = 0; i < stagedCount; ++i)
    {
        const auto index = static_cast<std::size_t>(i);
        result.completed[index] = passes[static_cast<std::size_t>(staged[index])].range;
    }
    if (activePass != none)
        result.active = passes[static_cast<std::size_t>(activePass)].range;
    return result;
}

void LoopEngine::reclaimPage(int index) noexcept
{
    auto& page = pages[static_cast<std::size_t>(index)];
    auto& pass = passes[static_cast<std::size_t>(page.pass)];
    if (pass.state == PassState::fold)
    {
        const auto start = static_cast<std::size_t>(page.tile) * tileFrames;
        for (int offset = page.first; offset < page.end; ++offset)
        {
            const auto sample = static_cast<std::size_t>(offset);
            base[start + sample].left += page.frames[sample].left;
            base[start + sample].right += page.frames[sample].right;
        }
        updateBasePeak(static_cast<std::size_t>(page.tile));
    }

    if (page.previousInTile != none)
        pages[static_cast<std::size_t>(page.previousInTile)].nextInTile = page.nextInTile;
    else
        tileHeads[static_cast<std::size_t>(page.tile)] = page.nextInTile;
    if (page.nextInTile != none)
        pages[static_cast<std::size_t>(page.nextInTile)].previousInTile = page.previousInTile;

    if (page.previousInPass != none)
        pages[static_cast<std::size_t>(page.previousInPass)].nextInPass = page.nextInPass;
    else
        pass.firstPage = page.nextInPass;
    if (page.nextInPass != none)
        pages[static_cast<std::size_t>(page.nextInPass)].previousInPass = page.previousInPass;
    freePages.push_back(index);

    if (pass.firstPage != none)
        return;
    if (pass.previousDeferred != none)
        passes[static_cast<std::size_t>(pass.previousDeferred)].nextDeferred = pass.nextDeferred;
    else
        deferredHead = pass.nextDeferred;
    if (pass.nextDeferred != none)
        passes[static_cast<std::size_t>(pass.nextDeferred)].previousDeferred = pass.previousDeferred;
    else
        deferredTail = pass.previousDeferred;
    freePasses.push_back(page.pass);
}

void LoopEngine::reclaimDeferredPage() noexcept
{
    if (deferredHead != none)
        reclaimPage(passes[static_cast<std::size_t>(deferredHead)].firstPage);
}

int LoopEngine::allocatePage(int tile, int offset) noexcept
{
    // Clean this tile before adding a page so playback visits at most one page per retained pass.
    auto& head = tileHeads[static_cast<std::size_t>(tile)];
    for (int index = head; index != none;)
    {
        const auto& page = pages[static_cast<std::size_t>(index)];
        const auto next = page.nextInTile;
        const auto state = passes[static_cast<std::size_t>(page.pass)].state;
        if (state == PassState::fold || state == PassState::discard)
            reclaimPage(index);
        index = next;
    }

    // While retired pages exist, return at least one page for every new allocation.
    reclaimDeferredPage();
    assert(!freePages.empty());
    const auto index = freePages.back();
    freePages.pop_back();
    auto& page = pages[static_cast<std::size_t>(index)];
    auto& pass = passes[static_cast<std::size_t>(activePass)];
    page.tile = tile;
    page.pass = activePass;
    page.first = page.end = offset;
    page.previousInTile = page.previousInPass = none;
    page.nextInTile = head;
    page.nextInPass = pass.firstPage;
    if (head != none)
        pages[static_cast<std::size_t>(head)].previousInTile = index;
    if (pass.firstPage != none)
        pages[static_cast<std::size_t>(pass.firstPage)].previousInPass = index;
    head = pass.firstPage = index;
    return index;
}

void LoopEngine::recordFrame(std::size_t position, StereoFrame frame) noexcept
{
    if (activePass == none)
    {
        assert(!freePasses.empty());
        activePass = freePasses.back();
        freePasses.pop_back();
        auto& pass = passes[static_cast<std::size_t>(activePass)];
        pass = {};
        pass.range.begin = position;
    }
    const auto tile = static_cast<int>(position / tileFrames);
    const auto offset = static_cast<int>(position % tileFrames);
    if (activePage == none || pages[static_cast<std::size_t>(activePage)].tile != tile)
        activePage = allocatePage(tile, offset);
    auto& page = pages[static_cast<std::size_t>(activePage)];
    page.frames[static_cast<std::size_t>(offset)] = frame;
    page.end = offset + 1;
    passes[static_cast<std::size_t>(activePass)].range.end = position + 1;
    const auto bin = static_cast<std::size_t>(tile) * peakBinCount / tileHeads.size();
    const auto peak = std::max(std::abs(frame.left), std::abs(frame.right));
    auto& previousPeak = peaks[activeWaveformLane][bin];
    if (peak > previousPeak)
    {
        previousPeak = peak;
        ++peakRevision;
    }
}

void LoopEngine::updateBasePeak(std::size_t tile) noexcept
{
    const auto firstFrame = tile * tileFrames;
    const auto endFrame = std::min(base.size(), firstFrame + tileFrames);
    float tilePeak = 0.0f;
    for (auto frame = firstFrame; frame < endFrame; ++frame)
        tilePeak = std::max({ tilePeak, std::abs(base[frame].left), std::abs(base[frame].right) });

    auto node = peakLeafCount + tile;
    if (basePeakTree[node] == tilePeak)
        return;
    basePeakTree[node] = tilePeak;
    for (node /= 2; node != 0; node /= 2)
        basePeakTree[node] = std::max(basePeakTree[node * 2], basePeakTree[node * 2 + 1]);

    // Bins are aligned to audio tiles. Query the max tree so a fold can also lower a peak.
    const auto tiles = tileHeads.size();
    const auto bin = tile * peakBinCount / tiles;
    auto first = peakLeafCount + (bin * tiles + peakBinCount - 1) / peakBinCount;
    auto end = peakLeafCount + ((bin + 1) * tiles + peakBinCount - 1) / peakBinCount;
    float binPeak = 0.0f;
    while (first < end)
    {
        if ((first & 1u) != 0)
            binPeak = std::max(binPeak, basePeakTree[first++]);
        if ((end & 1u) != 0)
            binPeak = std::max(binPeak, basePeakTree[--end]);
        first /= 2;
        end /= 2;
    }
    if (peaks[0][bin] != binPeak)
    {
        peaks[0][bin] = binPeak;
        ++peakRevision;
    }
}

StereoFrame LoopEngine::playbackFrame(std::size_t position) const noexcept
{
    auto result = base[position];
    const auto offset = static_cast<int>(position % tileFrames);
    for (int index = tileHeads[position / tileFrames]; index != none;)
    {
        const auto& page = pages[static_cast<std::size_t>(index)];
        if (offset >= page.first && offset < page.end
            && passes[static_cast<std::size_t>(page.pass)].state != PassState::discard)
        {
            const auto frame = page.frames[static_cast<std::size_t>(offset)];
            result.left += frame.left;
            result.right += frame.right;
        }
        index = page.nextInTile;
    }
    return result;
}

std::vector<StereoFrame> LoopEngine::snapshotAudio() const
{
    if (baseBeats == 0 && stagedCount == 0 && activePass == none)
        return {};

    std::vector<StereoFrame> audio(base.size());
    for (std::size_t frame = 0; frame < audio.size(); ++frame)
        audio[frame] = playbackFrame(frame);
    return audio;
}

void LoopEngine::restoreAudio(const std::vector<StereoFrame>& audio)
{
    assert(audio.size() == base.size());
    for (std::size_t frame = 0; frame < audio.size(); ++frame)
        recordFrame(frame, audio[frame]);
    finishTake();
}

LoopEngine LoopEngine::retimed(std::size_t newLength, float gain, const LoopRenderer& render) const
{
    LoopEngine result;
    result.prepare(newLength, gain, depth, beatCount);
    const auto oldLength = base.size();
    if (oldLength == 0 || (baseBeats == 0 && stagedCount == 0 && activePass == none))
        return result;

    std::vector<StereoFrame> layer(oldLength);
    const auto renderLayer = [&]
    {
        auto audio = render(layer);
        if (audio.size() != newLength)
            throw std::runtime_error("Time stretch did not match the grid length");
        return audio;
    };

    if (baseBeats != 0)
    {
        std::copy(base.begin(), base.end(), layer.begin());
        for (auto index = deferredHead; index != none; index = passes[static_cast<std::size_t>(index)].nextDeferred)
        {
            const auto& pass = passes[static_cast<std::size_t>(index)];
            if (pass.state != PassState::fold)
                continue;
            for (auto pageIndex = pass.firstPage; pageIndex != none;)
            {
                const auto& page = pages[static_cast<std::size_t>(pageIndex)];
                const auto start = static_cast<std::size_t>(page.tile) * tileFrames;
                for (auto offset = page.first; offset < page.end; ++offset)
                {
                    const auto& sample = page.frames[static_cast<std::size_t>(offset)];
                    auto& target = layer[start + static_cast<std::size_t>(offset)];
                    target.left += sample.left;
                    target.right += sample.right;
                }
                pageIndex = page.nextInPass;
            }
        }
        result.base = renderLayer();
        result.baseBeats = baseBeats;
        for (std::size_t tile = 0; tile < result.tileHeads.size(); ++tile)
            result.updateBasePeak(tile);
    }

    const auto renderPass = [&](int passIndex)
    {
        std::fill(layer.begin(), layer.end(), StereoFrame{});
        const auto& pass = passes[static_cast<std::size_t>(passIndex)];
        for (auto pageIndex = pass.firstPage; pageIndex != none;)
        {
            const auto& page = pages[static_cast<std::size_t>(pageIndex)];
            const auto start = static_cast<std::size_t>(page.tile) * tileFrames;
            std::copy(page.frames.begin() + page.first, page.frames.begin() + page.end,
                      layer.begin() + start + page.first);
            pageIndex = page.nextInPass;
        }
        const auto audio = renderLayer();
        const auto start = static_cast<std::uint64_t>(pass.range.begin) * newLength / oldLength;
        const auto end = (static_cast<std::uint64_t>(pass.range.end) * newLength + oldLength - 1) / oldLength;
        for (auto position = static_cast<std::size_t>(start); position < end; ++position)
            result.recordFrame(position, audio[position]);
        result.finishTake();
    };
    for (int index = 0; index < stagedCount; ++index)
        renderPass(staged[static_cast<std::size_t>(index)]);
    if (activePass != none)
        renderPass(activePass);
    return result;
}

void LoopEngine::mix(const float* inputLeft, const float* inputRight,
                     float* outputLeft, float* outputRight, std::size_t frames,
                     std::size_t position, bool playing, bool recording, bool monitor,
                     bool muted, float outputGain, float pan) noexcept
{
    if (frames == 0)
        return;
    if (!recording)
        finishTake();
    reclaimDeferredPage();
    const auto balance = std::clamp(pan, -1.0f, 1.0f);
    const StereoFrame target { outputGain * (1.0f - std::max(balance, 0.0f)),
                               outputGain * (1.0f + std::min(balance, 0.0f)) };
    auto gain = channelGain;
    const auto block = static_cast<float>(frames);
    const StereoFrame gainStep { (target.left - gain.left) / block, (target.right - gain.right) / block };
    for (std::size_t i = 0; i < frames; ++i)
    {
        const auto left = inputLeft ? inputLeft[i] : 0.0f;
        const StereoFrame input { left, inputRight ? inputRight[i] : left };
        StereoFrame playback;

        if ((playing || recording) && !base.empty())
        {
            playback = playbackFrame(position);
            if (recording)
                recordFrame(position, input);
            if (++position == base.size())
            {
                finishTake();
                position = 0;
            }
        }

        const auto live = monitor ? input : StereoFrame{};
        if (!muted && outputLeft)
            outputLeft[i] += (playback.left + live.left) * gain.left;
        if (!muted && outputRight)
            outputRight[i] += (playback.right + live.right) * gain.right;
        gain.left += gainStep.left;
        gain.right += gainStep.right;
    }
    channelGain = target;
}
}
