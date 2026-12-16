using PlasmaBuild.Core.Configuration;
using PlasmaBuild.Core.Rules;

public class EditorPluginPlasmaAudioTarget : TargetRules
{
    public EditorPluginPlasmaAudioTarget(BuildContext context) : base(context)
    {
        Type = TargetType.SharedLibrary;
        OutputName = "plEditorPluginPlasmaAudio";
        OutputDirectory = PlasmaPackageSdk.PackageBinaryDirectory(context);
        UsePCHFiles = true;
        UseUnityBuild = true;
        UseAdaptiveUnityBuild = true;
        UseIncrementalLinking = true;

        // Editor plugins load only into the editor, so an Android build of the package is its runtime plugins alone.
        SupportedPlatforms.Remove(TargetPlatform.Android);
        Enabled = context.Platform != TargetPlatform.Android;
        DisabledReason = "Editor plugins are built for the editor's platform only; build the runtime targets for Android.";

        TargetDependencies.Add("PlasmaAudioPlugin");
        TargetDependencies.Add("EnginePluginPlasmaAudio");
        ExtraModules.Add("EditorPluginPlasmaAudioModule");
        ExtraModules.Add("MiniAudioModule");
    }
}
