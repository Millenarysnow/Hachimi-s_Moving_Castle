#include "Audio/Editor/CastleAudioAssetAuthoringLibrary.h"

#if WITH_EDITOR

#include "Audio/CastleAudioConfigValidation.h"
#include "Audio/CastleBGMAudioConfigDataAsset.h"
#include "Audio/CastleSFXAudioConfigDataAsset.h"
#include "Audio/CastleVoiceAudioConfigDataAsset.h"
#include "Dialogue/CastleDialogueScriptDataAsset.h"
#include "EdGraph/EdGraphNode.h"
#include "Moving_Castle.h"
#include "Sound/SoundCue.h"
#include "Sound/SoundNodeWavePlayer.h"
#include "Sound/SoundWave.h"

bool UCastleAudioAssetAuthoringLibrary::SetCueWavePlayer(USoundCue* Cue, USoundWave* Wave, const bool bShouldLoop)
{
	if (!IsValid(Cue) || !IsValid(Wave) || !FMath::IsFinite(Wave->Duration) || Wave->Duration <= 0.0f)
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("无法构建音频 Cue %s：源 SoundWave %s 缺失、时长无效或 Cue 无效。"),
			*GetPathNameSafe(Cue), *GetPathNameSafe(Wave));
		return false;
	}
	USoundNodeWavePlayer* Player = Cast<USoundNodeWavePlayer>(Cue->FirstNode);
	const bool bNewGraph = !Cue->FirstNode && Cue->AllNodes.IsEmpty();
	if (!bNewGraph && (!Player || Cue->AllNodes.Num() != 1 || Cue->AllNodes[0] != Player || !Player->ChildNodes.IsEmpty()))
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("Cue %s 不是单 Wave Player 图，拒绝覆盖已有接线。"), *Cue->GetPathName());
		return false;
	}
	Cue->Modify();
	if (bNewGraph)
	{
		// 使用原生接口同时建立运行时声音节点和编辑器图节点，避免图与播放根节点脱节。
		Player = Cue->ConstructSoundNode<USoundNodeWavePlayer>(USoundNodeWavePlayer::StaticClass(), false);
		Player->GetGraphNode()->NodePosX = -350;
		Cue->FirstNode = Player;
		// 新资产保留源录音的播放增益，避免 UE 默认的 0.75 倍改变已有分类音量。
		Cue->VolumeMultiplier = 1.0f;
	}
	Player->Modify();
	Player->SetSoundWave(Wave);
	Player->bLooping = bShouldLoop;
	Cue->LinkGraphNodesFromSoundNodes();
	Cue->PostEditChange();
	if (!CastleAudio::IsPlayableCue(Cue, bShouldLoop) || Player->GetSoundWave() != Wave)
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("Cue %s 未通过播放校验，源 SoundWave %s，预期循环 %d。"),
			*Cue->GetPathName(), *Wave->GetPathName(), bShouldLoop);
		return false;
	}
	return true;
}

bool UCastleAudioAssetAuthoringLibrary::ValidateAudioAssets(const UCastleBGMAudioConfigDataAsset* BGM,
	const UCastleSFXAudioConfigDataAsset* SFX, const UCastleVoiceAudioConfigDataAsset* Voice)
{
	if (!IsValid(BGM) || !IsValid(SFX) || !IsValid(Voice))
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("缺少正式音频 DA，音乐 %s、音效 %s、语音 %s。"),
			*GetPathNameSafe(BGM), *GetPathNameSafe(SFX), *GetPathNameSafe(Voice));
		return false;
	}
	FText Reason;
	return BGM->ValidateConfiguration(Reason) && SFX->ValidateConfiguration(Reason)
		&& Voice->ValidateConfiguration(Reason) && CastleAudio::ValidateDisjointOneShotConfigs(*SFX, *Voice, Reason);
}

bool UCastleAudioAssetAuthoringLibrary::ValidateDialogueScript(const UCastleDialogueScriptDataAsset* Script)
{
	if (!IsValid(Script))
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("音频资产生成收到无效的剧本 %s。"), *GetPathNameSafe(Script));
		return false;
	}
	FText Reason;
	return Script->ValidateScript(Reason);
}

#endif // WITH_EDITOR
