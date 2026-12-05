//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
//     http://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.
//

#pragma once

#include <memory>
#include <vector>

#include <phonon.h>

#include "spectral_hrtf.h"

namespace SteamAudioFMOD {

// --------------------------------------------------------------------------------------------------------------------
// SpectralBinauralEffect
// --------------------------------------------------------------------------------------------------------------------

// Renders a mono signal binaurally through the SpectralHRTF. Each ear's filter is applied directly in the time
// domain, reading the input at that ear's fractional delay. When the direction changes, the effect crossfades from
// the previous filters to the new ones over 128 samples while the delays glide, so moving sources don't click or
// change pitch.
class SpectralBinauralEffect
{
public:
    // Not real-time safe: prepares the HRTF if needed and allocates.
    SpectralBinauralEffect(IPLContext context,
                           int samplingRate);

    void reset();

    // direction is relative to the listener, as returned by iplCalculateRelativeDirection. out must have 2 channels
    // of at least numSamples samples. Real-time safe.
    IPLAudioEffectState apply(const IPLVector3& direction,
                              const float* in,
                              int numSamples,
                              IPLAudioBuffer& out);

    // Renders what remains of the filters' response after the input has stopped.
    IPLAudioEffectState tail(int numSamples,
                             IPLAudioBuffer& out);

    const SpectralHRTF& hrtf() const { return *mHRTF; }

private:
    static const int kCrossfadeSamples = 128;
    // The current filters with their fractional delays folded in, padded for vectorization.
    static const int kSteadyFilterSize = SpectralHRTF::kHRIRSize + 16;

    std::shared_ptr<const SpectralHRTF> mHRTF;
    SpectralHRTF::HRIR mCurrent;
    SpectralHRTF::HRIR mPrevious;
    SpectralHRTF::HRIR mNext;
    IPLVector3 mDirection;
    bool mHasDirection;
    int mCrossfadeRemaining;
    int mTailRemaining;

    // Once no crossfade is running, the delays are fixed, so reading between samples can be folded into the filters:
    // with delay d + f, the filter h becomes g[i] = (1 - f) h[i] + f h[i - 1], applied at the whole delay d.
    float mSteadyFilters[2][kSteadyFilterSize];
    int mSteadyDelays[2];
    bool mHasSteadyFilters;

    // Input history, newest sample first, stored twice so a whole filter's window is contiguous.
    std::vector<float> mHistory;
    int mHistorySize;
    int mWriteIndex;

    void updateFilters(const IPLVector3& direction);
    void render(const float* in,
                int numSamples,
                IPLAudioBuffer& out);
    void filter(const SpectralHRTF::HRIR& hrir,
                float delayLeft,
                float delayRight,
                float& left,
                float& right) const;
    void calcSteadyFilters();
    void steadyFilter(float& left,
                      float& right) const;
};

}
