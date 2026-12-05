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

#include "spectral_hrtf.h"

#include <stdint.h>
#include <string.h>

#include <algorithm>
#include <cmath>
#include <complex>
#include <map>
#include <mutex>
#include <unordered_map>

namespace ipl {
typedef uint8_t byte_t;
}

namespace SteamAudioFMOD {

namespace {

// The same data Steam Audio's default HRTF is built from. Included here with internal linkage, so it doesn't clash
// with the core's copy when both are linked statically.
#include "../../core/src/core/cipic_124.inl"

const double kPi = 3.14159265358979323846;

typedef std::vector<std::complex<double>> Spectrum;

// In-place radix-2 FFT. The inverse is scaled by 1/n. Only used while preparing the HRTF.
void fft(Spectrum& a,
         bool inverse)
{
    auto n = a.size();

    for (size_t i = 1, j = 0; i < n; ++i)
    {
        auto bit = n >> 1;
        for (; j & bit; bit >>= 1)
            j ^= bit;
        j ^= bit;

        if (i < j)
            std::swap(a[i], a[j]);
    }

    for (size_t length = 2; length <= n; length <<= 1)
    {
        auto angle = (inverse ? 2.0 : -2.0) * kPi / length;
        std::complex<double> step(cos(angle), sin(angle));
        for (size_t i = 0; i < n; i += length)
        {
            std::complex<double> w = 1.0;
            for (size_t j = 0; j < length / 2; ++j)
            {
                auto u = a[i + j];
                auto v = a[i + j + length / 2] * w;
                a[i + j] = u + v;
                a[i + j + length / 2] = u - v;
                w *= step;
            }
        }
    }

    if (inverse)
    {
        for (auto& value : a)
            value /= static_cast<double>(n);
    }
}

// Reads the 48 kHz data out of the default HRTF data (format version 3).
class DefaultHRTFData
{
public:
    DefaultHRTFData()
    {
        const ipl::byte_t* readPointer = gDefaultHrtfData;

        auto magic = readUInt(readPointer);
        auto version = readUInt(readPointer);
        numHRIRs = static_cast<int>(readUInt(readPointer));
        valid = (magic == 0x46545248 && version == 3 && numHRIRs > 0);
        if (!valid)
            return;

        positions = readPointer;
        readPointer += 8 * numHRIRs;

        auto numSamplingRates = readUInt(readPointer);
        const ipl::byte_t* data = readPointer + 8 * numSamplingRates;
        for (auto i = 0u; i < numSamplingRates; ++i)
        {
            auto samplingRate = readUInt(readPointer);
            auto numSamples = static_cast<int>(readUInt(readPointer));
            if (samplingRate == 48000)
            {
                hrirs = data;
                numHRIRSamples = numSamples;
            }

            data += 2 * 4 * numHRIRs * numSamples;
        }

        valid = (hrirs != nullptr);
    }

    // Elevation and azimuth in degrees, positive azimuth to the left.
    void position(int index, float& elevation, float& azimuth) const
    {
        elevation = readFloat(positions + 8 * index);
        azimuth = readFloat(positions + 8 * index + 4);
    }

    // The HRIRs of all left ears come first, then those of all right ears.
    float sample(int index, int ear, int i) const
    {
        return readFloat(hrirs + 4 * ((static_cast<size_t>(ear) * numHRIRs + index) * numHRIRSamples + i));
    }

    bool valid = false;
    int numHRIRs = 0;
    int numHRIRSamples = 0;

private:
    const ipl::byte_t* positions = nullptr;
    const ipl::byte_t* hrirs = nullptr;

    static uint32_t readUInt(const ipl::byte_t*& readPointer)
    {
        uint32_t value;
        memcpy(&value, readPointer, sizeof(value));
        readPointer += sizeof(value);
        return value;
    }

