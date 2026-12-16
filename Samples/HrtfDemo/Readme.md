# HRTF Demo

Seven sounds around the listener, to hear what PlasmaAudio's headphone mode (HRTF) does and to compare it with speaker panning.
Put on headphones, open this folder as a project in the editor, open `Scenes/HrtfDemo.plScene` and use **Play the
Game** (or run it in the Player). You start in the middle facing the bell.

![The scene with headphone mode on](Thumbnail.jpg)

## What is in the scene

Every source has a glowing marker, a label with its name and the tier its voice plays at, and a guide line from the
listener.

| Object | Where | Sound |
| --- | --- | --- |
| **Front - Bell** | 3 m in front (+X) | A small bell, once a second |
| **Behind - Clock** | 3 m behind | A wooden tick-tock |
| **Left - Shaker** | 3 m to the left (+Y) | A shaker in sixteenth notes |
| **Right - Pluck** | 3 m to the right | Plucked strings |
| **Above - Birds** | 3 m above | Bird-like chirps |
| **Below - Drum** | 3 m below | A deep drum and a brush |
| **Moving - Buzz** | 4 m out, circling once every 10 s on an orbit tilted 25° | A buzzing drone |

Also in the scene:
- **Ambisonic Bed**: a third-order ambisonic recording (16 channels) that plays all the time: wind circling the horizon,
  six chimes at fixed places around and above you, and a shimmer high overhead. It stays fixed in the world while you
  turn.
- **Swarm**: 128 soft chirping sources on a sphere 12 m around you, placed by the sample's script when the scene starts
  (`SwarmEvent` in the script's settings), so the many-voice case can be heard and profiled.
- **Horizon Ring**: small grey spheres at 3 m on the horizon, for orientation.
- **Listener Start**: where the game camera starts.
- **Audio Mixer**: loads the mixer that every event plays through.

The events play inside their minimum distance, so all seven sources are equally loud. Only their direction differs.

## Switching between HRTF and panning

The **HRTF Demo** object runs the sample's script, `Scripts/SpatialAudioDemo.as` (an AngelScript in a Script component). While the scene runs, the script:

- **Shows the mode.** The top-left corner says whether the output renders with the HRTF. Under that are the reason (for example `Headphones (Auto: headset form factor)`), whether ambisonic sound fields are on and at which order, and how many voices play at Full, Lite, Pan and Ambi and how many are panned.
- **Switches the mode with H.** Pressing **H** switches `PlasmaAudio.HeadphoneMode` between Headphones and Speakers. The output fades out and back in, and every sound carries on. When the scene stops, the script puts the cvar back to what it was, so your saved setting is not changed.
- **Labels the sources.** Each playing sound below the object gets a label with its tier:
  - **Full HRTF** (green): front, back and height can be heard;
  - **Lite**: left and right only;
  - **panned** (orange): miniaudio's speaker panning, which is what you hear with HRTF off.

The tiers come from the Audio Profiler's voice snapshot (`plPlasmaAudio::GetVoiceCount` and the functions after it), which the script turns on while it runs. The settings at the top of the script turn the labels, the M and O keys and the swarm off.

## Ambisonics

- **M** switches the sound fields on and off. On speakers it switches `PlasmaAudio.SpatialMode` between Ambisonics and
  miniaudio's panning; on headphones it switches the voices below the Full cap between the Ambi tier (a binaural sound
  field) and Lite.
- **O** steps the ambisonic order through 1, 2 and 3 (`PlasmaAudio.AmbisonicOrder`).

Both fade the output out and back in, and both settings are put back when the scene stops. While the swarm plays, the
script also raises `PlasmaAudio.MaxRealVoices` so every source of it is mixed, and puts that back too.

**What to listen for:**
- **The bed:** turn around. The chimes stay where they are in the room, and the wind keeps circling. Press M on
  headphones: with Lite the bed loses front, back and height.
- **The swarm on headphones:** with the Ambi tier the 128 sources surround you, above and behind as well as left and
  right, for the cost of one binaural decode. With Lite (M) they collapse onto a line between your ears.
- **On 5.1 or 7.1 speakers:** with the sound fields, *Moving* keeps its level as it passes between the speakers. Step
  the order with O: order 1 is broad, order 3 is sharp.
- **Audio Profiler > Sound fields:** the energy map of each bus's field, with the bed's chimes and the swarm as bright
  spots.

See `Docs/Ambisonics.md` in the package for the settings, the clip import and the costs.

**What to listen for:** with HRTF on, *Behind* sounds behind you rather than in your head, and *Above* and *Below* sound above and below. *Moving* circles your head and rises and falls. Press H: with panning, front and back sound the same and height is gone. The left/right difference stays.

**In the editor:**
- **Simulate:** the editor camera is the listener. Fly to the middle of the ring to hear the sources from where they were placed.
- **Play the Game:** the free camera is the listener (with an engine that has that change; with an older one the listener stays where the game starts).
- **Audio Profiler:** the **3D** column shows each voice's tier, and the status bar shows the HRTF cost.
- **Headphone mode:** set in **Project Settings > Plasma Audio > Audio Platforms**, or with `PlasmaAudio.HeadphoneMode` in the console (1 = Headphones, 2 = Speakers).

See `Docs/HeadphoneMode.md` in the package for how the mode is chosen.

## Packages

| Package | Why |
| --- | --- |
| `plasma.audio` | The audio system and the HRTF spatializer. |
| `plasma.angelscript` | Runs the sample's script, `Scripts/SpatialAudioDemo.as`. |

Requires Windows and Plasma Engine 0.13 (ABI 17), plasma.audio 2.5.0 and plasma.angelscript, which the sample lists in
`Editor/Packages.ddl`. The ambisonic sound fields are new in 2.5.0, so until that release is published, install the
branch build into the sample:

1. Build `PlasmaAudioPlugin`, `EditorPluginPlasmaAudio` and `EnginePluginPlasmaAudio` from this repository.
2. Close the editor.
3. Run `powershell -File Samples\HrtfDemo\Tools\InstallPackageBuild.ps1`. It copies the build into `Plugins/`, which is not checked in.

## Sounds

The sounds are synthesised by `Utilities/MakeHrtfDemoSounds.py` and `Utilities/MakeAmbiDemoSounds.py` (the ambisonic bed
and the swarm) in the package repository, so they carry no third-party licence. Each is a seamless 4-second loop at 48 kHz, with enough high-frequency content for the HRTF's front/back and
height cues to be heard.
