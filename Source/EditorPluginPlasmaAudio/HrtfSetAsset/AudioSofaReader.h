#pragma once

#include <Foundation/Types/Status.h>
#include <PlasmaAudioPlugin/Spatial/AudioHrtfBaker.h>

/// \brief Reads the measured responses of a SOFA file (AES69, SimpleFreeFieldHRIR) with libmysofa.
///
/// Only the editor reads SOFA files: the HRTF Set asset bakes them into the .plAudioHrtf format games load.
class plAudioSofaReader
{
public:
  /// \brief The responses, their directions in listener space (+x forward, +y right, +z up) and the sample rate.
  ///
  /// Delays the file stores apart from the responses (Data.Delay) are applied to them, rounded to whole frames. The
  /// name is the database and listener name of the file; the source names the file and its licence and title.
  static plStatus Read(plStringView sAbsolutePath, plAudioHrtfMeasurements& out_measurements);
};
