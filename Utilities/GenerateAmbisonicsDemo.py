"""Generates the Ambisonics Demo sample (PLASM-309) into Samples/AmbisonicsDemo.

A hub with four stations around it, 32 m out, each a few sounds 14 m apart. Every station sound fades out by 7 m, so
standing on a pad you hear that one sound only:

  Orders (in front, +X)     the same chime recording at order 1, 2 and 3
  Formats (left, +Y)        the chimes as an ambiX, a FuMa and an N3D file: once imported they sound the same
  Spread (behind, -X)       a shaker with a spread of 0, 90, 180 and 360 degrees
  Motion (right, -Y)        a sound field on a turntable, and a point source orbiting the listener

At the hub, the demo component places a swarm of 128 sources on a sphere 8 m round you, heard only near the hub.

The ambisonic sounds come from MakeAmbisonicsDemoSounds.py (run it first); the shaker, buzz, swarm and the mixer are the
HRTF demo's, copied with their documents.

The files are written the way hand-authored assets are: an empty Types block and a hash of their content. The editor
transforms each once; to edit one, open and save it in the editor first (it then becomes a normal document).

Usage: python Utilities/GenerateAmbisonicsDemo.py
"""

import os
import re
import shutil
import struct
import wave

from GenerateAudioGraphSamples import (DOCUMENT_ROOT_ID, Writer, ddl_string, document, fhex, guid_pair, header,
                                       pair_to_string, u4, var_array, write)
from GenerateOcclusionDemo import BOX_MESH_ID, MATERIALS, environment_objects

ROOT = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
HRTF = os.path.join(ROOT, "Samples", "HrtfDemo")
OUT = os.path.join(ROOT, "Samples", "AmbisonicsDemo")

SPHERE_MESH = "{ 618ee743-ed04-4fac-bf5f-572939db2f1d }"   # Data/Base/Meshes/Sphere.plMeshAsset
GLOW_MATERIAL = "{ b93a6e80-5bf7-48f0-b7b3-2097d0133159 }"  # the HRTF demo's marker material

EAR_HEIGHT = 1.7
RING = 32.0          # how far the stations are from the hub
SPACING = 14.0       # between the sounds of a station
MIN_DISTANCE = 3.0   # full volume within this
MAX_DISTANCE = 7.0   # silent from this, half the spacing
BED_VOLUME = -12.0   # dB, as the HRTF demo's bed
POINT_VOLUME = -12.0
NORMALISE_LUFS = -18.0  # as the HRTF demo's clips, so the sounds are level-matched with it

# the ambisonic clips: name, file, format
FIELDS = [
    ("Chimes_foa_ambix", "AmbiX"),
    ("Chimes_hoa2_ambix", "AmbiX"),
    ("Chimes_hoa3_ambix", "AmbiX"),
    ("Chimes_foa_fuma", "FuMa"),
    ("Chimes_hoa3_n3d", "N3D"),
    ("Carousel_hoa3_ambix", "AmbiX"),
]

# the HRTF demo's mono sounds this sample uses
COPIED = ["Shaker", "Buzz", "Swarm"]

# marker colours of each station (linear RGB)
COLOURS = {
    "orders": (1.0, 0.55, 0.15),
    "formats": (0.2, 0.8, 0.9),
    "spread": (0.4, 0.9, 0.35),
    "motion": (0.85, 0.4, 0.95),
    "front": (1.0, 1.0, 1.0),
}


def dhex(value):
    value = float(value)
    if value == 0.0:
        return "0"
    return "0x" + struct.pack("<d", value).hex().upper()


def read_document_id(text):
    m = re.search(r"DocumentID\{u4\{(\d+),(\d+)\}\}", text)
    return (int(m.group(1)), int(m.group(2)))


# ----------------------------------------------------------------------------------------------
# project and copied documents

