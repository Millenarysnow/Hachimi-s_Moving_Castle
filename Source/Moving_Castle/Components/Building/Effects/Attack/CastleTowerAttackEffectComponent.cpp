// Copyright Epic Games, Inc. All Rights Reserved.

#include "CastleTowerAttackEffectComponent.h"
#include "Audio/CastleAudioSubsystem.h"

#include "Castle/Actors/CastleBuildingBase.h"
#include "Castle/Data/CastleBuildingDefinition.h"
#include "Castle/Actors/CastleBuildings.h"
#include "Castle/Actors/CastleBoard.h"
#include "Castle/Support/CastleSupportTowerSubsystem.h"
#include "CastleMassUnitSubsystem.h"
#include "Engine/World.h"
#include "MassEntitySubsystem.h"
#include "Moving_Castle.h"
#include "Units/Mass/Projectiles/CastleMassHomingProjectileFragments.h"

UCastleTowerAttackEffectComponent::UCastleTowerAttackEffectComponent()
{
	// 塔攻击需要用逐发计时，但无待射项时关闭 Tick，避免每座箭塔常驻逐帧开销。
	PrimaryComponentTick.bCanEverTick = true;
	// 打包版（!WITH_EDITOR）中 Mass 的 PrePhysics 队列在 TG_PrePhysics 内异步执行，
	// 塔攻击 Tick 需同步查询敌人并生成追踪弹，放到 TG_PostUpdateWork 避免与 Mass 处理并发导致卡弹。
	PrimaryComponentTick.TickGroup = TG_PostUpdateWork;
	PrimaryComponentTick.bStartWithTickEnabled = false;
	SetComponentTickEnabled(false);
}

bool UCastleTowerAttackEffectComponent::GetTriggerFarmBonus(const FCastleBuildingTriggerContext& Context, float& OutBonus) const
{
	OutBonus = 0.0f;
	// D7 明确主动调用没有 NPC 增益；实体进入必须读取真实 NPC 状态，不能读取失败后改为零。
	if (Context.Source == ECastleBuildingTriggerSource::Manual) { return true; }
	UCastleMassUnitSubsystem* Units = GetWorld() ? GetWorld()->GetSubsystem<UCastleMassUnitSubsystem>() : nullptr;
	if (!Units)
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("建筑 %s 读取 NPC 农田增益失败：缺少当前世界单位子系统。"), *GetNameSafe(GetOwner()));
		return false;
	}
	return Units->GetNPCFarmBuff(Context.NPC, OutBonus);
}

bool UCastleTowerAttackEffectComponent::ExecuteEffect(const FCastleBuildingTriggerContext& Context)
{
	const ACastleBuildingBase* Building = Cast<ACastleBuildingBase>(GetOwner());
	const UCastleTowerAttackDataAsset* Data = nullptr;
	const FCastleTowerAttackLevelData* LevelData = nullptr;
	if (!ResolveAttackConfiguration(Data, LevelData)) { return false; }
	const int32 Level = Building->GetBuildingLevel();
	int64 NumberSum = GetTriggeredBuildingNumber(Context);
	if (Level < 1 || Level > 5 || NumberSum <= 0)
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("箭塔 %s 装填失败：等级或自身数字无效，定义=%s。"), *Building->GetPathName(), *GetPathNameSafe(Building->GetBuildingDefinition()));
		return false;
	}
	if (Level > 1)
	{
		ACastleBoard* Board = ACastleBoard::FindBoardForBuilding(Building);
		if (!Board)
		{
			UE_LOG(LogMoving_Castle, Error, TEXT("箭塔 %s 无所属棋盘，无法查询下层建筑。"), *Building->GetPathName());
			return false;
		}
		TArray<ACastleBuildingBase*> Below;
		if (!Board->GetBuildingsBelow(Building, Level == 5 ? -1 : Level - 1, Below)) { return false; }
		for (const ACastleBuildingBase* Other : Below) { NumberSum += Other->GetEffectiveBuildingNumber(); }
	}
	float Bonus = 0.0f;
	if (!GetTriggerFarmBonus(Context, Bonus)) { return false; }
	const double Total = static_cast<double>(NumberSum) + static_cast<double>(Bonus);
	if (!FMath::IsFinite(Total) || Total <= 0.0 || Total >= static_cast<double>(MAX_int64))
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("箭塔 %s 装填数字溢出或无效，定义=%s。"), *Building->GetPathName(), *GetPathNameSafe(Building->GetBuildingDefinition()));
		return false;
	}
	// D7 的取整只发生在自身、下层建筑和 NPC 增益全部相加之后，不能逐项取整。
	return QueueShots(FMath::FloorToInt64(Total));
}

