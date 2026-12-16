"""Generates the Occlusion Demo sample (PLASM-117) into Samples/OcclusionDemo.

Two rooms split by a concrete wall with an open doorway (an Audio Portal) and a glass window, a concrete pillar in the
first room and a wooden closet in its corner. Four looping sounds, each set to Volumetric occlusion:

  Through the Door - Shaker   in the second room, behind the wall: heard through the doorway, from the doorway
  Behind Glass - Clock        in the second room, behind the window: glass lets more through than concrete
  Behind the Pillar - Bell    in the first room, behind a thin pillar: obstructed, heard round its edges
  In the Closet - Pluck       inside a closed wooden closet: occluded by wood, which lets more through than concrete

The sounds and the mixer are the HRTF demo's (synthesised, no third-party licence), copied with their documents. The
walls are Jolt static boxes with a Concrete, Glass or Wood surface and a box mesh to see them.

The files are written the way hand-authored assets are: an empty Types block and a fixed non-zero hash. The editor
transforms each once; to edit one, open and save it in the editor first (it then becomes a normal document).

Usage: python Utilities/GenerateOcclusionDemo.py
"""

import os
import re
import shutil

from DemoScript import script_component, settings_block, write_demo_script
from GenerateAudioGraphSamples import (DOCUMENT_ROOT_ID, Writer, ddl_string, document, fhex, guid_pair, header,
                                       pair_to_string, u4, var_array, write)

ROOT = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
HRTF = os.path.join(ROOT, "Samples", "HrtfDemo")
OUT = os.path.join(ROOT, "Samples", "OcclusionDemo")

# the samples' scripts run on plasma.angelscript; raise with the samples' other pins at a release
ANGELSCRIPT_VERSION = "1.4.0"

BOX_MESH_ID = (13189293914128476065, 5705408724662980111)        # Data/Base/Meshes/Box.plMeshAsset, a 1 m cube
MATERIALS = {
    "grey": (10817288328581493472, 10953237797222606822),    # Prototyping/PrototypeGrey
    "blue": (16668297155117188942, 18156468896546969089),    # Prototyping/PrototypeBlue
    "orange": (6900282458905858111, 17049917776711640671),   # Prototyping/PrototypeOrange
    "green": (2317821950688357886, 14717174246694988980),    # Prototyping/PrototypeGreen
}

# the HRTF demo's sounds this sample uses, and where they are heard from
SOUNDS = ["Shaker", "Clock", "Bell", "Pluck"]
MIN_DISTANCE = 1.5
MAX_DISTANCE = 40.0

SURFACES = {
    # surface asset name: acoustic preset
    "Concrete": "Concrete",
    "Glass": "Glass",
    "Wood": "Wood",
}


# ----------------------------------------------------------------------------------------------
# copied documents

def read_document_id(text):
    m = re.search(r"DocumentID\{u4\{(\d+),(\d+)\}\}", text)
    return (int(m.group(1)), int(m.group(2)))


def copy_project_files():
    for rel in ["plProject", "Editor/AssetProfiles.ddl", "RuntimeConfigs/DataDirectories.ddl", "RuntimeConfigs/Tags.ddl",
                "RuntimeConfigs/Default.plProfile", "RuntimeConfigs/Linux.plProfile", "RuntimeConfigs/Android.plProfile"]:
        src = os.path.join(HRTF, rel)
        dst = os.path.join(OUT, rel)
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        shutil.copyfile(src, dst)
        print("copied", dst)

    with open(os.path.join(ROOT, "Package.plPackage"), encoding="utf-8") as f:
        audio_version = re.search(r'%Version\{"([^"]+)"\}', f.read()).group(1)

    write(os.path.join(OUT, "Editor", "Packages.ddl"),
          'Package\n{\n\tstring %%Id{"plasma.audio"}\n\tstring %%Version{"%s"}\n}\n'
          'Package\n{\n\tstring %%Id{"plasma.jolt"}\n\tstring %%Version{"1.5.0"}\n}\n'
          'Package\n{\n\tstring %%Id{"plasma.angelscript"}\n\tstring %%Version{"%s"}\n}\n' % (audio_version, ANGELSCRIPT_VERSION))
    write(os.path.join(OUT, "RuntimeConfigs", "Plugins.ddl"),
          'Plugin\n{\n\tstring %Path{"plPlasmaAudioPlugin"}\n\tbool %LoadCopy{false}\n}\n'
          'Plugin\n{\n\tstring %Path{"plJoltPlugin"}\n\tbool %LoadCopy{false}\n}\n'
          'Plugin\n{\n\tstring %Path{"plAngelScriptPlugin"}\n\tbool %LoadCopy{false}\n}\n')


