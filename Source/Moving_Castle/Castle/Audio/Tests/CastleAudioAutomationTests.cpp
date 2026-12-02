#if WITH_EDITOR && WITH_DEV_AUTOMATION_TESTS

#include "Audio/CastleAudioConfigValidation.h"
#include "Audio/CastleAudioSettings.h"
#include "Audio/CastleAudioSubsystem.h"
#include "Audio/CastleBGMAudioConfigDataAsset.h"
#include "Audio/CastleSFXAudioConfigDataAsset.h"
#include "Audio/CastleVoiceAudioConfigDataAsset.h"
#include "Castle/Actors/CastleBoard.h"
#include "Castle/Actors/CastleBuildingBase.h"
#include "Castle/Automation/CastleBuildingTestUtilities.h"
#include "Castle/Automation/CastlePIEAutomation.h"
#include "Castle/Components/CastleMainTowerComponent.h"
#include "Castle/Controllers/CastlePlayerController.h"
#include "Castle/Dialogue/CastleDialogueScriptDataAsset.h"
#include "Castle/Dialogue/CastleDialogueSubsystem.h"
#include "Castle/Director/CastleDirectorSubsystem.h"
#include "Castle/Placement/CastleTowerSideGridComponent.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "Kismet/GameplayStatics.h"
#include "Misc/ScopeExit.h"
#include "Misc/PackageName.h"
#include "Sound/SoundCue.h"
#include "Sound/SoundNodeWavePlayer.h"
#include "Sound/SoundWave.h"

namespace
{
	const TCHAR* const CastleAudioDialogueRoot = TEXT("/Game/MovingCastle/Data/Tutorial");

	UCastleDialogueScriptDataAsset* LoadCastleAudioDialogueForTest(const TCHAR* Name)
	{
		const FString Path = FString::Printf(TEXT("%s/DA_%s.DA_%s"), CastleAudioDialogueRoot, Name, Name);
		return LoadObject<UCastleDialogueScriptDataAsset>(nullptr, *Path);
	}
}

