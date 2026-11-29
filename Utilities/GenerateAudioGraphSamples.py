"""Generates the Audio Graph sample content into a project.

Reads Samples/AudioGraphDemo/Graphs.json and writes, under <project>/GraphDemo:
  Graphs/<name>.plAudioGraphAsset   one Audio Graph per sample
  Events/<name>.plAudioEventAsset   an event per graph: one instrument that plays it, its inputs as event parameters
  Scenes/AudioGraphDemo.plScene     the project's Scenes/AudioTest.plScene with a station per event

The project needs the clips the samples name (DoorBump, Hum110, Tone440 as Sounds/*.plAudioClipAsset; see CLIP_FILES)
and Scenes/AudioTest.plScene for the scene's layout, light and camera.

The files are written the way hand-authored assets are: an empty Types block, a fixed non-zero hash. The editor
transforms each once; to edit one, open and save it in the editor first (it then becomes a normal document).

Usage: python Utilities/GenerateAudioGraphSamples.py <project dir> [--copy-to <dir>]
"""

import argparse
import json
import os
import re
import shutil
import struct
import uuid
import zlib

ROOT = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
SPEC = os.path.join(ROOT, "Samples", "AudioGraphDemo", "Graphs.json")

CLIP_FILES = {
    "DoorBump": "Sounds/77525__superex1110__door-bump-1.plAudioClipAsset",
    "Hum110": "Sounds/Hum110.plAudioClipAsset",
    "Tone440": "Sounds/Tone440.plAudioClipAsset",
}

# the document root of every editor document has this id
DOCUMENT_ROOT_ID = (18096612296587978288, 6449934965513159559)
NAMESPACE = uuid.UUID("5d0f3e5c-2b4a-4f0e-9a39-8c1b1d6a0a11")


# ----------------------------------------------------------------------------------------------
# DDL values

def guid_pair(name):
    """A stable GUID for a name, as the (a, b) pair DDL writes: b packs the first three fields, a is the last 8 bytes
    little endian."""
    u = uuid.uuid5(NAMESPACE, name)
    f = u.fields
    b = f[0] | (f[1] << 32) | (f[2] << 48)
    a = int.from_bytes(u.bytes[8:16], "little")
    return (a, b)


def pair_to_string(pair):
    a, b = pair
    d1 = b & 0xFFFFFFFF
    d2 = (b >> 32) & 0xFFFF
    d3 = (b >> 48) & 0xFFFF
    d4 = a.to_bytes(8, "little")
    return "{ %08x-%04x-%04x-%s-%s }" % (d1, d2, d3, d4[0:2].hex(), d4[2:8].hex())


def u4(pair):
    return "u4{%d,%d}" % pair


def fhex(value):
    value = float(value)
    if value == 0.0:
        return "0"
    return "0x" + struct.pack("<f", value).hex().upper()


def prop_name(name):
    return "%" + (name if re.fullmatch(r"[A-Za-z_][A-Za-z0-9_:]*", name) else "'" + name + "'")


def ident(text):
    return re.sub(r"[^A-Za-z0-9]", "", text)


def ddl_string(text):
    return '"' + text.replace("\\", "\\\\").replace('"', '\\"') + '"'


class Writer:
    def __init__(self):
        self.lines = []

    def obj(self, id_pair, type_name, version, props, name=None):
        self.lines.append("o\n{")
        self.lines.append("\tUuid %%id{%s}" % u4(id_pair))
        self.lines.append('\ts %%t{"%s"}' % type_name)
        self.lines.append("\tu3 %%v{%d}" % version)
        if name:
            self.lines.append('\ts %%n{"%s"}' % name)
        self.lines.append("\tp\n\t{")
        for line in props:
            self.lines.append("\t\t" + line.replace("\n", "\n\t\t"))
        self.lines.append("\t}\n}")

    def text(self):
        return "\n".join(self.lines)


def var_array(name, items):
    if not items:
        return "VarArray %s{}" % prop_name(name)
    return "VarArray %s\n{\n%s\n}" % (prop_name(name), "\n".join("\t" + i for i in items))


def document(header_objects, objects):
    return "HeaderV2\n{\n%s\n}\nObjects\n{\n%s\n}\nTypes\n{\n}\n" % (header_objects, objects)


