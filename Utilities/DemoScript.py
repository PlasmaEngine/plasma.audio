"""Writes a sample's copy of the spatial audio demo script (Scripts/SpatialAudioDemo.as) and its AngelScript asset.

Samples/HrtfDemo/Scripts/SpatialAudioDemo.as is the original. GenerateAmbisonicsDemo.py and GenerateOcclusionDemo.py
call write_demo_script() with their sample's settings, which replace the block between "// Settings." and
"// End of the settings." in their copy.

Usage: python DemoScript.py   (rewrites the HRTF demo's SpatialAudioDemo.plAngelScriptAsset)
"""

import os
import re

from GenerateAudioGraphSamples import Writer, ddl_string, document, guid_pair, header, pair_to_string, u4, var_array

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, ".."))
SOURCE = os.path.join(ROOT, "Samples", "HrtfDemo", "Scripts", "SpatialAudioDemo.as")

CLASS_NAME = "SpatialAudioDemo"
SCRIPT_FILE = "Scripts/SpatialAudioDemo.as"


def settings_block(show_labels, sound_field_keys, swarm_event, swarm_count, swarm_radius):
    return "\n".join([
        "    bool ShowLabels = %s;" % ("true" if show_labels else "false"),
        "    bool SoundFieldKeys = %s;" % ("true" if sound_field_keys else "false"),
        '    plString SwarmEvent = "%s";' % swarm_event,
        "    int SwarmCount = %d;" % swarm_count,
        "    float SwarmRadius = %sf;" % repr(float(swarm_radius)),
    ])


def script_text(settings):
    with open(SOURCE, encoding="utf-8") as f:
        text = f.read()

    if settings is None:
        return text

    pattern = re.compile(r"(    // their own values here\.\n)(.*?)(\n    // End of the settings\.)", re.S)
    if not pattern.search(text):
        raise SystemExit("%s has no settings block" % SOURCE)
    return pattern.sub(lambda m: m.group(1) + settings + m.group(3), text, count=1)


def asset_document(key):
    """The AngelScript asset of the sample's script; key keeps its GUIDs apart from the other samples'."""
    doc_id = guid_pair("%s:script" % key)
    meta_id = guid_pair("%s:script-meta" % key)
    props_id = guid_pair("%s:script:props" % key)
    root_id = guid_pair("%s:script:root" % key)

    objects = Writer()
    objects.obj(root_id, "plDocumentRoot", 1, [var_array("Children", ["Uuid{%s}" % u4(props_id)])], name="ObjectTree")
    objects.obj(props_id, "plAngelScriptAssetProperties", 1, [
        's %%ClassName{"%s"}' % CLASS_NAME,
        's %Code{""}',
        "VarArray %Dependencies{}",
        "VarArray %Parameters{}",
        's %Source{"plAngelScriptCodeMode::FromFile"}',
        "s %%SourceFile{%s}" % ddl_string(SCRIPT_FILE),
    ])
    content = objects.text()

    head = header(doc_id, "AngelScript", meta_id, [], [SCRIPT_FILE], content)
    head.obj(meta_id, "plExposedParameters", 4, ["VarArray %Parameters{}", "Uuid %SubAssetGuid{u4{0,0}}"])
    return document(head.text(), content), pair_to_string(doc_id)


def write_demo_script(sample_dir, key, settings=None):
    """Writes Scripts/SpatialAudioDemo.as (when settings are given) and its asset into the sample; returns the asset's
    GUID, which a scene's plScriptComponent names as its ScriptClass."""
    scripts = os.path.join(sample_dir, "Scripts")
    os.makedirs(scripts, exist_ok=True)

    if settings is not None:
        with open(os.path.join(scripts, "SpatialAudioDemo.as"), "w", encoding="utf-8", newline="\n") as f:
            f.write(script_text(settings))

    text, guid = asset_document(key)
    with open(os.path.join(scripts, "SpatialAudioDemo.plAngelScriptAsset"), "w", encoding="utf-8", newline="\n") as f:
        f.write(text)
    print("wrote", os.path.join(scripts, "SpatialAudioDemo.plAngelScriptAsset"))
    return guid


def script_component(scene, key, script_guid):
    """The plScriptComponent that runs the script, for a generator's Scene."""
    scene.package_deps.add(script_guid)
    return scene.component(key, "plScriptComponent", 3, [
        "b %HandleGlobalEvents{0}",
        "VarDict %Parameters{}",
        "b %PassThroughUnhandledEvents{0}",
        "s %%ScriptClass{%s}" % ddl_string(script_guid),
        "Time %UpdateInterval{d{0}}",
    ])


if __name__ == "__main__":
    print("HRTF demo script asset:", write_demo_script(os.path.join(ROOT, "Samples", "HrtfDemo"), "hrtfdemo"))