/** 复核磁盘上交付的语音引用，逐行断言顺序，避免同为有效音频的错绑通过总表校验。 */
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCastleAudioAssetValidationTest, "MovingCastle.Audio.ConfigAndAssetValidation",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCastleAudioAssetValidationTest::RunTest(const FString&)
{
	const auto* Settings = GetDefault<UCastleAudioSettings>();
	const auto* BGM = Settings->BGMAudioConfig.LoadSynchronous();
	const auto* SFX = Settings->SFXAudioConfig.LoadSynchronous();
	const auto* Voice = Settings->VoiceAudioConfig.LoadSynchronous();
	if (!TestNotNull(TEXT("项目设置可加载正式音乐表"), BGM)
		|| !TestNotNull(TEXT("项目设置可加载正式音效表"), SFX)
		|| !TestNotNull(TEXT("项目设置可加载正式语音表"), Voice))
	{
		return false;
	}
	TestEqual(TEXT("正式音乐表路径"), BGM->GetPathName(), FString(TEXT("/Game/MovingCastle/Data/Audio/DA_AudioBGM.DA_AudioBGM")));
	TestEqual(TEXT("正式音效表路径"), SFX->GetPathName(), FString(TEXT("/Game/MovingCastle/Data/Audio/DA_AudioSFX.DA_AudioSFX")));
	TestEqual(TEXT("正式语音表路径"), Voice->GetPathName(), FString(TEXT("/Game/MovingCastle/Data/Audio/DA_AudioVoice.DA_AudioVoice")));
	TestFalse(TEXT("旧音频总表已从磁盘移除"), FPackageName::DoesPackageExist(TEXT("/Game/MovingCastle/Data/Audio/DA_AudioConfig")));

	FText Reason;
	if (!BGM->ValidateConfiguration(Reason) || !SFX->ValidateConfiguration(Reason)
		|| !Voice->ValidateConfiguration(Reason) || !CastleAudio::ValidateDisjointOneShotConfigs(*SFX, *Voice, Reason))
	{
		AddError(Reason.ToString());
		return false;
	}
	TestEqual(TEXT("音乐音量沿用 0.6"), BGM->BGMVolume, 0.6f);
	TestEqual(TEXT("音效音量沿用 0.85"), SFX->SFXVolume, 0.85f);
	TestEqual(TEXT("语音音量沿用 1.0"), Voice->VoiceVolume, 1.0f);
	TestEqual(TEXT("高频节流沿用 0.08 秒"), SFX->HighFreqSFXCooldown, 0.08f);

	// 从 DA 和剧本的查表结果反查资产图，分别统计 Cue 与其录音，防止不同 Cue 指向同一波形。
	TSet<const USoundCue*> Cues;
	TSet<const USoundWave*> Waves;
	const auto CheckCue = [this, &Cues, &Waves](const USoundCue* Cue, const TCHAR* Group, const TCHAR* Name, const bool bLoops)
	{
		const FString Suffix = FString::Printf(TEXT("%s_%s"), Group, Name);
		const FString Root = FString::Printf(TEXT("/Game/MovingCastle/Audio/%s"), Group);
		if (!TestNotNull(Suffix, Cue)) { return; }
		TestEqual(Suffix, Cue->GetPathName(), FString::Printf(TEXT("%s/SC_%s.SC_%s"), *Root, *Suffix, *Suffix));
		Cues.Add(Cue);
		if (!TestNotNull(Suffix + TEXT(" 存在有效根节点"), Cue->FirstNode.Get())) { return; }
		// 策划可在 Cue 内串联 Modulator 等调音节点，从根节点遍历收集全部可达 Wave Player。
		TArray<const USoundNodeWavePlayer*> Players;
		TSet<const USoundNode*> Visited;
		TArray<const USoundNode*> Stack;
		Stack.Add(Cue->FirstNode);
		while (!Stack.IsEmpty())
		{
			const USoundNode* Node = Stack.Pop();
			if (!IsValid(Node) || Visited.Contains(Node)) { continue; }
			Visited.Add(Node);
			if (const auto* WavePlayer = Cast<USoundNodeWavePlayer>(Node))
			{
				Players.Add(WavePlayer);
			}
			for (const USoundNode* Child : Node->ChildNodes)
			{
				if (IsValid(Child)) { Stack.Add(Child); }
			}
		}
		if (!TestEqual(Suffix + TEXT(" 包含唯一可达 Wave Player"), Players.Num(), 1)) { return; }
		const USoundNodeWavePlayer* Player = Players[0];
		TestTrue(Suffix + TEXT(" 的 Wave Player 为叶子节点"), Player->ChildNodes.IsEmpty());
		TestEqual(Suffix + TEXT(" 的 Wave Player 循环属性"), !!Player->bLooping, bLoops);
		const USoundWave* Source = Player->GetSoundWave();
		if (TestNotNull(Suffix + TEXT(" 的源录音"), Source))
		{
			TestEqual(Suffix, Source->GetPathName(), FString::Printf(TEXT("%s/SW_%s.SW_%s"), *Root, *Suffix, *Suffix));
			Waves.Add(Source);
		}
	};
	const TCHAR* ExpectedBGM[] = {TEXT("MainMenu"), TEXT("Build"), TEXT("Battle"), TEXT("SkyIsland")};
	for (int32 Index = 0; Index < UE_ARRAY_COUNT(ExpectedBGM); ++Index)
	{
		const auto Track = static_cast<ECastleBGMTrack>(Index + static_cast<int32>(ECastleBGMTrack::MainMenu));
		CheckCue(BGM->FindTrack(Track), TEXT("BGM"), ExpectedBGM[Index], true);
	}
	const TCHAR* ExpectedSFX[] = {
		TEXT("Interact"), TEXT("ClosePanel"), TEXT("Gamble"), TEXT("Defeat"), TEXT("Build"), TEXT("Victory"),
		TEXT("Demolish"), TEXT("BowShot"), TEXT("Button"), TEXT("MainTowerHit_01"), TEXT("BalloonPop"),
		TEXT("CannonFire"), TEXT("ArrowFlight"), TEXT("CrateLanded"), TEXT("PageTurn"), TEXT("Reward"),
		TEXT("Gold"), TEXT("Bees"), TEXT("EnterGame"), TEXT("DragonFire")
	};
	static_assert(UE_ARRAY_COUNT(ExpectedSFX) == static_cast<int32>(ECastleSFXEvent::Count));
	for (int32 Index = 0; Index < UE_ARRAY_COUNT(ExpectedSFX); ++Index)
	{
		CheckCue(SFX->Events.FindRef(static_cast<ECastleSFXEvent>(Index)), TEXT("SFX"), ExpectedSFX[Index], false);
	}
	CheckCue(SFX->AlternateMainTowerHit, TEXT("SFX"), TEXT("MainTowerHit_02"), false);
	CheckCue(Voice->CryBubbleVoice, TEXT("Voice"), TEXT("CryBubble"), false);
	for (int32 Index = 0; Index < Voice->WangcaiVoices.Num(); ++Index)
	{
		const FString Name = FString::Printf(TEXT("Wangcai_%02d"), Index + 1);
		CheckCue(Voice->WangcaiVoices[Index], TEXT("Voice"), *Name, false);
	}

	struct FExpectedScript { const TCHAR* Name; TArray<const TCHAR*> Voices; };
	// 空后缀表示旺财短音池。数字为原始配音文件编号，S09 按资产行存储顺序验收。
	const FExpectedScript Scripts[] = {
		{TEXT("Tutorial_S01"), {TEXT("Tutorial_01"), TEXT("Tutorial_02"), nullptr, TEXT("Tutorial_03"), nullptr,
			TEXT("Tutorial_04"), TEXT("Tutorial_05"), nullptr, TEXT("Tutorial_06"), nullptr}},
		{TEXT("Tutorial_S03"), {TEXT("Tutorial_07"), nullptr}},
		{TEXT("Tutorial_S04"), {TEXT("Tutorial_08")}},
		{TEXT("Tutorial_S05"), {TEXT("Tutorial_09")}},
		{TEXT("Tutorial_S06"), {TEXT("Tutorial_10"), nullptr}},
		{TEXT("Tutorial_S07"), {TEXT("Tutorial_11")}},
		{TEXT("Tutorial_S08"), {TEXT("Tutorial_12")}},
		{TEXT("Tutorial_S09"), {nullptr, TEXT("Tutorial_13"), nullptr, TEXT("Tutorial_14"), nullptr, TEXT("Tutorial_15")}},
		{TEXT("Tutorial_S10"), {nullptr}},
		{TEXT("Tutorial_S11"), {nullptr}},
		{TEXT("Tutorial_S12"), {nullptr, TEXT("Tutorial_18")}},
		{TEXT("Tutorial_S13"), {TEXT("Tutorial_19")}},
		{TEXT("Tutorial_S14"), {TEXT("Tutorial_22")}},
		{TEXT("Tutorial_Claim"), {TEXT("Tutorial_17")}},
		{TEXT("Tutorial_OutOfStock"), {TEXT("Tutorial_20")}},
		{TEXT("Tutorial_FarmOffer"), {TEXT("Tutorial_21")}},
		{TEXT("Tutorial_Closing"), {nullptr, TEXT("Tutorial_23"), nullptr}},
		{TEXT("Arrival_Shop"), {TEXT("Arrival_Shop")}},
		{TEXT("Arrival_NPC"), {TEXT("Arrival_NPC")}},
		{TEXT("Arrival_Gamble"), {TEXT("Arrival_Gamble_01"), nullptr, TEXT("Arrival_Gamble_02")}},
	};
	static_assert(UE_ARRAY_COUNT(Scripts) == 20);
	TSet<FName> DialogueKeys;
	for (const auto& Expected : Scripts)
	{
		const auto* Script = LoadCastleAudioDialogueForTest(Expected.Name);
		if (!TestNotNull(Expected.Name, Script)) { continue; }
		TestTrue(FString::Printf(TEXT("%s 持久化强制正式语音"), Expected.Name), Script->bRequireVoiceLines);
		if (!Script->ValidateScript(Reason)) { AddError(Reason.ToString()); }
		if (!TestEqual(Expected.Name, Script->Lines.Num(), Expected.Voices.Num())) { continue; }
		for (int32 Index = 0; Index < Script->Lines.Num(); ++Index)
		{
			const auto& Line = Script->Lines[Index];
			const TCHAR* ExpectedKey = Expected.Voices[Index];
			const FString Label = FString::Printf(TEXT("%s 第 %d 行配音"), Expected.Name, Index + 1);
			TestEqual(Label, Line.bUseWangcaiVoice, ExpectedKey == nullptr);
			TestEqual(Label, Line.VoiceKey, ExpectedKey ? FName(ExpectedKey) : NAME_None);
			if (ExpectedKey)
			{
				const FName Key(ExpectedKey);
				DialogueKeys.Add(Key);
				CheckCue(Voice->FindDialogueVoice(Key), TEXT("Voice"), ExpectedKey, false);
			}
		}
	}
	TestEqual(TEXT("全部正式剧本覆盖 26 个独立剧情键"), DialogueKeys.Num(), 26);
	TestEqual(TEXT("三张音频 DA 覆盖 55 个独立 Cue"), Cues.Num(), 55);
	TestEqual(TEXT("55 个 Cue 一一对应 55 条原始录音"), Waves.Num(), 55);
	return true;
}

