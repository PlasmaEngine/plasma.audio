# Third-party notices

PlasmaAudio (`plasma.audio`) is MIT licensed. It compiles the following third-party code into its plugin binaries and ships the following data.

| Component | Version | Location | License |
| --- | --- | --- | --- |
| miniaudio | 0.11.22 | `ThirdParty/MiniAudio` | Public domain (Unlicense) or MIT No Attribution, at your choice. The full text is at the end of `miniaudio.h`. |
| Opus (libopus) | 1.5.2 | `ThirdParty/Opus` | BSD 3-Clause. The full text and patent grants are in `ThirdParty/Opus/COPYING`. |
| PFFFT | bitbucket.org/jpommier/pffft master (2026-11-28) | `ThirdParty/pffft` | FFTPACKv5 licence (BSD-style), copyright 2004 UCAR and 2013 Julien Pommier. The full text is in `ThirdParty/pffft/LICENSE.txt`. |
| libmysofa | 1.3.5 | `ThirdParty/libmysofa` (editor plugin only) | BSD 3-Clause, copyright 2016-2017 Symonics GmbH, Christian Hoene. The full text is in `ThirdParty/libmysofa/LICENSE.txt`. It includes the Speex resampler (`src/resampler`), BSD 3-Clause, copyright 2007-2008 Jean-Marc Valin and 2008 Thorvald Natvig, with the text in its file headers. |
| miniz | 3.1.2 | `ThirdParty/libmysofa/miniz` (editor plugin only) | MIT, copyright 2013-2014 RAD Game Tools and Valve Software, 2010-2014 Rich Geldreich and Tenacious Software LLC. The full text is in `ThirdParty/libmysofa/miniz/LICENSE.txt`. |
| SADIE II HRTF database, subject D2 (KEMAR), 48 kHz, 256 taps | v2-2 (2024-06-18) | `Assets/Hrtf/Default.plAudioHrtf` (616 of its 8802 directions, made minimum phase by `Utilities/BakeHrtf.py`) | Apache License 2.0, copyright 2018 University of York. The notice is in `Assets/Hrtf/LICENSE.txt`. |

The Opus license requires the copyright notice, conditions and disclaimer to be reproduced in the documentation or other materials of a binary distribution. Ship `ThirdParty/Opus/COPYING` (or this file plus that text) with any game that includes the PlasmaAudio runtime.

The PFFFT license likewise requires its copyright notices, conditions and disclaimer in the documentation of a binary distribution. Ship `ThirdParty/pffft/LICENSE.txt` alongside the Opus text.

libmysofa and miniz are compiled into the editor plugin only, to import SOFA files; games never contain them. An HRTF set imported from a SOFA file carries the licence of its database: the set's source text (shown in the HRTF Set window) names the file and its licence attribute.

The SADIE II data is under the Apache License 2.0, which requires a copy of the license and the attribution notice with any redistribution. `Assets/Hrtf/LICENSE.txt` holds both and ships in the package's assets next to the set; keep it with the set in a game's data.
