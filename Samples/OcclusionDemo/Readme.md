# Occlusion Demo

Four looping sounds in two rooms, to hear computed occlusion and obstruction: how walls, glass, a pillar and a closet
change a sound, and how a sound behind a wall is heard through the doorway. Open this folder as a project in the editor,
open `Scenes/OcclusionDemo.plScene` and use **Play the Game** (or run it in the Player). You start in the first room,
west of the dividing wall, facing it.

## What is in the scene

Every source is a small coloured box. Each one's **Audio Trigger** has **Occlusion** set to **Volumetric**.

| Object | Where | What you hear |
| --- | --- | --- |
| **Through the Door - Shaker** | In the second room, behind the concrete wall | Muffled straight through the wall, and also clear through the open doorway, so it seems to come *from the doorway* |
| **Behind Glass - Clock** | In the second room, behind the window | Through the glass: quieter and duller, but less so than through concrete |
| **Behind the Pillar - Bell** | In the first room, behind a thin pillar | Obstructed: the direct line is blocked, but the sound bends round the pillar's edges. Step sideways and it opens up |
| **In the Closet - Pluck** | Inside a closed wooden closet | Occluded by wood: there is no way round, and wood lets more through than concrete |

The rest of the scene:
- **Dividing Wall**: concrete, with a glass window and an open doorway. The doorway holds an **Audio Portal**
  (`plAudioPortalComponent`), which marks the opening as a way round the wall.
- **Pillar** and **Closet**: concrete and wood.
- **Floor**: concrete.
- **Spatial Audio Demo (H switches headphones)**: runs the sample's script, `Scripts/SpatialAudioDemo.as`, which shows
  whether the output renders with the HRTF; **H** switches between headphones and speakers. The game camera is the
  listener, as in any scene without a listener component (with an engine that has that change).
- **Listener Start**: where the game camera starts.
- **Audio Mixer**: loads the mixer that every event plays through.

Every wall is a Jolt static box. Its **Surface** (`Surfaces/Concrete`, `Glass` or `Wood`) sets the surface's
**Acoustic Preset**, and the preset decides how much low, mid and high sound gets through.

**What to listen for:**
- Walk along the wall past the doorway. The Shaker opens up as the doorway comes into line, and its direction follows
  the doorway rather than the source.
- Stand in front of the window and then in front of the concrete beside it. The Clock is louder and brighter through
  the glass.
- Circle the pillar. The Bell dips behind it, but never as far as a wall would take it down.
- Walk round the closet. The Pluck stays muffled from every side.

## Seeing it

- **Audio view:** in the editor, the **Audio** render mode draws each source's line to the listener. The line is red
  when the source is occluded or obstructed, and amber when the sound is heard by a way round (through a portal or past
  an edge), with a cross where it appears to come from. In a running game, `Audio.Debug.Draw 1` draws the same overlay.
- **Audio Profiler:** the voice details show **Occlusion**, **Obstruction**, **Path** (clear, via portal, round edge,
  no way round, blocked) and the low / mid / high loss in dB.
- **Console:**
  - `Audio.Occlusion.Enable 0` turns computed occlusion off, to compare.
  - `Audio.Occlusion.Quality` sets how many rays a source casts per update: 0 = the direct ray only, 1 = medium,
    2 = high.
  - `Audio.Occlusion.RayBudget` sets the rays per frame for all sources together.

See `Docs/Occlusion.md` in the package for how occlusion is computed and how to set it up in your own scenes.

## Limits to know

- Jolt ignores the back faces of a triangle mesh, so a single-sided sheet blocks sound only from its front. Use
  closed meshes or boxes for walls, as this scene does.
- A source inside its own collider is not occluded by that collider.

## Packages

| Package | Why |
| --- | --- |
| `plasma.audio` | The audio system, the acoustic presets, the audio portal and the profiler. |
| `plasma.jolt` | The physics scene that the occlusion rays are cast into. |
| `plasma.angelscript` | Runs the sample's script, `Scripts/SpatialAudioDemo.as`. |

Requires Windows and the Plasma Engine build with computed occlusion (0.14 development, ABI 17). The packages are listed in
`Editor/Packages.ddl`. Computed occlusion is new in this branch of plasma.audio, so until a release with it is
published, install the branch builds into the sample:

1. Build `PlasmaAudioPlugin`, `EditorPluginPlasmaAudio` and `EnginePluginPlasmaAudio` from this repository, and
   `JoltPlugin` and `EditorPluginJolt` from a plasma.jolt checkout.
2. Close the editor.
3. Run `powershell -File Samples\OcclusionDemo\Tools\InstallPackageBuilds.ps1 -JoltPackage <path to plasma.jolt>`.
   Add `-EngineAbiTag <tag>` when the engine's ABI tag differs from the manifests'. The script copies both builds into
   `Plugins/`, which is not checked in.

## Regenerating

The scene, surfaces and sound documents are written by `Utilities/GenerateOcclusionDemo.py`. The sounds are the HRTF
demo's: they are synthesised, so they carry no third-party licence. Once you open and save a document in the editor,
it becomes a normal editor document.
