#pragma once

#include "Kismet/BlueprintFunctionLibrary.h"
#include "CastleAudioAssetAuthoringLibrary.generated.h"

class UCastleBGMAudioConfigDataAsset;
class UCastleSFXAudioConfigDataAsset;
class UCastleVoiceAudioConfigDataAsset;
class UCastleDialogueScriptDataAsset;
class USoundCue;
class USoundWave;

/** 编辑器 Python 批量生成音频资产时调用的原生 Cue 图编辑及保存前校验入口。 */
UCLASS()
class UCastleAudioAssetAuthoringLibrary : public UBlueprintFunctionLibrary
{
	GENERATED_BODY()

public:
#if WITH_EDITOR
	/** 为新建的 Cue 接线，或用原始音频刷新已有的单节点 Cue。 */
	UFUNCTION(BlueprintCallable, Category = "音频|编辑器")
	static bool SetCueWavePlayer(USoundCue* Cue, USoundWave* Wave, bool bShouldLoop);

	/** 通过运行时使用的校验核对三张 DA 和跨表唯一性。 */
	UFUNCTION(BlueprintCallable, Category = "音频|编辑器")
	static bool ValidateAudioAssets(const UCastleBGMAudioConfigDataAsset* BGM,
		const UCastleSFXAudioConfigDataAsset* SFX, const UCastleVoiceAudioConfigDataAsset* Voice);

	/** 校验已经写回语音键的剧本，失败详情由剧本自身输出。 */
	UFUNCTION(BlueprintCallable, Category = "音频|编辑器")
	static bool ValidateDialogueScript(const UCastleDialogueScriptDataAsset* Script);
#endif
};
