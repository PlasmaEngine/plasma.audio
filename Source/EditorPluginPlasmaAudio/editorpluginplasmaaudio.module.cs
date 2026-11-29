using PlasmaBuild.Core.Configuration;
using PlasmaBuild.Core.Rules;

public class EditorPluginPlasmaAudioModule : ModuleRules
{
    public EditorPluginPlasmaAudioModule(BuildContext context) : base(context)
    {
        PlasmaPackageSdk.ConfigurePackageModule(this, context, "Source/EditorPluginPlasmaAudio", "EditorPluginPlasmaAudioPCH.h",
            "BUILDSYSTEM_BUILDING_EDITORPLUGINPLASMAAUDIO_LIB");

        PlasmaPackageSdk.ConfigureEditorSdkConsumer(this, context);
        PublicDependencies.Add("MiniAudioModule");

        // the HRTF Set asset reads SOFA files; libmysofa (with miniz) is compiled into the editor plugin only
        PrivateDependencies.Add("LibmysofaModule");
        PlasmaPackageSdk.AddPackagePluginImport(this, context, "Source/PlasmaAudioPlugin", "plPlasmaAudioPlugin");

        // the audition messages exchanged with the engine process
        PlasmaPackageSdk.AddPackagePluginImport(this, context, "Source/EnginePluginPlasmaAudio", "plEnginePluginPlasmaAudio");

        // The clip, event and mixer windows and the Audio Profiler are engine-drawn: EditorUi and the retained UI runtime.
        PlasmaPackageSdk.AddImportLibrary(this, context, "plEditorUi");
        PlasmaPackageSdk.AddImportLibrary(this, context, "plGameUiPlugin");

        // Each editor window keeps its own file-local helpers under the same names (GatherChildrenOfProperty, layout
        // constants), which collide when the windows share a unity batch.
        UseUnityBuild = false;
    }
}
