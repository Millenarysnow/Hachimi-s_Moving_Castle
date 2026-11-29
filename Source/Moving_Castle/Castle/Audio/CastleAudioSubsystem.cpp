#include "Audio/CastleAudioSubsystem.h"

#include "Audio/CastleAudioConfigValidation.h"
#include "Audio/CastleAudioSettings.h"
#include "Audio/CastleBGMAudioConfigDataAsset.h"
#include "Audio/CastleSFXAudioConfigDataAsset.h"
#include "Audio/CastleVoiceAudioConfigDataAsset.h"
#include "Components/AudioComponent.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "HAL/PlatformTime.h"
#include "Kismet/GameplayStatics.h"
#include "Moving_Castle.h"
#include "Sound/SoundCue.h"

namespace
{
	/** 每类音频只持有该类已通过校验的表，加载失败明确标注项目设置路径。 */
	template <typename T>
	T* LoadCastleAudioConfig(const TSoftObjectPtr<T>& ConfigPath, const TCHAR* Setting)
	{
		T* Loaded = ConfigPath.LoadSynchronous();
		if (!IsValid(Loaded))
		{
			UE_LOG(LogMoving_Castle, Error, TEXT("无法加载 CastleAudioSettings.%s 的音频配置 %s。"),
				Setting, *ConfigPath.ToString());
			return nullptr;
		}
		FText Reason;
		return Loaded->ValidateConfiguration(Reason) ? Loaded : nullptr;
	}

	template <typename T>
	bool HasCastleAudioConfig(const T* Config, const TSoftObjectPtr<T>& ConfigPath, const TCHAR* Category)
	{
		if (IsValid(Config)) { return true; }
		UE_LOG(LogMoving_Castle, Error, TEXT("音频配置 %s 未通过加载校验，拒绝播放%s。"),
			*ConfigPath.ToString(), Category);
		return false;
	}

	/** 只有音乐与语音需要保留组件句柄，以便切轨和跳句立即打断。 */
	void StopCastleAudioComponent(TObjectPtr<UAudioComponent>& Component)
	{
		if (IsValid(Component))
		{
			Component->Stop();
			Component->DestroyComponent();
		}
		Component = nullptr;
	}

	/** 群射和集中受击按事件节流，UI 与交易反馈始终逐次播放。 */
	bool IsHighFrequencyCastleSound(const ECastleSFXEvent Event)
	{
		switch (Event)
		{
		case ECastleSFXEvent::BowShot:
		case ECastleSFXEvent::ArrowFlight:
		case ECastleSFXEvent::AttackMainTower:
		case ECastleSFXEvent::CannonFire:
		case ECastleSFXEvent::Bees:
		case ECastleSFXEvent::DragonFire:
			return true;
		default:
			return false;
		}
	}
}

void UCastleAudioSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	AudioRandom.Initialize(static_cast<int32>(FPlatformTime::Cycles()));
	const auto* Settings = GetDefault<UCastleAudioSettings>();
	BGMConfiguration = LoadCastleAudioConfig(Settings->BGMAudioConfig, TEXT("BGMAudioConfig"));
	SFXConfiguration = LoadCastleAudioConfig(Settings->SFXAudioConfig, TEXT("SFXAudioConfig"));
	VoiceConfiguration = LoadCastleAudioConfig(Settings->VoiceAudioConfig, TEXT("VoiceAudioConfig"));
	FText Reason;
	if (SFXConfiguration && VoiceConfiguration
		&& !CastleAudio::ValidateDisjointOneShotConfigs(*SFXConfiguration, *VoiceConfiguration, Reason))
	{
		// 跨表重复同时违反两张表的约束，任何一方都不能继续消费共享 Cue。
		SFXConfiguration = nullptr;
		VoiceConfiguration = nullptr;
	}
	if (BGMConfiguration && SFXConfiguration && VoiceConfiguration)
	{
		UE_LOG(LogMoving_Castle, Display, TEXT("音频子系统 %s 已校验音乐 %s、音效 %s、语音 %s。"),
			*GetPathName(), *BGMConfiguration->GetPathName(), *SFXConfiguration->GetPathName(),
			*VoiceConfiguration->GetPathName());
	}
}

