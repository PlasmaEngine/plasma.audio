// The demo's keys, panel, labels and swarm, on the object with the sounds below it.
//
// H switches PlasmaAudio.HeadphoneMode between headphones and speakers. M switches the sound fields: on speakers
// PlasmaAudio.SpatialMode between ambisonics and miniaudio's panning, on headphones PlasmaAudio.HrtfLowTier between Ambi
// and Lite. O steps PlasmaAudio.AmbisonicOrder through 1, 2 and 3. Every setting is put back when the scene stops.
//
// The labels name each playing sound below this object and how its voice is rendered. They come from the profiler's
// voice snapshot (plPlasmaAudio::GetVoiceCount), which the script turns on while it runs. The swarm is SwarmCount
// sources of SwarmEvent on a sphere SwarmRadius metres round this object, started a few per frame. While it plays,
// PlasmaAudio.MaxRealVoices is raised so every source of it is mixed.
//
// In the editor's Simulate the editor camera is the listener; in Play the Game the free camera is.
class SpatialAudioDemo : plAngelScriptClass
{
    // Settings. GenerateAmbisonicsDemo.py and GenerateOcclusionDemo.py write their sample's copy of this script with
    // their own values here.
    bool ShowLabels = true;
    bool SoundFieldKeys = true;
    plString SwarmEvent = "{ c9a2ca67-36be-6897-3eb6-b9823f3960af }";
    int SwarmCount = 128;
    float SwarmRadius = 12.0f;
    // End of the settings.

    // the swarm's sources are not labelled: the panel counts them
    private plString m_sSwarmName = "Swarm";

    // the scene's own voices, on top of the swarm's, for PlasmaAudio.MaxRealVoices
    private int m_iSceneVoices = 16;

    // at most this many swarm sources get their first Play per frame, so their loads do not all land in one update
    private int m_iSwarmStartsPerFrame = 4;

    private int m_iModeBefore = 0;
    private int m_iSpatialModeBefore = 0;
    private int m_iLowTierBefore = 0;
    private int m_iOrderBefore = 0;
    private int m_iMaxRealBefore = -1;
    private bool m_bModeChanged = false;
    private bool m_bSoundFieldsChanged = false;
    private bool m_bOrderChanged = false;
    private bool m_bSnapshotTurnedOn = false;

    private array<plGameObjectHandle> m_Swarm;
    private int m_iSwarmStarted = 0;

    private plTime m_LastRead;
    private array<plString> m_VoiceEntities;
    private array<int> m_VoiceTiers;
    private array<bool> m_VoiceReal;
    private array<int> m_TierCounts;
    private int m_iPannedVoices = 0;

    void OnSimulationStarted()
    {
        m_iModeBefore = plCVar::GetIntValue("PlasmaAudio.HeadphoneMode");
        m_iSpatialModeBefore = plCVar::GetIntValue("PlasmaAudio.SpatialMode");
        m_iLowTierBefore = plCVar::GetIntValue("PlasmaAudio.HrtfLowTier");
        m_iOrderBefore = plCVar::GetIntValue("PlasmaAudio.AmbisonicOrder");

        SpawnSwarm();

        // the labels read the profiler's voice snapshot
        if (plCVar::GetIntValue("PlasmaAudio.ProfilerSnapshotHz") <= 0)
        {
            plCVar::SetIntValue("PlasmaAudio.ProfilerSnapshotHz", 10);
            m_bSnapshotTurnedOn = true;
        }
    }

    void OnDeactivated()
    {
        // the cvars are saved with the player's settings: the demo must not change them for good
        if (m_bModeChanged)
            plCVar::SetIntValue("PlasmaAudio.HeadphoneMode", m_iModeBefore);

        if (m_bSoundFieldsChanged)
        {
            plCVar::SetIntValue("PlasmaAudio.SpatialMode", m_iSpatialModeBefore);
            plCVar::SetIntValue("PlasmaAudio.HrtfLowTier", m_iLowTierBefore);
        }

        if (m_bOrderChanged)
            plCVar::SetIntValue("PlasmaAudio.AmbisonicOrder", m_iOrderBefore);

        m_bModeChanged = false;
        m_bSoundFieldsChanged = false;
        m_bOrderChanged = false;

        DestroySwarm();

        if (m_bSnapshotTurnedOn)
        {
            plCVar::SetIntValue("PlasmaAudio.ProfilerSnapshotHz", 0);
            m_bSnapshotTurnedOn = false;
        }
    }

