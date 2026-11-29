#pragma once

#include <EditorUi/Content.h>
#include <GameUiPlugin/Elements/UiDrawList.h>
#include <PlasmaAudioPlugin/Spatial/AudioHrtfSet.h>

class plAssetDocument;
struct plAssetCuratorEvent;
struct plEditorUiPointerEvent;

/// \brief The HRTF SET panel, engine-drawn: what the transformed set holds.
///
/// - a map of the measured directions (azimuth across, elevation up; the front in the middle), click one to select it;
/// - the left and right impulse responses of the selected direction, and its interaural delay;
/// - their magnitude responses in dB over a log frequency axis.
///
/// It reads the asset's transformed output and reads it again when the asset is transformed. Before the first
/// transform, or when it failed, it says so.
class plEditorUiAudioHrtfSet : public plEditorUiContent
{
public:
  explicit plEditorUiAudioHrtfSet(plAssetDocument* pDocument);
  ~plEditorUiAudioHrtfSet() override;

  /// The least height that shows the whole panel.
  static float GetMinimumHeight();

  plString GetToolTipAt(const plVec2& vLogical) const override;

protected:
  void OnUiUpdate() override;

private:
  void LoadSet();
  void BuildDocument();
  void Draw();
  void OnPointer(const plEditorUiPointerEvent& e);
  void AssetCuratorEventHandler(const plAssetCuratorEvent& e);

  plRectFloat GetMapRect() const;
  plRectFloat GetIrRect() const;
  plRectFloat GetMagnitudeRect() const;
  plVec2 DirectionToMap(const plVec3& vDirection) const;
  plInt32 PickDirection(const plVec2& vPos) const;

  plAssetDocument* m_pDocument = nullptr;

  plAudioHrtfSet m_Set;
  bool m_bLoaded = false;
  plString m_sProblem; ///< the error of the last transform, when it failed
  bool m_bReload = true;
  plUInt32 m_uiSelected = 0;

  bool m_bRebuild = true;
  bool m_bDrawDirty = true;
  plVec2 m_vBuiltSize = plVec2::MakeZero();
  plUiDrawListWriter m_Writer;
  plEventSubscriptionID m_PointerSubscription = 0;
};
