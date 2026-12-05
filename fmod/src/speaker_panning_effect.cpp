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

#include "speaker_panning_effect.h"

#include <algorithm>
#include <cmath>

namespace SteamAudioFMOD {

namespace {

const float kPi = 3.14159265358979323846f;
const float kDegreesToRadians = kPi / 180.0f;
const float kRadiansToDegrees = 180.0f / kPi;
const float kHeightElevation = 45.0f;

struct Speaker
{
    int channel;
    float azimuth;      // Degrees, positive to the right.
};

// Ear-level and height rings, each sorted by azimuth.
struct Layout
{
    int numChannels;
    int numRingSpeakers;
    Speaker ring[7];
    int numHeightSpeakers;
    Speaker heights[4];
};

const Layout kLayouts[] = {
    {1, 0, {}, 0, {}},
    {2, 0, {}, 0, {}},
    {4, 4, {{2, -135.0f}, {0, -45.0f}, {1, 45.0f}, {3, 135.0f}}, 0, {}},
    {5, 5, {{3, -110.0f}, {0, -30.0f}, {2, 0.0f}, {1, 30.0f}, {4, 110.0f}}, 0, {}},
    {6, 5, {{4, -110.0f}, {0, -30.0f}, {2, 0.0f}, {1, 30.0f}, {5, 110.0f}}, 0, {}},
    {8, 7, {{6, -150.0f}, {4, -90.0f}, {0, -30.0f}, {2, 0.0f}, {1, 30.0f}, {5, 90.0f}, {7, 150.0f}}, 0, {}},
    {12, 7, {{6, -150.0f}, {4, -90.0f}, {0, -30.0f}, {2, 0.0f}, {1, 30.0f}, {5, 90.0f}, {7, 150.0f}},
         4, {{10, -135.0f}, {8, -45.0f}, {9, 45.0f}, {11, 135.0f}}},
};

const Layout* layoutForNumChannels(int numChannels)
{
    for (const auto& layout : kLayouts)
    {
        if (layout.numChannels == numChannels)
            return &layout;
    }

    return nullptr;
}

// Adds weight times the power gains of pairwise panning between the two ring speakers around the horizontal
// direction (x right, z ahead).
void panInRing(const Speaker* ring,
               int numSpeakers,
               float x,
               float z,
               float weight,
               float* power)
{
    if (numSpeakers == 0 || weight <= 0.0f)
        return;

    auto azimuth = atan2f(x, z) * kRadiansToDegrees;

    // The pair across +-180 degrees, unless another pair encloses the direction.
    auto a = numSpeakers - 1;
    auto b = 0;
    for (auto i = 0; i + 1 < numSpeakers; ++i)
    {
        if (ring[i].azimuth <= azimuth && azimuth < ring[i + 1].azimuth)
        {
            a = i;
            b = i + 1;
        }
    }

    auto ax = sinf(ring[a].azimuth * kDegreesToRadians);
    auto az = cosf(ring[a].azimuth * kDegreesToRadians);
    auto bx = sinf(ring[b].azimuth * kDegreesToRadians);
    auto bz = cosf(ring[b].azimuth * kDegreesToRadians);

    // Every gap between neighbors is under 180 degrees, so the pair spans a basis.
    auto determinant = ax * bz - bx * az;
    auto gainA = std::max(0.0f, (x * bz - bx * z) / determinant);
    auto gainB = std::max(0.0f, (ax * z - x * az) / determinant);
    auto norm = gainA * gainA + gainB * gainB;
    if (norm <= 0.0f)
    {
        power[ring[a].channel] += weight;
        return;
    }

    power[ring[a].channel] += weight * gainA * gainA / norm;
    power[ring[b].channel] += weight * gainB * gainB / norm;
}

void spreadOverRing(const Speaker* ring,
                    int numSpeakers,
                    float weight,
                    float* power)
{
    for (auto i = 0; i < numSpeakers; ++i)
    {
        power[ring[i].channel] += weight / numSpeakers;
    }
}

}

// --------------------------------------------------------------------------------------------------------------------
// SpeakerPanningEffect
// --------------------------------------------------------------------------------------------------------------------

bool SpeakerPanningEffect::isSupported(int numChannels)
{
    return (layoutForNumChannels(numChannels) != nullptr);
}

void SpeakerPanningEffect::calcGains(int numChannels,
                                     const IPLVector3& direction,
                                     float* gains)
{
    const auto* layout = layoutForNumChannels(numChannels);
    if (!layout)
    {
        for (auto i = 0; i < numChannels; ++i)
            gains[i] = 0.0f;
        return;
    }

    // Steam Audio's listener space has -z ahead; here +z is ahead.
    auto x = direction.x;
    auto y = direction.y;
    auto z = -direction.z;

    auto length = sqrtf(x * x + y * y + z * z);
    if (length > 1e-8f && std::isfinite(length))
    {
        x /= length;
        y /= length;
        z /= length;
    }
    else
    {
        x = 0.0f;
        y = 0.0f;
        z = 1.0f;
    }

    auto up = std::min(std::max(y, -1.0f), 1.0f);
    auto vertical = up * up;  // The share of energy along the vertical axis.
    if (x * x + z * z < 1e-12f)
    {
        x = 0.0f;
        z = 1.0f;
    }

    float power[kMaxChannels] = {};

    if (numChannels == 1)
    {
        power[0] = 1.0f;
    }
    else if (numChannels == 2)
    {
        auto lateral = x / sqrtf(x * x + z * z);
        auto angle = (lateral + 1.0f) * (kPi / 4.0f);
        auto left = cosf(angle);
        auto right = sinf(angle);
        power[0] = (1.0f - vertical) * left * left + vertical / 2.0f;
        power[1] = (1.0f - vertical) * right * right + vertical / 2.0f;
    }
    else if (layout->numHeightSpeakers == 0 || up <= 0.0f)
    {
        panInRing(layout->ring, layout->numRingSpeakers, x, z, 1.0f - vertical, power);
        spreadOverRing(layout->ring, layout->numRingSpeakers, vertical, power);
    }
    else
    {
        auto elevation = asinf(up) * kRadiansToDegrees;
        if (elevation <= kHeightElevation)
        {
            auto s = sinf(elevation / kHeightElevation * (kPi / 2.0f));
            panInRing(layout->ring, layout->numRingSpeakers, x, z, 1.0f - s * s, power);
            panInRing(layout->heights, layout->numHeightSpeakers, x, z, s * s, power);
        }
        else
        {
            auto s = sinf((elevation - kHeightElevation) / (90.0f - kHeightElevation) * (kPi / 2.0f));
            panInRing(layout->heights, layout->numHeightSpeakers, x, z, 1.0f - s * s, power);
            spreadOverRing(layout->heights, layout->numHeightSpeakers, s * s, power);
        }
    }

    for (auto i = 0; i < numChannels; ++i)
    {
        gains[i] = sqrtf(power[i]);
    }
}

SpeakerPanningEffect::SpeakerPanningEffect()
{
    reset();
}

void SpeakerPanningEffect::reset()
{
    for (auto i = 0; i < kMaxChannels; ++i)
        mGains[i] = 0.0f;

    mNumChannels = 0;
}

void SpeakerPanningEffect::apply(const IPLVector3& direction,
                                 float level,
                                 int numChannels,
                                 const float* in,
                                 int numSamples,
                                 IPLAudioBuffer& out)
{
    if (numChannels > kMaxChannels)
        numChannels = kMaxChannels;

    float gains[kMaxChannels];
    calcGains(numChannels, direction, gains);
    for (auto i = 0; i < numChannels; ++i)
        gains[i] *= level;

    // The first block, or the first after a layout change, starts at its own gains.
    if (mNumChannels != numChannels)
    {
        for (auto i = 0; i < numChannels; ++i)
            mGains[i] = gains[i];

        mNumChannels = numChannels;
    }

    for (auto i = 0; i < numChannels; ++i)
    {
        auto start = mGains[i];
        auto step = (gains[i] - start) / numSamples;
        for (auto j = 0; j < numSamples; ++j)
        {
            out.data[i][j] = (start + step * (j + 1)) * in[j];
        }

        mGains[i] = gains[i];
    }
}

}
