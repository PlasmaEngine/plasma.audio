# Setting up headphone mode

PlasmaAudio > Output > Headphone mode

On headphones, panning only tells the player whether a sound is to the left or to the right. Headphone mode renders
every spatialized voice with a head-related transfer function (HRTF): the sound reaches each ear with the delay, level
and colour a real head gives it, so the player can also hear whether it is in front, behind, above or below.

Headphone mode needs no setup. PlasmaAudio ships a built-in HRTF set (SADIE II, KEMAR dummy head), and the default mode
(Auto) turns it on when the operating system reports headphones. This page explains how the mode is chosen, how to give
players a setting for it, what it costs and how to check it in the editor.

## How it works

While the output renders for headphones:

- The output runs at two channels.
- Every voice of an event with **Spatialize** on plays through an HRTF node instead of miniaudio's panning. The node
  mixes the voice to mono, delays each ear by the interaural delay of its direction, and filters it with the blended
  responses of the three measured directions around it. Distance, cones, occlusion and Doppler work as before.
- 2D events (and the editor's auditions without a distance) are not affected.

Each voice renders at one of three tiers:

| Tier | What it does | Cost |
| --- | --- | --- |
| Full | The full HRTF: front, back and height can be heard. | About 8 µs per 10 ms of audio on a desktop CPU |
| Lite | The interaural delay and a head-shadow filter on the far ear: left and right only. | About 5 µs per 10 ms |
| Pan | Equal-power stereo panning. Used for events with a spread of 360°. | Negligible |

The most audible voices play at Full, up to the **Full voices** limit of the platform profile; the others play at Lite.
A voice keeps its tier for at least 250 ms, and tier changes crossfade, so voices do not click when they move up or
down the ranking.

A moving source changes its responses smoothly: a new direction crossfades from the old responses to the new ones over
2.7 ms, and the interaural delay follows at a limited rate. The node adds 2.7 ms of latency at 48 kHz.

> **Note:** Voices are mixed to mono before they are placed. Stereo ambiences should use a spread of 360° or stay 2D.

## Choosing the mode

The mode is the cvar `PlasmaAudio.HeadphoneMode`:

| Value | Mode | Behaviour |
| --- | --- | --- |
| -1 | Profile | The platform profile's mode (the default until the player picks one). |
| 0 | Auto | Headphones when the OS reports headphones or a headset for the output device, otherwise speakers. |
| 1 | Headphones | Always HRTF. |
| 2 | Speakers | Always miniaudio's panning over the speaker layout. |

The cvar is saved with the player's settings. Changing it fades the output out over `PlasmaAudio.SuspendFadeMs`,
re-initializes the output like a device change (every playing event carries on where it was) and fades back in.

### How Auto decides

- **Windows:** the endpoint's form factor. Headphones and Headset count as headphones; speakers, line outputs and
  displays do not. If Windows spatial sound (Windows Sonic or Dolby Atmos for Headphones) is turned on for the device,
  Auto picks Speakers so the sound is not spatialized twice. Auto decides again when the output moves to another device,
  for example when a headset is unplugged.
- **Android:** a connected wired, USB or Bluetooth headset counts as headphones.
- **Other platforms:** Auto picks Speakers.

What decided the mode is shown in the output description, for example
`WASAPI · Headset · 2 ch · 48000 Hz · 10.0 ms · Headphones (Auto: headset form factor), HRTF`. It appears on the
editor's **Audio Platforms** page and in the stat `PlasmaAudio/Output/Device`.

> **Note:** Some USB DACs report themselves as speakers and some Bluetooth speakers as headsets. Auto is only a
> default: give players the explicit choice as well.

## Setting the defaults per platform

1. Open **Project Settings > Plasma Audio > Audio Platforms**.
2. Pick the platform profile's tab.
3. Under **Headphones**, set:
   - **Mode**: how a game on this profile starts, until the player picks a mode.
   - **3D quality**: High (256-tap responses) or Low (128 taps).
   - **Full voices**: how many voices get the Full tier.
4. Watch **Est. cost**: the estimated device-thread time of the Full voices per 10 ms period, against a budget of
   1.5 ms. It turns amber at 60 % and red at 90 % of the budget.

New Android profiles start at Headphones, Low and 12 voices (standalone VR headsets have speakers by the ears); every
other profile starts at Auto, High and 32.

### Platform config properties

| Property | Default | Description |
| --- | --- | --- |
| HeadphoneMode | Auto | The mode while `PlasmaAudio.HeadphoneMode` is -1. |
| HrtfSet | (empty) | A `.plAudioHrtf` file to use instead of the built-in set. |
| HrtfQuality | High | High uses 256-tap responses, Low 128 taps. |
| HrtfMaxVoices | 32 | Voices rendered at the Full tier; the rest use Lite. |

## Giving players a setting

Settings screens set the cvars, directly or through the script functions of **PlasmaAudio**:

| Function | Description |
| --- | --- |
| `SetHeadphoneMode(Mode)` | 0 = Auto, 1 = Headphones, 2 = Speakers, -1 = back to the profile's mode. |
| `GetHeadphoneMode()` | The mode the player picked, or the profile's. |
| `IsHeadphoneOutput()` | Whether the output renders for headphones right now (Auto resolved). |
| `GetHeadphoneModeReason()` | Why, for example "Speakers (Auto: headset form factor, but the OS spatial sound is on)". Show it next to the setting. |
| `SetHrtfQuality(Quality)` / `GetHrtfQuality()` | 0 = Low, 1 = High. |
| `SetHrtfSet(File)` / `GetHrtfSet()` | A `.plAudioHrtf` file; empty uses the profile's set, else the built-in one. |

A typical audio tab offers **Headphone mode** (Auto, Headphones, Speakers), shows the reason under it, and offers
**3D audio quality** while `IsHeadphoneOutput()` is true.

## Checking it in the editor

- **Audition with headphones**: in **Preferences > Plasma Audio**, turn on **Audition With Headphones** to render the
  editor's engine process for headphones whatever the profile says.
- **Listening test**: set `PlasmaAudio.HrtfOrbitTest` to true in the console. Pink noise circles your head at 2 m,
  once every `PlasmaAudio.HrtfOrbitSeconds`, rising and falling by 30°. Switch `PlasmaAudio.HeadphoneMode` between 1 and
  2 while it plays to compare HRTF with panning.
- **Demo scene**: the `Samples/HrtfDemo` project in the package repository places seven sounds in front, behind,
  left, right, above, below and circling the listener. Each sound has a visible marker and a label with its tier.
  Press H while the game runs to switch between HRTF and panning. Its readme lists what to listen for.
- **Audio Profiler**: the **3D** column shows each voice's tier (Full, Lite or Pan; "-" for voices that are panned or
  2D). The status row's **HRTF** item shows the HRTF cost per 10 ms of audio and how many voices are at Full against
  the limit.