    void Update()
    {
        if (plInput::WasKeyPressed("keyboard_h"))
            ToggleMode();

        if (SoundFieldKeys && plInput::WasKeyPressed("keyboard_m"))
            SwitchSoundFields();

        if (SoundFieldKeys && plInput::WasKeyPressed("keyboard_o"))
            StepOrder();

        StartSwarm();
        ReadVoices();
        DrawPanel();

        if (ShowLabels)
            DrawLabels();
    }

    void ToggleMode()
    {
        // 1 = Headphones, 2 = Speakers
        plCVar::SetIntValue("PlasmaAudio.HeadphoneMode", plPlasmaAudio::IsHeadphoneOutput() ? 2 : 1);
        m_bModeChanged = true;
    }

    void SwitchSoundFields()
    {
        if (plPlasmaAudio::IsHeadphoneOutput())
        {
            // headphones: the voices below the Full cap go to the binaural sound field (0 = Ambi) or to Lite (1)
            plCVar::SetIntValue("PlasmaAudio.HrtfLowTier", plCVar::GetIntValue("PlasmaAudio.HrtfLowTier") == 0 ? 1 : 0);
        }
        else
        {
            // speakers: 0 = miniaudio's panning, 1 = ambisonics
            plCVar::SetIntValue("PlasmaAudio.SpatialMode", plPlasmaAudio::IsAmbisonicActive() ? 0 : 1);
        }

        m_bSoundFieldsChanged = true;
    }

    void StepOrder()
    {
        plCVar::SetIntValue("PlasmaAudio.AmbisonicOrder", plPlasmaAudio::GetAmbisonicOrder() % 3 + 1);
        m_bOrderChanged = true;
    }

    void SpawnSwarm()
    {
        DestroySwarm();

        if (SwarmEvent.GetView().IsEmpty() || SwarmCount <= 0)
            return;

        // every source of the swarm is mixed for real, with room for the scene's own; put back with the swarm
        const int iMaxReal = plCVar::GetIntValue("PlasmaAudio.MaxRealVoices");
        if (iMaxReal < SwarmCount + m_iSceneVoices)
        {
            m_iMaxRealBefore = iMaxReal;
            plCVar::SetIntValue("PlasmaAudio.MaxRealVoices", SwarmCount + m_iSceneVoices);
        }

        // a Fibonacci spiral from a little below the horizon to nearly overhead, so the sources surround the listener
        // without sitting under the floor
        const float fLowest = -0.25f;
        const float fHighest = 0.95f;
        const float fGoldenAngle = 3.14159265f * (3.0f - plMath::Sqrt(5.0f));

        for (int i = 0; i < SwarmCount; ++i)
        {
            const float z = plMath::Lerp(fLowest, fHighest, (float(i) + 0.5f) / float(SwarmCount));
            const float fRing = plMath::Sqrt(plMath::Max(0.0f, 1.0f - z * z));
            const plAngle azimuth = plAngle::MakeFromRadian(fGoldenAngle * float(i));

            plGameObjectDesc desc;
            desc.m_sName.Assign(m_sSwarmName.GetView());
            desc.m_hParent = GetOwner().GetHandle();
            desc.m_bDynamic = true;
            desc.m_LocalPosition = plVec3(fRing * plMath::Cos(azimuth), fRing * plMath::Sin(azimuth), z) * SwarmRadius;

            plGameObject@ source;
            const plGameObjectHandle hSource = GetWorld().CreateObject(desc, source);

            plAudioTriggerComponent@ trigger;
            source.CreateComponent(@trigger);
            trigger.SetPlayTrigger(SwarmEvent);
            trigger.Looping = true;

            m_Swarm.PushBack(hSource);
        }

        m_iSwarmStarted = 0;
    }