def copy_project_files():
    for rel in ["plProject", ".gitignore", "Editor/AssetProfiles.ddl", "RuntimeConfigs/DataDirectories.ddl",
                "RuntimeConfigs/Tags.ddl", "RuntimeConfigs/Default.plProfile", "RuntimeConfigs/Linux.plProfile",
                "RuntimeConfigs/Android.plProfile", "RuntimeConfigs/Plugins.ddl", "Editor/Packages.ddl"]:
        src = os.path.join(HRTF, rel)
        dst = os.path.join(OUT, rel)
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        shutil.copyfile(src, dst)
        print("copied", dst)

    with open(os.path.join(HRTF, "Tools", "InstallPackageBuild.ps1"), encoding="utf-8") as f:
        script = f.read()
    write(os.path.join(OUT, "Tools", "InstallPackageBuild.ps1"), script.replace("Samples\\HrtfDemo\\", "Samples\\AmbisonicsDemo\\"))


def copy_sounds():
    """The clips, wavs and mixer as they are. Returns the clip GUIDs and the mixer's."""
    clips = {}
    sounds = os.path.join(HRTF, "Sounds")
    for name in COPIED:
        for ext in [".wav", ".plAudioClipAsset"]:
            shutil.copyfile(os.path.join(sounds, name + ext), os.path.join(OUT, "Sounds", name + ext))
        with open(os.path.join(sounds, name + ".plAudioClipAsset"), encoding="utf-8") as f:
            clips[name] = pair_to_string(read_document_id(f.read()))

    with open(os.path.join(sounds, "Audio Mixer.plAudioMixerAsset"), encoding="utf-8") as f:
        mixer_text = f.read()
    shutil.copyfile(os.path.join(sounds, "Audio Mixer.plAudioMixerAsset"), os.path.join(OUT, "Sounds", "Audio Mixer.plAudioMixerAsset"))
    return clips, pair_to_string(read_document_id(mixer_text))


# ----------------------------------------------------------------------------------------------
# clips and events

def clip_document(name, ambisonic_format):
    rel = "Sounds/%s.wav" % name
    with wave.open(os.path.join(OUT, rel), "rb") as w:
        channels, rate, frames = w.getnchannels(), w.getframerate(), w.getnframes()

    doc_id = guid_pair("ambidemo:clip:" + name)
    meta_id = guid_pair("ambidemo:clip-meta:" + name)
    props_id = guid_pair("ambidemo:clip:%s:props" % name)

    objects = Writer()
    objects.obj(props_id, "plAudioClipAssetProperties", 1, [
        's %Codec{"plAudioClipCodec::Pcm16"}',
        "b %Ambisonic{1}",
        's %%AmbisonicFormat{"plAudioAmbisonicFormat::%s"}' % ambisonic_format,
        "b %ForceMono{0}",
        "VarArray %Languages{}",
        's %LoadMode{"plAudioClipLoadMode::CompressedInMemory"}',
        "f %LoopEnd{0}",
        "f %LoopStart{0}",
        "f %%NormaliseLufs{%s}" % fhex(NORMALISE_LUFS),
        "u2 %OpusKbps{96}",
        "b %OverrideLoop{0}",
        "VarArray %PlatformOverrides{}",
        "u3 %SampleRate{0}",
        "s %%SourceFile{%s}" % ddl_string(rel),
        "b %TrimSilence{0}",
    ])
    objects.obj(DOCUMENT_ROOT_ID, "plDocumentRoot", 1, [var_array("Children", ["Uuid{%s}" % u4(props_id)])], name="ObjectTree")

    head = header(doc_id, "Audio Clip", meta_id, [], [rel], objects.text())
    head.obj(meta_id, "plAudioClipAssetMetaInfo", 1, [
        "u1 %%Channels{%d}" % channels,
        "d %%Duration{%s}" % dhex(frames / rate),
        "b %HasLoop{0}",
        "b %Ambisonic{1}",
        "d %LoopEnd{0}",
        "d %LoopStart{0}",
        "u3 %%SampleRate{%d}" % rate,
        "s %%SourceFile{%s}" % ddl_string(rel),
    ])
    return document(head.text(), objects.text()), pair_to_string(doc_id)


