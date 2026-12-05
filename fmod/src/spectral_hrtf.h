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

#include "spherical_mesh.h"

namespace SteamAudioFMOD {

// --------------------------------------------------------------------------------------------------------------------
// SpectralHRTF
// --------------------------------------------------------------------------------------------------------------------

// The default CIPIC HRTF (subject 124, as conditioned by Steam Audio), prepared for spectral interpolation:
//
//  -   Each measured HRIR is split into a per-ear delay (its onset, plus the excess group delay fitted between
//      300 Hz and 1.5 kHz) and a minimum-phase filter.
//  -   The filter is interpolated over a triangulation of the measured directions with quadratic (6-node) weights:
//      the filters at a triangle's corners and at its edge midpoints, where the midpoint filter is rebuilt from the
//      average of its endpoints' log spectra. This avoids the comb filtering of blending filters whose delays
//      differ.
//  -   The delays are interpolated linearly and applied separately, as fractional delays.
//
// The delay both ears share is removed, so there is no common flight time.
class SpectralHRTF
{
public:
    static const int kHRIRSize = 128;

    struct HRIR
    {
        float left[kHRIRSize];
        float right[kHRIRSize];
        float delayLeft;        // In samples.
        float delayRight;       // In samples.
    };

    // Returns the shared HRTF for the given sampling rate, preparing it if no one holds it. Not real-time safe.
    static std::shared_ptr<const SpectralHRTF> get(IPLContext context,
                                                   int samplingRate);

    // Calculates the filters and delays for a direction in the HRTF frame (+x right, +y up, +z ahead). Real-time
    // safe.
    void sample(const IPLVector3& direction,
                HRIR& hrir) const;

    // The largest delay sample() can return, in samples.
    int maxDelay() const { return mMaxDelay; }

    // The gain that makes energy-preserving panning to speakers as loud as this HRTF: the square root of both
    // ears' K-weighted energy for pink noise, averaged over the sphere. Binaural is the level reference.
    float speakerLevel() const { return mSpeakerLevel; }

    SpectralHRTF(IPLContext context,
                 int samplingRate);

private:
    // Per measurement and ear: kHRIRSize samples, left ear first.
    std::vector<float> mVertexFilters;
    // Per triangle edge and ear: the filter at the edge's midpoint.
    std::vector<float> mEdgeFilters;
    // Per triangle: the edges opposite its vertices 0, 1 and 2.
    std::vector<int> mFaceEdges;
    // Per measurement: left and right delays.
    std::vector<float> mDelays;
    SphericalMesh mMesh;
    int mMaxDelay;
    float mSpeakerLevel;

    void calcSpeakerLevel(int samplingRate);
};

}