    static float readFloat(const ipl::byte_t* readPointer)
    {
        float value;
        memcpy(&value, readPointer, sizeof(value));
        return value;
    }
};

// The HRIR of one ear at another sampling rate, by windowed sinc interpolation. Scaled by 48 kHz over the new rate, so
// the filter keeps its frequency response (and the level stays the same at every sampling rate).
std::vector<float> resampledHRIR(const DefaultHRTFData& data,
                                 int index,
                                 int ear,
                                 int samplingRate)
{
    auto numSamples = data.numHRIRSamples;

    if (samplingRate == 48000)
    {
        std::vector<float> hrir(numSamples);
        for (auto i = 0; i < numSamples; ++i)
            hrir[i] = data.sample(index, ear, i);
        return hrir;
    }

    auto ratio = static_cast<double>(samplingRate) / 48000.0;
    auto cutoff = std::min(1.0, ratio);
    auto radius = static_cast<int>(ceil(32.0 / cutoff));

    std::vector<float> hrir(static_cast<size_t>(ceil(numSamples * ratio)) + static_cast<size_t>(ceil(radius * ratio)), 0.0f);
    for (auto i = 0u; i < hrir.size(); ++i)
    {
        auto x = i / ratio;
        auto sum = 0.0;
        auto first = std::max(0, static_cast<int>(ceil(x - radius)));
        auto last = std::min(numSamples, static_cast<int>(floor(x + radius)) + 1);
        for (auto k = first; k < last; ++k)
        {
            auto d = x - k;
            auto t = d * cutoff;
            auto sinc = (fabs(t) < 1e-12) ? 1.0 : sin(kPi * t) / (kPi * t);
            auto window = 0.5 + 0.5 * cos(kPi * d / radius);
            sum += data.sample(index, ear, k) * cutoff * sinc * window;
        }
        hrir[i] = static_cast<float>(sum / ratio);
    }

    return hrir;
}

// Removes the samples before the onset (the first sample within 0.15 of the peak), and returns the onset.
float removeOnset(std::vector<float>& hrir)
{
    auto peak = 0.0f;
    for (auto value : hrir)
        peak = std::max(peak, fabsf(value));

    auto onset = 0;
    for (auto i = 0; i < static_cast<int>(hrir.size()); ++i)
    {
        if (fabsf(hrir[i]) >= peak * 0.15f)
        {
            onset = i;
            break;
        }
    }

    if (onset > 0)
    {
        std::copy(hrir.begin() + onset, hrir.end(), hrir.begin());
        std::fill(hrir.end() - onset, hrir.end(), 0.0f);
    }

    return static_cast<float>(onset);
}

// Turns an HRIR into its minimum-phase log spectrum (bins 0 to n/2: log magnitude as the real part, minimum phase
// as the imaginary part), and returns its excess group delay in samples: the slope of the phase that the minimum
// phase doesn't explain, fitted between 300 Hz and 1.5 kHz.
float calcMinimumPhaseSpectrum(const std::vector<float>& hrir,
                               int samplingRate,
                               Spectrum& logSpectrum)
{
    auto n = static_cast<int>(logSpectrum.size());

    Spectrum original(n, 0.0);
    for (auto i = 0u; i < hrir.size(); ++i)
        original[i % n] += hrir[i];
    fft(original, false);

    auto peak = 0.0;
    for (const auto& value : original)
        peak = std::max(peak, std::abs(value));
    auto floor = std::max(peak * 1e-6, 1e-12);

    // Real cepstrum, folded onto positive quefrencies.
    for (auto k = 0; k < n; ++k)
        logSpectrum[k] = log(std::max(std::abs(original[k]), floor));
    fft(logSpectrum, true);
    for (auto i = 1; i < n / 2; ++i)
        logSpectrum[i] *= 2.0;
    for (auto i = n / 2 + 1; i < n; ++i)
        logSpectrum[i] = 0.0;
    fft(logSpectrum, false);

    auto sx = 0.0, sy = 0.0, sxx = 0.0, sxy = 0.0, count = 0.0;
    auto phase = 0.0, previous = 0.0;
    for (auto k = 0; k <= n / 2; ++k)
    {
        auto excessPhase = std::arg(original[k]) - logSpectrum[k].imag();
        if (k > 0)
            phase += std::remainder(excessPhase - previous, 2.0 * kPi);
        else
            phase = excessPhase;
        previous = excessPhase;

        auto frequency = static_cast<double>(k) * samplingRate / n;
        if (300.0 <= frequency && frequency <= 1500.0 && std::abs(original[k]) > floor * 10.0)
        {
            auto x = 2.0 * kPi * k / n;
            sx += x;
            sy += phase;
            sxx += x * x;
            sxy += x * phase;
            count += 1.0;
        }
    }

    auto denominator = count * sxx - sx * sx;
    auto excessDelay = (denominator > 1e-12) ? -(count * sxy - sx * sy) / denominator : 0.0;
    return static_cast<float>(std::min(std::max(excessDelay, -n / 4.0), n / 4.0));
}

// The first kHRIRSize samples of the minimum-phase filter whose log spectrum is the average of two.
void calcAverageFilter(const Spectrum& a,
                       const Spectrum& b,
                       Spectrum& scratch,
                       float* filter)
{
    auto n = static_cast<int>(scratch.size());

    for (auto k = 0; k <= n / 2; ++k)
    {
        auto value = (a[k] + b[k]) * 0.5;
        scratch[k] = std::polar(exp(value.real()), value.imag());
    }
    scratch[0] = scratch[0].real();
    scratch[n / 2] = scratch[n / 2].real();
    for (auto k = 1; k < n / 2; ++k)
        scratch[n - k] = std::conj(scratch[k]);

    fft(scratch, true);

    for (auto i = 0; i < SpectralHRTF::kHRIRSize; ++i)
        filter[i] = static_cast<float>(scratch[i].real());
}

uint64_t edgeKey(int a,
                 int b)
{
    if (a > b)
        std::swap(a, b);

    return (static_cast<uint64_t>(static_cast<uint32_t>(a)) << 32) | static_cast<uint32_t>(b);
}

}

// --------------------------------------------------------------------------------------------------------------------
// SpectralHRTF
// --------------------------------------------------------------------------------------------------------------------

std::shared_ptr<const SpectralHRTF> SpectralHRTF::get(int samplingRate)
{
    static std::mutex mutex;
    static std::map<int, std::weak_ptr<const SpectralHRTF>> cache;

    std::lock_guard<std::mutex> lock(mutex);

    auto hrtf = cache[samplingRate].lock();
    if (!hrtf)
    {
        hrtf = std::make_shared<const SpectralHRTF>(samplingRate);
        cache[samplingRate] = hrtf;
    }

    return hrtf;
}

SpectralHRTF::SpectralHRTF(int samplingRate)
    : mMaxDelay(0)
    , mSpeakerLevel(1.0f)
{
    DefaultHRTFData data;
    if (!data.valid)
        return;

    auto numHRIRs = data.numHRIRs;

    auto spectrumSize = 1;
    while (spectrumSize < 4 * kHRIRSize)
        spectrumSize *= 2;

    std::vector<IPLVector3> directions(numHRIRs);
    std::vector<Spectrum> spectra(2 * numHRIRs, Spectrum(spectrumSize));
    mDelays.resize(2 * numHRIRs);

    for (auto i = 0; i < numHRIRs; ++i)
    {
        float elevation, azimuth;
        data.position(i, elevation, azimuth);

        auto a = azimuth * kPi / 180.0;
        auto e = elevation * kPi / 180.0;
        directions[i] = {static_cast<float>(-sin(a) * cos(e)), static_cast<float>(sin(e)), static_cast<float>(cos(a) * cos(e))};

        float* delays = &mDelays[2 * i];
        for (auto ear = 0; ear < 2; ++ear)
        {
            auto hrir = resampledHRIR(data, i, ear, samplingRate);
            delays[ear] = removeOnset(hrir);
            delays[ear] += calcMinimumPhaseSpectrum(hrir, samplingRate, spectra[2 * i + ear]);
        }

        // The excess delay may be negative; keep both delays non-negative.
        auto negative = std::min({0.0f, delays[0], delays[1]});
        delays[0] -= negative;
        delays[1] -= negative;

        // Keep the interaural delay, without the delay both ears share.
        auto common = std::min(delays[0], delays[1]);
        delays[0] -= common;
        delays[1] -= common;

        mMaxDelay = std::max(mMaxDelay, static_cast<int>(ceilf(std::max(delays[0], delays[1]))));
    }

    mMesh.build(directions);

    Spectrum scratch(spectrumSize);

    mVertexFilters.resize(static_cast<size_t>(numHRIRs) * 2 * kHRIRSize);
    for (auto i = 0; i < numHRIRs; ++i)
    {
        for (auto ear = 0; ear < 2; ++ear)
        {
            const auto& spectrum = spectra[2 * i + ear];
            calcAverageFilter(spectrum, spectrum, scratch, &mVertexFilters[(2 * i + ear) * kHRIRSize]);
        }
    }

    auto numFaces = mMesh.numFaces();
    mFaceEdges.resize(3 * numFaces);
    mEdgeFilters.reserve(static_cast<size_t>(numFaces) * 3 * kHRIRSize);

    std::unordered_map<uint64_t, int> edgeIndices;
    for (auto f = 0; f < numFaces; ++f)
    {
        const auto* vertices = mMesh.faceVertices(f);
        for (auto i = 0; i < 3; ++i)
        {
            auto a = vertices[(i + 1) % 3];
            auto b = vertices[(i + 2) % 3];

            auto entry = edgeIndices.emplace(edgeKey(a, b), static_cast<int>(edgeIndices.size()));
            if (entry.second)
            {
                auto offset = mEdgeFilters.size();
                mEdgeFilters.resize(offset + 2 * kHRIRSize);
                for (auto ear = 0; ear < 2; ++ear)
                {
                    calcAverageFilter(spectra[2 * a + ear], spectra[2 * b + ear], scratch, &mEdgeFilters[offset + ear * kHRIRSize]);
                }
            }

            mFaceEdges[3 * f + i] = entry.first->second;
        }
    }

    calcSpeakerLevel(samplingRate);
}

void SpectralHRTF::sample(const IPLVector3& direction,
                          HRIR& hrir) const
{
    memset(hrir.left, 0, sizeof(hrir.left));
    memset(hrir.right, 0, sizeof(hrir.right));
    hrir.delayLeft = 0.0f;
    hrir.delayRight = 0.0f;

    if (mDelays.empty())
        return;

    auto weights = mMesh.lookup(direction);

    for (auto i = 0; i < weights.numWeights; ++i)
    {
        hrir.delayLeft += weights.weights[i] * mDelays[2 * weights.indices[i]];
        hrir.delayRight += weights.weights[i] * mDelays[2 * weights.indices[i] + 1];
    }

    // Quadratic interpolation over the triangle needs at most three filters: in the corner sub-triangle nearest a
    // vertex (weight >= 0.5), that vertex and the midpoints of its two edges; in the central sub-triangle, the three
    // edge midpoints.
    const float* filters[3] = {};
    float filterWeights[3] = {};
    auto numFilters = 0;

    if (weights.numWeights == 3 && weights.face >= 0)
    {
        const int* edges = &mFaceEdges[3 * weights.face];

        auto corner = -1;
        for (auto i = 0; i < 3 && corner < 0; ++i)
        {
            if (weights.weights[i] >= 0.5f)
                corner = i;
        }

        if (corner >= 0)
        {
            auto j = (corner + 1) % 3;
            auto k = (corner + 2) % 3;

            filters[0] = &mVertexFilters[2 * weights.indices[corner] * kHRIRSize];
            filterWeights[0] = 2.0f * weights.weights[corner] - 1.0f;
            filters[1] = &mEdgeFilters[2 * edges[j] * kHRIRSize];
            filterWeights[1] = 2.0f * weights.weights[k];
            filters[2] = &mEdgeFilters[2 * edges[k] * kHRIRSize];
            filterWeights[2] = 2.0f * weights.weights[j];
        }
        else
        {
            for (auto i = 0; i < 3; ++i)
            {
                filters[i] = &mEdgeFilters[2 * edges[i] * kHRIRSize];
                filterWeights[i] = 1.0f - 2.0f * weights.weights[i];
            }
        }

        numFilters = 3;
    }
    else
    {
        for (auto i = 0; i < weights.numWeights; ++i)
        {
            filters[i] = &mVertexFilters[2 * weights.indices[i] * kHRIRSize];
            filterWeights[i] = weights.weights[i];
        }

        numFilters = weights.numWeights;
    }

    for (auto f = 0; f < numFilters; ++f)
    {
        const float* left = filters[f];
        const float* right = filters[f] + kHRIRSize;
        auto weight = filterWeights[f];

        for (auto i = 0; i < kHRIRSize; ++i)
        {
            hrir.left[i] += weight * left[i];
            hrir.right[i] += weight * right[i];
        }
    }
}

void SpectralHRTF::calcSpeakerLevel(int samplingRate)
{
    // ITU-R BS.1770 K-weighting (the 48 kHz design), as a power gain at a frequency.
    auto kWeighting = [](double frequency)
    {
        auto biquad = [frequency](double b0, double b1, double b2, double a1, double a2)
        {
            auto z = std::polar(1.0, -2.0 * kPi * frequency / 48000.0);
            return std::norm((b0 + b1 * z + b2 * z * z) / (1.0 + a1 * z + a2 * z * z));
        };

        return biquad(1.53512485958697, -2.69169618940638, 1.19839281085285, -1.69065929318241, 0.73248077421585) *
               biquad(1.0, -2.0, 1.0, -1.99004745483398, 0.99007225036621);
    };

    // Pink noise has equal energy per octave: equal weights on a logarithmic frequency grid.
    std::vector<double> frequencies;
    std::vector<double> frequencyWeights;
    auto maxFrequency = std::min(20000.0, 0.45 * samplingRate);
    for (auto frequency = 20.0; frequency <= maxFrequency; frequency *= pow(2.0, 1.0 / 12.0))
    {
        frequencies.push_back(frequency);
        frequencyWeights.push_back(kWeighting(frequency));
    }

    auto totalWeight = 0.0;
    for (auto weight : frequencyWeights)
        totalWeight += weight;

    std::vector<std::complex<double>> basis(frequencies.size() * kHRIRSize);
    for (auto j = 0u; j < frequencies.size(); ++j)
    {
        for (auto i = 0; i < kHRIRSize; ++i)
            basis[j * kHRIRSize + i] = std::polar(1.0, -2.0 * kPi * frequencies[j] * i / samplingRate);
    }

    // Equal-area (Fibonacci) directions.
    const int kNumDirections = 1024;

    HRIR hrir;
    auto energy = 0.0;
    for (auto d = 0; d < kNumDirections; ++d)
    {
        auto y = 1.0 - 2.0 * (d + 0.5) / kNumDirections;
        auto r = sqrt(1.0 - y * y);
        auto phi = d * 2.399963229728653;
        sample({static_cast<float>(r * sin(phi)), static_cast<float>(y), static_cast<float>(r * cos(phi))}, hrir);

        for (const float* filter : {hrir.left, hrir.right})
        {
            for (auto j = 0u; j < frequencies.size(); ++j)
            {
                std::complex<double> response = 0.0;
                for (auto i = 0; i < kHRIRSize; ++i)
                    response += static_cast<double>(filter[i]) * basis[j * kHRIRSize + i];

                energy += std::norm(response) * frequencyWeights[j];
            }
        }
    }

    energy /= totalWeight * kNumDirections;

    mSpeakerLevel = (energy > 0.0) ? static_cast<float>(sqrt(energy)) : 1.0f;
}

}