def event_document(name, clip, volume_db, min_distance=MIN_DISTANCE, max_distance=MAX_DISTANCE, spread=0.0, max_instances=2):
    """A looping event playing one clip, spatialized, fading out linearly from min_distance to max_distance."""
    doc_id = guid_pair("ambidemo:event:" + name)
    meta_id = guid_pair("ambidemo:event-meta:" + name)
    props_id = guid_pair("ambidemo:event:%s:props" % name)
    instrument_id = guid_pair("ambidemo:event:%s:instrument" % name)
    entry_id = guid_pair("ambidemo:event:%s:entry" % name)

    objects = Writer()
    objects.obj(entry_id, "plAudioEventPlaylistEntry", 1, [
        "s %%Clip{%s}" % ddl_string(clip),
        's %File{""}',
        "f %%Weight{%s}" % fhex(1.0),
    ])
    objects.obj(props_id, "plAudioEventAssetProperties", 2, [
        "VarArray %Automations{}",
        "f %Cooldown{0}",
        's %Curve{"plAudioAttenuationCurve::Linear"}',
        "f %DopplerFactor{0}",
        "f %FadeIn{0}",
        "f %FadeOut{0}",
        var_array("Instruments", ["Uuid{%s}" % u4(instrument_id)]),
        "f %%LoopEnd{%s}" % fhex(1.0),
        "b %LoopRegion{0}",
        "f %LoopStart{0}",
        "f %%MaxDistance{%s}" % fhex(max_distance),
        "u1 %%MaxInstances{%d}" % max_instances,
        "f %%MinDistance{%s}" % fhex(min_distance),
        's %OutputBus{"SFX"}',
        "VarArray %Parameters{}",
        "u1 %Priority{128}",
        "f %%Rolloff{%s}" % fhex(1.0),
        "b %Spatialize{1}",
        "f %%Spread{%s}" % fhex(spread),
        's %Stealing{"plAudioEventStealingMode::Oldest"}',
        's %VirtualMode{"plAudioEventVirtualMode::Resume"}',
    ])
    objects.obj(instrument_id, "plAudioEventInstrument", 1, [
        "b %Loop{1}",
        "f %MaxRetriggerDelay{0}",
        "f %MinRetriggerDelay{0}",
        "b %Mute{0}",
        "s %%Name{%s}" % ddl_string(name),
        "f %Pitch{0}",
        "f %PitchRandomization{0}",
        var_array("Playlist", ["Uuid{%s}" % u4(entry_id)]),
        's %PlaylistMode{"plAudioEventPlaylistMode::Random"}',
        "f %StartDelay{0}",
        's %SwitchState{""}',
        "f %%Volume{%s}" % fhex(volume_db),
        "f %VolumeRandomization{0}",
    ])
    objects.obj(DOCUMENT_ROOT_ID, "plDocumentRoot", 1, [var_array("Children", ["Uuid{%s}" % u4(props_id)])], name="ObjectTree")

    head = header(doc_id, "Audio Event", meta_id, [clip], [clip], objects.text())
    head.obj(meta_id, "plAudioEventAssetMetaInfo", 1, ["VarArray %Parameters{}", "VarArray %SwitchStates{}"])
    return document(head.text(), objects.text()), pair_to_string(doc_id)


# ----------------------------------------------------------------------------------------------
# scene

