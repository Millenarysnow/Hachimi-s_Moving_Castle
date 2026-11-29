#pragma once

#include "Audio/CastleAudioTypes.h"
#include "Engine/DataAsset.h"
#include "CastleBGMAudioConfigDataAsset.generated.h"

class USoundCue;

/** 随打包加载的四条背景音乐，按玩法曲目而非数组顺序查找。 */
UCLASS()
class MOVING_CASTLE_API UCastleBGMAudioConfigDataAsset : public UDataAsset
{
	GENERATED_BODY()

public:
	/** None 是运行时的停止指令，表中只允许四个可播放曲目。 */
	UPROPERTY(EditAnywhere, Category = "音频|音乐")
	TMap<ECastleBGMTrack, TObjectPtr<USoundCue>> Tracks;

	UPROPERTY(EditAnywhere, Category = "音频|音乐")
	float BGMVolume = 0.6f;

	bool ValidateConfiguration(FText& OutReason) const;
	USoundCue* FindTrack(ECastleBGMTrack Track) const;
};
