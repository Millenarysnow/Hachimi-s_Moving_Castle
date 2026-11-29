#include "Audio/CastleAudioConfigValidation.h"

#include "Audio/CastleBGMAudioConfigDataAsset.h"
#include "Audio/CastleSFXAudioConfigDataAsset.h"
#include "Audio/CastleVoiceAudioConfigDataAsset.h"
#include "Moving_Castle.h"
#include "Sound/SoundCue.h"

namespace
{
	bool RejectAudioConfig(FText& OutReason, const FString& Detail)
	{
		OutReason = FText::FromString(Detail);
		UE_LOG(LogMoving_Castle, Error, TEXT("%s"), *Detail);
		return false;
	}

	/** 在单张 DA 内累计已用 Cue，使事件、备用音和短音之间也不能重复。 */
	class FCueSlotValidation
	{
	public:
		FCueSlotValidation(const UDataAsset& InConfig, FText& InReason)
			: Config(InConfig), Reason(InReason)
		{
			Reason = FText::GetEmpty();
		}

		bool Reject(const FString& Detail) const
		{
			return RejectAudioConfig(Reason,
				FString::Printf(TEXT("音频配置 %s：%s"), *Config.GetPathName(), *Detail));
		}

		bool CheckCue(const USoundCue* Cue, const FString& Slot, const bool bShouldLoop)
		{
			if (!CastleAudio::IsPlayableCue(Cue, bShouldLoop))
			{
				return Reject(FString::Printf(TEXT("槽位 %s 的 Cue %s 缺失、根节点或时长无效，或循环状态不符（预期循环 %d）。"),
					*Slot, *GetPathNameSafe(Cue), bShouldLoop));
			}
			if (const FString* PreviousSlot = UsedCues.Find(Cue))
			{
				return Reject(FString::Printf(TEXT("槽位 %s 与 %s 重复引用 Cue %s。"),
					*Slot, **PreviousSlot, *Cue->GetPathName()));
			}
			UsedCues.Add(Cue, Slot);
			return true;
		}

		bool CheckVolume(const float Volume) const
		{
			return (FMath::IsFinite(Volume) && Volume > 0.0f && Volume <= 2.0f)
				|| Reject(FString::Printf(TEXT("音量 %g 须为 (0, 2] 内的有限数。"), Volume));
		}

	private:
		const UDataAsset& Config;
		FText& Reason;
		TMap<const USoundCue*, FString> UsedCues;
	};
}

bool CastleAudio::IsPlayableCue(const USoundCue* Cue, const bool bShouldLoop)
{
	if (!IsValid(Cue) || !IsValid(Cue->FirstNode))
	{
		return false;
	}
	// UE 用无限播放时长代表 Cue 持续循环，检查整个图的结果而不是源音频的循环标记。
	const float Duration = Cue->GetDuration();
	return FMath::IsFinite(Duration) && Duration > 0.0f && Cue->IsLooping() == bShouldLoop;
}

bool CastleAudio::ValidateDisjointOneShotConfigs(const UCastleSFXAudioConfigDataAsset& SFX,
	const UCastleVoiceAudioConfigDataAsset& Voice, FText& OutReason)
{
	OutReason = FText::GetEmpty();
	TSet<const USoundCue*> Effects;
	for (const auto& Slot : SFX.Events) { Effects.Add(Slot.Value); }
	Effects.Add(SFX.AlternateMainTowerHit);
	const auto CheckVoice = [&Effects, &Voice, &SFX, &OutReason](const USoundCue* Cue)
	{
		return !Effects.Contains(Cue) || RejectAudioConfig(OutReason,
			FString::Printf(TEXT("音频配置 %s 与 %s 共同引用了 Cue %s。"),
				*SFX.GetPathName(), *Voice.GetPathName(), *Cue->GetPathName()));
	};
	for (const auto& Slot : Voice.DialogueVoices)
	{
		if (!CheckVoice(Slot.Value)) { return false; }
	}
	for (const auto& Cue : Voice.WangcaiVoices)
	{
		if (!CheckVoice(Cue)) { return false; }
	}
	return CheckVoice(Voice.CryBubbleVoice);
}