## Console variables

| Cvar | Default | Description |
| --- | --- | --- |
| `PlasmaAudio.HeadphoneMode` | -1 | See [Choosing the mode](#choosing-the-mode). Saved. |
| `PlasmaAudio.ProfileHeadphoneMode` | 0 | The profile's mode (0 Auto, 1 Headphones, 2 Speakers), used while `PlasmaAudio.HeadphoneMode` is -1. Set from the profile at startup and by the Audio Platforms page, so a change there applies to the editor at once. Not saved. |
| `PlasmaAudio.HrtfSet` | (empty) | A `.plAudioHrtf` file; empty = the profile's set, else the built-in one. Saved. |
| `PlasmaAudio.HrtfQuality` | 1 | 0 = Low, 1 = High. Set from the profile at startup. |
| `PlasmaAudio.HrtfMaxVoices` | 32 | Voices at the Full tier. Set from the profile at startup; changes apply at once. |
| `PlasmaAudio.HrtfForceTier` | -1 | -1 ranks voices; 0, 1 or 2 renders every voice at Full, Lite or Pan. For A/B listening and profiling. |
| `PlasmaAudio.HrtfOrbitTest` | false | Plays the listening test. |
| `PlasmaAudio.HrtfOrbitSeconds` | 4 | Seconds per circle of the listening test. |

## Troubleshooting

| Symptom | Cause | What to do |
| --- | --- | --- |
| Auto picks Speakers on headphones. | The device does not report a headphone form factor, or Windows spatial sound is on. | Read the reason in the output description. Turn Windows spatial sound off, or pick Headphones. |
| Sounds seem to be inside the head. | The built-in dummy head does not suit every listener. | Try another set (`PlasmaAudio.HrtfSet`). Sounds directly in front are the hardest to place for any HRTF. |
| A voice sounds left/right only. | It plays at Lite: more voices are audible than **Full voices** allows. | Raise the limit if the cost allows it; check the **3D** column of the Audio Profiler. |
| "HRTF unavailable" in the output description. | The HRTF set could not be loaded. | Check the log; a missing custom set falls back to the built-in one, a missing built-in set means the package's assets are not mounted. |

## See also

- `THIRD_PARTY_NOTICES.md`: the SADIE II licence that ships with the built-in set.
- `Utilities/BakeHrtf.py`: how the built-in set is made from the SADIE II SOFA file.
