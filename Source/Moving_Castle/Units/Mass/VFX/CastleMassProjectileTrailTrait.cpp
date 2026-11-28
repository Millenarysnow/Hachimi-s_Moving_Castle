#include "CastleMassProjectileTrailTrait.h"

#include "CastleMassFragments.h"
#include "MassCommonFragments.h"
#include "MassEntityTemplateRegistry.h"
#include "Moving_Castle.h"
#include "Particles/ParticleSystem.h"

FTransform FCastleMassProjectileTrailFragment::MakeWorldTransform(const FTransform& ProjectileTransform) const
{
	return FTransform(ProjectileTransform.GetRotation(), ProjectileTransform.TransformPositionNoScale(LocalOffset), FVector(Scale));
}

void UCastleMassProjectileTrailTrait::BuildTemplate(FMassEntityTemplateBuildContext& BuildContext, const UWorld& World) const
{
	// 依赖真正的子弹模板提供运动数据。拖尾单独装配时不创建任何模拟组成。
	BuildContext.RequireFragment<FCastleMassProjectileFragment>();
	BuildContext.RequireFragment<FTransformFragment>();
	auto& Trail = BuildContext.AddFragment_GetRef<FCastleMassProjectileTrailFragment>();
	Trail.TrailSystem = TrailSystem.Get();
	Trail.LocalOffset = LocalOffset;
	Trail.Scale = Scale;
}

bool UCastleMassProjectileTrailTrait::ValidateTemplate(const FMassEntityTemplateBuildContext& BuildContext,
	const UWorld& World, FAdditionalTraitRequirements& OutTraitRequirements) const
{
	// 跟随寿命由 Mass 管理，粒子系统必须持续发射到显式停止，才能覆盖长短不一的飞行时间。
	if (!IsValid(TrailSystem) || !TrailSystem->IsLooping() || !FMath::IsFinite(Scale) || Scale <= 0.0f || LocalOffset.ContainsNaN())
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("Mass 投掷物拖尾配置无效：%s，粒子资产 %s 必须有效且循环，尺度必须是有限正数，偏移必须为有限坐标。"),
			*GetPathName(), *GetPathNameSafe(TrailSystem));
		return false;
	}
	return Super::ValidateTemplate(BuildContext, World, OutTraitRequirements);
}
