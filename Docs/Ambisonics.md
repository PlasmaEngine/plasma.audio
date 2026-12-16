# Ambisonics: sound fields and ambisonic clips

PlasmaAudio > Output > Spatialisation

PlasmaAudio can place sounds through **ambisonic sound fields** instead of panning each voice between the speakers.
Every voice is encoded into the sound field of the bus it plays on, and each field is decoded once for the output: for
the speaker layout, or binaurally for headphones. The same fields play **ambisonic clips** (ambiX, FuMa or N3D
recordings and renders of orders 1 to 3), which stay fixed in the world while the listener turns.

What it gives over panning:

- **Even loudness around the listener.** A source moving around the room keeps its level between the speakers instead
  of dipping between them and peaking on them (around the horizon 1 to 2 dB of ripple, against up to 7 dB for
  miniaudio's panning on 5.1).
- **Height and the gaps of a layout.** A source above or behind a 5.1 listener is decoded onto the speakers that image
  it best (AllRAD), not snapped to the nearest one.
- **Front, back and height below the Full cap on headphones, at about the cost of Lite.** Below the **Full voices**
  cap, each headphone voice is encoded into its bus's field and one binaural decode per bus renders them all. The Lite
  tier only has left and right. Per voice, Ambi costs 1 to 2 us per 10 ms more than Lite; the decode is one per bus.
- **Sound field recordings.** Ambience beds recorded with an ambisonic microphone or rendered by a DAW play as they were
  made.

## Modes

### Speakers: Spatial mode

The platform profile's **Speakers** setting, or the cvar `PlasmaAudio.SpatialMode` (saved with the player's settings):

| Value | Mode | Behaviour |
| --- | --- | --- |
| -1 | Profile | The platform profile's mode (the default until the player picks one). |
| 0 | Panning | miniaudio's panning, voice by voice. The default of every profile. |
| 1 | Ambisonics | Every spatialized voice goes through its bus's sound field, decoded once for the layout. |
| 2 | Auto | Ambisonics on 4 or more speakers, Panning on stereo and mono. |

The order is the profile's **Order**, or `PlasmaAudio.AmbisonicOrder` (1 to 3): order 1 has 4 channels per field, order
2 has 9, order 3 has 16. Higher orders place sounds more sharply and cost more. Desktop profiles default to order 3,
mobile ones to order 1.

Changing the mode or the order fades the output out, re-initializes it like a device change (every playing event
carries on where it was) and fades back in.

### Headphones: the Ambi tier

In headphone mode the most audible voices still render at Full (the full HRTF per voice). The others play at the
profile's **Low tier** (`PlasmaAudio.HrtfLowTier`):

| Low tier | What the voices below the Full cap get |
| --- | --- |
| Ambisonic (desktop default) | The **Ambi** tier: encoded into the bus's sound field, decoded binaurally once per bus. Front, back and height can be heard. |
| Lite (mobile default) | The interaural delay and a head shadow per voice: left and right only. |

The Ambi tier needs order 2 or 3 and the head the project chose. At order 1 the low tier is Lite, and so it is while
the parametric head only stands in for a measured set that did not load. A parametric head chosen on purpose
(`PlasmaAudio.HrtfHeadModel` 1) gets the Ambi tier, designed from its own responses (`Ambisonics/BinauralRates`). Tier
changes between Full and Ambi crossfade without a click, the same as between Full and Lite. The ears fade when the
field's side of the crossfade reaches them: after the field's block and the delay its filters carry (the set's shared
delay and lead-in, and the modelling delay), so a set whose responses start late does not leave a gap
(`Ambisonics/BinauralDelayedTierChange`). The Pan tier carries the same delay while the fields are on, so changes
between Pan and Ambi do not cancel either.

A spread voice at the Ambi tier keeps its level: the encoding lowers the higher orders and raises the rest to make up,
weighed by how much of each order the binaural decoder actually brings to the ears, measured from its filters. A set
that sounds the same from every direction is decoded by W alone, so spreading such a voice changes nothing
(`Ambisonics/BinauralSpreadLevel`; weighing every order equally made that set 12 dB louder at 350°, and the built-in
set 6.6 dB louder).