def copy_sounds():
    """The clips, wavs and mixer as they are; the events with a shorter minimum distance and a new hash."""
    events = {}
    sounds = os.path.join(HRTF, "Sounds")
    for name in SOUNDS:
        for ext in [".wav", ".plAudioClipAsset"]:
            shutil.copyfile(os.path.join(sounds, name + ext), os.path.join(OUT, "Sounds", name + ext))

        with open(os.path.join(sounds, name + ".plAudioEventAsset"), encoding="utf-8") as f:
            text = f.read()
        text = re.sub(r"f %MinDistance\{[^}]*\}", "f %%MinDistance{%s}" % fhex(MIN_DISTANCE), text, count=1)
        text = re.sub(r"f %MaxDistance\{[^}]*\}", "f %%MaxDistance{%s}" % fhex(MAX_DISTANCE), text, count=1)
        doc_id = read_document_id(text)
        text = re.sub(r"u4 %Hash\{\d+\}", "u4 %%Hash{%d}" % ((doc_id[0] ^ doc_id[1] ^ 0x117) | 1), text, count=1)
        write(os.path.join(OUT, "Sounds", name + ".plAudioEventAsset"), text)
        events[name] = pair_to_string(doc_id)

    with open(os.path.join(sounds, "Audio Mixer.plAudioMixerAsset"), encoding="utf-8") as f:
        mixer_text = f.read()
    shutil.copyfile(os.path.join(sounds, "Audio Mixer.plAudioMixerAsset"), os.path.join(OUT, "Sounds", "Audio Mixer.plAudioMixerAsset"))
    return events, pair_to_string(read_document_id(mixer_text))


# ----------------------------------------------------------------------------------------------
# surfaces

def surface_document(name, preset):
    doc_id = guid_pair("occlusion:surface:" + name)
    props_id = guid_pair("occlusion:surface:%s:props" % name)

    objects = Writer()
    objects.obj(props_id, "plSurfaceResourceDescriptor", 2, [
        's %%AcousticPreset{"plSurfaceAcousticPreset::%s"}' % preset,
        's %BaseSurface{""}',
        "f %%DynamicFriction{%s}" % fhex(0.4),
        "i1 %GroundType{-1}",
        "VarArray %Interactions{}",
        's %OnCollideInteraction{""}',
        "f %%Restitution{%s}" % fhex(0.25),
        's %RollReaction{""}',
        's %SlideReaction{""}',
        "f %%SoundObstruction{%s}" % fhex(0.5),
        "f %%StaticFriction{%s}" % fhex(0.6),
    ])
    objects.obj(DOCUMENT_ROOT_ID, "plDocumentRoot", 1, [var_array("Children", ["Uuid{%s}" % u4(props_id)])], name="ObjectTree")
    head = header(doc_id, "Surface", None, [], [], objects.text())
    return document(head.text(), objects.text()), pair_to_string(doc_id)


# ----------------------------------------------------------------------------------------------
# scene

