using PlasmaBuild.Core.Configuration;
using PlasmaBuild.Core.Rules;

// PFFFT (Julien Pommier, FFTPACK licence, see LICENSE.txt): real and complex single-precision FFTs with SSE and NEON
// paths, taken unchanged from https://bitbucket.org/jpommier/pffft (master, 2026-11-28). It backs plAudioFft and the
// partitioned convolver of the HRTF spatializer.
public class PffftModule : ModuleRules
{
    public PffftModule(BuildContext context) : base(context)
    {
        Type = ModuleType.ThirdParty;
        SourceDirectory = "ThirdParty/pffft";

        // pffft has no export annotations, so it is compiled into the consuming binary (plPlasmaAudioPlugin) instead of
        // being imported from one. Only the plugin's .cpp files include <pffft.h>; no public header of the plugin does.
        ExportsSymbols = false;
        PublicIncludePaths.Add(".");

        CStandard = CStandard.C17;
        TreatWarningsAsErrors = false;
    }
}
