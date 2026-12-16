using PlasmaBuild.Core.Configuration;
using PlasmaBuild.Core.Rules;

// PlasmaAudio changes to upstream: miniaudio.h includes <aaudio/AAudio.h> instead of <AAudio/AAudio.h> (the NDK's include
// folder is lowercase), so the Android build, which links AAudio directly through MA_NO_RUNTIME_LINKING, also compiles on
// case-sensitive Linux and macOS hosts.
public class MiniAudioModule : ModuleRules
{
    public MiniAudioModule(BuildContext context) : base(context)
    {
        Type = ModuleType.ThirdParty;
        SourceDirectory = "ThirdParty/MiniAudio";

        PublicIncludePaths.Add("..");
        PublicDefinitions.Add("BUILDSYSTEM_ENABLE_MINIAUDIO_SUPPORT");
        PublicDefinitions.Add("MA_DLL");

        PrivateDefinitions.Add("MA_NO_ENCODING");
        PrivateDefinitions.Add("MA_NO_GENERATION");

        // Custom backends stay compiled in: platform plugins bring their own output through plAudioCustomBackend. WinMM
        // and DirectSound are loaded at run time like WASAPI, so offering them costs no link dependency.

        CStandard = CStandard.C17;
        TreatWarningsAsErrors = false;

        ConfigureForPlatform(TargetPlatform.Windows, () =>
        {
            PublicSystemLibraries.Add("ole32");
            PublicSystemLibraries.Add("avrt");
            PublicSystemLibraries.Add("user32");
        });

        // Android plays through AAudio, with OpenSL ES as the fallback. Both are linked directly (API level 29 has them)
        // rather than opened at run time, which fails for libOpenSLES.so on some devices.
        ConfigureForPlatform(TargetPlatform.Android, () =>
        {
            PrivateDefinitions.Add("MA_NO_RUNTIME_LINKING");
            PublicSystemLibraries.Add("aaudio");
            PublicSystemLibraries.Add("OpenSLES");
        });

        PlasmaPackageSdk.ConfigureThirdPartyModule(this, context);
    }
}