/** 用正式 MainMap 的开局、对话与死亡入口验证状态；显式关闭世界音频以涵盖无设备运行。 */
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCastleAudioRuntimeHooksTest, "MovingCastle.Audio.RuntimeHooks",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCastleAudioRuntimeHooksTest::RunTest(const FString&)
{
	if (!CastlePIEAutomation::StartPIE(*this, TEXT("/Game/MovingCastle/Maps/MainMap"))) { return false; }
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, Deadline = FPlatformTime::Seconds() + 45.0]()
	{
		UWorld* World = GEditor->PlayWorld;
		auto* Player = World ? Cast<ACastlePlayerController>(World->GetFirstPlayerController()) : nullptr;
		auto* Director = World ? World->GetSubsystem<UCastleDirectorSubsystem>() : nullptr;
		if (!Player || !Director || !Director->IsRunning())
		{
			if (FPlatformTime::Seconds() < Deadline) { return false; }
			AddError(TEXT("MainMap 控制器和正式导演未就绪"));
			return true;
		}
		auto* Audio = UCastleAudioSubsystem::GetForWorld(World);
		auto* Dialogue = World->GetGameInstance()->GetSubsystem<UCastleDialogueSubsystem>();
		auto* MainTower = World->GetSubsystem<UCastleMainTowerSubsystem>()->GetRegisteredMainTower();
		auto* Opening = LoadCastleAudioDialogueForTest(TEXT("Tutorial_S01"));
		if (!TestNotNull(TEXT("正式音频实例"), Audio) || !TestNotNull(TEXT("正式对话实例"), Dialogue)
			|| !TestNotNull(TEXT("正式主塔"), MainTower) || !TestNotNull(TEXT("正式测试剧本"), Opening))
		{
			return true;
		}
		TestEqual(TEXT("正式局开场请求建造曲"), Audio->GetCurrentBGMTrack(), ECastleBGMTrack::Build);
		const bool bPreviousAudioPlayback = World->bAllowAudioPlayback;
		World->bAllowAudioPlayback = false;
		ON_SCOPE_EXIT { World->bAllowAudioPlayback = bPreviousAudioPlayback; };
		// 同一实例在禁用音频的世界中走原生 PlaySound2D/CreateSound2D 路径，相关 Error/ensure 会使测试失败。
		Audio->SetBGM(ECastleBGMTrack::MainMenu);
		const uint32 StartCount = Audio->GetBGMStartCount();
		Audio->SetBGM(ECastleBGMTrack::MainMenu);
		TestEqual(TEXT("同曲不重新起播"), Audio->GetBGMStartCount(), StartCount);
		Audio->SetBGM(ECastleBGMTrack::Battle);
		TestEqual(TEXT("无音频设备仍提交战斗曲请求"), Audio->GetCurrentBGMTrack(), ECastleBGMTrack::Battle);
		TestEqual(TEXT("切曲只启动一次"), Audio->GetBGMStartCount(), StartCount + 1);
		Audio->PlaySFX(ECastleSFXEvent::Button);
		TestEqual(TEXT("无音频设备仍提交音效请求"), Audio->GetLastPlayedSFX(), ECastleSFXEvent::Button);

		// 验证建造音效在玩家放置提交且飞入起播当帧立即触发，拒绝放置或飞入落定时不重复触发。
		ACastleBoard* Board = Cast<ACastleBoard>(UGameplayStatics::GetActorOfClass(World, ACastleBoard::StaticClass()));
		if (!TestNotNull(TEXT("MainMap 存在正式棋盘"), Board)) { return true; }
		const FIntVector Base = Board->GetBoardCenterCoordinate();
		const FVector Center = Board->GetGridWorldLocation(Base);
		FCastleGridCursorTarget Target;
		const FVector RayStart = Center + FVector(1.0, 0.0, 0.0) * Board->CellSize * 2.0;
		if (!TestTrue(TEXT("解析正式主塔侧格用于建造音效时机验证"),
			Board->TryResolveGridCursorTarget(RayStart, Center, Target)
			&& Target.Surface == ECastleGridCursorSurface::MainTowerSide))
		{
			return true;
		}
		const FCastleTowerSideCell* SideCell = Board->FindTowerSideCell(Target.Cell, Target.Face);
		if (!TestNotNull(TEXT("查询主塔侧格色号"), SideCell)) { return true; }
		FCastleBuildingDescriptor BuildCard;
		BuildCard.Definition = Board->FindBuildingDefinition(ECastleBuildingType::NormalRoom);
		BuildCard.Level = 1;
		BuildCard.Color = SideCell->Color;
		BuildCard.Rarity = ECastleItemRarity::None;
		FText Reason;
		ACastleBuildingBase* PlacedBuilding = Board->PlaceBuildingAtCursor(Target, BuildCard, false, Reason);
		if (!TestNotNull(TEXT("在塔侧放置普通房验证建造音效"), PlacedBuilding))
		{
			AddError(Reason.ToString());
			return true;
		}
		TestFalse(TEXT("放置返回当帧建筑仍处于飞入装配中"), PlacedBuilding->bHasCompletedPlacement);
		TestEqual(TEXT("建造音效在放置成功起播飞入的当帧立即播放"), Audio->GetLastPlayedSFX(), ECastleSFXEvent::Build);

		Audio->PlaySFX(ECastleSFXEvent::Button);
		TestNull(TEXT("重复放置到已占格被拒绝"), Board->PlaceBuildingAtCursor(Target, BuildCard, false, Reason));
		TestEqual(TEXT("放置被拒绝不触发建造音效"), Audio->GetLastPlayedSFX(), ECastleSFXEvent::Button);

		Audio->PlaySFX(ECastleSFXEvent::Button);
		TestTrue(TEXT("推进新放置建筑完成飞入装配"), CastleBuildingTests::CompletePlacement(PlacedBuilding));
		TestEqual(TEXT("飞入完成落定时不再延迟或重复播放建造音效"), Audio->GetLastPlayedSFX(), ECastleSFXEvent::Button);

		if (!TestTrue(TEXT("正式语音剧本启动"), Dialogue->PlayScript(Opening, Player, Reason))) { AddError(Reason.ToString()); return true; }
		TestNotNull(TEXT("对话播放使用 SoundCue"), Cast<USoundCue>(Audio->GetCurrentVoiceSound()));
		TestEqual(TEXT("首行 VoiceKey 选中第一条 Cue"), GetNameSafe(Audio->GetCurrentVoiceSound()), FString(TEXT("SC_Voice_Tutorial_01")));
		Dialogue->AdvanceDialogueForAutomation();
		TestEqual(TEXT("快进根据 VoiceKey 切换到第二条 Cue"), GetNameSafe(Audio->GetCurrentVoiceSound()), FString(TEXT("SC_Voice_Tutorial_02")));
		for (int32 Index = 1; Index < Opening->Lines.Num(); ++Index) { Dialogue->AdvanceDialogueForAutomation(); }
		TestFalse(TEXT("剧本顺序播放结束"), Dialogue->IsDialoguePlaying());
		TestNull(TEXT("对话正常结束停止语音"), Audio->GetCurrentVoiceSound());
		if (!TestTrue(TEXT("重新开始以验证取消"), Dialogue->PlayScript(Opening, Player, Reason))) { AddError(Reason.ToString()); return true; }
		Dialogue->CancelForController(*Player);
		TestNull(TEXT("控制器取消立即停止语音"), Audio->GetCurrentVoiceSound());

		// 显式请求未知语音键必须报错并结束当前语音，不能借用旺财短音。
		Audio->PlayDialogueVoice(FName(TEXT("Tutorial_01")), false);
		AddExpectedMessage(TEXT("MissingAudioAutomationKey 未指向有效的非循环 Cue"),
			ELogVerbosity::Error, EAutomationExpectedMessageFlags::Contains, 1);
		Audio->PlayDialogueVoice(FName(TEXT("MissingAudioAutomationKey")), false);
		TestNull(TEXT("未知 VoiceKey 被拒绝且上一句已停止"), Audio->GetCurrentVoiceSound());

		auto* Temporary = NewObject<UCastleDialogueScriptDataAsset>();
		auto& Line = Temporary->Lines.AddDefaulted_GetRef();
		Line.LineId = TEXT("OptionalVoice");
		Line.SpeakerName = INVTEXT("测试发言人");
		Line.TextTemplate = INVTEXT("这句临时台词没有录音。");
		Line.bEndsScript = true;
		AddExpectedMessage(TEXT("存在未配置语音的台词"), ELogVerbosity::Warning, EAutomationExpectedMessageFlags::Contains, 1);
		TestTrue(TEXT("临时剧本校验成功并记录一次预期 Warning"), Temporary->ValidateScript(Reason));
		if (!TestTrue(TEXT("临时剧本无语音仍显示"), Dialogue->PlayScript(Temporary, Player, Reason))) { AddError(Reason.ToString()); return true; }
		TestNull(TEXT("临时剧本无语音保持语音通道空白"), Audio->GetCurrentVoiceSound());
		Dialogue->AdvanceDialogueForAutomation();

		TestTrue(TEXT("主塔真实死亡触发游戏结束"), MainTower->ApplyDamage(MainTower->CurrentHealth));
		TestEqual(TEXT("正式导演切换到 GameOver"), Director->GetPhase(), ECastleDirectorPhase::GameOver);
		TestEqual(TEXT("GameOver 停止当前音乐"), Audio->GetCurrentBGMTrack(), ECastleBGMTrack::None);
		TestEqual(TEXT("主塔死亡提交失败音效"), Audio->GetLastPlayedSFX(), ECastleSFXEvent::Defeat);
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand(CastlePIEAutomation::StopPIE()));
	return true;
}

#endif
