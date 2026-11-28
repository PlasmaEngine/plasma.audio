# Third-party notices

PlasmaAudio (`plasma.audio`) is MIT licensed. It compiles the following third-party code into its plugin binaries.

| Component | Version | Location | License |
| --- | --- | --- | --- |
| miniaudio | 0.11.22 | `ThirdParty/MiniAudio` | Public domain (Unlicense) or MIT No Attribution, at your choice. The full text is at the end of `miniaudio.h`. |
| Opus (libopus) | 1.5.2 | `ThirdParty/Opus` | BSD 3-Clause. The full text and patent grants are in `ThirdParty/Opus/COPYING`. |
| PFFFT | bitbucket.org/jpommier/pffft master (2026-11-28) | `ThirdParty/pffft` | FFTPACKv5 licence (BSD-style), copyright 2004 UCAR and 2013 Julien Pommier. The full text is in `ThirdParty/pffft/LICENSE.txt`. |

The Opus license requires the copyright notice, conditions and disclaimer to be reproduced in the documentation or other materials of a binary distribution. Ship `ThirdParty/Opus/COPYING` (or this file plus that text) with any game that includes the PlasmaAudio runtime.

The PFFFT license likewise requires its copyright notices, conditions and disclaimer in the documentation of a binary distribution. Ship `ThirdParty/pffft/LICENSE.txt` alongside the Opus text.