    void StartSwarm()
    {
        // A trigger cannot play before its simulation has started, the frame after it was made: Play is called again on
        // every source started so far until all of them play. Play does nothing on a source that plays or is starting.
        if (m_iSwarmStarted < int(m_Swarm.GetCount()))
            m_iSwarmStarted = plMath::Min(m_iSwarmStarted + m_iSwarmStartsPerFrame, int(m_Swarm.GetCount()));

        for (int i = 0; i < m_iSwarmStarted; ++i)
        {
            plGameObject@ source;
            plAudioTriggerComponent@ trigger;
            if (GetWorld().TryGetObject(m_Swarm[i], source) && source.TryGetComponentOfBaseType(@trigger))
                trigger.Play(false);
        }
    }

    void DestroySwarm()
    {
        for (uint i = 0; i < m_Swarm.GetCount(); ++i)
            GetWorld().DeleteObjectDelayed(m_Swarm[i]);

        m_Swarm.Clear();
        m_iSwarmStarted = 0;

        if (m_iMaxRealBefore >= 0)
        {
            plCVar::SetIntValue("PlasmaAudio.MaxRealVoices", m_iMaxRealBefore);
            m_iMaxRealBefore = -1;
        }
    }

    void ReadVoices()
    {
        const plTime tNow = plTime::Now();
        if ((tNow - m_LastRead).GetSeconds() < 0.1)
            return;

        m_LastRead = tNow;

        m_VoiceEntities.Clear();
        m_VoiceTiers.Clear();
        m_VoiceReal.Clear();
        m_TierCounts.SetCount(4);
        for (uint t = 0; t < 4; ++t)
            m_TierCounts[t] = 0;
        m_iPannedVoices = 0;

        const int iVoices = plPlasmaAudio::GetVoiceCount();
        for (int i = 0; i < iVoices; ++i)
        {
            const int iTier = plPlasmaAudio::GetVoiceTier(i);
            const bool bReal = plPlasmaAudio::IsVoiceReal(i);

            if (bReal)
            {
                if (iTier >= 0 && iTier < 4)
                    m_TierCounts[iTier] += 1;
                else
                    m_iPannedVoices += 1;
            }

            m_VoiceEntities.PushBack(plPlasmaAudio::GetVoiceEntity(i));
            m_VoiceTiers.PushBack(iTier);
            m_VoiceReal.PushBack(bReal);
        }
    }