class Scene:
    def __init__(self):
        self.objects = Writer()
        self.roots = []
        self.package_deps = set()

    def game_object(self, key, name, position, components=(), children=(), scale=(1.0, 1.0, 1.0), uniform=1.0, tags=()):
        go_id = guid_pair("ambidemo:scene:" + key)
        self.objects.obj(go_id, "plGameObject", 1, [
            "b %Active{1}",
            var_array("Children", ["Uuid{%s}" % u4(c) for c in children]),
            var_array("Components", ["Uuid{%s}" % u4(c) for c in components]),
            's %GlobalKey{""}',
            "Vec3 %%LocalPosition{f{%s,%s,%s}}" % tuple(fhex(v) for v in position),
            "Quat %%LocalRotation{f{0,0,0,%s}}" % fhex(1.0),
            "Vec3 %%LocalScaling{f{%s,%s,%s}}" % tuple(fhex(v) for v in scale),
            "f %%LocalUniformScaling{%s}" % fhex(uniform),
            's %Mode{"plObjectMode::Automatic"}',
            "s %%Name{%s}" % ddl_string(name),
            var_array("Tags", ['s{%s}' % ddl_string(t) for t in tags]),
        ])
        return go_id

    def component(self, key, type_name, version, props):
        cid = guid_pair("ambidemo:scene:%s:%s" % (key, type_name))
        self.objects.obj(cid, type_name, version, ["b %Active{1}"] + props)
        return cid

    def box(self, key, name, center, size, colour):
        """A box mesh scaled to size, in a prototype material."""
        material = pair_to_string(MATERIALS[colour])
        self.package_deps.update([material, pair_to_string(BOX_MESH_ID)])
        comp = self.component(key + ":mesh", "plMeshComponent", 3, [
            "Color %%Color{f{%s,%s,%s,%s}}" % tuple(fhex(c) for c in (1.0, 1.0, 1.0, 1.0)),
            var_array("Materials", ['s{%s}' % ddl_string(material)]),
            "s %%Mesh{%s}" % ddl_string(pair_to_string(BOX_MESH_ID)),
            's %ShadowCastMode{"plShadowCastMode::Normal"}',
            "f %SortingDepthOffset{0}",
        ])
        return self.game_object(key, name, center, [comp], scale=size)

    def marker(self, key, position, size, colour):
        """A glowing sphere, as the HRTF demo marks its sources."""
        self.package_deps.update([SPHERE_MESH, GLOW_MATERIAL])
        comp = self.component(key + ":marker", "plMeshComponent", 3, [
            "Color %%Color{f{%s,%s,%s,%s}}" % tuple(fhex(c) for c in COLOURS[colour] + (1.0,)),
            "Vec4 %%CustomData{f{0,%s,0,%s}}" % (fhex(1.0), fhex(1.0)),
            var_array("Materials", ['s{%s}' % ddl_string(GLOW_MATERIAL)]),
            "s %%Mesh{%s}" % ddl_string(SPHERE_MESH),
            's %ShadowCastMode{"plShadowCastMode::None"}',
            "f %SortingDepthOffset{0}",
        ])
        return self.game_object(key + ":marker", "Marker", position, [comp], uniform=size, tags=["CastShadow"])

    def source(self, key, name, position, event, colour, size=0.3, children=()):
        self.package_deps.add(event)
        trigger = self.component(key, "plAudioTriggerComponent", 3, [
            "b %LoadOnInit{1}",
            "b %Looping{1}",
            "u1 %OcclusionCollisionLayer{0}",
            's %OnFinishedAction{"plOnComponentFinishedAction::None"}',
            "b %PlayOnActivate{1}",
            "s %%PlayTrigger{%s}" % ddl_string(event),
            's %SoundObstructionType{"plAudioSystemSoundObstructionType::None"}',
            's %StopTrigger{""}',
        ])
        marker = self.marker(key, (0, 0, 0), size, colour)
        return self.game_object(key, name, position, [trigger], children=[marker] + list(children))

    def rotor(self, key, name, position, degrees_per_second, children):
        comp = self.component(key, "plRotorComponent", 3, [
            "f %Acceleration{0}",
            's %Axis{"plBasisAxis::PositiveZ"}',
            "Angle %AxisDeviation{f{0}}",
            "f %Deceleration{0}",
            "i3 %DegreesToRotate{0}",
            "b %ReverseAtEnd{0}",
            "b %ReverseAtStart{0}",
            "b %Running{1}",
            "f %%Speed{%s}" % fhex(degrees_per_second),
        ])
        return self.game_object(key, name, position, [comp], children=children)


def station_positions(direction, count):
    """count positions SPACING apart across the ring at direction (a unit axis), left to right as seen from the hub."""
    dx, dy = direction
    # left of the direction, seen from the hub, is the direction turned 90 degrees counter-clockwise
    lx, ly = -dy, dx
    out = []
    for i in range(count):
        offset = (0.5 * (count - 1) - i) * SPACING
        out.append((RING * dx + offset * lx, RING * dy + offset * ly))
    return out


