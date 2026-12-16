# Ambisonics Demo

A walk-round of PlasmaAudio's ambisonic sound fields (plasma.audio 2.5.0): ambisonic recordings at each order, the three
file formats the clip import reads, a source's spread, a sound field on a turning object, and 128 sources rendered as one
field. Put on headphones (or sit in a 5.1 or 7.1 speaker setup), open this folder as a project in the editor, open
`Scenes/AmbisonicsDemo.plScene` and use **Play the Game** (or run it in the Player). Move with **WASD**; hold **Shift**
to run.

## The layout

You start on the hub, facing the **Orders** station. Four stations stand 32 m out from the hub, one in each direction.
A station is a row of glowing markers 14 m apart, each on a coloured pad. Every station sound plays at full volume on its
pad (within 3 m) and fades out by 7 m, so standing on a pad you hear only that one sound. The swarm plays only around the
hub.

| Station | Where | What plays | Listen for |
| --- | --- | --- | --- |
| **Orders** | in front (+X), orange pads | The chime recording at order 1 (4 channels), 2 (9) and 3 (16) | Order 1 is broad and soft-edged; at order 3 each chime is a sharp point. |
| **Formats** | on the left (+Y), blue pads | The chimes as an ambiX, a FuMa and an N3D file | No difference: the import converts FuMa and N3D to ambiX. The N3D file is order 3, so it matches *Order 3*. |
| **Spread** | behind (-X), green pads | A shaker with a spread of 0°, 90°, 180° and 360° | At 0° a point; wider and wider; at 360° all round you with no direction. |
| **Motion** | on the right (-Y), grey pads | **Turntable**: a sound field on an object that turns once every 20 s. **Orbit**: a buzz circling the pad 3 m out, once every 10 s | On the turntable the whole field turns with the object: the four sounds in it circle you. The small white sphere marks the field's front, where the swelling tone is. The orbiting buzz keeps its level all the way round. |
| **Swarm** | round the hub | 128 soft chirps on a sphere 8 m round you, placed by the sample's script when the scene starts | Sources above and behind as well as left and right, for the cost of one field decode. |

The chime recording is eight chimes around the horizon, one a second, rising in pitch counter-clockwise from the front.
The sound fields stay fixed in the world (except on the turntable), so the first chime is always towards +X, the way
you face at the start. Turn round on a pad and the chimes stay where they are.

## Keys

The **Ambisonics Demo** object runs the sample's script, `Scripts/SpatialAudioDemo.as` (an AngelScript in a Script
component). It labels each playing sound with its name and how its voice is rendered, and shows the mode at the top left.
While the scene runs:

- **H** switches `PlasmaAudio.HeadphoneMode` between Headphones and Speakers.
- **M** switches the sound fields on and off. On speakers it switches `PlasmaAudio.SpatialMode` between Ambisonics and
  miniaudio's panning; on headphones it switches the voices below the Full cap between the Ambi tier (a binaural sound
  field) and Lite.
- **O** steps the decode order through 1, 2 and 3 (`PlasmaAudio.AmbisonicOrder`). It sets the order of the mix, not of
  the recordings: at order 1 the *Order 3* recording sounds like the *Order 1* one.

All three fade the output out and back in, and every setting is put back when the scene stops. While the swarm plays,
the script also raises `PlasmaAudio.MaxRealVoices` so every source of it is mixed, and puts that back too. The labels
come from the Audio Profiler's voice snapshot, which the script turns on while it runs.

**In the editor:** in **Simulate** the editor camera is the listener, in **Play the Game** the free camera is. The
**Audio Profiler**'s **Sound fields** view
shows each bus's field as an energy map, with the chimes and the swarm as bright spots.

See `Docs/Ambisonics.md` in the package for the settings, the clip import and the costs.

## Packages

| Package | Why |
| --- | --- |
| `plasma.audio` | The audio system and the sound fields. |
| `plasma.angelscript` | Runs the sample's script, `Scripts/SpatialAudioDemo.as`. |

Requires Windows and Plasma Engine 0.13 (ABI 17), plasma.audio 2.5.0 and plasma.angelscript, which the sample lists in
`Editor/Packages.ddl`. In **Play the Game** the free camera is the listener only with an engine that has that change;
with an older one the listener stays where the game starts. The ambisonic sound fields are new in 2.5.0, so until that release is published, install the
branch build into the sample:

1. Build `PlasmaAudioPlugin`, `EditorPluginPlasmaAudio` and `EnginePluginPlasmaAudio` from this repository.
2. Close the editor.
3. Run `powershell -File Samples\AmbisonicsDemo\Tools\InstallPackageBuild.ps1`. It copies the build into `Plugins/`,
   which is not checked in.

## Sounds and files

Everything is synthesised, so the sample carries no third-party audio:

- `Utilities/MakeAmbisonicsDemoSounds.py` writes the chime recording at each order and in each format, and the
  turntable's field. The file names carry the format the way the clip import guesses it (`foa`, `hoa3`, `fuma`, `n3d`);
  the clip assets also set it explicitly. The clips are stored as 16-bit PCM, so the format comparison is not coloured by
  a codec, and normalised to -18 LUFS (measured on W after the conversion to ambiX), as the HRTF demo's sounds are.
- The shaker, buzz and swarm sounds and the mixer are the HRTF demo's.
- `Utilities/GenerateAmbisonicsDemo.py` writes the clips, events, scene and script (the HRTF demo's
  `Scripts/SpatialAudioDemo.as` with this sample's settings). They are hand-authored documents: the editor
  transforms each once, and to change one, open and save it in the editor first.
