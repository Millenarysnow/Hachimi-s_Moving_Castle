#pragma once

#include "CoreMinimal.h"

class USoundCue;
class UCastleSFXAudioConfigDataAsset;
class UCastleVoiceAudioConfigDataAsset;

namespace CastleAudio
{
	/** DA 槽位与运行时查表都使用 Cue 自身的可播放性和循环语义。 */
	bool IsPlayableCue(const USoundCue* Cue, bool bShouldLoop);

	/** 循环曲目无法通过非循环表的校验，因此只需检查音效与语音之间的共享引用。 */
	bool ValidateDisjointOneShotConfigs(const UCastleSFXAudioConfigDataAsset& SFX,
		const UCastleVoiceAudioConfigDataAsset& Voice, FText& OutReason);
}