bool UCastleTowerAttackEffectComponent::QueueShots(const int64 ShotCount)
{

	// 基类已经接受本次触发；即使发射间隔未到或上一发仍在处理，本次也必须独立排队。
	if (ShotCount <= 0 || PendingShotCount > MAX_int64 - ShotCount)
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("塔攻击待射队列溢出，建筑=%s；本次触发无法记录。"), *GetNameSafe(GetOwner()));
		return false;
	}
	if (PendingShotCount == 0 || bWaitingForExternalRetry)
	{
		// 队列空闲或错误恢复时只对齐首发时刻；连续队列的后续射击仍由冷却间隔推进。
		const UWorld* World = GetWorld();
		if (!IsValid(World))
		{
			UE_LOG(LogMoving_Castle, Error, TEXT("塔攻击接收新待射时无法访问世界时间，建筑=%s。"), *GetNameSafe(GetOwner()));
			bWaitingForExternalRetry = true;
			return false;
		}
		else
		{
			const double CurrentWorldTime = static_cast<double>(World->GetTimeSeconds());
			if (!FMath::IsFinite(CurrentWorldTime) || CurrentWorldTime < 0.0)
			{
				UE_LOG(LogMoving_Castle, Error, TEXT("塔攻击接收新待射时世界时间无效，建筑=%s，TimeSeconds=%f。"),
					*GetNameSafe(GetOwner()), CurrentWorldTime);
				bWaitingForExternalRetry = true;
				return false;
			}
			else
			{
				NextShotWorldTime = NextShotWorldTime < 0.0
					? CurrentWorldTime
					: FMath::Max(NextShotWorldTime, CurrentWorldTime);
				bWaitingForExternalRetry = false;
			}
		}
	}
	PendingShotCount += ShotCount;
	SetComponentTickEnabled(true);
	return true;
}

void UCastleTowerAttackEffectComponent::TickComponent(const float DeltaTime, const ELevelTick TickType,
	FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);

	if (PendingShotCount <= 0)
	{
		bWaitingForExternalRetry = false;
		SetComponentTickEnabled(false);
		return;
	}
	if (bWaitingForExternalRetry)
	{
		return;
	}
	if (!IsInGameThread())
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("塔攻击 Tick 必须运行在游戏线程，建筑=%s。"), *GetNameSafe(GetOwner()));
		bWaitingForExternalRetry = true;
		return;
	}
	if (!FMath::IsFinite(DeltaTime) || DeltaTime < 0.0f)
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("塔攻击收到无效 Tick 时间，建筑=%s，DeltaTime=%f。"), *GetNameSafe(GetOwner()), DeltaTime);
		bWaitingForExternalRetry = true;
		return;
	}

	const UCastleTowerAttackDataAsset* DataAsset = nullptr;
	const FCastleTowerAttackLevelData* LevelData = nullptr;
	if (!ResolveAttackConfiguration(DataAsset, LevelData))
	{
		bWaitingForExternalRetry = true;
		return;
	}
	const double IntervalSeconds = 1.0 / static_cast<double>(LevelData->AttacksPerSecond);
	if (!FMath::IsFinite(IntervalSeconds) || IntervalSeconds <= 0.0f)
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("塔攻击间隔无效，攻击资产=%s，等级=%d。"),
			*DataAsset->GetPathName(), LevelData->Level);
		bWaitingForExternalRetry = true;
		return;
	}
	const UWorld* World = GetWorld();
	if (!IsValid(World))
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("塔攻击无法读取当前世界时间，建筑=%s。"), *GetNameSafe(GetOwner()));
		bWaitingForExternalRetry = true;
		return;
	}
	const double CurrentWorldTime = static_cast<double>(World->GetTimeSeconds());
	if (!FMath::IsFinite(CurrentWorldTime) || CurrentWorldTime < 0.0)
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("塔攻击收到无效世界时间，建筑=%s，TimeSeconds=%f。"),
			*GetNameSafe(GetOwner()), CurrentWorldTime);
		bWaitingForExternalRetry = true;
		return;
	}

	// 冷却独立于待射队列：首发无历史冷却时本 Tick 即可发射，清空队列也不重置下一发时刻。
	if (NextShotWorldTime < 0.0)
	{
		NextShotWorldTime = CurrentWorldTime;
	}
	const auto* Building = CastChecked<ACastleBuildingBase>(GetOwner());
	const auto* Support = World->GetSubsystem<UCastleSupportTowerSubsystem>();
	if (!Support)
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("塔 %s 无法读取射速：当前世界缺少支援塔子系统。"), *Building->GetPathName());
		bWaitingForExternalRetry = true;
		return;
	}
	const float Rate = Support->GetTowerFireRateMultiplier(*Building);
	if (!FMath::IsFinite(Rate) || Rate <= 0.0f)
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("塔 %s 的有效射速倍率 %g 无效。"), *Building->GetPathName(), Rate);
		bWaitingForExternalRetry = true;
		return;
	}
	if (Rate != CooldownRateMultiplier && NextShotWorldTime > CurrentWorldTime)
	{
		NextShotWorldTime = CurrentWorldTime + (NextShotWorldTime - CurrentWorldTime) * CooldownRateMultiplier / Rate;
	}
	CooldownRateMultiplier = Rate;
	while (PendingShotCount > 0 && CurrentWorldTime + KINDA_SMALL_NUMBER >= NextShotWorldTime)
	{
		const double FollowingShotWorldTime = NextShotWorldTime + IntervalSeconds / Rate;
		if (!FMath::IsFinite(FollowingShotWorldTime))
		{
			UE_LOG(LogMoving_Castle, Error, TEXT("塔攻击下一发冷却时间溢出，攻击资产=%s，等级=%d。"),
				*DataAsset->GetPathName(), LevelData->Level);
			bWaitingForExternalRetry = true;
			return;
		}
		if (!FireOneShot(*DataAsset, *LevelData))
		{
			// 生成接口失败时保留当前待射项并暂停计时；新触发解除等待，避免逐帧重复错误日志。
			bWaitingForExternalRetry = true;
			return;
		}

		--PendingShotCount;
		NextShotWorldTime = FollowingShotWorldTime;
		if (PendingShotCount == 0)
		{
			bWaitingForExternalRetry = false;
			SetComponentTickEnabled(false);
			return;
		}
	}
}

