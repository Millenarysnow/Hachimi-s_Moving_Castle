#pragma once

#include "Engine/DeveloperSettings.h"
#include "CastleCombatVFXSettings.generated.h"

class UNiagaraSystem;

/** 游戏世界统一使用显式配置的敌人受击反馈。零值表示未填写，交由子系统报错。 */
UCLASS(Config=Game, DefaultConfig, meta=(DisplayName="Castle Combat VFX"))
class MOVING_CASTLE_API UCastleCombatVFXSettings : public UDeveloperSettings
{
	GENERATED_BODY()

public:
	UPROPERTY(Config, EditAnywhere, Category="Enemy Hit")
	TSoftObjectPtr<UNiagaraSystem> EnemyHitSystem;

	UPROPERTY(Config, EditAnywhere, Category="Enemy Hit")
	float ArrowHitScale = 0.0f;

	UPROPERTY(Config, EditAnywhere, Category="Enemy Hit")
	float CannonHitScale = 0.0f;

	/** 蜂群、反伤和空投均通过即时伤害入口结算。 */
	UPROPERTY(Config, EditAnywhere, Category="Enemy Hit")
	float ImmediateHitScale = 0.0f;

	/** 每个 Mass 实体的即时伤害特效冷却，以游戏秒计。 */
	UPROPERTY(Config, EditAnywhere, Category="Enemy Hit")
	float ImmediateHitCooldown = 0.0f;

	/** 原包可用于循环预览。战斗只保留一轮发射窗口，窗口结束后让余粒自然消散。 */
	UPROPERTY(Config, EditAnywhere, Category="Enemy Hit")
	float EnemyHitEmissionSeconds = 0.0f;

	UPROPERTY(Config, EditAnywhere, Category="Enemy Hit")
	int32 MaxConcurrentEnemyHits = 0;
};
