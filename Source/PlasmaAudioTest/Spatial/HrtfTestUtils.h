#pragma once

#include <Foundation/IO/FileSystem/FileSystem.h>
#include <Foundation/IO/MemoryStream.h>
#include <Foundation/IO/OSFile.h>
#include <PlasmaAudioPlugin/Spatial/AudioHrtfSet.h>

namespace plHrtfTestUtils
{
  /// \brief The package's built-in set, read from the source tree next to the test binary (Bin/Tests/<config>/).
  inline plString GetBuiltInSetPath()
  {
    plStringBuilder sPath = plOSFile::GetApplicationDirectory();
    sPath.AppendPath("../../../Assets/Hrtf/Default.plAudioHrtf");
    sPath.MakeCleanPath();
    return sPath;
  }

  inline plResult ReadBuiltInFile(plDynamicArray<plUInt8>& out_bytes)
  {
    plOSFile file;
    PL_SUCCEED_OR_RETURN(file.Open(GetBuiltInSetPath(), plFileOpenMode::Read));
    file.ReadAll(out_bytes);
    return out_bytes.IsEmpty() ? PL_FAILURE : PL_SUCCESS;
  }

  /// \brief Mounts the package's Assets folder as ":plasma.audio/", as an installed package is, so the backend finds
  /// the built-in set. Removed again with RemoveDataDirectoryGroup("HrtfTestAssets").
  inline plResult MountPackageAssets()
  {
    plStringBuilder sPath = plOSFile::GetApplicationDirectory();
    sPath.AppendPath("../../../Assets");
    sPath.MakeCleanPath();
    return plFileSystem::AddDataDirectory(sPath, "HrtfTestAssets", "plasma.audio", plDataDirUsage::ReadOnly);
  }

  inline plResult LoadBuiltInSet(plAudioHrtfSet& out_set)
  {
    plDynamicArray<plUInt8> bytes;
    PL_SUCCEED_OR_RETURN(ReadBuiltInFile(bytes));
    plRawMemoryStreamReader reader(bytes.GetData(), bytes.GetCount());
    return out_set.Read(reader);
  }
} // namespace plHrtfTestUtils