bool UCastleBGMAudioConfigDataAsset::ValidateConfiguration(FText& OutReason) const
{
	FCueSlotValidation Validation(*this, OutReason);
	constexpr ECastleBGMTrack RequiredTracks[] = {
		ECastleBGMTrack::MainMenu, ECastleBGMTrack::Build, ECastleBGMTrack::Battle, ECastleBGMTrack::SkyIsland
	};
	// 逐个检查必需键。四个曲目全部存在后，数量约束也排除了 None 和非法枚举。
	for (const ECastleBGMTrack Track : RequiredTracks)
	{
		if (!Validation.CheckCue(FindTrack(Track), UEnum::GetValueAsString(Track), true)) { return false; }
	}
	return (Tracks.Num() == UE_ARRAY_COUNT(RequiredTracks) || Validation.Reject(TEXT("曲目表包含 None 或其他无效键。")))
		&& Validation.CheckVolume(BGMVolume);
}

USoundCue* UCastleBGMAudioConfigDataAsset::FindTrack(const ECastleBGMTrack Track) const
{
	return Tracks.FindRef(Track);
}

bool UCastleSFXAudioConfigDataAsset::ValidateConfiguration(FText& OutReason) const
{
	FCueSlotValidation Validation(*this, OutReason);
	// 数量与逐事件检查共同保证 SFX 槽覆盖完整，并排除 Count 等非事件键。
	for (int32 Index = 0; Index < static_cast<int32>(ECastleSFXEvent::Count); ++Index)
	{
		const auto Event = static_cast<ECastleSFXEvent>(Index);
		if (!Validation.CheckCue(Events.FindRef(Event), UEnum::GetValueAsString(Event), false)) { return false; }
	}
	if (Events.Num() != static_cast<int32>(ECastleSFXEvent::Count))
	{
		return Validation.Reject(TEXT("音效表包含 Count 或其他无效键。"));
	}
	if (!FMath::IsFinite(HighFreqSFXCooldown) || HighFreqSFXCooldown < 0.0f || HighFreqSFXCooldown > 1.0f)
	{
		return Validation.Reject(FString::Printf(TEXT("高频音效冷却 %g 须为 [0, 1] 秒内的有限数。"), HighFreqSFXCooldown));
	}
	return Validation.CheckCue(AlternateMainTowerHit, TEXT("第二条主塔受击音效"), false)
		&& Validation.CheckVolume(SFXVolume);
}

bool UCastleVoiceAudioConfigDataAsset::ValidateConfiguration(FText& OutReason) const
{
	FCueSlotValidation Validation(*this, OutReason);
	if (WangcaiVoices.Num() != 3 || DialogueVoices.Num() != 26)
	{
		return Validation.Reject(FString::Printf(TEXT("要求 3 条旺财短音和 26 条剧情配音，实际为 %d 条和 %d 条。"),
			WangcaiVoices.Num(), DialogueVoices.Num()));
	}
	for (int32 Index = 0; Index < WangcaiVoices.Num(); ++Index)
	{
		if (!Validation.CheckCue(WangcaiVoices[Index], FString::Printf(TEXT("旺财语音 %d"), Index + 1), false)) { return false; }
	}
	for (const auto& Slot : DialogueVoices)
	{
		if (Slot.Key.IsNone()) { return Validation.Reject(TEXT("剧情配音表含空 VoiceKey。")); }
		if (!Validation.CheckCue(Slot.Value, Slot.Key.ToString(), false)) { return false; }
	}
	return Validation.CheckCue(CryBubbleVoice, TEXT("城主气泡语音"), false)
		&& Validation.CheckVolume(VoiceVolume);
}

USoundCue* UCastleVoiceAudioConfigDataAsset::FindDialogueVoice(const FName VoiceKey) const
{
	USoundCue* Cue = DialogueVoices.FindRef(VoiceKey);
	return CastleAudio::IsPlayableCue(Cue, false) ? Cue : nullptr;
}
