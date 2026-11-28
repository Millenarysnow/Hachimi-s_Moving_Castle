#pragma once

#include "Engine/TimerHandle.h"
#include "Mass/EntityHandle.h"
#include "Subsystems/WorldSubsystem.h"
#include "CastleCombatVFXSubsystem.generated.h"

class UCastleCombatVFXSettings;
class UNiagaraComponent;
class UNiagaraSystem;
class UParticleSystemComponent;
struct FCastleMassProjectileTrailFragment;

enum class ECastleEnemyHitVFX : uint8
{
	Arrow,
	Cannon,
	Immediate
};

/** 按游戏世界持有战斗粒子组件，实体索引仅在发射拖尾时有效。 */
UCLASS()
class MOVING_CASTLE_API UCastleCombatVFXSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	/** 返回是否实际播放。表现失败由此处记录，调用者的已结算伤害保持有效。 */
	bool NotifyEnemyHit(FMassEntityHandle Enemy, const FVector& WorldLocation, ECastleEnemyHitVFX Source);

	/** 创建 Observer 传入已经写好的发射位置，Representation 后续仅更新同一组件。 */
	bool StartProjectileTrail(FMassEntityHandle Entity, const FCastleMassProjectileTrailFragment& Trail, const FTransform& ProjectileTransform);
	void UpdateProjectileTrail(FMassEntityHandle Entity, const FTransform& TrailTransform);
	void StopProjectileTrail(FMassEntityHandle Entity);

	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;
	virtual void OnWorldBeginPlay(UWorld& InWorld) override;
	virtual void OnWorldEndPlay(UWorld& InWorld) override;
	virtual void Deinitialize() override;

protected:
	virtual bool DoesSupportWorldType(EWorldType::Type WorldType) const override;

private:
	friend struct FCastleCombatVFXTestAccess;

	bool LoadHitConfiguration(const UCastleCombatVFXSettings& Settings);
	void ReleaseEffects();

	UFUNCTION()
	void OnImpactFinished(UNiagaraComponent* Component);

	UFUNCTION()
	void OnTrailFinished(UParticleSystemComponent* Component);

	UPROPERTY(Transient)
	TObjectPtr<UNiagaraSystem> HitSystem;

	UPROPERTY(Transient)
	TMap<TObjectPtr<UNiagaraComponent>, FTimerHandle> ActiveImpacts;

	/** 句柄含序列号，后来的投掷物复用索引时也不会移动前一发的余粒。 */
	UPROPERTY(Transient)
	TMap<FMassEntityHandle, TObjectPtr<UParticleSystemComponent>> ActiveTrails;

	/** 已摘除实体关系的拖尾继续模拟到系统完成。 */
	UPROPERTY(Transient)
	TSet<TObjectPtr<UParticleSystemComponent>> FadingTrails;

	TMap<FMassEntityHandle, double> ImmediateHitExpiry;
	float ArrowHitScale = 0.0f;
	float CannonHitScale = 0.0f;
	float ImmediateHitScale = 0.0f;
	float ImmediateHitCooldown = 0.0f;
	float EnemyHitEmissionSeconds = 0.0f;
	int32 MaxConcurrentEnemyHits = 0;
	bool bEndingPlay = false;
};
