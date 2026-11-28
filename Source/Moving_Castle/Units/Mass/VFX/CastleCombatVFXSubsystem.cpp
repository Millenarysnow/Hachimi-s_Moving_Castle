#include "CastleCombatVFXSubsystem.h"

#include "CastleCombatVFXSettings.h"
#include "CastleMassProjectileTrailTrait.h"
#include "Engine/World.h"
#include "Kismet/GameplayStatics.h"
#include "Moving_Castle.h"
#include "NiagaraComponent.h"
#include "NiagaraFunctionLibrary.h"
#include "NiagaraSystem.h"
#include "Particles/ParticleSystem.h"
#include "Particles/ParticleSystemComponent.h"
#include "TimerManager.h"

bool UCastleCombatVFXSubsystem::DoesSupportWorldType(EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

bool UCastleCombatVFXSubsystem::LoadHitConfiguration(const UCastleCombatVFXSettings& Settings)
{
	// 一次性验证全部字段，配置失败时不提交任何部分设置。
	UNiagaraSystem* System = Settings.EnemyHitSystem.LoadSynchronous();
	if (!IsValid(System) || !System->IsValid()
		|| !FMath::IsFinite(Settings.ArrowHitScale) || Settings.ArrowHitScale <= 0.0f
		|| !FMath::IsFinite(Settings.CannonHitScale) || Settings.CannonHitScale <= Settings.ArrowHitScale
		|| !FMath::IsFinite(Settings.ImmediateHitScale) || Settings.ImmediateHitScale <= 0.0f
		|| !FMath::IsFinite(Settings.ImmediateHitCooldown) || Settings.ImmediateHitCooldown <= 0.0f
		|| !FMath::IsFinite(Settings.EnemyHitEmissionSeconds) || Settings.EnemyHitEmissionSeconds <= 0.0f
		|| Settings.MaxConcurrentEnemyHits <= 0)
	{
		HitSystem = nullptr;
		UE_LOG(LogMoving_Castle, Error, TEXT("战斗受击 VFX 配置无效：%s，Niagara 资产 %s、击中尺度、发射窗口、即时冷却或并发上限非法（炮弹尺度须大于箭矢）。"),
			*Settings.GetPathName(), *Settings.EnemyHitSystem.ToString());
		return false;
	}
	ArrowHitScale = Settings.ArrowHitScale;
	CannonHitScale = Settings.CannonHitScale;
	ImmediateHitScale = Settings.ImmediateHitScale;
	ImmediateHitCooldown = Settings.ImmediateHitCooldown;
	EnemyHitEmissionSeconds = Settings.EnemyHitEmissionSeconds;
	MaxConcurrentEnemyHits = Settings.MaxConcurrentEnemyHits;
	HitSystem = System;
	return true;
}

void UCastleCombatVFXSubsystem::OnWorldBeginPlay(UWorld& InWorld)
{
	Super::OnWorldBeginPlay(InWorld);
	bEndingPlay = false;
	LoadHitConfiguration(*GetDefault<UCastleCombatVFXSettings>());
}

bool UCastleCombatVFXSubsystem::NotifyEnemyHit(FMassEntityHandle Enemy, const FVector& WorldLocation, ECastleEnemyHitVFX Source)
{
	if (bEndingPlay || !Enemy.IsSet() || WorldLocation.ContainsNaN())
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("受击 Niagara %s 无法播放：世界 %s 或敌人 %d 的受击位置无效。"),
			*GetPathNameSafe(HitSystem), *GetPathNameSafe(GetWorld()), Enemy.Index);
		return false;
	}
	// Mass 的独立模拟世界也可通过真实伤害入口驱动表现，此时第一次通知负责同一套配置校验。
	if (!HitSystem && !LoadHitConfiguration(*GetDefault<UCastleCombatVFXSettings>()))
	{
		return false;
	}

	const double Now = GetWorld()->GetTimeSeconds();
	const bool bImmediate = Source == ECastleEnemyHitVFX::Immediate;
	const double* Expiry = ImmediateHitExpiry.Find(Enemy);
	if (bImmediate && Expiry && Now < *Expiry)
	{
		// 这是即时伤害规定的视觉节奏。扣血在调用端完成，冷却不延长。
		UE_LOG(LogMoving_Castle, Warning, TEXT("受击 Niagara %s：敌人 %d 仍在 %.2f 秒即时表现冷却内，本次只结算伤害。"),
			*HitSystem->GetPathName(), Enemy.Index, ImmediateHitCooldown);
		return false;
	}
	if (ActiveImpacts.Num() >= MaxConcurrentEnemyHits)
	{
		UE_LOG(LogMoving_Castle, Warning, TEXT("受击 Niagara %s 已达世界并发上限 %d，敌人 %d 本次不播放。"),
			*HitSystem->GetPathName(), MaxConcurrentEnemyHits, Enemy.Index);
		return false;
	}

	const float Scale = bImmediate ? ImmediateHitScale : (Source == ECastleEnemyHitVFX::Arrow ? ArrowHitScale : CannonHitScale);
	// 先保留组件和回收委托，再激活单次爆发。使用原生工厂保持 Niagara 的世界/场景注册契约。
	UNiagaraComponent* Component = UNiagaraFunctionLibrary::SpawnSystemAtLocation(GetWorld(), HitSystem, WorldLocation,
		FRotator::ZeroRotator, FVector(Scale), true, false, ENCPoolMethod::None, false);
	if (!Component)
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("无法在世界 %s 创建敌人 %d 的受击 Niagara %s。"),
			*GetPathNameSafe(GetWorld()), Enemy.Index, *HitSystem->GetPathName());
		return false;
	}
	Component->OnSystemFinished.AddDynamic(this, &UCastleCombatVFXSubsystem::OnImpactFinished);
	// 原商业系统会循环预览。游戏秒计时器在首轮后关掉发射，不中断尚未消散的余粒。
	FTimerHandle& StopEmission = ActiveImpacts.Add(Component);
	GetWorld()->GetTimerManager().SetTimer(StopEmission, Component, &UNiagaraComponent::Deactivate, EnemyHitEmissionSeconds, false);
	if (bImmediate)
	{
		ImmediateHitExpiry.Add(Enemy, Now + ImmediateHitCooldown);
	}
	Component->Activate(true);
	return true;
}

