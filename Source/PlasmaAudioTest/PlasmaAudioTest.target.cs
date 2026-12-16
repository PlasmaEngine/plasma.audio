using System.IO;
using PlasmaBuild.Core.Configuration;
using PlasmaBuild.Core.Rules;

public class PlasmaAudioTestTarget : TargetRules
{
    public PlasmaAudioTestTarget(BuildContext context) : base(context)
    {
        Type = TargetType.Executable;
        OutputName = "PlasmaAudioTest";
        // Kept out of the package binary directory: that directory is what a local install copies into a
        // project and what the publisher draws the platform components from. The test resolves the plugin
        // and engine DLLs through PATH.
        OutputDirectory = Path.Combine(context.ProjectRoot, "Bin", "Tests", $"{context.Platform}_x64_{context.Configuration}");
        UsePCHFiles = true;
        // The test files keep many file-local helpers with the same names (Report, Emitter, BudgetScope, ...), which
        // clash when unity batches them together, so every file compiles on its own.
        UseUnityBuild = false;
        UseIncrementalLinking = true;
        GenerateDebugInfo = true;

        // The tests run on the desktop, next to the editor build of the package.
        SupportedPlatforms.Remove(TargetPlatform.Android);
        Enabled = context.Platform != TargetPlatform.Android;
        DisabledReason = "The PlasmaAudio tests run on the desktop; build the runtime targets for Android.";

        // miniaudio is compiled into (and exported from) plPlasmaAudioPlugin, so the test binds to that copy
        // instead of building its own: the offline ma_engine it creates is driven by the plugin's code.
        TargetDependencies.Add("PlasmaAudioPlugin");
        ExtraModules.Add("PlasmaAudioTestModule");
    }
}