The binaural decoder is designed from the HRTF set in use when the output starts (MagLS: least squares on the low
frequencies, magnitude only above the order's limit, then diffuse-field equalised). It is fitted to as many taps of
each response as the Full tier convolves at the chosen quality, and is as loud as the Full tier over all directions
(within 0.4 dB at Low and High, `Ambisonics/BinauralLevelByQuality`). It adds 32 frames of latency to every headphone tier (0.7 ms at 48 kHz), so the tiers stay in time
with each other: a voice's sound reaches the near ear through the field within 0.1 ms of when Full delivers it
(`Ambisonics/BinauralCues`, at 48, 96 and 192 kHz). At 96 and 192 kHz the responses are resampled and the decoder's
filters are sized for them: 512 taps at 48 kHz, 1024 at 96 kHz and 2048 at 192 kHz, so a response and its delays fit before the filter's fade-out (`Ambisonics/BinauralRates`; a set with long delays gets longer filters the same way, `Ambisonics/MagLsDelayedSet`). Above the order's limit (1.9 kHz at order 3) the field keeps the level difference between
the ears but not the time difference: there the far ear of a source to the side hears it as early as the near ear. The
time difference below that limit, and the level difference, place the source; the test checks both against Full.

## Level

Sound fields are level-matched to the panning they replace:

- **Speakers.** The decoder is scaled so that a source has the loudness of miniaudio's panning averaged over all
  directions (`Ambisonics/SpeakerFields` measures 0.0 dB). One difference: miniaudio also plays every panned voice full
  band from the LFE channel; the sound fields leave the LFE to the events that send to it. A spread voice keeps the
  level it has unspread: the spread weighs each order by how much of it the decoder brings to the speakers, measured
  from the matrix, so a few speakers that reproduce the higher orders only in part do not make it louder
  (`Ambisonics/SpeakerSpread`: within 0.01 dB at 90°, 180° and 360° on 2, 4, 6 and 8 channels; nominal weights gave up
  to +7.3 dB on stereo). miniaudio's panning gets louder with spread instead (up to +4.7 dB at 360°), since the spread
  raises each speaker's least gain; the fields do not copy that.
- **Headphones.** The Ambi tier is as loud as Full over all directions (`Ambisonics/BinauralTier`: within 0.2 dB).
- **Clips.** An ambisonic clip's loudness is measured on its omnidirectional channel (W), so **Normalise LUFS** gives it
  the level a mono clip of that loudness would have.

The safety limiter of headphone mode covers the sound fields as well, and it runs on speakers in Ambisonics mode. In
Panning mode it runs while an ambisonic clip decodes itself (see below), since several such clips add up on the speakers.
`PlasmaAudio.HeadphoneLimiter` false turns it off on headphones, for the binaural fields too: the Ambi tier's voices then
reach the output unlimited, like the Full and Lite tiers'. Only a clip decoding itself keeps it on, whatever that
setting. On speakers in Ambisonics mode the setting does not apply and the limiter always runs.

## Ambisonic clips

### Importing

1. Import the multichannel WAV as an **Audio Clip** asset.
2. Tick **Ambisonic Clip** (group Ambisonics) and pick the **Source Format**:

| Source format | Channel order and scaling | Notes |
| --- | --- | --- |
| ambiX (default) | ACN, SN3D | The format of most current tools and of YouTube 360. Stored as is. |
| FuMa | Furse-Malham (W X Y Z ...) | Older B-format recordings, orders 1 to 3. Converted to ambiX at import. |
| N3D | ACN, N3D | Converted to ambiX at import. |

A file of 4, 9 or 16 channels whose name says so (`ambix`, `ambisonic`, `bformat`, `b-format` or `fuma` anywhere, `foa`
or `hoa` as a tag that may carry the order, as in `forest_hoa3` but not `foam`) is detected when it is imported: the box is ticked, and the format is FuMa when the name says `fuma`, N3D when it says
`n3d` as a word of its own (`room_ambix_sn3d` stays ambiX), else ambiX. Other channel counts are
refused for an ambisonic clip, and **Force Mono** is ignored.

Codecs: PCM, IMA ADPCM and Opus. An ambisonic Opus clip codes each channel as its own stream with at least 32 kbit/s per
channel (order 1: 128 kbit/s, order 3: 512 kbit/s), in CELT mode so the channels stay in phase with each other. That is
still 24 times smaller than 16-bit PCM at order 3.

### Playing

An ambisonic clip plays through any Audio Event, like a mono or stereo clip:

- **Spatialize off:** the bed is aligned with the world: its front is the world's +X, its left +Y and its up +Z. Turn
  the listener and the field stays where it is.
- **Spatialize on:** the bed turns with the emitter, so a recording can be pointed by rotating its object. The
  event's distance curve sets its volume; the field itself is not moved or narrowed by the distance.

In Ambisonics mode (and in the Ambi tier) the bed is added to its bus's sound field. In Panning mode, or on headphones
without the Ambi tier, it decodes itself for the output layout (AllRAD for speakers; on headphones a stereo decode, so
the bed keeps left and right but not front, back and height).

Beds take no occlusion or acoustic filters and no environment sends: they are already the room. Their volume still
follows the event's entity as a voice's does: the distance curve, the cone, and, without a computed acoustic path, the
legacy occlusion and obstruction amounts. A computed acoustic path does not change a bed.

## Setting it up per platform

1. Open **Project Settings > Plasma Audio > Audio Platforms** and pick the profile's tab.
2. Under **Spatialisation**, set **Speakers** (Panning, Ambisonics or Auto) and **Order, low tier**.
3. The **Est. cost** bar shows what the sound fields of the pool cost per 10 ms with 32 voices, against the
   1.5 ms HRTF budget. A mobile profile counts three times the desktop cost.

**Sound fields** (`PlasmaAudio.SoundFieldPool`) is how many buses can hold a field at once without allocating; a field is
taken by the first ambisonic voice of a bus and given back when the last one stops and its decode has rung out. On
headphones every HRTF voice of a bus holds the field, whatever its tier, so it is in place before the voice moves to Ambi.
More buses than that grow the pool on the update thread, with a warning.

## For players: scripting

The script class `PlasmaAudio` has:

| Function | |
| --- | --- |
| `SetSpatialMode(int)` | -1 = the profile's, 0 = Panning, 1 = Ambisonics, 2 = Auto. Saved like `PlasmaAudio.SpatialMode`. |
| `GetSpatialMode()` | The setting (-1 to 2). |
| `SetAmbisonicOrder(int)` | 1 to 3. |
| `GetAmbisonicOrder()` | The order asked for, 1 to 3; the fields use it while `IsAmbisonicActive()`. |
| `IsAmbisonicActive()` | Whether sound fields render the output now (speakers in Ambisonics, or headphones with the Ambi tier). |
| `GetVoiceCount()` | Reads the voices of the latest Audio Profiler snapshot and returns how many there are; 0 while `PlasmaAudio.ProfilerSnapshotHz` is 0. The three functions below describe the voices this call read. |
| `GetVoiceEntity(int)` | The name of the object that plays the voice (empty without one). |
| `GetVoiceTier(int)` | 0 = Full HRTF, 1 = Lite, 2 = Pan, 3 = Ambi (a sound field), -1 = miniaudio's panning. |
| `IsVoiceReal(int)` | Whether the voice is mixed, rather than virtual or stopping. |

C++: `plMiniAudioSingleton::SetSpatialMode`, `SetAmbisonicOrder`, `IsAmbisonicActive`.

The samples' `Scripts/SpatialAudioDemo.as` uses these for its panel, its labels and its M and O keys.

## What it costs

Per 10 ms of audio on a desktop CPU (development build, optimised), as the `Ambisonics` tests measure it:

| Work | Order 3 | Notes |
| --- | --- | --- |
| Encode one voice | about 3.3 us | The encoder node alone. Scales with the channels: order 1 about a quarter. |
| A voice in the field against a panned voice | about 4 us more | The whole graph: the encoder and the voice's 16 channels into the field, in place of miniaudio's panning (`Ambisonics/FieldCost`). |
| Decode one field for speakers | about 9 us at 6 channels | The same with 16 voices or 256. |
| Decode one field binaurally | about 35 us | 16 x 2 filters of 512 taps, in blocks of 128 frames. |
| A headphone voice at Ambi against Lite | about 1 to 2 us more | The whole graph with 32 Full and 200 voices below the cap (`Ambisonics/BinauralCost`). |

Every voice's own chain (its source, filters and sends) costs about 8 to 9 us whatever places it, and an HRTF voice
node at Lite or Ambi about as much again, so 232 headphone voices take about 3.5 ms of the graph per 10 ms. The Ambi tier
does not change that much: what it saves is front, back and height for the voices below the cap.

A field whose input has been silent for longer than its decode rings (a binaural one: about 16 ms) skips its decode, so
an idle field costs only the check for silence. Rendering takes nothing from the default allocator
(`Ambisonics/SpeakerNoAllocation`): the pools of fields and voice nodes are prepared with the output. Starting a voice
allocates its miniaudio node heaps, as for a panned voice.

A headphone voice whose sound has ended keeps its HRTF node, still processed, until what the node holds has played
out: its last block, the ears' delays, the response and any fade (about 17 ms at 48 kHz), so the end is not cut. A
spread voice waits as well for its decorrelators' echoes to fall below -120 dBFS (about 0.3 s after a fully spread
impulse, `Hrtf/SpreadTailDrain`). The drain counts from the first buffer the device thread begins after the voice
ended, so a voice that was silent for a while before a last sound is not freed on the quiet from before that sound
(`Hrtf/ReleaseAfterSilence`). The
node is then given back by the next audio update (`Ambisonics/VoiceEndsBetweenReads`). The editor's platform estimate
scales these figures with the profile's rate, and the binaural fields' by their filter length as well (twice at
96 kHz, four times at 192 kHz).

