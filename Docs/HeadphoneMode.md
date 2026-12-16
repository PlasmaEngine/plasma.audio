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
  responses of the three measured directions around it. Distance and occlusion work as before. The Doppler shift (the event's **Doppler Factor**) is the same on headphones and speakers: it is capped at an octave up or down, follows a change of speed over about 50 ms instead of jumping, and is not applied to virtual voices. A sound cone is the same on headphones and speakers: outside the outer angle the event is quieter by the cone's **Outer Volume** and, when **Cone Outer Low Pass** is below 22 kHz, duller through that low pass.
- 2D events (and the editor's auditions without a distance) are not affected.

Each voice renders at one of three tiers:

| Tier | What it does | Cost |
| --- | --- | --- |
| Full | The full HRTF: front, back and height can be heard. | About 8 Âµs per 10 ms of audio on a desktop CPU |
| Lite | The interaural delay and a head-shadow filter on the far ear: left and right only. | About 5 Âµs per 10 ms |
| Pan | Equal-power stereo panning. Used for events with a spread of 360Â°. | Negligible |
| Ambi | Encoded into the bus's ambisonic sound field, which one binaural decode renders for all such voices: front, back and height. | 1 to 2 us per 10 ms more than Lite, plus about 35 us per bus |

The most audible voices play at Full, up to the **Full voices** limit of the platform profile; the others play at the
profile's **Low tier**: Ambi on desktop profiles (at order 2 or 3 with a measured head), Lite on mobile ones. See
`Ambisonics.md`.
A voice keeps its tier for at least 250 ms, and tier changes crossfade, so voices do not click when they move up or
down the ranking.

A moving source changes its responses smoothly: a new direction crossfades from the old responses to the new ones over
2.7 ms, and the interaural delay follows at a limited rate. The node adds 2.7 ms of latency at 48 kHz.

Closer than a metre a source is in the head's near field, where measured (far-field) responses no longer hold: the near
ear gets louder and the far ear quieter and darker as the source comes closer, up to +6 and -9 dB from the side at
15 cm. A whisper at the ear sounds at the ear.

### Level

Headphone mode is never louder than speakers:

- **Same level as panning.** Every tier plays as loud as miniaudio's panning, averaged over all directions: the Full tier applies the set's loudness gain (measured from its responses, so imported sets match too), and Lite and Pan are equal power, all scaled to the average power of miniaudio's pan law (-1.7 dB). Switching between headphones and speakers does not jump in level.
- **Near field shapes, never boosts.** Close sources change the difference between the ears; only the distance curve makes them louder.
- **No automatic fades.** A sound starts at full level on its first sample and stops at once. Each Audio Event sets its own **Fade In (ms)** and **Fade Out (ms)** (the second applies when the event is stopped). Both default to 0, which means an instant start and an instant cut-off.
- **Safety limiter.** While headphone mode renders, a limiter keeps the output under -1 dBFS, so a pile of loud voices never reaches the ears at full scale. In a balanced mix it never acts. `PlasmaAudio.HeadphoneLimiter` turns it off.
- **Safe defaults for new events.** A new Audio Event's instrument starts at -12 dB (0.25). Raise it once the level is right. Existing events keep their settings.

### The head: measured or parametric

The **Head** of the platform profile picks what the responses come from:

- **Measured head** (default): an HRTF set. The profile's **HrtfSet** or `PlasmaAudio.HrtfSet`, else the built-in
  SADIE II KEMAR set.
- **Parametric head**: a sphere computed from its radius (`PlasmaAudio.HrtfHeadRadius`, 8.75 cm by default). It needs no
  data and is built in a few milliseconds. It gives the left/right delay and head shadow of a real head, and
  front/back and height cues from a simple pinna model that are clearly weaker than a measured head's.

If a measured set cannot be loaded (a missing file, or the package's assets not mounted yet), headphone mode carries on
with the parametric head instead of falling back to speaker panning, and switches to the measured set once it loads.
The output description says so: `..., parametric head until the measured set loads, HRTF`.

### Per event: Spatial mode

Every Audio Event with **Spatialize** on has a **Spatial mode** (in the Spatializer group):

| Spatial mode | In headphone mode |
| --- | --- |
| Auto (default) | The voice is ranked with the others: Full while it is among the most audible, else Lite. |
| Always HRTF | Always Full, also past the **Full voices** limit, and without taking one of its places. For dialogue and key cues. Costs a Full voice each. |
| Panned only | Never the HRTF: miniaudio's panning, as on speakers. For music stingers, UI-like 3D sounds and anything that should stay "in the head". |

On speakers the mode changes nothing. Events made before it play as Auto.

> **Note:** Voices are mixed to mono before they are placed. Stereo ambiences should use a spread of 360Â° or stay 2D.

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
- **macOS:** the built-in output's jack: headphones plugged in count as headphones, the internal speakers as speakers.
  HDMI, DisplayPort and AirPlay outputs are speakers. Bluetooth and USB devices count as headphones when their name
  says so (AirPods, a "Headset", "Headphones", "Buds" and so on).
- **Linux and other platforms:** the device's name. USB and Bluetooth headsets and PulseAudio/PipeWire headset sinks count
  as headphones. Headphones in a laptop's jack share the speakers' device there and are not told apart: pick
  Headphones in the setting.

What decided the mode is shown in the output description, for example
`WASAPI Â· Headset Â· 2 ch Â· 48000 Hz Â· 10.0 ms Â· Headphones (Auto: headset form factor), HRTF`. It appears on the
editor's **Audio Platforms** page and in the stat `PlasmaAudio/Output/Device`.

> **Note:** Some USB DACs report themselves as speakers and some Bluetooth speakers as headsets. Auto is only a
> default: give players the explicit choice as well.

## Setting the defaults per platform

1. Open **Project Settings > Plasma Audio > Audio Platforms**.
2. Pick the platform profile's tab.
3. Under **Headphones**, set:
   - **Mode**: how a game on this profile starts, until the player picks a mode.
   - **3D quality**: High (256-tap responses) or Low (128 taps).
   - **Head**: Measured head (an HRTF set) or Parametric head (no data). See [The head](#the-head-measured-or-parametric).
   - **Full voices**: how many voices get the Full tier.
4. Watch **Est. cost**: the estimated device-thread time of the Full voices per 10 ms period, against a budget of
   1.5 ms. It turns amber at 60 % and red at 90 % of the budget.

New Android profiles start at Headphones, Low and 12 voices (standalone VR headsets have speakers by the ears); every
other profile starts at Auto, High and 32.

### Platform config properties

| Property | Default | Description |
| --- | --- | --- |
| HeadphoneMode | Auto | The mode while `PlasmaAudio.HeadphoneMode` is -1. |
| HrtfSet | (empty) | An Audio HRTF Set asset to use instead of the built-in set (see [Using another HRTF set](#using-another-hrtf-set)). |
| HrtfQuality | High | High uses 256-tap responses, Low 128 taps. |
| HrtfMaxVoices | 32 | Voices rendered at the Full tier; the rest use Lite. |
| HrtfHeadModel | Measured | Measured (an HRTF set) or Parametric (a computed spherical head). |
| HrtfHeadRadius | 8.75 cm | The parametric head's radius, 6 to 11 cm. |

## Using another HRTF set

The built-in set is one dummy head. A project can import any HRTF database published as a SOFA file (AES69,
`SimpleFreeFieldHRIR`), for example another SADIE II subject, CIPIC, LISTEN or a measured head of your own.

1. Put the `.sofa` file into the project and import it (drag it into the Asset Browser, or **Import** on the file).
   This creates an **Audio HRTF Set** asset next to it.
2. Open the asset and set:
   - **Density**: how many of the measured directions to keep. Coarse keeps 162 directions, Standard 642 (the built-in
     set's density) and Fine 2562. More directions are a smoother set and a larger file; the cost of playing it does not change.
   - **Taps**: the length of the responses, 64 to 1024 frames. 256 is enough for any head; the profile's **3D quality**
     still decides how many of them play.
   - **Display Name**: shown in the editor and the logs. Empty uses the database and listener name of the file.
3. Save. The asset transforms (Ctrl+E transforms it again): it reads the file, keeps the measured direction closest to
   each point of an even grid, turns every response into its minimum-phase version, measures the interaural delays
   and triangulates the directions, exactly as the built-in set was made.
4. Pick the asset as **HrtfSet** of a platform profile (Audio Platforms page), or set `PlasmaAudio.HrtfSet` to its GUID.

The asset's window shows what the set holds: every direction on a map (front in the middle, click one), and the left and
right responses of the selected direction with their magnitudes and interaural delay. If the import fails, the window
says why, for example a file with one ear or an unsupported layout.

SOFA files are read in the editor only. Games load the baked set like the built-in one. The set's licence is the
database's: keep its notice with your game, as you do for the built-in set.

## Giving players a setting

Settings screens set the cvars, directly or through the script functions of **PlasmaAudio**:

| Function | Description |
| --- | --- |
| `SetHeadphoneMode(Mode)` | 0 = Auto, 1 = Headphones, 2 = Speakers, -1 = back to the profile's mode. |
| `GetHeadphoneMode()` | The mode the player picked, or the profile's. |
| `IsHeadphoneOutput()` | Whether the output renders for headphones right now (Auto resolved). |
| `GetHeadphoneModeReason()` | Why, for example "Speakers (Auto: headset form factor, but the OS spatial sound is on)". Show it next to the setting. |
| `SetHrtfQuality(Quality)` / `GetHrtfQuality()` | 0 = Low, 1 = High. |
| `SetHrtfSet(File)` / `GetHrtfSet()` | An HRTF Set asset GUID or a `.plAudioHrtf` file; empty uses the profile's set, else the built-in one. |

A typical audio tab offers **Headphone mode** (Auto, Headphones, Speakers), shows the reason under it, and offers
**3D audio quality** while `IsHeadphoneOutput()` is true.

`IsHeadphoneOutput()` and `GetHeadphoneModeReason()` can be called from any thread, also while the audio thread rebuilds
the output: they give the state of the last finished rebuild (`Ambisonics/BackendModeSwitchRecovery` reads them in the
middle of one). A setting changed while the output is rebuilt (headphone mode, spatial mode, order, low tier, quality,
head, HRTF set, field pool) is applied by the next rebuild: each rebuild takes one copy of these settings when it
begins, and the change asks for the next one.

## Checking it in the editor

- **Audition with headphones**: in **Preferences > Plasma Audio**, turn on **Audition With Headphones** to render the
  editor's engine process for headphones whatever the profile says.
- **Listening test**: set `PlasmaAudio.HrtfOrbitTest` to true in the console. Pink noise circles your head at 2 m,
  once every `PlasmaAudio.HrtfOrbitSeconds`, rising and falling by 30Â°. Switch `PlasmaAudio.HeadphoneMode` between 1 and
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
| `PlasmaAudio.HrtfSet` | (empty) | An HRTF Set asset GUID or a `.plAudioHrtf` file; empty = the profile's set, else the built-in one. Saved. |
| `PlasmaAudio.HrtfQuality` | 1 | 0 = Low, 1 = High. Set from the profile at startup. |
| `PlasmaAudio.HrtfMaxVoices` | 32 | Voices at the Full tier. Set from the profile at startup; changes apply at once. |
| `PlasmaAudio.HeadphoneLimiter` | true | The safety limiter at -1 dBFS while headphone mode renders. |
| `PlasmaAudio.HrtfHeadModel` | 0 | 0 = Measured, 1 = Parametric. Set from the profile at startup. |
| `PlasmaAudio.HrtfHeadRadius` | 8.75 | The parametric head's radius in cm. Set from the profile at startup. |
| `PlasmaAudio.HrtfForceTier` | -1 | -1 ranks voices; 0, 1 or 2 renders every voice at Full, Lite or Pan. For A/B listening and profiling. |
| `PlasmaAudio.HrtfOrbitTest` | false | Plays the listening test. |
| `PlasmaAudio.HrtfOrbitSeconds` | 4 | Seconds per circle of the listening test. |

## Troubleshooting

| Symptom | Cause | What to do |
| --- | --- | --- |
| Auto picks Speakers on headphones. | The device does not report a headphone form factor, or Windows spatial sound is on. | Read the reason in the output description. Turn Windows spatial sound off, or pick Headphones. |
| Sounds seem to be inside the head. | The built-in dummy head does not suit every listener. | Try another set (`PlasmaAudio.HrtfSet`). Sounds directly in front are the hardest to place for any HRTF. |
| A voice sounds left/right only. | It plays at Lite: more voices are audible than **Full voices** allows. | Raise the limit if the cost allows it; check the **3D** column of the Audio Profiler. |
| "parametric head until the measured set loads" in the output description. | No measured set could be loaded. | Check the log: a missing custom set falls back to the built-in one, a missing built-in set means the package's assets are not mounted. Headphone mode keeps working with the parametric head meanwhile. |

## See also

- `THIRD_PARTY_NOTICES.md`: the SADIE II licence that ships with the built-in set.
- `Utilities/BakeHrtf.py`: how the built-in set is made from the SADIE II SOFA file.