def header(doc_id, asset_type, meta_id, package_deps, references, content=""):
    """content: the document's objects; its hash goes into the header, so a changed sample transforms again."""
    w = Writer()
    w.obj(doc_id, "plAssetDocumentInfo", 2, [
        's %%AssetType{"%s"}' % asset_type,
        var_array("Dependencies", ['s{%s}' % ddl_string(d) for d in references]),
        "Uuid %%DocumentID{%s}" % u4(doc_id),
        "u4 %%Hash{%d}" % (((doc_id[0] ^ doc_id[1]) ^ zlib.crc32(content.encode("utf-8"))) & 0xFFFFFFFF | 1),
        var_array("MetaInfo", ["Uuid{%s}" % u4(meta_id)] if meta_id else []),
        "VarArray %Outputs{}",
        var_array("PackageDeps", ['s{%s}' % ddl_string(d) for d in package_deps]),
        var_array("References", ['s{%s}' % ddl_string(d) for d in references]),
    ], name="Header")
    return w


# ----------------------------------------------------------------------------------------------
# graphs

def read_document_id(path):
    with open(path, encoding="utf-8") as f:
        m = re.search(r"DocumentID\{u4\{(\d+),(\d+)\}\}", f.read())
    if not m:
        raise RuntimeError("no DocumentID in " + path)
    return (int(m.group(1)), int(m.group(2)))


def graph_document(graph, clips):
    name = graph["name"]
    doc_id = guid_pair("graph:" + name)
    meta_id = guid_pair("graph-meta:" + name)
    ids = {n["id"]: guid_pair("graph:%s:node:%s" % (name, n["id"])) for n in graph["nodes"]}

    used_clips = []
    used_graphs = []
    objects = Writer()
    children = []

    for node in graph["nodes"]:
        node_id = ids[node["id"]]
        x, y = node.get("pos", [0, 0])
        pos = "Vec2 %%Node::Pos{f{%s,%s}}" % (fhex(x), fhex(y))
        children.append(node_id)

        if node["type"] == "Graph Inputs":
            input_ids = []
            for inp in graph.get("inputs", []):
                input_id = guid_pair("graph:%s:input:%s" % (name, inp["name"]))
                input_ids.append(input_id)
                objects.obj(input_id, "plAudioGraphInputProperty", 1, [
                    "s %%Name{%s}" % ddl_string(inp["name"]),
                    's %%Type{"plAudioGraphInputKind::%s"}' % inp.get("type", "Float"),
                    "f %%Default{%s}" % fhex(inp.get("default", 0)),
                    "f %%Min{%s}" % fhex(inp.get("min", 0)),
                    "f %%Max{%s}" % fhex(inp.get("max", 1)),
                ])
            objects.obj(node_id, "plAudioGraphInputsNode", 1, [var_array("Inputs", ["Uuid{%s}" % u4(i) for i in input_ids]), pos])
            continue

        if node["type"] == "Graph Outputs":
            objects.obj(node_id, "plAudioGraphOutputsNode", 1, [
                "b %%OneShot{%d}" % (1 if graph.get("oneShot", True) else 0),
                "b %%Stereo{%d}" % (1 if graph.get("stereo", False) else 0),
                pos,
            ])
            continue

        props = []
        for key, value in node.get("values", {}).items():
            if isinstance(value, bool):
                props.append("b %s{%d}" % (prop_name(key), 1 if value else 0))
            elif isinstance(value, (int, float)):
                props.append("f %s{%s}" % (prop_name(key), fhex(value)))
            elif key.startswith("Clip"):
                guid = clips[value]
                used_clips.append(guid)
                props.append("s %s{%s}" % (prop_name(key), ddl_string(guid)))
            elif node["type"] == "Subgraph" and key == "Graph":
                # another sample graph, by name: its asset GUID (a transform dependency of this graph)
                guid = pair_to_string(guid_pair("graph:" + value))
                used_graphs.append(guid)
                props.append("s %s{%s}" % (prop_name(key), ddl_string(guid)))
            else:
                enum = "plAudioGraphEnum_%s_%s::%s" % (ident(node["type"]), ident(key), ident(value))
                props.append("s %s{%s}" % (prop_name(key), ddl_string(enum)))
        props.append(pos)
        objects.obj(node_id, "plAudioGraphNode_" + ident(node["type"]), 1, props)

    for i, (src, src_pin, dst, dst_pin) in enumerate(graph["links"]):
        link_id = guid_pair("graph:%s:link:%d" % (name, i))
        children.append(link_id)
        objects.obj(link_id, "plDocumentObject_ConnectionBase", 1, [
            "Uuid %%Source{%s}" % u4(ids[src]),
            "s %%SourcePin{%s}" % ddl_string(src_pin),
            "Uuid %%Target{%s}" % u4(ids[dst]),
            "s %%TargetPin{%s}" % ddl_string(dst_pin),
        ])

    objects.obj(DOCUMENT_ROOT_ID, "plDocumentRoot", 1, [var_array("Children", ["Uuid{%s}" % u4(c) for c in children])], name="ObjectTree")

    used_clips = sorted(set(used_clips))
    head = header(doc_id, "Audio Graph", meta_id, used_clips, sorted(set(used_graphs)), objects.text())
    inputs = graph.get("inputs", [])
    head.obj(meta_id, "plAudioGraphAssetMetaInfo", 1, [
        var_array("InputDefaults", ["f{%s}" % fhex(i.get("default", 0)) for i in inputs]),
        var_array("InputNames", ["s{%s}" % ddl_string(i["name"]) for i in inputs]),
        var_array("InputTypes", ["s{%s}" % ddl_string(i.get("type", "Float")) for i in inputs]),
        "b %%OneShot{%d}" % (1 if graph.get("oneShot", True) else 0),
        "b %%Stereo{%d}" % (1 if graph.get("stereo", False) else 0),
    ])
    return document(head.text(), objects.text()), pair_to_string(doc_id)