bool UCastleCombatVFXSubsystem::StartProjectileTrail(FMassEntityHandle Entity, const FCastleMassProjectileTrailFragment& Trail,
	const FTransform& ProjectileTransform)
{
	UParticleSystem* System = Trail.TrailSystem.Get();
	if (bEndingPlay || !IsValid(System) || ProjectileTransform.ContainsNaN() || ActiveTrails.Contains(Entity))
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("Mass 投掷物 %d 的拖尾 %s 无法启动：世界已结束、资产或变换无效，或实体已有拖尾。"),
			Entity.Index, *GetPathNameSafe(System));
		return false;
	}

	// 注册时即处在发射点，避免积累从原点到发射点的首帧粒子线段。
	const FTransform Transform = Trail.MakeWorldTransform(ProjectileTransform);
	UParticleSystemComponent* Component = UGameplayStatics::SpawnEmitterAtLocation(GetWorld(), System, Transform, false, EPSCPoolMethod::None, false);
	if (!Component)
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("无法在世界 %s 创建投掷物 %d 的 Cascade 拖尾 %s。"),
			*GetPathNameSafe(GetWorld()), Entity.Index, *System->GetPathName());
		return false;
	}
	Component->OnSystemFinished.AddDynamic(this, &UCastleCombatVFXSubsystem::OnTrailFinished);
	ActiveTrails.Add(Entity, Component);
	Component->Activate(true);
	return true;
}

void UCastleCombatVFXSubsystem::UpdateProjectileTrail(FMassEntityHandle Entity, const FTransform& TrailTransform)
{
	if (const auto* Component = ActiveTrails.Find(Entity))
	{
		(*Component)->SetWorldTransform(TrailTransform);
	}
}

void UCastleCombatVFXSubsystem::StopProjectileTrail(FMassEntityHandle Entity)
{
	TObjectPtr<UParticleSystemComponent> Component;
	if (ActiveTrails.RemoveAndCopyValue(Entity, Component))
	{
		// DeactivateSystem 只抑制发射。已经离开发射点的粒子继续模拟到各自寿命结束。
		FadingTrails.Add(Component);
		Component->bAutoDestroy = true;
		Component->DeactivateSystem();
	}
}

void UCastleCombatVFXSubsystem::OnImpactFinished(UNiagaraComponent* Component)
{
	// 原生完成流程在本委托结束后自动销毁组件，世界退出由 ReleaseEffects 立即清理。
	FTimerHandle StopEmission;
	if (ActiveImpacts.RemoveAndCopyValue(Component, StopEmission))
	{
		GetWorld()->GetTimerManager().ClearTimer(StopEmission);
	}
}

void UCastleCombatVFXSubsystem::OnTrailFinished(UParticleSystemComponent* Component)
{
	// Cascade 在完成委托返回后执行 bAutoDestroy，避免在它更新粒子内部状态时重入销毁。
	FadingTrails.Remove(Component);
}

void UCastleCombatVFXSubsystem::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	// 过期项包含已死亡的敌人。按游戏时间回收，且完整句柄防止槽位复用继承冷却。
	const double Now = GetWorld()->GetTimeSeconds();
	for (auto It = ImmediateHitExpiry.CreateIterator(); It; ++It)
	{
		if (Now >= It.Value())
		{
			It.RemoveCurrent();
		}
	}
}

TStatId UCastleCombatVFXSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UCastleCombatVFXSubsystem, STATGROUP_Tickables);
}

void UCastleCombatVFXSubsystem::ReleaseEffects()
{
	// 世界结束无需等待粒子寿命。先解除委托，再销毁组件，避免清空期间重入容器。
	bEndingPlay = true;
	for (auto& Entry : ActiveImpacts)
	{
		GetWorld()->GetTimerManager().ClearTimer(Entry.Value);
		Entry.Key->OnSystemFinished.RemoveAll(this);
		Entry.Key->DestroyComponent();
	}
	for (const auto& Entry : ActiveTrails)
	{
		Entry.Value->OnSystemFinished.RemoveAll(this);
		Entry.Value->DestroyComponent();
	}
	for (UParticleSystemComponent* Component : FadingTrails)
	{
		Component->OnSystemFinished.RemoveAll(this);
		Component->DestroyComponent();
	}
	ActiveImpacts.Reset();
	ActiveTrails.Reset();
	FadingTrails.Reset();
	ImmediateHitExpiry.Reset();
	HitSystem = nullptr;
}

void UCastleCombatVFXSubsystem::OnWorldEndPlay(UWorld& InWorld)
{
	ReleaseEffects();
	Super::OnWorldEndPlay(InWorld);
}

void UCastleCombatVFXSubsystem::Deinitialize()
{
	ReleaseEffects();
	Super::Deinitialize();
}