void UCastleAudioSubsystem::Deinitialize()
{
	SetBGM(ECastleBGMTrack::None);
	StopDialogueVoice();
	BGMConfiguration = nullptr;
	SFXConfiguration = nullptr;
	VoiceConfiguration = nullptr;
	Super::Deinitialize();
}

UCastleAudioSubsystem* UCastleAudioSubsystem::GetForWorld(const UWorld* World)
{
	auto* Instance = World ? World->GetGameInstance() : nullptr;
	return Instance ? Instance->GetSubsystem<UCastleAudioSubsystem>() : nullptr;
}

void UCastleAudioSubsystem::SetBGM(const UWorld* World, const ECastleBGMTrack Track)
{
	if (auto* Audio = GetForWorld(World)) { Audio->SetBGM(Track); }
}

void UCastleAudioSubsystem::PlaySFX(const UWorld* World, const ECastleSFXEvent Event)
{
	if (auto* Audio = GetForWorld(World)) { Audio->PlaySFX(Event); }
}

void UCastleAudioSubsystem::SetBGM(const ECastleBGMTrack Track)
{
	if (Track == CurrentTrack) { return; }
	if (Track == ECastleBGMTrack::None)
	{
		StopCastleAudioComponent(BGMComponent);
		CurrentTrack = Track;
		return;
	}
	if (!HasCastleAudioConfig(BGMConfiguration.Get(), GetDefault<UCastleAudioSettings>()->BGMAudioConfig, TEXT("音乐"))) { return; }
	auto* Sound = BGMConfiguration->FindTrack(Track);
	if (!IsValid(Sound))
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("音频配置 %s 无有效曲目 %s。"),
			*BGMConfiguration->GetPathName(), *UEnum::GetValueAsString(Track));
		return;
	}
	StopCastleAudioComponent(BGMComponent);
	CurrentTrack = Track;
	++BGMStartCount;
	// 跨图保留组件直到下一张地图接管。禁用声音的 UE 世界会合法返回空组件。
	BGMComponent = UGameplayStatics::CreateSound2D(GetWorld(), Sound, BGMConfiguration->BGMVolume, 1.0f, 0.0f, nullptr, true, false);
	if (BGMComponent) { BGMComponent->Play(); }
}

void UCastleAudioSubsystem::PlaySFX(const ECastleSFXEvent Event)
{
	if (!HasCastleAudioConfig(SFXConfiguration.Get(), GetDefault<UCastleAudioSettings>()->SFXAudioConfig, TEXT("音效"))) { return; }
	USoundCue* Sound = SFXConfiguration->Events.FindRef(Event);
	if (!IsValid(Sound))
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("音频配置 %s 无有效音效 %s。"),
			*SFXConfiguration->GetPathName(), *UEnum::GetValueAsString(Event));
		return;
	}
	if (IsHighFrequencyCastleSound(Event))
	{
		const double Now = FPlatformTime::Seconds();
		const double* Last = LastHighFreqStartTimes.Find(Event);
		if (Last && Now - *Last < SFXConfiguration->HighFreqSFXCooldown) { return; }
		LastHighFreqStartTimes.Add(Event, Now);
	}
	if (Event == ECastleSFXEvent::AttackMainTower && AudioRandom.RandHelper(2) == 1)
	{
		Sound = SFXConfiguration->AlternateMainTowerHit;
		if (!IsValid(Sound))
		{
			UE_LOG(LogMoving_Castle, Error, TEXT("音频配置 %s 的第二条主塔受击音效无效。"), *SFXConfiguration->GetPathName());
			return;
		}
	}
	LastPlayedSFX = Event;
	if (Event == ECastleSFXEvent::EnterGame)
	{
		// 进入游戏音效在 OpenLevel 前一刻启动，需要在旧世界被卸载后继续播完。
		UGameplayStatics::SpawnSound2D(GetWorld(), Sound, SFXConfiguration->SFXVolume, 1.0f, 0.0f, nullptr, true);
		return;
	}
	UGameplayStatics::PlaySound2D(GetWorld(), Sound, SFXConfiguration->SFXVolume);
}