# ----------------------------------------------------------------------------------------------
# events

def event_document(graph, graph_guid):
    name = graph["name"]
    doc_id = guid_pair("event:" + name)
    meta_id = guid_pair("event-meta:" + name)
    props_id = guid_pair("event:%s:props" % name)
    instrument_id = guid_pair("event:%s:instrument" % name)
    entry_id = guid_pair("event:%s:entry" % name)
    ev = graph.get("event", {})

    objects = Writer()
    objects.obj(entry_id, "plAudioEventPlaylistEntry", 1, [
        "s %%Graph{%s}" % ddl_string(graph_guid),
        's %Event{""}',
        's %Clip{""}',
        's %File{""}',
        "f %%Weight{%s}" % fhex(1.0),
    ])

    parameter_ids = []
    for inp in graph.get("inputs", []):
        if inp.get("type") == "Trigger":
            continue
        pid = guid_pair("event:%s:param:%s" % (name, inp["name"]))
        parameter_ids.append(pid)
        objects.obj(pid, "plAudioEventParameter", 1, [
            "s %%Name{%s}" % ddl_string(inp["name"]),
            "f %%Min{%s}" % fhex(inp.get("min", 0)),
            "f %%Max{%s}" % fhex(inp.get("max", 1)),
            "f %%Default{%s}" % fhex(inp.get("default", 0)),
            "f %%SeekSpeed{%s}" % fhex(0),
        ])

    objects.obj(instrument_id, "plAudioEventInstrument", 1, [
        "b %%Loop{%d}" % (1 if ev.get("loop", True) else 0),
        "f %%MaxRetriggerDelay{%s}" % fhex(ev.get("retriggerMax", 0)),
        "f %%MinRetriggerDelay{%s}" % fhex(ev.get("retriggerMin", 0)),
        "b %Mute{0}",
        "s %%Name{%s}" % ddl_string(name),
        "f %Pitch{0}",
        "f %PitchRandomization{0}",
        var_array("Playlist", ["Uuid{%s}" % u4(entry_id)]),
        's %PlaylistMode{"plAudioEventPlaylistMode::Random"}',
        "f %StartDelay{0}",
        's %SwitchState{""}',
        "f %Volume{0}",
        "f %VolumeRandomization{0}",
    ])

    objects.obj(props_id, "plAudioEventAssetProperties", 1, [
        "VarArray %Automations{}",
        "f %Cooldown{0}",
        "f %DopplerFactor{0}",
        "f %FadeIn{0}",
        var_array("Instruments", ["Uuid{%s}" % u4(instrument_id)]),
        "f %%LoopEnd{%s}" % fhex(1.0),
        "b %LoopRegion{0}",
        "f %LoopStart{0}",
        "f %%MaxDistance{%s}" % fhex(ev.get("maxDistance", 6.0)),
        "u1 %MaxInstances{8}",
        "f %%MinDistance{%s}" % fhex(ev.get("minDistance", 1.0)),
        's %OutputBus{"SFX"}',
        var_array("Parameters", ["Uuid{%s}" % u4(p) for p in parameter_ids]),
        "u1 %Priority{128}",
        "f %%Rolloff{%s}" % fhex(1.0),
        "b %Spatialize{1}",
        's %Stealing{"plAudioEventStealingMode::Oldest"}',
        "f %%StopFadeOut{%s}" % fhex(0.1),
        's %VirtualMode{"plAudioEventVirtualMode::Resume"}',
    ])
    objects.obj(DOCUMENT_ROOT_ID, "plDocumentRoot", 1, [var_array("Children", ["Uuid{%s}" % u4(props_id)])], name="ObjectTree")

    head = header(doc_id, "Audio Event", meta_id, [graph_guid], [graph_guid], objects.text())
    head.obj(meta_id, "plAudioEventAssetMetaInfo", 1, [
        var_array("Parameters", ["s{%s}" % ddl_string(i["name"]) for i in graph.get("inputs", []) if i.get("type") != "Trigger"]),
        "VarArray %SwitchStates{}",
    ])
    return document(head.text(), objects.text()), pair_to_string(doc_id)


