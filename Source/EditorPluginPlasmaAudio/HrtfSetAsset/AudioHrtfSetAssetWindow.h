#pragma once

#include <GuiFoundation/DocumentWindow/DocumentWindow.h>

class plEditorUiDockManager;

/// \brief Audio HRTF Set editor: the engine-drawn HRTF Set panel (directions, responses, magnitudes) over the asset's
/// status and property grid.
///
/// The panel: "AudioHrtfSetAssetDockWidget".
class plAudioHrtfSetAssetDocumentWindow : public plDocumentWindow
{
public:
  plAudioHrtfSetAssetDocumentWindow(plDocument* pDocument);

  /// The default layout of the panels: the one panel fills the document.
  static void ArrangePanels(plEditorUiDockManager& ref_panels);
};