class Scene:
    def __init__(self):
        self.objects = Writer()
        self.roots = []
        self.package_deps = set()

    def game_object(self, key, name, position, components, children=(), scale=(1.0, 1.0, 1.0), tags=()):
        go_id = guid_pair("occlusion:scene:" + key)
        self.objects.obj(go_id, "plGameObject", 1, [
            "b %Active{1}",
            var_array("Children", ["Uuid{%s}" % u4(c) for c in children]),
            var_array("Components", ["Uuid{%s}" % u4(c) for c in components]),
            's %GlobalKey{""}',
            "Vec3 %%LocalPosition{f{%s,%s,%s}}" % tuple(fhex(v) for v in position),
            "Quat %%LocalRotation{f{0,0,0,%s}}" % fhex(1.0),
            "Vec3 %%LocalScaling{f{%s,%s,%s}}" % tuple(fhex(v) for v in scale),
            "f %%LocalUniformScaling{%s}" % fhex(1.0),
            's %Mode{"plObjectMode::Automatic"}',
            "s %%Name{%s}" % ddl_string(name),
            var_array("Tags", ['s{%s}' % ddl_string(t) for t in tags]),
        ])
        return go_id

    def component(self, key, type_name, version, props):
        cid = guid_pair("occlusion:scene:%s:%s" % (key, type_name))
        self.objects.obj(cid, type_name, version, ["b %Active{1}"] + props)
        return cid

    def mesh(self, key, size, colour):
        """A child object with a box mesh scaled to size (the physics stays on the unscaled parent)."""
        material = pair_to_string(MATERIALS[colour])
        self.package_deps.add(material)
        self.package_deps.add(pair_to_string(BOX_MESH_ID))
        comp = self.component(key + ":mesh", "plMeshComponent", 3, [
            "Color %%Color{f{%s,%s,%s,%s}}" % tuple(fhex(c) for c in (1.0, 1.0, 1.0, 1.0)),
            var_array("Materials", ['s{%s}' % ddl_string(material)]),
            "s %%Mesh{%s}" % ddl_string(pair_to_string(BOX_MESH_ID)),
            's %ShadowCastMode{"plShadowCastMode::Normal"}',
            "f %SortingDepthOffset{0}",
        ])
        return self.game_object(key + ":visual", "Visual", (0, 0, 0), [comp], scale=size, tags=["CastShadow"])

    def wall(self, key, name, center, half, surface, colour, root=True):
        actor = self.component(key, "plJoltStaticActorComponent", 1, ["s %%Surface{%s}" % ddl_string(surface)])
        shape = self.component(key, "plJoltShapeBoxComponent", 1, ["Vec3 %%HalfExtents{f{%s,%s,%s}}" % tuple(fhex(v) for v in half)])
        visual = self.mesh(key, tuple(2.0 * v for v in half), colour)
        go = self.game_object(key, name, center, [actor, shape], children=[visual])
        if root:
            self.roots.append(go)
        return go

    def group(self, key, name, children):
        go = self.game_object(key, name, (0, 0, 0), [], children=children)
        self.roots.append(go)
        return go

    def source(self, key, name, position, event, colour):
        self.package_deps.add(event)
        trigger = self.component(key, "plAudioTriggerComponent", 3, [
            "b %LoadOnInit{1}",
            "b %Looping{1}",
            "u1 %OcclusionCollisionLayer{0}",
            's %OnFinishedAction{"plOnComponentFinishedAction::None"}',
            "b %PlayOnActivate{1}",
            "s %%PlayTrigger{%s}" % ddl_string(event),
            's %SoundObstructionType{"plAudioSystemSoundObstructionType::MultipleRay"}',
            's %StopTrigger{""}',
        ])
        marker = self.mesh(key + ":marker", (0.3, 0.3, 0.3), colour)
        go = self.game_object(key, name, position, [trigger], children=[marker])
        self.roots.append(go)
        return go