void UCastleTowerAttackEffectComponent::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	// 合成会销毁原建筑 Actor；待射队列只属于原实例，不迁移到合成结果。
	ClearPendingShots();
	Super::EndPlay(EndPlayReason);
}

bool UCastleTowerAttackEffectComponent::ResolveAttackConfiguration(const UCastleTowerAttackDataAsset*& OutDataAsset,
	const FCastleTowerAttackLevelData*& OutLevelData) const
{
	OutDataAsset = nullptr;
	OutLevelData = nullptr;
	const ACastleBuildingBase* Building = Cast<ACastleBuildingBase>(GetOwner());
	if (!IsValid(Building))
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("塔攻击组件缺少有效建筑拥有者，组件=%s。"), *GetPathName());
		return false;
	}
	const UCastleBuildingDefinition* Definition = Building->GetBuildingDefinition();
	if (!IsValid(Definition) || !IsValid(Definition->AttackData))
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("建筑 %s 缺少有效的塔攻击 Data Asset，建筑定义=%s。"),
			*Building->GetName(), *GetPathNameSafe(Definition));
		return false;
	}
	FText FailureReason;
	if (!Definition->AttackData->ValidateConfiguration(FailureReason))
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("塔攻击配置无效，资产=%s，原因=%s。"),
			*Definition->AttackData->GetPathName(), *FailureReason.ToString());
		return false;
	}
	const FCastleTowerAttackLevelData* ExactLevel = Definition->AttackData->FindLevel(Building->GetBuildingLevel());
	if (ExactLevel == nullptr)
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("塔攻击资产 %s 没有建筑 %s 的当前等级 %d，拒绝发射。"),
			*Definition->AttackData->GetPathName(), *Building->GetName(), Building->GetBuildingLevel());
		return false;
	}
	OutDataAsset = Definition->AttackData;
	OutLevelData = ExactLevel;
	return true;
}

bool UCastleTowerAttackEffectComponent::FireOneShot(const UCastleTowerAttackDataAsset& DataAsset,
	const FCastleTowerAttackLevelData& LevelData)
{
	return FireProjectile(DataAsset, LevelData, LevelData.ProjectileDamage);
}

