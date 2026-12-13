AssetProfiles
{
	Config %Default
	{
		Objects
		{
			o
			{
				Uuid %id{uint64{10386675348308922682,207938457348376428}}
				string %t{"plAudioBudgetProfileConfig"}
				uint32 %v{1}
				p
				{
					float %CompressedMB{0}
					float %DecodedMB{0}
					float %StreamingMB{0}
					float %TotalMB{0}
				}
			}
			o
			{
				Uuid %id{uint64{385040311378845408,1178138948935131612}}
				string %t{"plAudioClipProfileConfig"}
				uint32 %v{1}
				p
				{
					uint32 %MaxSampleRate{48000}
					float %OpusBitrateScale{0x0000803F}
					bool %PreferAdpcmOverPcm{false}
				}
			}
			o
			{
				Uuid %id{uint64{6024007684197752254,9388485812360408817}}
				string %t{"plCoreRenderProfileConfig"}
				uint32 %v{1}
				p
				{
					uint32 %MaxShadowMapSize{1024}
					uint32 %MinShadowMapSize{64}
					uint32 %RuntimeDecalAtlasTextureSize{3072}
					uint32 %ShadowAtlasTextureSize{4096}
				}
			}
			o
			{
				Uuid %id{uint64{12864990251623352826,9666195570002018408}}
				string %t{"plPlasmaAudioPlatformConfig"}
				uint32 %v{1}
				p
				{
					string %Backend{""}
					bool %FollowDefaultDevice{true}
					string %HeadphoneMode{"plAudioHeadphoneMode::Auto"}
					string %HrtfHeadModel{"plAudioHrtfHeadModel::Measured"}
					float %HrtfHeadRadius{0x00000C41}
					uint32 %HrtfMaxVoices{32}
					string %HrtfQuality{"plAudioHrtfQuality::High"}
					string %HrtfSet{""}
					uint32 %PeriodMs{0}
					uint32 %SampleRate{0}
					string %Speakers{"plAudioSpeakerLayout::Device"}
					float %SuspendFade{0x0000A042}
					string %SuspendPolicy{"plAudioSuspendPolicy::Pause"}
				}
			}
			o
			{
				Uuid %id{uint64{5711920407854164216,10066580512123966748}}
				string %t{"plXRConfig"}
				uint32 %v{2}
				p
				{
					string %BlendMode{"plXREnvironmentBlendMode::Opaque"}
					bool %EnableXR{false}
					uint8 %MsaaSampleCount{1}
					string %XRRenderPipeline{"{ 2fe25ded-776c-7f9e-354f-e4c52a33d125 }"}
				}
			}
			o
			{
				Uuid %id{uint64{10774142103725993254,12187784150539446644}}
				string %t{"plRenderPipelineProfileConfig"}
				uint32 %v{1}
				p
				{
					VarDict %CameraPipelines{}
					string %MainRenderPipeline{"{ c533e113-2a4c-4f42-a546-653c78f5e8a7 }"}
					uint8 %MsaaSampleCount{1}
				}
			}
			o
			{
				Uuid %id{uint64{3821783988184046669,15370839493438779908}}
				string %t{"plDedicatedServerConfig"}
				uint32 %v{1}
				p
				{
					bool %DedicatedServer{false}
					uint16 %GamePort{7777}
					uint16 %TickRate{60}
					bool %WriteContainerFiles{true}
				}
			}
			o
			{
				Uuid %id{uint64{8341519292606584866,16089769571062246001}}
				string %t{"plPlatformProfile"}
				uint32 %v{1}
				string %n{"root"}
				p
				{
					VarArray %Configs
					{
						Uuid{uint64{10386675348308922682,207938457348376428}}
						Uuid{uint64{385040311378845408,1178138948935131612}}
						Uuid{uint64{6024007684197752254,9388485812360408817}}
						Uuid{uint64{3821783988184046669,15370839493438779908}}
						Uuid{uint64{12864990251623352826,9666195570002018408}}
						Uuid{uint64{10774142103725993254,12187784150539446644}}
						Uuid{uint64{16087582174696421448,16708823648628348544}}
						Uuid{uint64{5711920407854164216,10066580512123966748}}
					}
					string %Name{"Default"}
					string %TargetPlatform{"Windows"}
				}
			}
			o
			{
				Uuid %id{uint64{16087582174696421448,16708823648628348544}}
				string %t{"plTextureAssetProfileConfig"}
				uint32 %v{1}
				p
				{
					string %AndroidCompression{"plTexConvAndroidCompression::Astc6x6"}
					uint16 %MaxResolution{16384}
				}
			}
		}
	}
	Config %Linux
	{
		Objects
		{
			o
			{
				Uuid %id{uint64{15318696607724717460,6045110293106184905}}
				string %t{"plCoreRenderProfileConfig"}
				uint32 %v{1}
				p
				{
					uint32 %MaxShadowMapSize{1024}
					uint32 %MinShadowMapSize{64}
					uint32 %RuntimeDecalAtlasTextureSize{3072}
					uint32 %ShadowAtlasTextureSize{4096}
				}
			}
			o
			{
				Uuid %id{uint64{10016146251127147583,6184298965198675368}}
				string %t{"plRenderPipelineProfileConfig"}
				uint32 %v{1}
				p
				{
					VarDict %CameraPipelines{}
					string %MainRenderPipeline{"{ c533e113-2a4c-4f42-a546-653c78f5e8a7 }"}
					uint8 %MsaaSampleCount{1}
				}
			}
			o
			{
				Uuid %id{uint64{5839525325585937867,9470424167665436894}}
				string %t{"plDedicatedServerConfig"}
				uint32 %v{1}
				p
				{
					bool %DedicatedServer{false}
					uint16 %GamePort{7777}
					uint16 %TickRate{60}
					bool %WriteContainerFiles{true}
				}
			}
			o
			{
				Uuid %id{uint64{303302106810943111,10817692175764931987}}
				string %t{"plTextureAssetProfileConfig"}
				uint32 %v{1}
				p
				{
					string %AndroidCompression{"plTexConvAndroidCompression::Astc6x6"}
					uint16 %MaxResolution{16384}
				}
			}
			o
			{
				Uuid %id{uint64{18117095289529290612,13330136855958037737}}
				string %t{"plAudioBudgetProfileConfig"}
				uint32 %v{1}
				p
				{
					float %CompressedMB{0}
					float %DecodedMB{0}
					float %StreamingMB{0}
					float %TotalMB{0}
				}
			}
			o
			{
				Uuid %id{uint64{17537840743366042690,15520652812013755120}}
				string %t{"plXRConfig"}
				uint32 %v{2}
				p
				{
					string %BlendMode{"plXREnvironmentBlendMode::Opaque"}
					bool %EnableXR{false}
					uint8 %MsaaSampleCount{1}
					string %XRRenderPipeline{"{ 2fe25ded-776c-7f9e-354f-e4c52a33d125 }"}
				}
			}
			o
			{
				Uuid %id{uint64{3564525018022983354,15815505540026274989}}
				string %t{"plPlasmaAudioPlatformConfig"}
				uint32 %v{1}
				p
				{
					string %Backend{""}
					bool %FollowDefaultDevice{true}
					string %HeadphoneMode{"plAudioHeadphoneMode::Auto"}
					string %HrtfHeadModel{"plAudioHrtfHeadModel::Measured"}
					float %HrtfHeadRadius{0x00000C41}
					uint32 %HrtfMaxVoices{32}
					string %HrtfQuality{"plAudioHrtfQuality::High"}
					string %HrtfSet{""}
					uint32 %PeriodMs{0}
					uint32 %SampleRate{0}
					string %Speakers{"plAudioSpeakerLayout::Device"}
					float %SuspendFade{0x0000A042}
					string %SuspendPolicy{"plAudioSuspendPolicy::Pause"}
				}
			}
			o
			{
				Uuid %id{uint64{10409216501488640469,17110137226627428592}}
				string %t{"plPlatformProfile"}
				uint32 %v{1}
				string %n{"root"}
				p
				{
					VarArray %Configs
					{
						Uuid{uint64{18117095289529290612,13330136855958037737}}
						Uuid{uint64{11850880575465069964,18068185164358754495}}
						Uuid{uint64{15318696607724717460,6045110293106184905}}
						Uuid{uint64{5839525325585937867,9470424167665436894}}
						Uuid{uint64{3564525018022983354,15815505540026274989}}
						Uuid{uint64{10016146251127147583,6184298965198675368}}
						Uuid{uint64{303302106810943111,10817692175764931987}}
						Uuid{uint64{17537840743366042690,15520652812013755120}}
					}
					string %Name{"Linux"}
					string %TargetPlatform{"Linux"}
				}
			}
			o
			{
				Uuid %id{uint64{11850880575465069964,18068185164358754495}}
				string %t{"plAudioClipProfileConfig"}
				uint32 %v{1}
				p
				{
					uint32 %MaxSampleRate{48000}
					float %OpusBitrateScale{0x0000803F}
					bool %PreferAdpcmOverPcm{false}
				}
			}
		}
	}
	Config %Android
	{
		Objects
		{
			o
			{
				Uuid %id{uint64{7986049834876382200,1510005021445668531}}
				string %t{"plTextureAssetProfileConfig"}
				uint32 %v{1}
				p
				{
					string %AndroidCompression{"plTexConvAndroidCompression::Astc6x6"}
					uint16 %MaxResolution{16384}
				}
			}
			o
			{
				Uuid %id{uint64{6254889518651497815,1925153709652274566}}
				string %t{"plAudioBudgetProfileConfig"}
				uint32 %v{1}
				p
				{
					float %CompressedMB{0}
					float %DecodedMB{0}
					float %StreamingMB{0}
					float %TotalMB{0}
				}
			}
			o
			{
				Uuid %id{uint64{8533732567622071327,7303880961986261971}}
				string %t{"plPlasmaAudioPlatformConfig"}
				uint32 %v{1}
				p
				{
					string %Backend{""}
					bool %FollowDefaultDevice{true}
					string %HeadphoneMode{"plAudioHeadphoneMode::Auto"}
					string %HrtfHeadModel{"plAudioHrtfHeadModel::Measured"}
					float %HrtfHeadRadius{0x00000C41}
					uint32 %HrtfMaxVoices{32}
					string %HrtfQuality{"plAudioHrtfQuality::High"}
					string %HrtfSet{""}
					uint32 %PeriodMs{0}
					uint32 %SampleRate{0}
					string %Speakers{"plAudioSpeakerLayout::Device"}
					float %SuspendFade{0x0000A042}
					string %SuspendPolicy{"plAudioSuspendPolicy::Pause"}
				}
			}
			o
			{
				Uuid %id{uint64{288558262873517458,9699341865981989901}}
				string %t{"plDedicatedServerConfig"}
				uint32 %v{1}
				p
				{
					bool %DedicatedServer{false}
					uint16 %GamePort{7777}
					uint16 %TickRate{60}
					bool %WriteContainerFiles{true}
				}
			}
			o
			{
				Uuid %id{uint64{923818555026311103,12972827684282822178}}
				string %t{"plAudioClipProfileConfig"}
				uint32 %v{1}
				p
				{
					uint32 %MaxSampleRate{48000}
					float %OpusBitrateScale{0x0000803F}
					bool %PreferAdpcmOverPcm{false}
				}
			}
			o
			{
				Uuid %id{uint64{11592751623319371637,13121262766510098711}}
				string %t{"plPlatformProfile"}
				uint32 %v{1}
				string %n{"root"}
				p
				{
					VarArray %Configs
					{
						Uuid{uint64{6254889518651497815,1925153709652274566}}
						Uuid{uint64{923818555026311103,12972827684282822178}}
						Uuid{uint64{15844351413070786501,15792889753157021679}}
						Uuid{uint64{288558262873517458,9699341865981989901}}
						Uuid{uint64{8533732567622071327,7303880961986261971}}
						Uuid{uint64{6492058898269448708,16113694855912899712}}
						Uuid{uint64{7986049834876382200,1510005021445668531}}
						Uuid{uint64{16377413474147807738,14209318282694778960}}
					}
					string %Name{"Android"}
					string %TargetPlatform{"Android"}
				}
			}
			o
			{
				Uuid %id{uint64{16377413474147807738,14209318282694778960}}
				string %t{"plXRConfig"}
				uint32 %v{2}
				p
				{
					string %BlendMode{"plXREnvironmentBlendMode::Opaque"}
					bool %EnableXR{false}
					uint8 %MsaaSampleCount{1}
					string %XRRenderPipeline{"{ 2fe25ded-776c-7f9e-354f-e4c52a33d125 }"}
				}
			}
			o
			{
				Uuid %id{uint64{15844351413070786501,15792889753157021679}}
				string %t{"plCoreRenderProfileConfig"}
				uint32 %v{1}
				p
				{
					uint32 %MaxShadowMapSize{1024}
					uint32 %MinShadowMapSize{64}
					uint32 %RuntimeDecalAtlasTextureSize{3072}
					uint32 %ShadowAtlasTextureSize{4096}
				}
			}
			o
			{
				Uuid %id{uint64{6492058898269448708,16113694855912899712}}
				string %t{"plRenderPipelineProfileConfig"}
				uint32 %v{1}
				p
				{
					VarDict %CameraPipelines{}
					string %MainRenderPipeline{"{ c533e113-2a4c-4f42-a546-653c78f5e8a7 }"}
					uint8 %MsaaSampleCount{1}
				}
			}
		}
	}
}