void UCastleAudioSubsystem::PlayDialogueVoice(const FName VoiceKey, const bool bUseWangcaiVoice)
{
	StopDialogueVoice();
	// 临时剧本的可选空语音已由剧本校验记 Warning。切到该行时仍打断上一句。
	if (VoiceKey.IsNone() && !bUseWangcaiVoice) { return; }
	const auto& ConfigPath = GetDefault<UCastleAudioSettings>()->VoiceAudioConfig;
	if (!HasCastleAudioConfig(VoiceConfiguration.Get(), ConfigPath, TEXT("语音"))) { return; }
	if (!VoiceKey.IsNone() && bUseWangcaiVoice)
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("语音配置 %s 收到互斥的 VoiceKey %s 与旺财短音请求。"),
			*VoiceConfiguration->GetPathName(), *VoiceKey.ToString());
		return;
	}
	if (bUseWangcaiVoice)
	{
		const int32 Count = VoiceConfiguration->WangcaiVoices.Num();
		if (Count != 3)
		{
			UE_LOG(LogMoving_Castle, Error, TEXT("语音配置 %s 要求三条旺财短音，实际为 %d 条。"),
				*VoiceConfiguration->GetPathName(), Count);
			return;
		}
		// 先抽取其余索引，再跨过上次的位置，让其它短音的概率相同。
		int32 Pick = AudioRandom.RandHelper(Count - (LastWangcaiIndex != INDEX_NONE ? 1 : 0));
		if (LastWangcaiIndex != INDEX_NONE && Pick >= LastWangcaiIndex) { ++Pick; }
		USoundCue* Cue = VoiceConfiguration->WangcaiVoices[Pick];
		if (!CastleAudio::IsPlayableCue(Cue, false))
		{
			UE_LOG(LogMoving_Castle, Error, TEXT("语音配置 %s 第 %d 条旺财短音 %s 无效。"),
				*VoiceConfiguration->GetPathName(), Pick + 1, *GetPathNameSafe(Cue));
			return;
		}
		LastWangcaiIndex = Pick;
		StartVoice(Cue);
		return;
	}
	USoundCue* Cue = VoiceConfiguration->FindDialogueVoice(VoiceKey);
	if (!Cue)
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("语音配置 %s 的 VoiceKey %s 未指向有效的非循环 Cue %s。"),
			*VoiceConfiguration->GetPathName(), *VoiceKey.ToString(),
			*GetPathNameSafe(VoiceConfiguration->DialogueVoices.FindRef(VoiceKey)));
		return;
	}
	StartVoice(Cue);
}

void UCastleAudioSubsystem::StartVoice(USoundCue* Cue)
{
	CurrentVoice = Cue;
	// 录音跟随当前世界，切图时由对话结束钩子和 UE 世界卸载共同终止。
	VoiceComponent = UGameplayStatics::CreateSound2D(GetWorld(), Cue, VoiceConfiguration->VoiceVolume, 1.0f, 0.0f, nullptr, false, false);
	if (VoiceComponent) { VoiceComponent->Play(); }
}

USoundBase* UCastleAudioSubsystem::GetCurrentVoiceSound() const
{
	return CurrentVoice;
}

void UCastleAudioSubsystem::StopDialogueVoice()
{
	StopCastleAudioComponent(VoiceComponent);
	CurrentVoice = nullptr;
}

void UCastleAudioSubsystem::PlayTutorialCryBubbleVoice()
{
	if (!HasCastleAudioConfig(VoiceConfiguration.Get(), GetDefault<UCastleAudioSettings>()->VoiceAudioConfig, TEXT("城主气泡语音"))) { return; }
	StopDialogueVoice();
	USoundCue* Cue = VoiceConfiguration->CryBubbleVoice;
	if (!CastleAudio::IsPlayableCue(Cue, false))
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("语音配置 %s 的城主气泡语音 %s 无效。"),
			*VoiceConfiguration->GetPathName(), *GetPathNameSafe(Cue));
		return;
	}
	StartVoice(Cue);
}
