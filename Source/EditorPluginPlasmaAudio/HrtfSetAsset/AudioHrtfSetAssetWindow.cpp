#include <EditorPluginPlasmaAudio/EditorPluginPlasmaAudioPCH.h>

#include <EditorFramework/Assets/AssetDocument.h>
#include <EditorFramework/EngineShell/AssetDocumentContent.h>
#include <EditorPluginPlasmaAudio/EngineUi/AudioShellPanels.h>
#include <EditorPluginPlasmaAudio/HrtfSetAsset/AudioHrtfSetAssetWindow.h>
#include <EditorPluginPlasmaAudio/HrtfSetAsset/AudioHrtfSetView.h>

plAudioHrtfSetAssetDocumentWindow::plAudioHrtfSetAssetDocumentWindow(plDocument* pDocument)
  : plDocumentWindow(pDocument)
{
  SetMenuBarActions("AudioHrtfSetAssetMenuBar");
  SetToolBarActions("AudioHrtfSetAssetToolBar");

  // HRTF Set: what the set holds over the asset's status and grid
  {
    plEditorUiAudioShellStack* pMain = AddPanel<plEditorUiAudioShellStack>({"AudioHrtfSetAssetDockWidget", "HRTF Set"});
    pMain->SetSeparators(true);

    auto* pView = static_cast<plEditorUiAudioHrtfSet*>(pMain->AddOwnedPart(PL_DEFAULT_NEW(plEditorUiAudioHrtfSet, static_cast<plAssetDocument*>(pDocument)), 0.0f));

    // the view takes two thirds, but never less than it needs; the grid gets the rest
    pMain->SetExtentSource(pView, [](float fLength)
      { return plMath::Max(plEditorUiAudioHrtfSet::GetMinimumHeight(), fLength * 0.66f); });

    pMain->AddOwnedPart(PL_DEFAULT_NEW(plEditorUiAssetProperties, static_cast<plAssetDocument*>(pDocument), this), 0.0f);
  }

  pDocument->GetSelectionManager()->SetSelection(pDocument->GetObjectManager()->GetRootObject()->GetChildren()[0]);
}

void plAudioHrtfSetAssetDocumentWindow::ArrangePanels(plEditorUiDockManager& ref_panels)
{
  PL_IGNORE_UNUSED(ref_panels);
}