def environment_objects(template, scene):
    """The HRTF demo's sky, sun, listener start and mixer objects, copied as they are, and the listener object."""

    def block(obj_id):
        at = template.index("\tUuid %%id{%s}" % u4(obj_id))
        start = template.rindex("o\n{\n", 0, at)
        end = template.index("\n}\n", at) + 3
        return template[start:end]

    def children_of(obj_id):
        text = block(obj_id)
        ids = re.findall(r"Uuid\{u4\{(\d+),(\d+)\}\}", text)
        return [(int(a), int(b)) for a, b in ids]

    def tree(obj_id):
        out = [obj_id]
        for child in children_of(obj_id):
            out.extend(tree(child))
        return out

    def find_object(name):
        at = template.index('\t\ts %%Name{"%s"}' % name)
        start = template.rindex("o\n{\n", 0, at)
        m = re.match(r"o\n\{\n\tUuid %id\{u4\{(\d+),(\d+)\}\}", template[start:])
        return (int(m.group(1)), int(m.group(2)))

    copied = []
    roots = []
    for name in ["Environment", "Audio Mixer", "Listener Start"]:
        obj_id = find_object(name)
        roots.append(obj_id)
        copied.extend(tree(obj_id))

    blocks = []
    for obj_id in dict.fromkeys(copied):
        text = block(obj_id).rstrip("\n")
        if '\t\ts %Name{"Listener Start"}' in text:
            # 8 m into the first room at eye height, looking along +x at the dividing wall
            text = text.replace("Vec3 %LocalPosition{f{0,0,0}}", "Vec3 %%LocalPosition{f{%s,0,%s}}" % (fhex(-8.0), fhex(1.7)))
        blocks.append(text)
    return "\n".join(blocks), roots


