# Setting up occlusion and obstruction

PlasmaAudio > Spatial > Occlusion

A sound behind a wall should be quieter and duller than the same sound in the open. If there is a way round, through a
doorway or past the edge of a pillar, it should come from that way round. The engine works this out from the physics
scene while the game runs, and PlasmaAudio renders it. A scene needs three things:

1. **Colliders with surfaces.** Walls, floors and props that block sound already have a collider. The collider's
   surface says how much sound gets through.
2. **Audio triggers set to Volumetric.** A trigger's **Occlusion** property decides whether its sound is occluded.
3. **Audio Portals in the openings.** These are optional. A portal marks a doorway or a window as a way round a wall.

This page explains what each one does, what the event options change, and how to check the result.

## How it works

For each playing sound, the engine's acoustics world module casts rays through the physics scene, between the sound
and the listener:

- **Through.** One ray along the straight line collects every surface it crosses. Each crossing takes away its
  surface's loss in three bands: low (below 800 Hz), mid, and high (above 8 kHz). The entry and exit of one body count
  as one crossing. At most 4 crossings count, and the total loss is capped at `Audio.Occlusion.MaxLossDb` (60 dB).
- **Partly visible.** At Medium and High quality, a few more rays from around the listener to around the source measure
  how much of the source can be seen. Half a source behind a pillar edge is half muffled.
- **Round.** When the line is blocked, the module looks for a way round:
  - through the nearest **Audio Portals**, each checked with two rays;
  - past the blocker's edges, with **probes** beside and above it.

  The shortest clear way wins. Its extra length makes it lose high frequencies first, like sound bending round a
  corner.

The result is split in two:

- **Obstruction:** there is a way round, or the sound and the listener are in the same environment zone. Only the
  direct (dry) sound is filtered, so the room's reverb is unchanged. The sound seems to come from the way round: a
  doorway, or the edge of a pillar.
- **Occlusion:** there is no way round, and the two are in different zones. The whole sound is filtered, reverb
  included.

Moving through a doorway blends from one to the other, so there are no jumps.

The values are sent to the audio thread, where two three-band filters on each voice render them:

- the **acoustic filter**, on the whole sound, for occlusion;
- the **direct filter**, on the dry sound only, for obstruction.

The filters glide to new values, with an attack of `PlasmaAudio.OcclusionAttackMs` (120 ms) when the sound gets more
blocked and a release of `PlasmaAudio.OcclusionReleaseMs` (60 ms) when it opens up. An open voice skips both filters
and costs nothing. A one-shot that starts behind a wall is muffled from its first sample.

Occluded voices also rank lower for real and virtual voices and for the headphone (HRTF) tiers.

## Surfaces

Open a **Surface** asset. Its **Acoustics** card has an **Acoustic Preset**. Each preset sets a loss in dB for one
crossing:

| Preset | Low (≤ 800 Hz) | Mid | High (≥ 8 kHz) |
| --- | --- | --- | --- |
| Default | 10.0 | 13.0 | 15.2 |
| Concrete | 18.2 | 27.0 | 30.0 |
| Brick | 18.2 | 18.2 | 18.2 |
| Wood | 11.5 | 18.5 | 23.0 |
| Plaster | 12.5 | 12.5 | 24.0 |
| Glass | 12.2 | 13.6 | 19.6 |
| Metal | 7.0 | 16.0 | 20.0 |
| Fabric | 1.5 | 3.0 | 6.0 |
| Foliage | 1.0 | 2.5 | 5.0 |
| Rock | 22.0 | 32.0 | 40.0 |
| Water | 10.0 | 20.0 | 30.0 |
| Custom | the three **Transmission Loss** values as typed | | |

The presets are tuned for games, not taken from building data. A real concrete wall stops almost everything. These
leave a sound muffled but still audible, so the player can hear what is behind a wall. A project that wants it
harsher raises the event's **Occlusion Scale**.

**Default** keeps surfaces made before this feature sounding the way they were tuned. Its loss is the row above at the
old **Sound Obstruction** value of 0.5, and scales with that value: 1.0 doubles it, and 0 lets everything through.
Surfaces with any other preset ignore Sound Obstruction.

## Audio triggers

The **Occlusion** property of an **Audio Trigger**:

| Value | What it does |
| --- | --- |
| **Off** | No occlusion. Use it for 2D sounds, music and UI. |
| **Direct** | Only the straight line, one ray: walls muffle the sound, and there is no way round. |
| **Volumetric** | The full query, at the project's quality. This is the default for new triggers. |

Scenes made before this feature keep what they had: the old *SingleRay* setting loads as Direct, and *MultipleRay* as
Volumetric. **Occlusion Collision Layer** picks which colliders block the trigger's sound.

## Audio Portals

Add an **Audio Portal** component (`plAudioPortalComponent`) to an object in a doorway or a window opening, and set its
**Half Extents** to the size of the opening. The box visualizer shows it in the editor.

**Openness** (0 to 1) says how open the opening is: 0 is shut, and a shut portal is no way round. A door script can
change it in three ways:

- set it with the `SetOpenness` function;
- send a `plMsgSetFloatParameter` named `Openness`;
- animate the property.

You do not need portals for everything. The edge probes already find the way round pillars, crates and short walls.
Use portals where the way round is a specific opening that the probes would miss: a doorway in a long wall, a hatch,
a window.

A sound in the same environment zone as the listener is never occluded, only obstructed. A doorway is never the way
round inside one room.

## Event options

Spatialized events have an **Occlusion** group in the event asset:

| Property | Default | What it does |
| --- | --- | --- |
| **Occlusion Response** | Automatic | **Automatic:** the filters render occlusion and obstruction. **Parameters Only:** no filters. The event's graph or automation reads the values and decides what to do. |
| **Occlusion Scale** | 1 | Scales every loss in dB, from 0 to 2. 0 turns the event's occlusion off, and 2 doubles it. |
| **Occlusion Cutoff** / **Occlusion Volume** | 250 Hz / −6 dB | Used only by middlewares and paths that send the two old values. |

### Built-in parameters

An event that declares a parameter with one of these names gets it filled by the event system, like `Distance`. Each
one is 0 to 1:

| Parameter | Value |
| --- | --- |
| `Occlusion` | How occluded the whole sound is: 1 − its mean gain. |
| `Obstruction` | How obstructed the dry sound is: 1 − its mean gain. |
| `Transmission` | The mid-band gain of the whole sound: 1 is open. |
| `Portal` | 1 while the way round goes through an Audio Portal. |

With **Parameters Only**, these values are all the event gets. An Audio Graph can use them to crossfade to a "behind
the wall" layer, or to drive its own filter.

## Settings

| Console variable | Default | What it does |
| --- | --- | --- |
| `Audio.Occlusion.Enable` | 1 | Computes occlusion for playing sounds. 0 turns it off for the whole project. |
| `Audio.Occlusion.Quality` | 1 (desktop), 0 (mobile) | 0 = the direct ray only, 1 = Medium (up to 9 rays per update), 2 = High (up to 25). |
| `Audio.Occlusion.RayBudget` | 192 (desktop), 48 (mobile) | Rays per frame for all sounds together. |
| `Audio.Occlusion.MaxDistance` | 150 m | Sounds farther away keep their last value. |
| `Audio.Occlusion.MaxLossDb` | 60 dB | The most that transmission through geometry can take away. |
| `Audio.Occlusion.ProbeOffset` | 1.5 m | How far beside a blocker the edge probes look. High also tries twice this. |
| `PlasmaAudio.OcclusionAttackMs` | 120 | How long the filters take to close 90 % of the way when a sound gets more blocked. |
| `PlasmaAudio.OcclusionReleaseMs` | 60 | How long they take to open 90 % of the way. |

Updates are scheduled by how stale each sound is:

- Near sounds (within 15 m) update about every 66 ms, and far ones every 125 or 250 ms.
- A sound or listener that moved more than a metre updates twice as often.
- Every sound updates at least every 500 ms, whatever the budget.

## What it costs

Measured in a Development build on a desktop PC with Jolt:

| | Cost |
| --- | --- |
| One ray through the scene, all hits | about 0.6 µs |
| One closest-hit ray | about 0.2 µs |
| 128 sounds at Medium, per frame | 0.03–0.04 ms on average, up to 0.25 ms at worst (about 150 rays) |
| Audio thread, per occluded voice | about 4 µs per 10 ms of audio while the filters glide; nothing for an open voice |

## Checking it

- **Audio view:** in the editor, the **Audio** render mode draws each sound's line to the listener:
  - red when the sound is occluded or obstructed;
  - amber for a way round (a portal or an edge), with a cross where the sound seems to come from.

  The labels show the occlusion and obstruction amounts. In a running game, `Audio.Debug.Draw 1` draws the same
  overlay, and `Audio.Debug.Layers` picks its layers (4 = occlusion rays).
- **Audio Profiler:** each voice's details show **Occlusion**, **Obstruction**, **Path** and the low / mid / high loss
  in dB. Path is one of clear, via portal, round edge, no way round or blocked, and shows "out of range" past
  MaxDistance.
- **The demo:** `Samples/OcclusionDemo` has a wall with a doorway and a window, a pillar and a closet, with a sound
  behind each.

## Limits

- **One-sided meshes:** the rays ignore the back faces of triangle meshes, so a single-sided sheet blocks sound only from
  its front. Build sound-blocking walls from boxes, convex shapes or closed meshes.
- **Inside a collider:** a sound inside a collider is not occluded by that collider. A radio inside a crate is not
  muffled by the crate.
- **One listener:** occlusion is computed for the default listener. With no listener component, the last listener
  position set on the audio system is used, which is what the editor camera does.
- **One hop:** a way round goes through at most one portal or one edge. Sound that needs two doorways to reach the
  listener is heard through the walls instead.
- **Other middlewares:** FMOD and Amplitude get the two old values, occlusion and obstruction, not the three bands.
