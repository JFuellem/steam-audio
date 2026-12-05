Spatializer
~~~~~~~~~~~

Provides options for controlling how an event is spatialized.

.. image:: media/spatializer.png

HRTF Interpolation
    Controls how HRTFs are interpolated when the source moves relative to the listener.

    -  *Nearest*: Uses the HRTF from the direction nearest to the direction of the source for which HRTF data is available. The fastest option, but can result in audible artifacts for certain kinds of audio clips, such as white noise or engine sounds.

    -  *Bilinear*: Uses an HRTF generated after interpolating from four directions nearest to the direction of the source, for which HRTF data is available. This may result in smoother audio for some kinds of sources when the listener looks around, but has higher CPU usage (up to 2x).

    -  *Spectral* (default): Splits each measured HRTF into a per-ear delay and a minimum-phase filter, and interpolates them separately: the delays linearly, and the filters over a triangulation of the measured directions, using filters rebuilt from averaged log spectra at the triangles' edge midpoints. This avoids the comb filtering of blending filters whose delays differ, and changes crossfade over 128 samples. Always uses the default HRTF (CIPIC subject 124), ignoring any custom HRTF set by the game.

    In speaker output, sources are panned instead (see *Output Modes* below), and this setting has no effect.

Distance Attenuation
    Specifies how distance attenuation is calculated and applied to the event.

    -   *Off*. Distance attenuation is not applied.

    -   *Physics-Based*. A physics-based distance attenuation model is used. This is an inverse distance falloff (1 / max(distance, 1 m)). The curves and min/max distances on the Steam Audio Spatializer are ignored.

    -   *Curve-Driven*. Distance attenuation is controlled by the rolloff type on the Steam Audio Spatializer (Linear, Inverse, Inverse Tapered, etc.). These match FMOD's built-in spatializer curves. The fourth curve is Inverse Tapered, or Inverse Squared on older Studio that still uses that name; the stored value is the same. Min/max come from the event unless **Override** is on.

    Distance is measured from the source to FMOD's listener attenuation position. If Unity's Studio Listener has an **Attenuation Object**, that object's position is used for volume. If it is left empty, distance falls back to the listener, matching FMOD's built-in spatializer. HRTF direction always uses the listener.

Override
    Off (default) uses the event's min/max distance (including Unity Override Attenuation). On uses the min/max fader on this effect.

Min & Max Distances
    Only applied when **Override** is on. When override is off, this fader follows the event's min/max distance.

Air Absorption
    Specifies how frequency-dependent distance-based air absorption is calculated and applied to the event.

    -   *Off*. Air absorption is not applied.

    -   *Simulation-Defined*. Uses a physics-based air absorption model. This is an exponential falloff, with higher frequencies falling off faster with distance than lower frequencies. Uses the same source-to-attenuation-object distance as **Distance Attenuation**.

    -   *User-Defined*. Uses the values specified in the **Air Absorption Low**, **Air Absorption Mid**, and **Air Absorption High** dials as the EQ values. The air absorption value will not automatically change with distance to the source. You are expected to control the **Air Absorption Low**, **Air Absorption Mid**, and **Air Absorption High** dials using a parameter to achieve this effect.

Air Absorption Low
    The low frequency (up to 800 Hz) EQ value for air absorption. Only used if **Air Absorption** is set to **User-Defined**. 0% = low frequencies are completely attenuated, 100% = low frequencies are not attenuated at all.

Air Absorption Mid
    The middle frequency (800 Hz - 8 kHz) EQ value for air absorption. Only used if **Air Absorption** is set to **User-Defined**. 0% = middle frequencies are completely attenuated, 100% = middle frequencies are not attenuated at all.

Air Absorption High
    The high frequency (8 kHz and above) EQ value for air absorption. Only used if **Air Absorption** is set to **User-Defined**. 0% = high frequencies are completely attenuated, 100% = high frequencies are not attenuated at all.

Directivity
    Specifies how attenuation based on the source's directivity pattern and orientation is calculated and applied to the event.

    -   *Off*. Directivity is not applied.

    -   *Simulation-Defined*. Uses a dipole directivity model. You can control the dipole shape using the **Weight** and **Power** dials.

    -   *User-Defined*. Uses the value specified in the **Directivity Value** dial. This value will *not* automatically change as the source rotates. You are expected to control the **Directivity Value** dial using a parameter to achieve this effect.

Directivity Value
    The directivity attenuation value. Only used if **Directivity** is set to **User-Defined**. 0% = sound is completely attenuated, 100% = sound is not attenuated at all.

Weight
    Blends between monopole (omnidirectional) and dipole directivity patterns. 0 = pure monopole (sound is emitted in all directions with equal intensity), 100% = pure dipole (sound is focused to the front and back of the source). At 50%, the source has a cardioid directivity, with most of the sound emitted to the front of the source. Only used if **Directivity** is set to **Simulation-Defined**.

Power
    Controls how focused the dipole directivity is. Higher values result in sharper directivity patterns. Only used if **Directivity** is set to **Simulation-Defined**.

Occlusion
    Specifies how occlusion is simulated and applied to the event.

    -   *Off*. Occlusion is not applied.

    -   *Simulation-Defined*. Occlusion is applied. The occlusion value must be supplied by the game engine via the ``IPL_SPATIALIZE_SIMULATION_OUTPUTS_HANDLE`` DSP parameter.

    -   *User-Defined*. Uses the **Occlusion Value** dial to control occlusion. The occlusion value will *not* automatically change based on surrounding geometry. You are expected to control the **Occlusion Value** dial using a parameter to achieve this effect. This option is intended for integrating your own occlusion model with Steam Audio.