## Checking it

- **Audio Profiler > Sound fields:** the mode, the order and the cost, and a card per field with the voices feeding it now and an
  energy map: the field's loudness over all directions, front in the middle, left to the left, 30 dB of range. A source
  shows as a bright spot where it is heard. The map is only computed while the profiler records.
- **Audio Profiler > Voices:** the 3D column says **Ambi** for a voice in a sound field.
- **The HRTF demo** (`Samples/HrtfDemo`): press **M** to switch between the sound fields and panning (on headphones,
  between the Ambi and Lite tiers), **O** to step the order, and listen to the ambisonic bed and the swarm of 128
  sources around the listener.
- **The Ambisonics demo** (`Samples/AmbisonicsDemo`): stations to walk between, with the same recording at orders 1, 2
  and 3, as an ambiX, a FuMa and an N3D file, a shaker at four spreads, a sound field on a turntable and an orbiting
  source, and the swarm at the hub.

## Limits

- Ambisonic clips must be orders 1 to 3 (4, 9 or 16 channels); mixed-order and non-diegetic (head-locked stereo)
  channels are not supported.
- The speaker decoder is AllRAD with max-rE weighting, mirrored to be exactly symmetric left to right. Layouts are
  miniaudio's channel maps: its 4-channel layout is FL, FR, FC, BC (not a square quad). Over the whole sphere a
  source's energy stays within 1.5 dB of its average on quad, 5.1 and 7.1; stereo at order 3 dips to -1.6 dB behind
  and below, and 7.1.4 spreads up to 2.8 dB between its rings (`Ambisonics/AllRadMatchesPanningLoudness`).
- Changing the mode or the order re-initializes the output (with a fade) instead of crossfading two decoders.
- While the parametric head only stands in for a measured set that did not load, the low tier is Lite: the decoder is
  designed when the set the project chose is there.
- A spatializer of your own (`plAudioSpatializer`) built against an earlier version of the plugin must be rebuilt: the
  interface gained `AttachVoiceNode`, `DetachVoiceNode`, `GetSoundFields` and `ReleaseVoiceNode`.
