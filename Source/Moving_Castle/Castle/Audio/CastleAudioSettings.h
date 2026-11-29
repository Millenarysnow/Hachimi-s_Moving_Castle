#pragma once

#include "Engine/DeveloperSettings.h"
#include "CastleAudioSettings.generated.h"

class UCastleBGMAudioConfigDataAsset;
class UCastleSFXAudioConfigDataAsset;
class UCastleVoiceAudioConfigDataAsset;

/** 项目设置分别声明音乐、音效和语音资产，子系统负责加载和校验。 */
UCLASS(Config = Game, DefaultConfig, meta = (DisplayName = "Castle Audio"))
class MOVING_CASTLE_API UCastleAudioSettings : public UDeveloperSettings
{
	GENERATED_BODY()

public:
	UPROPERTY(Config, EditAnywhere, Category = "音频")
	TSoftObjectPtr<UCastleBGMAudioConfigDataAsset> BGMAudioConfig;

	UPROPERTY(Config, EditAnywhere, Category = "音频")
	TSoftObjectPtr<UCastleSFXAudioConfigDataAsset> SFXAudioConfig;

	UPROPERTY(Config, EditAnywhere, Category = "音频")
	TSoftObjectPtr<UCastleVoiceAudioConfigDataAsset> VoiceAudioConfig;
};