def scene_document(events, mixer, surfaces):
    with open(os.path.join(HRTF, "Scenes", "HrtfDemo.plScene"), encoding="utf-8") as f:
        template = f.read()

    s = Scene()
    concrete, glass, wood = surfaces["Concrete"], surfaces["Glass"], surfaces["Wood"]
    s.package_deps.update([concrete, glass, wood, mixer])

    # floor: 30 x 20 m, its top at z = 0
    s.wall("floor", "Floor", (0, 0, -0.25), (15.0, 10.0, 0.25), concrete, "grey")

    # the dividing wall at x = 0, 4 m high and 0.3 m thick, from y = -10 to 10, with a window and a doorway
    t = 0.15
    parts = [
        s.wall("wall:south", "Wall", (0, -7.5, 2.0), (t, 2.5, 2.0), concrete, "grey", root=False),
        s.wall("wall:sill", "Wall below the window", (0, -3.5, 0.5), (t, 1.5, 0.5), concrete, "grey", root=False),
        s.wall("wall:window", "Window (Glass)", (0, -3.5, 1.75), (0.03, 1.5, 0.75), glass, "blue", root=False),
        s.wall("wall:lintel", "Wall above the window", (0, -3.5, 3.25), (t, 1.5, 0.75), concrete, "grey", root=False),
        s.wall("wall:middle", "Wall", (0, 0.5, 2.0), (t, 2.5, 2.0), concrete, "grey", root=False),
        s.wall("wall:door-top", "Wall above the doorway", (0, 3.75, 3.1), (t, 0.75, 0.9), concrete, "grey", root=False),
        s.wall("wall:north", "Wall", (0, 7.25, 2.0), (t, 2.75, 2.0), concrete, "grey", root=False),
    ]

    portal = s.component("doorway", "plAudioPortalComponent", 1, [
        "Vec3 %%HalfExtents{f{%s,%s,%s}}" % (fhex(t), fhex(0.75), fhex(1.1)),
        "f %%Openness{%s}" % fhex(1.0),
    ])
    parts.append(s.game_object("doorway", "Doorway (Audio Portal)", (0, 3.75, 1.1), [portal]))
    s.group("dividing-wall", "Dividing Wall", parts)

    # a thin concrete pillar in the first room, between the listener start and the bell
    s.wall("pillar", "Pillar", (-5.5, -3.0, 2.0), (0.3, 0.3, 2.0), concrete, "grey")

    # a closed wooden closet in the first room's corner, 1.6 x 1.6 x 2.4 m, 5 cm walls
    cx, cy, w = -4.0, 6.5, 0.05
    closet = [
        s.wall("closet:front", "Closet side", (cx - 0.8, cy, 1.2), (w, 0.8, 1.2), wood, "orange", root=False),
        s.wall("closet:back", "Closet side", (cx + 0.8, cy, 1.2), (w, 0.8, 1.2), wood, "orange", root=False),
        s.wall("closet:left", "Closet side", (cx, cy - 0.8, 1.2), (0.8, w, 1.2), wood, "orange", root=False),
        s.wall("closet:right", "Closet side", (cx, cy + 0.8, 1.2), (0.8, w, 1.2), wood, "orange", root=False),
        s.wall("closet:roof", "Closet roof", (cx, cy, 2.4 + w), (0.8 + w, 0.8 + w, w), wood, "orange", root=False),
    ]
    s.group("closet", "Closet (Wood)", closet)

    # the sounds; the listener starts at (-8, 0, 1.7) looking along +x
    s.source("src:door", "Through the Door - Shaker", (7.0, 1.0, 1.2), events["Shaker"], "green")
    s.source("src:glass", "Behind Glass - Clock", (4.0, -4.0, 1.7), events["Clock"], "blue")
    s.source("src:pillar", "Behind the Pillar - Bell", (-3.0, -6.0, 1.2), events["Bell"], "green")
    s.source("src:closet", "In the Closet - Pluck", (cx, cy, 1.0), events["Pluck"], "orange")

    # the sample's script: the H key and the panel; its labels, sound field keys and swarm stay off. The game's camera
    # is the listener, as in any scene without a listener component
    script = write_demo_script(OUT, "occlusion", settings_block(False, False, "", 0, 0.0))
    panel = script_component(s, "panel", script)
    s.roots.append(s.game_object("panel", "Spatial Audio Demo (H switches headphones)", (0, 0, 0), [panel]))

    env_text, env_roots = environment_objects(template, s)

    doc_id = guid_pair("occlusion:scene")
    layer_id = guid_pair("occlusion:scene:layer")
    settings_id = guid_pair("occlusion:scene:settings")

    objects = s.objects.text() + "\n" + env_text + "\n"
    tail = Writer()
    tail.obj(layer_id, "plSceneLayer", 1, ["Uuid %%Layer{%s}" % u4(doc_id)])
    tail.obj(settings_id, "plSceneDocumentSettings", 2, [var_array("Layers", ["Uuid{%s}" % u4(layer_id)])])
    tail.obj(DOCUMENT_ROOT_ID, "plSceneDocumentRoot", 2, [
        var_array("Children", ["Uuid{%s}" % u4(r) for r in env_roots + s.roots]),
        "Uuid %%Settings{%s}" % u4(settings_id),
    ], name="ObjectTree")
    objects += tail.text()

    # the environment objects reference the sky cube map and the mixer
    deps = sorted(s.package_deps | set(re.findall(r'"(\{ [0-9a-f-]+ \})"', env_text)))
    head = header(doc_id, "Scene", None, deps, deps, objects)
    return document(head.text(), objects)


# ----------------------------------------------------------------------------------------------

def main():
    os.makedirs(os.path.join(OUT, "Sounds"), exist_ok=True)
    copy_project_files()
    events, mixer = copy_sounds()

    surfaces = {}
    for name, preset in SURFACES.items():
        text, guid = surface_document(name, preset)
        write(os.path.join(OUT, "Surfaces", name + ".plSurfaceAsset"), text)
        surfaces[name] = guid

    write(os.path.join(OUT, "Scenes", "OcclusionDemo.plScene"), scene_document(events, mixer, surfaces))


if __name__ == "__main__":
    main()