def scene_document(events, mixer):
    with open(os.path.join(HRTF, "Scenes", "HrtfDemo.plScene"), encoding="utf-8") as f:
        template = f.read()

    s = Scene()
    s.package_deps.add(mixer)
    pads = []

    def pad(key, x, y, colour):
        pads.append(s.box("pad:" + key, "Pad", (x, y, 0.025), (2 * MIN_DISTANCE, 2 * MIN_DISTANCE, 0.05), colour))

    # the stations are children of the demo object at the listener's ear height, so their local z is 0
    def local(x, y):
        return (x, y, 0.0)

    stations = []

    # orders, in front
    items = []
    for (x, y), (label, clip) in zip(station_positions((1, 0), 3), [
            ("Order 1 - Chimes (4 channels)", "Chimes_foa_ambix"),
            ("Order 2 - Chimes (9 channels)", "Chimes_hoa2_ambix"),
            ("Order 3 - Chimes (16 channels)", "Chimes_hoa3_ambix")]):
        items.append(s.source("orders:" + clip, label, local(x, y), events[clip], "orders", 0.5))
        pad("orders:" + clip, x, y, "orange")
    stations.append(s.game_object("orders", "Orders (in front)", (0, 0, 0), children=items))

    # formats, on the left
    items = []
    for (x, y), (label, clip) in zip(station_positions((0, 1), 3), [
            ("ambiX order 1 - Chimes_foa_ambix.wav", "Chimes_foa_ambix:formats"),
            ("FuMa order 1 - Chimes_foa_fuma.wav", "Chimes_foa_fuma"),
            ("N3D order 3 - Chimes_hoa3_n3d.wav", "Chimes_hoa3_n3d")]):
        event = events[clip.split(":")[0]]
        items.append(s.source("formats:" + clip, label, local(x, y), event, "formats", 0.5))
        pad("formats:" + clip, x, y, "blue")
    stations.append(s.game_object("formats", "Formats (on the left)", (0, 0, 0), children=items))

    # spread, behind
    items = []
    for (x, y), spread in zip(station_positions((-1, 0), 4), [0, 90, 180, 360]):
        items.append(s.source("spread:%d" % spread, "Spread %d deg - Shaker" % spread, local(x, y), events["Shaker Spread %d" % spread], "spread"))
        pad("spread:%d" % spread, x, y, "green")
    stations.append(s.game_object("spread", "Spread (behind)", (0, 0, 0), children=items))

    # motion, on the right: a turning sound field and an orbiting point source
    (tx, ty), (ox, oy) = station_positions((0, -1), 2)
    front = s.marker("motion:turntable:front", (1.0, 0, 0), 0.2, "front")
    bed = s.source("motion:turntable:bed", "Turntable - Carousel (sound field)", (0, 0, 0), events["Carousel_hoa3_ambix"], "motion", 0.5, children=[front])
    turntable = s.rotor("motion:turntable", "Turntable (once every 20 s)", local(tx, ty), 18.0, [bed])
    pad("motion:turntable", tx, ty, "grey")
    buzz = s.source("motion:orbit:buzz", "Orbit - Buzz (point source)", (MIN_DISTANCE, 0, 0), events["Buzz"], "motion")
    orbit = s.rotor("motion:orbit", "Orbit (once every 10 s)", local(ox, oy), 36.0, [buzz])
    pad("motion:orbit", ox, oy, "grey")
    stations.append(s.game_object("motion", "Motion (on the right)", (0, 0, 0), children=[turntable, orbit]))

    # the demo component: labels, the mode keys and the swarm round the hub
    s.package_deps.add(events["Swarm"])
    demo = s.component("demo", "plAudioHrtfDemoComponent", 2, [
        "b %ListenerFollowsGameCamera{1}",
        's %OrderKey{"keyboard_o"}',
        "b %ShowLabels{1}",
        's %SpatialModeKey{"keyboard_m"}',
        "u3 %SwarmCount{128}",
        "s %%SwarmEvent{%s}" % ddl_string(events["Swarm"]),
        "f %%SwarmRadius{%s}" % fhex(8.0),
        's %ToggleKey{"keyboard_h"}',
    ])
    s.roots.append(s.game_object("demo", "Ambisonics Demo", (0, 0, EAR_HEIGHT), [demo], children=stations))

    # the ground: a floor, the hub's pad and a pad under every station sound
    pads.append(s.box("pad:hub", "Hub", (0, 0, 0.025), (2 * MIN_DISTANCE, 2 * MIN_DISTANCE, 0.05), "blue"))
    floor = s.box("floor", "Floor", (0, 0, -0.25), (100.0, 100.0, 0.5), "grey")
    s.roots.append(s.game_object("ground", "Ground", (0, 0, 0), children=[floor] + pads))

    env_text, env_roots = environment_objects(template, s)
    # the listener starts at the hub at ear height, facing +x (the orders)
    env_text = env_text.replace("Vec3 %%LocalPosition{f{%s,0,%s}}" % (fhex(-8.0), fhex(1.7)),
                                "Vec3 %%LocalPosition{f{0,0,%s}}" % fhex(EAR_HEIGHT))

    doc_id = guid_pair("ambidemo:scene")
    layer_id = guid_pair("ambidemo:scene:layer")
    settings_id = guid_pair("ambidemo:scene:settings")

    objects = s.objects.text() + "\n" + env_text + "\n"
    tail = Writer()
    tail.obj(layer_id, "plSceneLayer", 1, ["Uuid %%Layer{%s}" % u4(doc_id)])
    tail.obj(settings_id, "plSceneDocumentSettings", 2, [var_array("Layers", ["Uuid{%s}" % u4(layer_id)])])
    tail.obj(DOCUMENT_ROOT_ID, "plSceneDocumentRoot", 2, [
        var_array("Children", ["Uuid{%s}" % u4(r) for r in env_roots + s.roots]),
        "Uuid %%Settings{%s}" % u4(settings_id),
    ], name="ObjectTree")
    objects += tail.text()

    deps = sorted(s.package_deps | set(re.findall(r'"(\{ [0-9a-f-]+ \})"', env_text)))
    head = header(doc_id, "Scene", None, deps, deps, objects)
    return document(head.text(), objects)


