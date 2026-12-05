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

#include <phonon.h>

namespace SteamAudioFMOD {

// --------------------------------------------------------------------------------------------------------------------
// SpeakerPanningEffect
// --------------------------------------------------------------------------------------------------------------------

// Pans a mono signal to FMOD's speaker layouts (mono, stereo, quad, 5.0, 5.1, 7.1 and 7.1.4, in FMOD's channel order),
// preserving energy:
//
//  -   Stereo uses a sine law between speakers at +-90 degrees, so sounds ahead and behind stay centered.
//  -   Other layouts pan between the two neighboring speakers of a ring (2D VBAP). With height speakers, elevation
//      crossfades from the ear-level ring to the height ring at 45 degrees, and spreads evenly over the height ring
//      towards the zenith. Without them, elevation spreads evenly over the ear-level ring.
//  -   The LFE speaker gets nothing.
//
// Speaker angles are ITU-R BS.775 and Dolby 7.1.4: front +-30, center 0, quad +-45/+-135, 5.x surrounds +-110,
// 7.x sides +-90 and backs +-150, heights +-45/+-135 at 45 degrees elevation.
class SpeakerPanningEffect
{
public:
    static const int kMaxChannels = 12;

    static bool isSupported(int numChannels);

    // Calculates the gain of each speaker for a direction relative to the listener, as returned by
    // iplCalculateRelativeDirection.
    static void calcGains(int numChannels,
                          const IPLVector3& direction,
                          float* gains);

    SpeakerPanningEffect();

    void reset();

    // Pans in to the first numChannels channels of out, scaled by level. Gains ramp linearly from the previous call's,
    // so a moving source follows a continuous path whatever the block size. Real-time safe.
    void apply(const IPLVector3& direction,
               float level,
               int numChannels,
               const float* in,
               int numSamples,
               IPLAudioBuffer& out);

private:
    float mGains[kMaxChannels];
    int mNumChannels;
};

}
