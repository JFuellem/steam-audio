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

#include "spectral_binaural_effect.h"

#include <string.h>

#include <algorithm>
#include <cmath>

namespace SteamAudioFMOD {

namespace {

// Filters are only updated once the direction has moved by more than this.
const float kAngularToleranceDegrees = 0.1f;

IPLVector3 normalized(const IPLVector3& v)
{
    auto length = sqrtf(v.x * v.x + v.y * v.y + v.z * v.z);
    if (!(length > 1e-8f) || !std::isfinite(length))
        return {0.0f, 0.0f, 1.0f};

    return {v.x / length, v.y / length, v.z / length};
}

// Filters are summed in this many interleaved partial sums: the compiler can vectorize them without reordering
// floating-point additions, and four independent vector accumulators hide the latency of each addition.
const int kNumPartialSums = 16;

float addPartialSums(const float* sums)
{
    float pairs[kNumPartialSums / 2];
    for (auto i = 0; i < kNumPartialSums / 2; ++i)
        pairs[i] = sums[i] + sums[i + kNumPartialSums / 2];

    return ((pairs[0] + pairs[4]) + (pairs[2] + pairs[6])) + ((pairs[1] + pairs[5]) + (pairs[3] + pairs[7]));
}

bool areSimilar(const SpectralHRTF::HRIR& a,
                const SpectralHRTF::HRIR& b)
{
    if (fabsf(a.delayLeft - b.delayLeft) > 1e-4f || fabsf(a.delayRight - b.delayRight) > 1e-4f)
        return false;

    auto difference = 0.0f;
    for (auto i = 0; i < SpectralHRTF::kHRIRSize; ++i)
    {
        auto left = a.left[i] - b.left[i];
        auto right = a.right[i] - b.right[i];
        difference += left * left + right * right;
    }

    return (difference < 1e-10f);
}

}

// --------------------------------------------------------------------------------------------------------------------
// SpectralBinauralEffect
// --------------------------------------------------------------------------------------------------------------------

SpectralBinauralEffect::SpectralBinauralEffect(IPLContext context,
                                               int samplingRate)
    : mHRTF(SpectralHRTF::get(context, samplingRate))
{
    mHistorySize = 1;
    while (mHistorySize < kSteadyFilterSize + mHRTF->maxDelay() + 8)
        mHistorySize *= 2;

    mHistory.resize(2 * mHistorySize);

    reset();
}

void SpectralBinauralEffect::reset()
{
    memset(&mCurrent, 0, sizeof(mCurrent));
    memset(&mPrevious, 0, sizeof(mPrevious));
    memset(&mNext, 0, sizeof(mNext));
    mDirection = {0.0f, 0.0f, 0.0f};
    mHasDirection = false;
    mCrossfadeRemaining = 0;
    mTailRemaining = 0;
    mHasSteadyFilters = false;

    std::fill(mHistory.begin(), mHistory.end(), 0.0f);
    mWriteIndex = 0;
}

IPLAudioEffectState SpectralBinauralEffect::apply(const IPLVector3& direction,
                                                  const float* in,
                                                  int numSamples,
                                                  IPLAudioBuffer& out)
{
    // Steam Audio's listener space has -z ahead; the HRTF frame has +z ahead.
    updateFilters(normalized({direction.x, direction.y, -direction.z}));

    render(in, numSamples, out);

    mTailRemaining = SpectralHRTF::kHRIRSize + mHRTF->maxDelay() + 2;
    return IPL_AUDIOEFFECTSTATE_TAILREMAINING;
}

IPLAudioEffectState SpectralBinauralEffect::tail(int numSamples,
                                                 IPLAudioBuffer& out)
{
    render(nullptr, numSamples, out);

    mTailRemaining = std::max(0, mTailRemaining - numSamples);
    return (mTailRemaining > 0) ? IPL_AUDIOEFFECTSTATE_TAILREMAINING : IPL_AUDIOEFFECTSTATE_TAILCOMPLETE;
}

void SpectralBinauralEffect::updateFilters(const IPLVector3& direction)
{
    if (mHasDirection)
    {
        // Comparing chord lengths avoids acos, and wrapping at the poles.
        const float kDegreesToRadians = 3.14159265358979323846f / 180.0f;
        auto maxChord = 2.0f * sinf(0.5f * kAngularToleranceDegrees * kDegreesToRadians);

        auto dx = direction.x - mDirection.x;
        auto dy = direction.y - mDirection.y;
        auto dz = direction.z - mDirection.z;
        if (dx * dx + dy * dy + dz * dz <= maxChord * maxChord)
            return;
    }

    mHRTF->sample(direction, mNext);

    if (!areSimilar(mCurrent, mNext))
    {
        if (mCrossfadeRemaining > 0)
        {
            // Interrupted crossfade: start the new one from what is audible now, not from the old target.
            auto t = 1.0f - static_cast<float>(mCrossfadeRemaining) / kCrossfadeSamples;
            for (auto i = 0; i < SpectralHRTF::kHRIRSize; ++i)
            {
                mPrevious.left[i] += t * (mCurrent.left[i] - mPrevious.left[i]);
                mPrevious.right[i] += t * (mCurrent.right[i] - mPrevious.right[i]);
            }
            mPrevious.delayLeft += t * (mCurrent.delayLeft - mPrevious.delayLeft);
            mPrevious.delayRight += t * (mCurrent.delayRight - mPrevious.delayRight);
        }
        else
        {
            mPrevious = mCurrent;
        }

        // The first filters fade in from silence, without gliding the delays in from zero.
        if (!mHasDirection)
        {
            mPrevious.delayLeft = mNext.delayLeft;
            mPrevious.delayRight = mNext.delayRight;
        }

        std::swap(mCurrent, mNext);
        mCrossfadeRemaining = kCrossfadeSamples;
        mHasSteadyFilters = false;
    }

    mDirection = direction;
    mHasDirection = true;
}

void SpectralBinauralEffect::render(const float* in,
                                    int numSamples,
                                    IPLAudioBuffer& out)
{
    for (auto i = 0; i < numSamples; ++i)
    {
        mWriteIndex = (mWriteIndex - 1) & (mHistorySize - 1);
        mHistory[mWriteIndex] = mHistory[mWriteIndex + mHistorySize] = (in) ? in[i] : 0.0f;

        float left, right;
        if (mCrossfadeRemaining > 0)
        {
            auto fraction = 1.0f - static_cast<float>(mCrossfadeRemaining--) / kCrossfadeSamples;
            auto delayLeft = mPrevious.delayLeft + fraction * (mCurrent.delayLeft - mPrevious.delayLeft);
            auto delayRight = mPrevious.delayRight + fraction * (mCurrent.delayRight - mPrevious.delayRight);

            float previousLeft, previousRight;
            filter(mPrevious, delayLeft, delayRight, previousLeft, previousRight);
            filter(mCurrent, delayLeft, delayRight, left, right);

            left = previousLeft + fraction * (left - previousLeft);
            right = previousRight + fraction * (right - previousRight);
        }
        else
        {
            if (!mHasSteadyFilters)
                calcSteadyFilters();

            steadyFilter(left, right);
        }

        out.data[0][i] = left;
        out.data[1][i] = right;
    }
}

void SpectralBinauralEffect::filter(const SpectralHRTF::HRIR& hrir,
                                    float delayLeft,
                                    float delayRight,
                                    float& left,
                                    float& right) const
{
    auto maxDelay = static_cast<float>(mHistorySize - SpectralHRTF::kHRIRSize - 2);

    // Sums the filter over the input at a fractional delay, reading between samples linearly.
    auto apply = [&](const float* coefficients, float delay)
    {
        delay = std::min(std::max(delay, 0.0f), maxDelay);
        auto wholeDelay = static_cast<int>(delay);
        auto fraction = delay - wholeDelay;
        const float* x = &mHistory[mWriteIndex + wholeDelay];

        float sums[kNumPartialSums] = {};
        for (auto i = 0; i < SpectralHRTF::kHRIRSize; i += kNumPartialSums)
        {
            for (auto j = 0; j < kNumPartialSums; ++j)
            {
                auto a = x[i + j];
                auto b = x[i + j + 1];
                sums[j] += coefficients[i + j] * (a + (b - a) * fraction);
            }
        }

        return addPartialSums(sums);
    };

    left = apply(hrir.left, delayLeft);
    right = apply(hrir.right, delayRight);
}

void SpectralBinauralEffect::calcSteadyFilters()
{
    auto maxDelay = static_cast<float>(mHistorySize - kSteadyFilterSize - 2);

    const float* filters[2] = {mCurrent.left, mCurrent.right};
    float delays[2] = {mCurrent.delayLeft, mCurrent.delayRight};

    for (auto ear = 0; ear < 2; ++ear)
    {
        auto delay = std::min(std::max(delays[ear], 0.0f), maxDelay);
        mSteadyDelays[ear] = static_cast<int>(delay);
        auto fraction = delay - mSteadyDelays[ear];

        const float* h = filters[ear];
        float* g = mSteadyFilters[ear];

        g[0] = (1.0f - fraction) * h[0];
        for (auto i = 1; i < SpectralHRTF::kHRIRSize; ++i)
            g[i] = (1.0f - fraction) * h[i] + fraction * h[i - 1];
        g[SpectralHRTF::kHRIRSize] = fraction * h[SpectralHRTF::kHRIRSize - 1];
        for (auto i = SpectralHRTF::kHRIRSize + 1; i < kSteadyFilterSize; ++i)
            g[i] = 0.0f;
    }

    mHasSteadyFilters = true;
}

void SpectralBinauralEffect::steadyFilter(float& left,
                                          float& right) const
{
    auto apply = [&](int ear)
    {
        const float* g = mSteadyFilters[ear];
        const float* x = &mHistory[mWriteIndex + mSteadyDelays[ear]];

        float sums[kNumPartialSums] = {};
        for (auto i = 0; i < kSteadyFilterSize; i += kNumPartialSums)
        {
            for (auto j = 0; j < kNumPartialSums; ++j)
                sums[j] += g[i + j] * x[i + j];
        }

        return addPartialSums(sums);
    };

    left = apply(0);
    right = apply(1);
}

}