# ----------------------------------------------------------------------------------------------
# scene

def scene_document(template_text, stations):
    """The template scene with its own document id, its emitter silenced and a station per sample event."""
    doc_id = guid_pair("scene:AudioGraphDemo")
    old = re.search(r"DocumentID\{u4\{(\d+),(\d+)\}\}", template_text)
    old_pair = "u4{%s,%s}" % (old.group(1), old.group(2))
    text = template_text.replace(old_pair, u4(doc_id))
    text = re.sub(r"u4 %Hash\{\d+\}", "u4 %%Hash{%d}" % ((doc_id[0] ^ doc_id[1]) | 1), text, count=1)

    # the template's emitter plays Hum110 everywhere: the demo starts it off
    text = text.replace("b %PlayOnActivate{1}", "b %PlayOnActivate{0}")

    mesh = re.search(r's %Mesh\{"([^"]*)"\}', text).group(1)
    material = re.search(r'VarArray %Materials\s*\{\s*s\{"([^"]*)"\}', text).group(1)

    objects = Writer()
    roots = []
    for i, (name, event_guid, rtpcs, colour) in enumerate(stations):
        x = (i - (len(stations) - 1) / 2.0) * 6.0
        go_id = guid_pair("scene:station:" + name)
        trigger_id = guid_pair("scene:station:%s:trigger" % name)
        mesh_id = guid_pair("scene:station:%s:mesh" % name)
        rtpc_ids = []

        objects.obj(trigger_id, "plAudioTriggerComponent", 3, [
            "b %Active{1}",
            "b %LoadOnInit{1}",
            "b %Looping{1}",
            "u1 %OcclusionCollisionLayer{0}",
            's %OnFinishedAction{"plOnComponentFinishedAction::None"}',
            "b %PlayOnActivate{1}",
            "s %%PlayTrigger{%s}" % ddl_string(event_guid),
            's %SoundObstructionType{"plAudioSystemSoundObstructionType::None"}',
            's %StopTrigger{""}',
        ])
        for rtpc_name, value in rtpcs:
            rid = guid_pair("scene:station:%s:rtpc:%s" % (name, rtpc_name))
            rtpc_ids.append(rid)
            objects.obj(rid, "plAudioRtpcComponent", 1, [
                "b %Active{1}",
                "f %%InitialValue{%s}" % fhex(value),
                "s %%Rtpc{%s}" % ddl_string(rtpc_name),
            ])
        objects.obj(mesh_id, "plMeshComponent", 3, [
            "b %Active{1}",
            "Color %%Color{f{%s,%s,%s,%s}}" % tuple(fhex(c) for c in colour + (1.0,)),
            var_array("Materials", ['s{%s}' % ddl_string(material)]),
            "s %%Mesh{%s}" % ddl_string(mesh),
            's %ShadowCastMode{"plShadowCastMode::Normal"}',
            "f %SortingDepthOffset{0}",
        ])
        objects.obj(go_id, "plGameObject", 1, [
            "b %Active{1}",
            "VarArray %Children{}",
            var_array("Components", ["Uuid{%s}" % u4(c) for c in [mesh_id, trigger_id] + rtpc_ids]),
            's %GlobalKey{""}',
            "Vec3 %%LocalPosition{f{%s,%s,%s}}" % (fhex(x), fhex(4.0), fhex(0.5)),
            "Quat %%LocalRotation{f{0,0,0,%s}}" % fhex(1.0),
            "Vec3 %%LocalScaling{f{%s,%s,%s}}" % (fhex(1.0), fhex(1.0), fhex(1.0)),
            "f %%LocalUniformScaling{%s}" % fhex(0.5),
            's %Mode{"plObjectMode::Automatic"}',
            "s %%Name{%s}" % ddl_string("Station " + name),
            var_array("Tags", ['s{"CastShadow"}']),
        ])
        roots.append(go_id)

    # the new objects go before the scene root; the root lists the stations
    root_marker = "\tUuid %%id{%s}\n\ts %%t{\"plSceneDocumentRoot\"}" % u4(DOCUMENT_ROOT_ID)
    root_at = text.index(root_marker)
    root_obj = text.rindex("o\n{\n", 0, root_at)
    text = text[:root_obj] + objects.text() + "\n" + text[root_obj:]

    children_at = text.index("VarArray %Children", text.index(root_marker))
    brace = text.index("{", children_at) + 1
    text = text[:brace] + "".join("\n\t\t\tUuid{%s}" % u4(r) for r in roots) + text[brace:]
    return text


