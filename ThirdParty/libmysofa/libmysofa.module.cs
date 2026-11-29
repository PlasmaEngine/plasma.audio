using PlasmaBuild.Core.Configuration;
using PlasmaBuild.Core.Rules;

// libmysofa 1.3.5 (Christian Hoene, Symonics GmbH, BSD-3-Clause, see LICENSE.txt): reads SOFA files (HDF5) for the HRTF Set
// asset's import. Only the editor plugin uses it; shipped games load the baked .plAudioHrtf instead.
// Taken from https://github.com/hoene/libmysofa (tag v1.3.5): src/hdf, src/hrtf and src/resampler unchanged, without the
// tests. config.h and hrtf/mysofa_export.h replace the files CMake generates.
//
// gunzip.c needs zlib's inflate. miniz 3.1.2 (Rich Geldreich, MIT, see miniz/LICENSE.txt), taken unchanged from the
// amalgamated release of https://github.com/richgel999/miniz, provides it under zlib's names; zlib/zlib.h includes it.
public class LibmysofaModule : ModuleRules
{
    public LibmysofaModule(BuildContext context) : base(context)
    {
        Type = ModuleType.ThirdParty;
        SourceDirectory = "ThirdParty/libmysofa";

        // no export annotations: compiled into the consuming binary (plEditorPluginPlasmaAudio). Consumers include <mysofa.h>.
        ExportsSymbols = false;
        PublicIncludePaths.Add("src/hrtf");

        PrivateIncludePaths.Add("src");
        PrivateIncludePaths.Add("zlib");
        PrivateIncludePaths.Add("miniz");

        // several translation units define file-local helpers with the same names
        UseUnityBuild = false;

        CStandard = CStandard.C17;
        TreatWarningsAsErrors = false;

        ConfigureForPlatform(TargetPlatform.Windows, () =>
        {
            PrivateDefinitions.Add("_CRT_SECURE_NO_WARNINGS");
            AdditionalCompilerFlags.Add("/wd4244");
            AdditionalCompilerFlags.Add("/wd4267");
            AdditionalCompilerFlags.Add("/wd4996");
        });
    }
}
