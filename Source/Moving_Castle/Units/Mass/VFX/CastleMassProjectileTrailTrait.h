#pragma once

#include "MassEntityTraitBase.h"
#include "MassEntityTypes.h"
#include "CastleMassProjectileTrailTrait.generated.h"

class UParticleSystem;

/** 每发实体携带显示所需的值，粒子资产由装配模板的 Trait 持有。 */
USTRUCT()
struct FCastleMassProjectileTrailFragment : public FMassFragment
{
	GENERATED_BODY()

	UPROPERTY()
	TWeakObjectPtr<UParticleSystem> TrailSystem;

	UPROPERTY()
	FVector LocalOffset = FVector::ZeroVector;

	UPROPERTY()
	float Scale = 0.0f;

	/** 偏移按弹体局部朝向计算，特效尺度独立于弹体网格比例。 */
	FTransform MakeWorldTransform(const FTransform& ProjectileTransform) const;
};

/** 每份正式弹体 DA 显式装配一套持续发射的 Cascade 拖尾。 */
UCLASS(EditInlineNew, meta=(DisplayName="Castle Mass Projectile Trail"))
class MOVING_CASTLE_API UCastleMassProjectileTrailTrait : public UMassEntityTraitBase
{
	GENERATED_BODY()

public:
	UPROPERTY(EditAnywhere, Category="Trail")
	TObjectPtr<UParticleSystem> TrailSystem;

	UPROPERTY(EditAnywhere, Category="Trail")
	FVector LocalOffset = FVector::ZeroVector;

	UPROPERTY(EditAnywhere, Category="Trail")
	float Scale = 0.0f;

protected:
	virtual void BuildTemplate(FMassEntityTemplateBuildContext& BuildContext, const UWorld& World) const override;
	virtual bool ValidateTemplate(const FMassEntityTemplateBuildContext& BuildContext, const UWorld& World,
		FAdditionalTraitRequirements& OutTraitRequirements) const override;
};