# ----------------------------------------------------------------------------------------------

def main():
    for name, _ in FIELDS:
        if not os.path.exists(os.path.join(OUT, "Sounds", name + ".wav")):
            raise SystemExit("Sounds/%s.wav is missing: run Utilities/MakeAmbisonicsDemoSounds.py first" % name)

    os.makedirs(os.path.join(OUT, "Sounds"), exist_ok=True)
    copy_project_files()
    clips, mixer = copy_sounds()

    for name, ambisonic_format in FIELDS:
        text, guid = clip_document(name, ambisonic_format)
        write(os.path.join(OUT, "Sounds", name + ".plAudioClipAsset"), text)
        clips[name] = guid

    events = {}

    def add_event(name, *args, **kwargs):
        text, guid = event_document(name, *args, **kwargs)
        write(os.path.join(OUT, "Sounds", name + ".plAudioEventAsset"), text)
        events[name] = guid

    for name, _ in FIELDS:
        add_event(name, clips[name], BED_VOLUME)
    for spread in [0, 90, 180, 360]:
        add_event("Shaker Spread %d" % spread, clips["Shaker"], POINT_VOLUME, spread=float(spread))
    add_event("Buzz", clips["Buzz"], POINT_VOLUME)
    # the swarm's sources sit 8 m out: full volume at the hub, silent past 18 m, well before the stations. -36 dB here
    # is the HRTF demo's swarm level (-30 dB, 6 dB down by distance there)
    add_event("Swarm", clips["Swarm"], -36.0, min_distance=9.0, max_distance=18.0, max_instances=0)

    write(os.path.join(OUT, "Scenes", "AmbisonicsDemo.plScene"), scene_document(events, mixer))


if __name__ == "__main__":
    main()
