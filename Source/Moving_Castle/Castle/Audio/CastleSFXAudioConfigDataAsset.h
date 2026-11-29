#pragma once

#include "Audio/CastleAudioTypes.h"
#include "Engine/DataAsset.h"
#include "CastleSFXAudioConfigDataAsset.generated.h"

class USoundCue;

/** 每个音效事件对应一条 Cue，主塔受击另有一条可随机选用的录音。 */
UCLASS()
class MOVING_CASTLE_API UCastleSFXAudioConfigDataAsset : public UDataAsset
{
	GENERATED_BODY()

public:
	/** Count 只标记枚举范围，不能配置该键。 */
	UPROPERTY(EditAnywhere, Category = "音频|音效")
	TMap<ECastleSFXEvent, TObjectPtr<USoundCue>> Events;

	UPROPERTY(EditAnywhere, Category = "音频|音效")
	TObjectPtr<USoundCue> AlternateMainTowerHit;

	UPROPERTY(EditAnywhere, Category = "音频|音效")
	float SFXVolume = 0.85f;

	/** 高频战斗音效按事件计算真实时间冷却，不受战斗倍速影响。 */
	UPROPERTY(EditAnywhere, Category = "音频|音效")
	float HighFreqSFXCooldown = 0.08f;

	bool ValidateConfiguration(FText& OutReason) const;
};