bool UCastleTowerAttackEffectComponent::FireProjectile(const UCastleTowerAttackDataAsset& DataAsset,
	const FCastleTowerAttackLevelData& LevelData, const float Damage)
{
	ACastleBuildingBase* Building = Cast<ACastleBuildingBase>(GetOwner());
	if (!IsValid(Building))
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("塔攻击发射时建筑已失效，组件=%s。"), *GetPathName());
		return false;
	}
	UCastleMassUnitSubsystem* Units = GetWorld() ? GetWorld()->GetSubsystem<UCastleMassUnitSubsystem>() : nullptr;
	if (!IsValid(Units))
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("塔攻击无法访问当前世界的 Mass 单位子系统，建筑=%s。"), *Building->GetName());
		return false;
	}
	UMassEntitySubsystem* MassEntities = GetWorld()->GetSubsystem<UMassEntitySubsystem>();
	if (!IsValid(MassEntities))
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("塔攻击无法访问当前世界的 Mass 实体管理器，建筑=%s。"), *Building->GetName());
		return false;
	}
	if (MassEntities->GetMutableEntityManager().IsProcessing())
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("Mass 正在处理时拒绝塔攻击发射，建筑=%s；待射项保留。"), *Building->GetName());
		return false;
	}

	// 发射点沿建筑自身局部 Z 偏移，随后转换到世界空间供三维半径查询和 Mass 生成共用。
	const FVector Origin = Building->GetActorTransform().TransformPosition(FVector(0.0f, 0.0f, DataAsset.LaunchHeightOffset));
	if (Origin.ContainsNaN())
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("塔攻击发射点包含无效坐标，建筑=%s，攻击资产=%s。"),
			*Building->GetName(), *DataAsset.GetPathName());
		return false;
	}
	FCastleMassUnitHandle Target;
	if (!Units->FindNearestEnemy(Origin, LevelData.AttackRadius, Target))
	{
		UE_LOG(LogMoving_Castle, Warning, TEXT("塔 %s 本次待射作废：攻击半径内没有存活敌人。"), *Building->GetName());
		return true;
	}

	FCastleMassHomingProjectileSpawn Spawn;
	Spawn.Origin = Origin;
	Spawn.Target = Target;
	// 红色空投影响发射时攻击力，已经射出的箭/炮弹保持逐发锁定伤害。
	const auto* Support = GetWorld()->GetSubsystem<UCastleSupportTowerSubsystem>();
	if (!Support)
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("塔 %s 无法发射：当前世界缺少支援塔子系统。"), *Building->GetPathName());
		return false;
	}
	Spawn.Damage = Damage * Support->GetTowerDamageMultiplier(*Building);
	TArray<FCastleMassUnitHandle> SpawnedProjectiles;
	FText FailureReason;
	if (!Units->SpawnHomingProjectiles(DataAsset.ProjectileConfiguration, { Spawn }, SpawnedProjectiles, FailureReason))
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("攻击塔 %s 生成追踪子弹失败，攻击资产=%s，原因=%s；待射数量保留。"),
			*Building->GetName(), *DataAsset.GetPathName(), *FailureReason.ToString());
		return false;
	}
	// 唯有箭塔正式箭矢标注吸血身份；炮塔和空投塔的联动弹仍使用原模板且不会吸血。
	if (Building->GetBuildingType() == ECastleBuildingType::ArcherTower)
	{
		check(SpawnedProjectiles.Num() == 1);
		MassEntities->GetMutableEntityManager().GetFragmentDataChecked<FCastleMassHomingProjectileFragment>(
			SpawnedProjectiles[0].Entity).bArcherTowerArrow = true;
		// 两个独立录音分别反馈拉弓和已成功发出的追踪箭。
		UCastleAudioSubsystem::PlaySFX(GetWorld(), ECastleSFXEvent::BowShot);
		UCastleAudioSubsystem::PlaySFX(GetWorld(), ECastleSFXEvent::ArrowFlight);
	}
	else if (Building->GetBuildingType() == ECastleBuildingType::CannonTower)
	{
		UCastleAudioSubsystem::PlaySFX(GetWorld(), ECastleSFXEvent::CannonFire);
	}
	return true;
}

void UCastleTowerAttackEffectComponent::ClearPendingShots()
{
	PendingShotCount = 0;
	NextShotWorldTime = -1.0;
	CooldownRateMultiplier = 1.0f;
	bWaitingForExternalRetry = false;
	SetComponentTickEnabled(false);
}
