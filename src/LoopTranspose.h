#pragma once

#include "LoopEngine.h"

namespace looper
{
// Render one stereo loop at its original length, outside the audio callback.
std::vector<StereoFrame> transposeLoop(const std::vector<StereoFrame>& source, double sampleRate, int semitones);
std::vector<StereoFrame> stretchLoop(const std::vector<StereoFrame>& source, double sampleRate, std::size_t newLength);
}
