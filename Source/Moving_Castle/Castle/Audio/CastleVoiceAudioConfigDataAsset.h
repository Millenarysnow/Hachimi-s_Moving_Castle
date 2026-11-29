#pragma once

#include "Engine/DataAsset.h"
#include "CastleVoiceAudioConfigDataAsset.generated.h"

class USoundCue;

/** 独立台词和通用短音共享语音通道，通过此表统一引用 Cue。 */
UCLASS()
class MOVING_CASTLE_API UCastleVoiceAudioConfigDataAsset : public UDataAsset
{
	GENERATED_BODY()

public:
	/** 旺财的三条短音按索引抽取，禁止连续重复。 */
	UPROPERTY(EditAnywhere, Category = "音频|语音")
	TArray<TObjectPtr<USoundCue>> WangcaiVoices;

	UPROPERTY(EditAnywhere, Category = "音频|语音")
	TObjectPtr<USoundCue> CryBubbleVoice;

	/** 剧本只存语义键，替换录音时集中修改此表。 */
	UPROPERTY(EditAnywhere, Category = "音频|语音")
	TMap<FName, TObjectPtr<USoundCue>> DialogueVoices;

	UPROPERTY(EditAnywhere, Category = "音频|语音")
	float VoiceVolume = 1.0f;

	bool ValidateConfiguration(FText& OutReason) const;

	/** 键缺失或 Cue 不可播放时返回空，由调用方补充剧本或播放上下文。 */
	USoundCue* FindDialogueVoice(FName VoiceKey) const;
};