# ----------------------------------------------------------------------------------------------

def write(path, text):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)
    print("wrote", path)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("project", help="project directory (with Sounds/ and Scenes/AudioTest.plScene)")
    parser.add_argument("--copy-to", help="also copy the generated GraphDemo folder here")
    args = parser.parse_args()

    with open(SPEC, encoding="utf-8") as f:
        spec = json.load(f)

    clips = {name: pair_to_string(read_document_id(os.path.join(args.project, rel))) for name, rel in CLIP_FILES.items()}
    out = os.path.join(args.project, "GraphDemo")

    stations = []
    colours = [(0.9, 0.6, 0.2), (0.9, 0.2, 0.2), (0.8, 0.8, 0.8), (0.2, 0.6, 0.9), (0.4, 0.9, 0.4)]
    for i, graph in enumerate(spec["graphs"]):
        graph_text, graph_guid = graph_document(graph, clips)
        write(os.path.join(out, "Graphs", graph["name"] + ".plAudioGraphAsset"), graph_text)

        # a graph only other graphs play (as a Subgraph) has no event or station of its own
        if graph.get("event") is False:
            continue

        event_text, event_guid = event_document(graph, graph_guid)
        write(os.path.join(out, "Events", graph["name"] + ".plAudioEventAsset"), event_text)

        rtpcs = [(inp["name"], inp.get("default", 0)) for inp in graph.get("inputs", []) if inp.get("type") != "Trigger"]
        stations.append((graph["name"], event_guid, rtpcs, colours[len(stations) % len(colours)]))

    with open(os.path.join(args.project, "Scenes", "AudioTest.plScene"), encoding="utf-8") as f:
        template = f.read()
    write(os.path.join(out, "Scenes", "AudioGraphDemo.plScene"), scene_document(template, stations))

    if args.copy_to:
        dst = os.path.join(args.copy_to, "GraphDemo")
        if os.path.isdir(dst):
            shutil.rmtree(dst)
        shutil.copytree(out, dst)
        print("copied to", dst)


if __name__ == "__main__":
    main()