Occlusion Value
    The occlusion attenuation value. Only used if **Occlusion** is set to **User-Defined**. 0% = sound is completely attenuated, 100% = sound is not attenuated at all.

Transmission
    Specifies how transmission is simulated and applied to the event.

    -   *Off*. Transmission is not applied.

    -   *Simulation-Defined*. Transmission is applied. The transmission filter EQ values must be supplied by the game engine via the ``IPL_SPATIALIZE_SIMULATION_OUTPUTS_HANDLE`` DSP parameter.

    -   *User-Defined*. Uses the **Transmission Low**, **Transmission Mid**, and **Transmission High** dials to control transmission. The transmission values will *not* automatically change based on surrounding geometry. You are expected to control the dials using a parameter to achieve this effect. This option is intended for integrating your own occlusion and transmission model with Steam Audio.

Transmission Type
    Specifies how the transmission filter is applied.

    -  *Frequency Independent*. Transmission is modeled as a single attenuation factor.

    -  *Frequency Dependent*. Transmission is modeled as a 3-band EQ.

Transmission Low
    The low frequency (up to 800 Hz) EQ value for transmission. Only used if **Transmission** is set to **User-Defined**. 0% = low frequencies are completely attenuated, 100% = low frequencies are not attenuated at all.

Transmission Mid
    The middle frequency (800 Hz to 8 kHz) EQ value for transmission. Only used if **Transmission** is set to **User-Defined**. 0% = middle frequencies are completely attenuated, 100% = middle frequencies are not attenuated at all.

Transmission High
    The high frequency (8 kHz and above) EQ value for transmission. Only used if **Transmission** is set to **User-Defined**. 0% = high frequencies are completely attenuated, 100% = high frequencies are not attenuated at all.

Direct Mix Level
    The contribution of the direct sound path to the overall mix for this event. Lower values reduce the contribution more.

Reflections
    If enabled, reflections reaching the listener from the source will be applied to the event. The reflections data must be specified via the ``IPL_SPATIALIZE_SIMULATION_OUTPUTS_HANDLE`` DSP parameter.

Apply HRTF To Reflections
    If checked, applies HRTF-based 3D audio rendering to reflections. Results in an improvement in spatialization quality when using convolution or hybrid reverb, at the cost of slightly increased CPU usage. Default: off.

Reflections Mix Level
    The contribution of reflections to the overall mix for this event. Lower values reduce the contribution more.

Pathing
    If checked, shortest paths taken by sound as it propagates from the source to the listener will be simulated, and appropriate spatialization will be applied to the event for these indirect paths. The pathing data must be specified via the ``IPL_SPATIALIZE_SIMULATION_OUTPUTS_HANDLE`` DSP parameter.

Apply HRTF To Pathing
    If checked, applies HRTF-based 3D audio rendering to pathing. Results in an improvement in spatialization quality, at the cost of slightly increased CPU usage. Default: off.

Pathing Mix Level
    The contribution of pathing to the overall mix for this event. Lower values reduce the contribution more.

LFE Level
    Level of the event's LFE channel, when its input is 5.1, 7.1 or 7.1.4 (channel 3). The LFE channel is never spatialized, and is left out of what the direct sound, reflections and pathing spatialize. It plays on the LFE speaker; with speakers but no LFE speaker, evenly on all speakers; binaurally, in both ears. It keeps its weight among the input's channels (which are averaged before spatialization), and follows the direct sound's distance attenuation, filtering and **Direct Mix Level**. -80 dB mutes it. Default: 0 dB.

LFE Send
    Also sends the spatialized direct sound (after distance attenuation, air absorption, occlusion and transmission) to the LFE speaker, at this level relative to the other speakers. Only used when rendering to speakers with an LFE speaker (5.1, 7.1 and 7.1.4). The send is full-band, like FMOD's own LFE: low-pass it in bass management. Default: -80 dB (off).

Output Modes
------------

FMOD cannot tell headphones from stereo speakers, so the game chooses how Steam Audio effects render, with ``iplFMODSetOutputMode`` (in Unity, **Output Mode** in the Steam Audio Settings, when the audio engine is FMOD Studio):

-  *Auto* (default): binaural if an effect's **Output Format** is stereo, otherwise panned to speakers.
-  *Headphones*: always binaural stereo.
-  *Speakers*: always panned to speakers.

``iplFMODSetSpeakerLayout`` (in Unity, **Speaker Layout**) sets the layout to pan to: each effect's **Output Format** by default, or mono, stereo, quad, 5.0, 5.1, 7.1 or 7.1.4. Set 7.1.4 explicitly when using FMOD Studio's 7.1.4 setup, whose mixer runs in 7.1.

Both can change while sounds play; each spatializer crossfades its direct sound to the new format over 1024 samples. Speakers are panned between neighboring speakers of each ring, crossfading to the height speakers by elevation, and play as loud as binaural rendering on average over directions (about +2.9 dB over energy-preserving panning). Stereo speakers are treated as left and right (+-90 degrees), so sounds ahead and behind stay centered. **Disable HRTF Globally** still forces speakers.

The direct sound is panned to ITU-R BS.775 and Dolby 7.1.4 angles. Reflections, pathing and reverb are decoded by Steam Audio: to its own quad, 5.1 and 7.1 layouts (fronts at +-45 degrees, surrounds and backs at +-135, 7.1 sides at +-90), reordered to FMOD's channel order, and to the angles above for 5.0 and 7.1.4. Nothing but the LFE channel and the **LFE Send** reaches the LFE speaker.

