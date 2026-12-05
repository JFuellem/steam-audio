//
// Copyright 2017-2023 Valve Corporation.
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

#include "steamaudio_fmod.h"

#include <algorithm>
#include <exception>

#if defined(IPL_OS_MACOSX)
#include <mach-o/dyld.h>
#elif defined(IPL_OS_LINUX)
#include <unistd.h>
#endif

#if defined(IPL_OS_IOS) || defined(IPL_OS_WASM)
#define STEAMAUDIO_SKIP_API_FUNCTIONS
#endif
#include <phonon_interfaces.h>


namespace SteamAudioFMOD {

// --------------------------------------------------------------------------------------------------------------------
// Global State
// --------------------------------------------------------------------------------------------------------------------

IPLContext gContext = nullptr;
IPLHRTF gHRTF[2] = { nullptr, nullptr };
IPLSimulationSettings gSimulationSettings;
IPLSource gReverbSource[2] = { nullptr, nullptr };
IPLReflectionMixer gReflectionMixer[2] = { nullptr, nullptr };

std::atomic<bool> gNewHRTFWritten{ false };
std::atomic<bool> gIsSimulationSettingsValid{ false };
std::atomic<bool> gNewReverbSourceWritten{ false };
std::atomic<bool> gNewReflectionMixerWritten{ false };
std::atomic<bool> gHRTFDisabled{ false };
std::atomic<IPLFMODOutputMode> gOutputMode{ IPL_FMODOUTPUTMODE_AUTO };
std::atomic<IPLFMODSpeakerLayout> gSpeakerLayout{ IPL_FMODSPEAKERLAYOUT_FROMOUTPUTFORMAT };

std::shared_ptr<SourceManager> gSourceManager;


// --------------------------------------------------------------------------------------------------------------------
// Helper Functions
// --------------------------------------------------------------------------------------------------------------------

// Speaker directions in Steam Audio's coordinate system, in FMOD's channel order, for the layouts Steam Audio has no
// built-in type for. LFE speakers are at the origin.
IPLVector3 gSurround50Speakers[] = {
    {-0.5f, 0.0f, -0.866025f}, {0.5f, 0.0f, -0.866025f}, {0.0f, 0.0f, -1.0f},
    {-0.939693f, 0.0f, 0.342020f}, {0.939693f, 0.0f, 0.342020f},
};

IPLVector3 gSurround714Speakers[] = {
    {-0.5f, 0.0f, -0.866025f}, {0.5f, 0.0f, -0.866025f}, {0.0f, 0.0f, -1.0f}, {0.0f, 0.0f, 0.0f},
    {-1.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, {-0.5f, 0.0f, 0.866025f}, {0.5f, 0.0f, 0.866025f},
    {-0.5f, 0.707107f, -0.5f}, {0.5f, 0.707107f, -0.5f}, {-0.5f, 0.707107f, 0.5f}, {0.5f, 0.707107f, 0.5f},
};

IPLSpeakerLayout speakerLayoutForNumChannels(int numChannels)
{
    IPLSpeakerLayout speakerLayout;
    speakerLayout.numSpeakers = numChannels;
    speakerLayout.speakers = nullptr;

    if (numChannels == 1)
        speakerLayout.type = IPL_SPEAKERLAYOUTTYPE_MONO;
    else if (numChannels == 2)
        speakerLayout.type = IPL_SPEAKERLAYOUTTYPE_STEREO;
    else if (numChannels == 4)
        speakerLayout.type = IPL_SPEAKERLAYOUTTYPE_QUADRAPHONIC;
    else if (numChannels == 6)
        speakerLayout.type = IPL_SPEAKERLAYOUTTYPE_SURROUND_5_1;
    else if (numChannels == 8)
        speakerLayout.type = IPL_SPEAKERLAYOUTTYPE_SURROUND_7_1;
    else
        speakerLayout.type = IPL_SPEAKERLAYOUTTYPE_CUSTOM;

    if (numChannels == 5)
        speakerLayout.speakers = gSurround50Speakers;
    else if (numChannels == 12)
        speakerLayout.speakers = gSurround714Speakers;

    return speakerLayout;
}

bool isSameSpeakerLayout(const IPLSpeakerLayout& a,
                         const IPLSpeakerLayout& b)
{
    return (a.type == b.type && a.numSpeakers == b.numSpeakers);
}

void reorderSpeakerChannelsForFMOD(IPLAudioBuffer& buffer)
{
    // Steam Audio's built-in 7.1 layout is FL FR C LFE BL BR SL SR; FMOD's is FL FR C LFE SL SR BL BR.
    if (buffer.numChannels != 8)
        return;

    for (auto i = 4; i < 6; ++i)
    {
        std::swap_ranges(buffer.data[i], buffer.data[i] + buffer.numSamples, buffer.data[i + 2]);
    }
}

int lfeChannelForSpeakerMode(FMOD_SPEAKERMODE speakerMode,
                             int numChannels)
{
    switch (speakerMode)
    {
    case FMOD_SPEAKERMODE_5POINT1:
    case FMOD_SPEAKERMODE_7POINT1:
    case FMOD_SPEAKERMODE_7POINT1POINT4:
        return (numChannels > 3) ? 3 : -1;
    default:
        return -1;
    }
}

int lfeChannelForNumChannels(int numChannels)
{
    return (numChannels == 6 || numChannels == 8 || numChannels == 12) ? 3 : -1;
}

void downmixWithoutChannel(const IPLAudioBuffer& in,
                           int excludedChannel,
                           IPLAudioBuffer& out)
{
    if (excludedChannel < 0 || excludedChannel >= in.numChannels || in.numChannels < 2)
    {
        iplAudioBufferDownmix(gContext, const_cast<IPLAudioBuffer*>(&in), &out);
        return;
    }

    auto mono = out.data[0];
    auto numSamples = std::min(in.numSamples, out.numSamples);
    memset(mono, 0, numSamples * sizeof(float));

    for (auto i = 0; i < in.numChannels; ++i)
    {
        if (i == excludedChannel)
            continue;

        for (auto j = 0; j < numSamples; ++j)
        {
            mono[j] += in.data[i][j];
        }
    }

    auto scale = 1.0f / (in.numChannels - 1);
    for (auto j = 0; j < numSamples; ++j)
    {
        mono[j] *= scale;
    }
}

int orderForNumChannels(int numChannels)
{
    return static_cast<int>(sqrtf(static_cast<float>(numChannels))) - 1;
}

int numChannelsForOrder(int order)
{
    return (order + 1) * (order + 1);
}

int numSamplesForDuration(float duration,
                          int samplingRate)
{
    return static_cast<int>(ceilf(duration * samplingRate));
}

IPLVector3 convertVector(float x,
                         float y,
                         float z)
{
    return IPLVector3{ x, y, -z };
}

IPLVector3 unitVector(IPLVector3 v)
{
    auto length = sqrtf(v.x * v.x + v.y * v.y + v.z * v.z);
    if (length < 1e-2f)
        length = 1e-2f;

    return IPLVector3{v.x / length, v.y / length, v.z / length};
}

float dot(const IPLVector3& a,
          const IPLVector3& b)
{
    return (a.x * b.x + a.y * b.y + a.z * b.z);
}

IPLVector3 cross(const IPLVector3& a,
                 const IPLVector3& b)
{
    IPLVector3 c;
    c.x = a.y * b.z - a.z * b.y;
    c.y = a.z * b.x - a.x * b.z;
    c.z = a.x * b.y - a.y * b.x;
    return c;
}

float distance(const IPLVector3& a,
               const IPLVector3& b)
{
    auto d = IPLVector3{a.x - b.x, a.y - b.y, a.z - b.z};
    return sqrtf(dot(d, d));
}

void applyVolumeRamp(float startVolume,
                     float endVolume,
                     int numSamples,
                     float* buffer)
{
    for (auto i = 0; i < numSamples; ++i)
    {
        auto fraction = static_cast<float>(i) / static_cast<float>(numSamples);
        auto volume = fraction * endVolume + (1.0f - fraction) * startVolume;

        buffer[i] *= volume;
    }
}

IPLCoordinateSpace3 calcCoordinates(const FMOD_3D_ATTRIBUTES& attributes)
{
    IPLCoordinateSpace3 coordinates;
    coordinates.ahead = convertVector(attributes.forward.x, attributes.forward.y, attributes.forward.z);
    coordinates.up = convertVector(attributes.up.x, attributes.up.y, attributes.up.z);
    coordinates.right = unitVector(cross(coordinates.ahead, coordinates.up));
    coordinates.origin = convertVector(attributes.position.x, attributes.position.y, attributes.position.z);
    return coordinates;
}

IPLCoordinateSpace3 calcListenerCoordinates(FMOD_DSP_STATE* state)
{
    auto numListeners = 1;
    FMOD_3D_ATTRIBUTES listenerAttributes;
    state->functions->getlistenerattributes(state, &numListeners, &listenerAttributes);

    return calcCoordinates(listenerAttributes);
}

float calcAttenuationDistance(const FMOD_DSP_PARAMETER_3DATTRIBUTES& sourceAttributes,
                              const IPLVector3& listenerOrigin)
{
    const auto& relative = sourceAttributes.relative.position;
    auto relativeDistance = sqrtf(relative.x * relative.x + relative.y * relative.y + relative.z * relative.z);

    auto sourceOrigin = convertVector(sourceAttributes.absolute.position.x,
                                      sourceAttributes.absolute.position.y,
                                      sourceAttributes.absolute.position.z);
    auto listenerDistance = distance(sourceOrigin, listenerOrigin);

    // Studio always fills relative. Core API users may only set absolute; if relative
    // is zero while the source is not at the listener, use the listener distance.
    constexpr float kUnsetEpsilon = 1.0e-6f;
    if (relativeDistance <= kUnsetEpsilon && listenerDistance > kUnsetEpsilon)
        return listenerDistance;

    return relativeDistance;
}

bool isRunningInEditor()
{
#if defined(IPL_OS_WINDOWS)
    wchar_t moduleFileName[MAX_PATH] = {0};
    GetModuleFileName(nullptr, moduleFileName, MAX_PATH);
    // Match versioned installs too (e.g. "FMOD Studio 2.02.27.exe").
    return (wcsstr(moduleFileName, L"FMOD Studio") != nullptr);
#elif defined(IPL_OS_MACOSX)
    char moduleFileName[1024] = {0};
    uint32_t bufferSize = 1024;
    _NSGetExecutablePath(moduleFileName, &bufferSize);
    // Match versioned app bundles too (e.g. "FMOD Studio 2.02.27.app").
    return (strstr(moduleFileName, "FMOD Studio") != nullptr);
#elif defined(IPL_OS_LINUX)
    char moduleFileName[1024] = {0};
    readlink("/proc/self/exe", moduleFileName, 1024);

    auto baseName = strrchr(moduleFileName, '/');
    if (!baseName)
        return false;

    baseName++;

    return (strstr(baseName, "fmodstudio") != nullptr);
#else
    return false;
#endif
}

void initContextAndDefaultHRTF(IPLAudioSettings audioSettings)
{
    try
    {
        IPLContextSettings contextSettings{};
        contextSettings.version = STEAMAUDIO_VERSION;
        contextSettings.simdLevel = IPL_SIMDLEVEL_AVX2;

        IPLContext context = nullptr;
        IPL_API(iplContextCreate(&contextSettings, &context));

        IPLHRTFSettings hrtfSettings{};
        hrtfSettings.type = IPL_HRTFTYPE_DEFAULT;
        hrtfSettings.volume = 1.0f;

        IPLHRTF hrtf = nullptr;
        iplHRTFCreate(context, &audioSettings, &hrtfSettings, &hrtf);

        iplFMODInitialize(context);
        iplFMODSetHRTF(hrtf);

        iplHRTFRelease(&hrtf);
        iplContextRelease(&context);
    }
    catch (const std::exception&)
    {
        // Failed dlopen of libphonon (often unsigned on macOS) must not abort FMOD Studio.
    }
}

namespace {

int numChannelsForSpeakerMode(FMOD_SPEAKERMODE speakerMode)
{
    switch (speakerMode)
    {
    case FMOD_SPEAKERMODE_MONO:
        return 1;
    case FMOD_SPEAKERMODE_STEREO:
        return 2;
    case FMOD_SPEAKERMODE_QUAD:
        return 4;
    case FMOD_SPEAKERMODE_SURROUND:
        return 5;
    case FMOD_SPEAKERMODE_5POINT1:
        return 6;
    case FMOD_SPEAKERMODE_7POINT1:
        return 8;
    case FMOD_SPEAKERMODE_7POINT1POINT4:
        return 12;
    default:
        return 0;
    }
}

int numChannelsForSpeakerLayout(IPLFMODSpeakerLayout speakerLayout)
{
    switch (speakerLayout)
    {
    case IPL_FMODSPEAKERLAYOUT_MONO:
        return 1;
    case IPL_FMODSPEAKERLAYOUT_STEREO:
        return 2;
    case IPL_FMODSPEAKERLAYOUT_QUADRAPHONIC:
        return 4;
    case IPL_FMODSPEAKERLAYOUT_SURROUND_5_0:
        return 5;
    case IPL_FMODSPEAKERLAYOUT_SURROUND_5_1:
        return 6;
    case IPL_FMODSPEAKERLAYOUT_SURROUND_7_1:
        return 8;
    case IPL_FMODSPEAKERLAYOUT_SURROUND_7_1_4:
        return 12;
    default:
        return 0;
    }
}

}

bool getOutputFormat(const FMOD_DSP_BUFFER_ARRAY* inBuffers,
                     FMOD_DSP_STATE* state,
                     ParameterSpeakerFormatType outputFormat,
                     OutputFormat& format)
{
    if (!inBuffers || !state || !state->functions)
        return false;

    // platforms speaker mode
    FMOD_SPEAKERMODE mixerMode = {};
    // final speaker mode
    FMOD_SPEAKERMODE outputMode = {};
    state->functions->getspeakermode(state, &mixerMode, &outputMode);

    FMOD_SPEAKERMODE speakerMode = {};
    switch (outputFormat)
    {
    case PARAMETER_FROM_MIXER:
        speakerMode = mixerMode;
        break;
    case PARAMETER_FROM_FINAL_OUTPUT:
        speakerMode = outputMode;
        break;
    case PARAMETER_FROM_INPUT:
        speakerMode = inBuffers->speakermode;
        break;
    default:
        return false;
    }

    auto numChannels = numChannelsForSpeakerMode(speakerMode);
    if (numChannels == 0)
        return false;

    auto mode = gOutputMode.load();
    auto binaural = (mode == IPL_FMODOUTPUTMODE_HEADPHONES) || (mode == IPL_FMODOUTPUTMODE_AUTO && numChannels == 2);
    if (gHRTFDisabled)
        binaural = false;

    if (binaural)
    {
        numChannels = 2;
    }
    else
    {
        auto layoutNumChannels = numChannelsForSpeakerLayout(gSpeakerLayout.load());
        if (layoutNumChannels > 0)
            numChannels = layoutNumChannels;
    }

    format.binaural = binaural;
    format.numChannels = numChannels;
    return true;
}

void setFmodOutBufferFormat(FMOD_DSP_BUFFER_ARRAY* outBuffers,
                            int numChannels)
{
    FMOD_CHANNELMASK channelMask = 0;
    FMOD_SPEAKERMODE speakerMode = FMOD_SPEAKERMODE_DEFAULT;

    switch (numChannels)
    {
    case 1:
        channelMask = FMOD_CHANNELMASK_MONO;
        speakerMode = FMOD_SPEAKERMODE_MONO;
        break;
    case 2:
        channelMask = FMOD_CHANNELMASK_STEREO;
        speakerMode = FMOD_SPEAKERMODE_STEREO;
        break;
    case 4:
        channelMask = FMOD_CHANNELMASK_QUAD;
        speakerMode = FMOD_SPEAKERMODE_QUAD;
        break;
    case 5:
        channelMask = FMOD_CHANNELMASK_SURROUND;
        speakerMode = FMOD_SPEAKERMODE_SURROUND;
        break;
    case 6:
        channelMask = FMOD_CHANNELMASK_5POINT1;
        speakerMode = FMOD_SPEAKERMODE_5POINT1;
        break;
    case 8:
        channelMask = FMOD_CHANNELMASK_7POINT1;
        speakerMode = FMOD_SPEAKERMODE_7POINT1;
        break;
    case 12:
        // FMOD has no channel mask for 7.1.4; the speaker mode implies the channel order.
        speakerMode = FMOD_SPEAKERMODE_7POINT1POINT4;
        break;
    }

    for (auto i = 0; i < outBuffers->numbuffers; i++)
    {
        outBuffers->buffernumchannels[i] = numChannels;
        outBuffers->bufferchannelmask[i] = channelMask;
    }

    outBuffers->speakermode = speakerMode;
}

bool initFmodOutBufferFormat(const FMOD_DSP_BUFFER_ARRAY* inBuffers, 
                             FMOD_DSP_BUFFER_ARRAY* outBuffers,
                             FMOD_DSP_STATE* state,
                             ParameterSpeakerFormatType outputFormat,
                             OutputFormat* format /* = nullptr */)
{
    if (!outBuffers)
        return false;

    OutputFormat resolvedFormat{};
    if (!getOutputFormat(inBuffers, state, outputFormat, resolvedFormat))
        return false;

    setFmodOutBufferFormat(outBuffers, resolvedFormat.numChannels);

    if (format)
        *format = resolvedFormat;

    return true;
}


// --------------------------------------------------------------------------------------------------------------------
// SourceManager
// --------------------------------------------------------------------------------------------------------------------

SourceManager::SourceManager()
: mNextHandle(0)
{}

SourceManager::~SourceManager()
{
    {
        std::lock_guard<std::mutex> lock(mSourceMutex);
        for (auto& it : mSources)
        {
            iplSourceRelease(&mSources[it.first]);
        }
    }
}

int32_t SourceManager::addSource(IPLSource source)
{
    // Retain a reference to this source.
    auto sourceRetained = iplSourceRetain(source);

    auto handle = -1;

    // First, figure out the handle we want to use.
    {
        std::lock_guard<std::mutex> lock(mHandleMutex);

        if (mFreeHandles.empty())
        {
            // No free handles, use the next-available unused handle.
            handle = mNextHandle++;
        }
        else
        {
            // Use one of the free handles.
            handle = mFreeHandles.top();
            mFreeHandles.pop();
        }
    }

    assert(handle >= 0);

    // Now store the mapping from the handle to this source.
    {
        std::lock_guard<std::mutex> lock(mSourceMutex);

        assert(mSources.find(handle) == mSources.end());

        mSources[handle] = sourceRetained;
    }

    return handle;
}

void SourceManager::removeSource(int32_t handle)
{
    // Remove the source from the handle-to-source map.
    {
        std::lock_guard<std::mutex> lock(mSourceMutex);

        if (mSources.find(handle) != mSources.end())
        {
            iplSourceRelease(&mSources[handle]);
            mSources.erase(handle);
        }
    }

    // Mark the handle as free.
    {
        std::lock_guard<std::mutex> lock(mHandleMutex);

        mFreeHandles.push(handle);
    }
}

IPLSource SourceManager::getSource(int32_t handle)
{
    std::lock_guard<std::mutex> lock(mSourceMutex);

    if (mSources.find(handle) != mSources.end())
        return mSources[handle];
    else
        return nullptr;
}

extern FMOD_DSP_DESCRIPTION gSpatializeEffect;
extern FMOD_DSP_DESCRIPTION gMixerReturnEffect;
extern FMOD_DSP_DESCRIPTION gReverbEffect;

static FMOD_PLUGINLIST gPluginList[] =
{
    { FMOD_PLUGINTYPE_DSP, &gSpatializeEffect },
    { FMOD_PLUGINTYPE_DSP, &gMixerReturnEffect },
    { FMOD_PLUGINTYPE_DSP, &gReverbEffect },
    { FMOD_PLUGINTYPE_MAX, nullptr }
};

namespace SpatializeEffect { extern void initParamDescs(); }
namespace MixerReturnEffect { extern void initParamDescs(); }
namespace ReverbEffect { extern void initParamDescs(); }

}


// --------------------------------------------------------------------------------------------------------------------
// API Functions
// --------------------------------------------------------------------------------------------------------------------

using namespace SteamAudioFMOD;

FMOD_PLUGINLIST * F_CALL FMODGetPluginDescriptionList()
{
    SpatializeEffect::initParamDescs();
    MixerReturnEffect::initParamDescs();
    ReverbEffect::initParamDescs();
    return gPluginList;
}

FMOD_DSP_DESCRIPTION* F_CALL FMOD_SteamAudio_Spatialize_GetDSPDescription()
{
    SteamAudioFMOD::SpatializeEffect::initParamDescs();
    return &SteamAudioFMOD::gSpatializeEffect;
}

FMOD_DSP_DESCRIPTION* F_CALL FMOD_SteamAudio_MixerReturn_GetDSPDescription()
{
    SteamAudioFMOD::MixerReturnEffect::initParamDescs();
    return &SteamAudioFMOD::gMixerReturnEffect;
}

FMOD_DSP_DESCRIPTION* F_CALL FMOD_SteamAudio_Reverb_GetDSPDescription()
{
    SteamAudioFMOD::ReverbEffect::initParamDescs();
    return &SteamAudioFMOD::gReverbEffect;
}

void F_CALL iplFMODGetVersion(unsigned int* major,
                              unsigned int* minor,
                              unsigned int* patch)
{
    if (major)
        *major = STEAMAUDIO_FMOD_VERSION_MAJOR;
    if (minor)
        *minor = STEAMAUDIO_FMOD_VERSION_MINOR;
    if (patch)
        *patch = STEAMAUDIO_FMOD_VERSION_PATCH;
}

void F_CALL iplFMODInitialize(IPLContext context)
{
    assert(gContext == nullptr);

    gContext = iplContextRetain(context);

    gSourceManager = std::make_shared<SourceManager>();
}

void F_CALL iplFMODTerminate()
{
    gNewReflectionMixerWritten = false;
    iplReflectionMixerRelease(&gReflectionMixer[0]);
    iplReflectionMixerRelease(&gReflectionMixer[1]);

    gNewReverbSourceWritten = false;
    iplSourceRelease(&gReverbSource[0]);
    iplSourceRelease(&gReverbSource[1]);

    gIsSimulationSettingsValid = false;

    gNewHRTFWritten = false;
    iplHRTFRelease(&gHRTF[0]);
    iplHRTFRelease(&gHRTF[1]);

    iplContextRelease(&gContext);

    gSourceManager = nullptr;
}

void F_CALL iplFMODSetHRTF(IPLHRTF hrtf)
{
    if (hrtf == gHRTF[1])
        return;

    if (!gNewHRTFWritten)
    {
        iplHRTFRelease(&gHRTF[1]);
        gHRTF[1] = iplHRTFRetain(hrtf);

        gNewHRTFWritten = true;
    }
}

void F_CALL iplFMODSetSimulationSettings(IPLSimulationSettings simulationSettings)
{
    gSimulationSettings = simulationSettings;

    gIsSimulationSettingsValid = true;
}

void F_CALL iplFMODSetReverbSource(IPLSource reverbSource)
{
    if (reverbSource == gReverbSource[1])
        return;

    if (!gNewReverbSourceWritten)
    {
        iplSourceRelease(&gReverbSource[1]);
        gReverbSource[1] = iplSourceRetain(reverbSource);

        gNewReverbSourceWritten = true;
    }
}

IPLint32 F_CALL iplFMODAddSource(IPLSource source)
{
    if (!gSourceManager)
        return -1;

    return gSourceManager->addSource(source);
}

void F_CALL iplFMODRemoveSource(IPLint32 handle)
{
    if (!gSourceManager)
        return;

    gSourceManager->removeSource(handle);
}

void F_CALL iplFMODSetHRTFDisabled(bool disabled)
{
    gHRTFDisabled = disabled;
}

void F_CALL iplFMODSetOutputMode(IPLFMODOutputMode mode)
{
    gOutputMode = mode;
}

void F_CALL iplFMODSetSpeakerLayout(IPLFMODSpeakerLayout layout)
{
    gSpeakerLayout = layout;
}