    void DrawPanel()
    {
        const plColor textColor = plColor(plColorGammaUB(230, 230, 235));
        const plColor dimColor = plColor(plColorGammaUB(150, 150, 160));
        const plColor onColor = plColor(plColorGammaUB(105, 219, 124));
        const plColor offColor = plColor(plColorGammaUB(255, 170, 80));

        const bool bHeadphones = plPlasmaAudio::IsHeadphoneOutput();
        const bool bFields = plPlasmaAudio::IsAmbisonicActive();
        float y = 20;

        plDebug::Draw2DText("Spatial audio demo", plVec3(20, y, 0), textColor, 20, plDebugTextHAlign::Left);
        y += 28;

        if (bHeadphones)
        {
            plDebug::Draw2DText("HRTF ON", plVec3(20, y, 0), onColor, 20, plDebugTextHAlign::Left);
            y += 26;
            plDebug::Draw2DText("front, back, above and below can be heard", plVec3(20, y, 0), onColor, 14, plDebugTextHAlign::Left);
        }
        else
        {
            plDebug::Draw2DText("HRTF OFF", plVec3(20, y, 0), offColor, 20, plDebugTextHAlign::Left);
            y += 26;
            // on speakers the sound fields replace miniaudio's panning
            plDebug::Draw2DText(bFields ? "speakers: sound fields decoded to the speaker layout" : "speaker panning: left and right only", plVec3(20, y, 0), offColor, 14, plDebugTextHAlign::Left);
        }
        y += 22;

        plString sReason = plPlasmaAudio::GetHeadphoneModeReason();
        plDebug::Draw2DText(sReason.GetView(), plVec3(20, y, 0), dimColor, 14, plDebugTextHAlign::Left);
        y += 20;

        plStringBuilder sText;
        if (bFields)
        {
            const int iOrder = plPlasmaAudio::GetAmbisonicOrder();
            sText.SetFormat("Ambisonic sound fields ON, order {} ({} channels)", iOrder, (iOrder + 1) * (iOrder + 1));
        }
        else
        {
            sText.Set(bHeadphones ? "Ambisonic sound fields off: Lite below the Full cap" : "Ambisonic sound fields off: miniaudio's panning");
        }
        plDebug::Draw2DText(sText.GetView(), plVec3(20, y, 0), bFields ? onColor : offColor, 14, plDebugTextHAlign::Left);
        y += 20;

        if (m_TierCounts.GetCount() == 4)
        {
            sText.SetFormat("Voices: {} Full, {} Lite, {} Pan, {} Ambi, {} panned", m_TierCounts[0], m_TierCounts[1], m_TierCounts[2], m_TierCounts[3], m_iPannedVoices);
            plDebug::Draw2DText(sText.GetView(), plVec3(20, y, 0), dimColor, 14, plDebugTextHAlign::Left);
            y += 20;
        }

        plDebug::Draw2DText("Press H to switch (listen on headphones)", plVec3(20, y, 0), textColor, 14, plDebugTextHAlign::Left);
        y += 20;

        if (SoundFieldKeys)
        {
            plDebug::Draw2DText(bHeadphones ? "Press M for the sound fields or Lite below the Full cap" : "Press M for the sound fields or miniaudio's panning", plVec3(20, y, 0), textColor, 14, plDebugTextHAlign::Left);
            y += 20;
            plDebug::Draw2DText("Press O to step the order 1, 2, 3", plVec3(20, y, 0), textColor, 14, plDebugTextHAlign::Left);
        }
    }

    void DrawLabels()
    {
        const plColor textColor = plColor(plColorGammaUB(230, 230, 235));
        const plColor dimColor = plColor(plColorGammaUB(150, 150, 160));
        const plColor onColor = plColor(plColorGammaUB(105, 219, 124));
        const plColor offColor = plColor(plColorGammaUB(255, 170, 80));

        for (uint i = 0; i < m_VoiceEntities.GetCount(); ++i)
        {
            if (m_VoiceEntities[i].GetView().IsEmpty() || m_VoiceEntities[i].GetView() == m_sSwarmName.GetView())
                continue;

            // an object can play several voices: a virtual one is labelled only when no real one is
            if (!m_VoiceReal[i] && HasRealVoice(m_VoiceEntities[i]))
                continue;

            plGameObject@ source = GetOwner().FindChildByName(plTempHashedString(m_VoiceEntities[i].GetView()), true);
            if (source is null)
                continue;

            const plVec3 vPos = source.GetGlobalPosition();
            plDebug::Draw3DText(m_VoiceEntities[i].GetView(), vPos + plVec3(0, 0, 0.7f), textColor, 20);

            const int iTier = m_VoiceTiers[i];
            const plColor tierColor = iTier == 0 ? onColor : (iTier < 0 ? offColor : dimColor);
            plDebug::Draw3DText(m_VoiceReal[i] ? TierName(iTier).GetView() : "virtual", vPos + plVec3(0, 0, 0.45f), m_VoiceReal[i] ? tierColor : dimColor, 16);
        }
    }

    bool HasRealVoice(const plString& in sEntity)
    {
        for (uint i = 0; i < m_VoiceEntities.GetCount(); ++i)
        {
            if (m_VoiceReal[i] && m_VoiceEntities[i].GetView() == sEntity.GetView())
                return true;
        }

        return false;
    }

    plString TierName(int iTier)
    {
        switch (iTier)
        {
            case 0: return "Full HRTF";
            case 1: return "Lite (left/right only)";
            case 2: return "Pan";
            case 3: return "Ambi (sound field)";
        }

        return "panned";
    }
}
