// Copyright Epic Games, Inc. All Rights Reserved.

#include "CastleBoard.h"
#include "CastleAffixTypes.h"

#include "Castle/Visuals/CastleFloatingSwaySubsystem.h"
#include "Algo/RandomShuffle.h"
#include "Audio/CastleAudioSubsystem.h"
#include "Castle/Director/CastleDirectorSubsystem.h"
#include "Castle/Items/CastleBadgeSubsystem.h"
#include "Castle/Placement/CastleTowerSideGridComponent.h"
#include "Castle/PCG/CastleBuildingPCGSubsystem.h"
#include "Units/BuildingInteraction/CastleBuildingTriggerSubsystem.h"

#include "CastleBackpackComponent.h"
#include "CastleBuildingBase.h"
#include "CastleBuildingDefinition.h"
#include "CastleGroundTileActor.h"
#include "BuildingMergeComponent.h"
#include "AssemblyFlightComponent.h"
#include "CastleGroundGenerator.h"
#include "CastleCombatData.h"
#include "CastleMainTowerBalloonComponent.h"
#include "CastleMainTowerComponent.h"
#include "CastleMassEnemySpawner.h"
#include "CastleShopComponent.h"
#include "CastleNavigationSubsystem.h"
#include "CastleTowerDispatchConfigDataAsset.h"
#include "CastleTowerDispatchSubsystem.h"
#include "Interaction/CastleTowerDispatchDoors.h"
#include "Components/SceneComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/Engine.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Components/Building/Effects/CastleBuildingEffectComponent.h"
#include "Moving_Castle.h"
#include "UObject/ConstructorHelpers.h"

namespace
{
	// L05 随套件加载校验，正式棋盘只开放到 L04 的九层。
	constexpr int32 MaxPlayableTowerLayers = 9;

	/** 将局部空间法线转换成六面枚举，优先使用绝对值最大的轴。 */
	ECastleGridFace GetGridFaceFromNormal(const FVector& LocalNormal)
	{
		const FVector AbsNormal = LocalNormal.GetAbs();
		if (AbsNormal.Z >= AbsNormal.X && AbsNormal.Z >= AbsNormal.Y)
		{
			return LocalNormal.Z >= 0.0f ? ECastleGridFace::Up : ECastleGridFace::Down;
		}

		if (AbsNormal.X >= AbsNormal.Y)
		{
			return LocalNormal.X >= 0.0f ? ECastleGridFace::PositiveX : ECastleGridFace::NegativeX;
		}

		return LocalNormal.Y >= 0.0f ? ECastleGridFace::PositiveY : ECastleGridFace::NegativeY;
	}

	/** 返回一个面外侧紧邻的坐标增量。 */
	FIntVector GetGridFaceOffset(ECastleGridFace Face)
	{
		switch (Face)
		{
		case ECastleGridFace::Up:
			return FIntVector(0, 0, 1);
		case ECastleGridFace::Down:
			return FIntVector(0, 0, -1);
		case ECastleGridFace::PositiveX:
			return FIntVector(1, 0, 0);
		case ECastleGridFace::NegativeX:
			return FIntVector(-1, 0, 0);
		case ECastleGridFace::PositiveY:
			return FIntVector(0, 1, 0);
		case ECastleGridFace::NegativeY:
			return FIntVector(0, -1, 0);
		default:
			return FIntVector::ZeroValue;
		}
	}

	/** 返回一个面在棋盘局部坐标中的单位法线。 */
	FVector GetGridFaceNormal(ECastleGridFace Face)
	{
		switch (Face)
		{
		case ECastleGridFace::Up:
			return FVector::UpVector;
		case ECastleGridFace::Down:
			return FVector::DownVector;
		case ECastleGridFace::PositiveX:
			return FVector::ForwardVector;
		case ECastleGridFace::NegativeX:
			return -FVector::ForwardVector;
		case ECastleGridFace::PositiveY:
			return FVector::RightVector;
		case ECastleGridFace::NegativeY:
			return -FVector::RightVector;
		default:
			return FVector::UpVector;
		}
	}

}

ACastleBoard::ACastleBoard()
{
	// 棋盘管理器不需要 Tick；地面格由独立 Actor 承载，不依赖 PCG 或正式模型。
	PrimaryActorTick.bCanEverTick = false;

	SceneRoot = CreateDefaultSubobject<USceneComponent>(TEXT("SceneRoot"));
	SetRootComponent(SceneRoot);
	PrototypeBackpack = CreateDefaultSubobject<UCastleBackpackComponent>(TEXT("PrototypeBackpack"));

	GroundGeneratorClass = UCastleRandomGroundGenerator::StaticClass();
	// 项目初始规则是明确的资产配置；资产丢失时子系统拒绝更新，不生成替代规则。
	static ConstructorHelpers::FObjectFinder<UCastlePCGRuleSetDataAsset> PCGRules(TEXT("/Game/MovingCastle/Data/DA_CastlePCGRuleSet.DA_CastlePCGRuleSet"));
	PCGRuleSet = PCGRules.Object;

	static ConstructorHelpers::FClassFinder<AActor> MainTowerBlueprint(
		TEXT("/Game/MovingCastle/BP/BP_MainTower"));
	MainTowerClass = MainTowerBlueprint.Class;
}

void ACastleBoard::BeginPlay()
{
	Super::BeginPlay();

	// CombatData 由 BP_CastleBoard 蓝图或关卡实例通过原生引用链显式配置，缺失时在 SpawnMainTower 中明确报错。

	// 建造面由地图显式指定；塔侧模式从不创建地面作为备用来源。
	if (PlacementSurfaceMode == ECastlePlacementSurfaceMode::MainTowerSides)
	{
		if (!bSpawnMainTowerOnBeginPlay)
		{
			UE_LOG(LogMoving_Castle, Error, TEXT("棋盘 %s 启用了塔侧建造面但禁用了开局生成主塔。"), *GetPathName());
			return;
		}
		if (UsesProgressiveTowerLayers())
		{
			// 棋盘层数须对应正式可玩套件，最大层数同时受玩法上限和棋盘容量约束。
			if (UCastleMainTowerBalloonComponent::FindTierIndex(InitialUnlockedLayers) == INDEX_NONE
				|| UCastleMainTowerBalloonComponent::FindTierIndex(MaxTowerLayers) == INDEX_NONE
				|| MaxTowerLayers < InitialUnlockedLayers || MaxTowerLayers > MaxPlayableTowerLayers || GridSize.Z < MaxTowerLayers)
			{
				UE_LOG(LogMoving_Castle, Error, TEXT("棋盘 %s 的主塔层数配置无效：初始 %d，最大 %d，棋盘容量 %d；棋盘只开放 3、5、7、9 层。"),
					*GetPathName(), InitialUnlockedLayers, MaxTowerLayers, GridSize.Z);
				return;
			}
			if (!FMath::IsNearlyEqual(LayerHeight, 560.0f))
			{
				UE_LOG(LogMoving_Castle, Error, TEXT("棋盘 %s 的层高 %.2f cm 与主塔套件的 560 cm 不一致。"),
					*GetPathName(), LayerHeight);
				return;
			}
			CurrentUnlockedLayers = InitialUnlockedLayers;
		}
	}
	else if (PlacementSurfaceMode != ECastlePlacementSurfaceMode::GroundBoard)
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("棋盘 %s 的建造面模式无效。"), *GetPathName());
		return;
	}
	else if (bGenerateGroundOnBeginPlay)
	{
		FText FailureReason;
		if (!GenerateGround(FailureReason))
		{
			UE_LOG(LogMoving_Castle, Error, TEXT("棋盘 BeginPlay 生成地面失败：%s"), *FailureReason.ToString());
		}
	}

	if (PlacementSurfaceMode == ECastlePlacementSurfaceMode::GroundBoard && !GeneratedGroundCells.IsEmpty())
	{
		if (bDealPrototypeDeckOnBeginPlay) { InitializePrototypeDeck(); }
	}

	if (bSpawnMainTowerOnBeginPlay)
	{
		FText FailureReason;
		if (!SpawnMainTower(FailureReason))
		{
			UE_LOG(LogMoving_Castle, Error, TEXT("棋盘 %s 生成主塔失败（%s）：%s"), *GetPathName(),
				*GetPathNameSafe(MainTowerClass.Get()), *FailureReason.ToString());
			return;
		}
	}

	if (bDealPrototypeDeckOnBeginPlay && PlacementSurfaceMode == ECastlePlacementSurfaceMode::MainTowerSides)
	{
		InitializePrototypeDeck();
	}

	if (bSpawnInitialEnemiesOnBeginPlay)
	{
		FText FailureReason;
		if (!SpawnInitialEnemies(FailureReason))
		{
			UE_LOG(LogMoving_Castle, Error, TEXT("棋盘 BeginPlay 生成初始敌人失败：%s"), *FailureReason.ToString());
		}
	}
}

FIntVector ACastleBoard::GetBoardCenterCoordinate() const
{
	return GridOrigin + FIntVector(
		FMath::Max(0, (GridSize.X - 1) / 2),
		FMath::Max(0, (GridSize.Y - 1) / 2),
		0);
}

bool ACastleBoard::SpawnMainTower(FText& OutFailureReason)
{
	OutFailureReason = FText::GetEmpty();
	if (IsValid(MainTowerActor))
	{
		OutFailureReason = FText::FromString(TEXT("棋盘已经生成过主塔，不能重复生成。"));
		return false;
	}
	if (!IsValid(CombatData))
	{
		OutFailureReason = FText::FromString(TEXT("棋盘没有配置战斗 Data Asset。"));
		return false;
	}
	if (!CombatData->ValidateConfiguration(OutFailureReason))
	{
		return false;
	}
	if (MainTowerClass == nullptr || GetWorld() == nullptr)
	{
		OutFailureReason = FText::FromString(TEXT("棋盘没有配置有效的主塔 Actor 类或 World。"));
		return false;
	}
	if (!IsCoordinateWithinBoard(GetBoardCenterCoordinate()))
	{
		OutFailureReason = FText::FromString(TEXT("棋盘中心坐标超出棋盘范围。"));
		return false;
	}

	if (PlacementSurfaceMode == ECastlePlacementSurfaceMode::MainTowerSides && !ValidateBoardDimensions(OutFailureReason))
	{
		return false;
	}
	if (UsesProgressiveTowerLayers())
	{
		if (TowerBalloonLimitsByTier.Num() != 4 || !FMath::IsFinite(TowerHealthPerBalloon) || TowerHealthPerBalloon <= 0.0f)
		{
			OutFailureReason = FText::FromString(TEXT("主塔须显式配置四个等级的气球上限以及有限正数的每球生命。"));
			return false;
		}
		for (const int32 Count : TowerBalloonLimitsByTier)
		{
			if (Count < 1 || Count > 100 || !FMath::IsFinite(Count * TowerHealthPerBalloon))
			{
				OutFailureReason = FText::FromString(TEXT("主塔各级气球上限须在 1～100，每级换算出的生命上限须为有限数。"));
				return false;
			}
		}
	}

	// 主塔和普通建筑共用最低格的底面锚点；塔侧放置占用塔身外侧而非塔根格。
	// 使用棋盘变换转换偏移，保证旋转和缩放棋盘时主塔仍与其他建筑保持同一落格规则。
	const FVector TowerBottomCenter = GetGridWorldLocation(GetBoardCenterCoordinate())
		+ GetActorTransform().TransformVector(FVector(0.0f, 0.0f, -LayerHeight * 0.5f));
	const FTransform TowerTransform(GetActorQuat(), TowerBottomCenter, GetActorScale3D());
	AActor* TowerActor = GetWorld()->SpawnActorDeferred<AActor>(MainTowerClass, TowerTransform, this, nullptr,
		ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
	if (TowerActor == nullptr)
	{
		OutFailureReason = FText::FromString(TEXT("World 延迟生成主塔 Actor 失败。"));
		return false;
	}

	UCastleMainTowerComponent* TowerComponent = NewObject<UCastleMainTowerComponent>(TowerActor, TEXT("MainTowerHealth"));
	if (TowerComponent == nullptr)
	{
		TowerActor->Destroy();
		OutFailureReason = FText::FromString(TEXT("创建主塔生命组件失败。"));
		return false;
	}
	TowerActor->AddInstanceComponent(TowerComponent);
	TowerComponent->MaxHealth = CombatData->MainTowerMaxHealth;
	if (UsesProgressiveTowerLayers())
	{
		TowerComponent->MaxBalloons = TowerBalloonLimitsByTier[0];
		TowerComponent->HealthPerBalloon = TowerHealthPerBalloon;
		TowerComponent->MaxHealth = TowerHealthPerBalloon * TowerComponent->MaxBalloons;
	}
	TowerComponent->TargetHeightOffset = CombatData->MainTowerTargetHeightOffset;
	const int32 TowerLayerCount = UsesProgressiveTowerLayers() ? InitialUnlockedLayers : 3;
	const float TowerShaftHeight = static_cast<float>(TowerLayerCount) * LayerHeight;
	FString TowerGeometryFailure;
	if (!TowerComponent->SetTowerShaftDimensions(FCastleTowerPrism::DefaultShaftWidth,
		TowerShaftHeight, TowerGeometryFailure))
	{
		TowerActor->Destroy();
		OutFailureReason = FText::FromString(FString::Printf(TEXT("主塔战斗塔身几何初始化失败：%s"), *TowerGeometryFailure));
		return false;
	}
	if (!TowerComponent->InitializeHealth())
	{
		TowerActor->Destroy();
		OutFailureReason = FText::FromString(TEXT("主塔生命组件初始化失败。"));
		return false;
	}
	TowerComponent->RegisterComponent();
	TowerActor->FinishSpawning(TowerTransform);

	UCastleMainTowerSubsystem* TowerSubsystem = GetWorld()->GetSubsystem<UCastleMainTowerSubsystem>();
	if (TowerSubsystem == nullptr || TowerSubsystem->GetRegisteredMainTower() != TowerComponent)
	{
		TowerActor->Destroy();
		OutFailureReason = FText::FromString(TEXT("主塔生成后没有成功注册到当前 World。"));
		return false;
	}

	if (PlacementSurfaceMode == ECastlePlacementSurfaceMode::MainTowerSides)
	{
		// 真实塔根在 FinishSpawning 后才确定。完整初始化前不发布主塔或侧格索引。
		if (UsesProgressiveTowerLayers() && !InitializeProgressiveTowerPresentation(*TowerActor, *TowerComponent, OutFailureReason))
		{
			TowerActor->Destroy();
			return false;
		}
		UCastleTowerSideGridComponent* Grid = NewObject<UCastleTowerSideGridComponent>(TowerActor, TEXT("TowerSideGrid"));
		TowerActor->AddInstanceComponent(Grid);
		Grid->RegisterComponent();
		const int32 RunSeed = bUseFixedTowerSideSeed ? FixedTowerSideSeed : static_cast<int32>(GetTypeHash(FGuid::NewGuid()));
		if (!Grid->Initialize(GetBoardCenterCoordinate(), GetUnlockedLayerCount(), GroundTileSize, CellSize, LayerHeight,
			TowerSideSurfaceOffset, RunSeed, OutFailureReason))
		{
			TowerActor->Destroy();
			return false;
		}
		if (TowerDispatchConfig)
		{
			UCastleTowerDispatchDoors* Doors = NewObject<UCastleTowerDispatchDoors>(TowerActor, TEXT("TowerDispatchDoors"));
			TowerActor->AddInstanceComponent(Doors);
			Doors->RegisterComponent();
			UCastleTowerDispatchSubsystem* Dispatch = GetWorld()->GetSubsystem<UCastleTowerDispatchSubsystem>();
			if (!Doors->Initialize(*this, OutFailureReason) || !Dispatch->Configure(TowerDispatchConfig, OutFailureReason))
			{
				TowerActor->Destroy();
				return false;
			}
		}
		TowerSideGrid = Grid;
		UE_LOG(LogMoving_Castle, Display, TEXT("主塔 %s 已生成 %d 个侧格（种子 %d）；本局不生成地面棋盘。"),
			*GetPathNameSafe(TowerActor), Grid->GetCells().Num(), RunSeed);
	}
	MainTowerActor = TowerActor;
	// 主塔、吊挂和侧格全部就绪后才发布给本局表现系统。
	if (auto* Sway = GetWorld()->GetSubsystem<UCastleFloatingSwaySubsystem>()) { Sway->RegisterBoard(*this); }
	UE_LOG(LogMoving_Castle, Display, TEXT("主塔已在棋盘中心格 (%d, %d, %d) 生成，生命 %.1f。"),
		GetBoardCenterCoordinate().X, GetBoardCenterCoordinate().Y, GetBoardCenterCoordinate().Z,
		TowerComponent->MaxHealth);
	return true;
}

bool ACastleBoard::InitializeProgressiveTowerPresentation(AActor& Tower, UCastleMainTowerComponent& Health, FText& OutReason)
{
	USceneComponent* Root = Tower.GetRootComponent();
	const TInlineComponentArray<UStaticMeshComponent*> Meshes(&Tower);
	if (!IsValid(Root) || Meshes.Num() != 1 || Meshes[0]->GetFName() != TEXT("TowerBodyMesh")
		|| Meshes[0]->GetStaticMesh() == nullptr)
	{
		OutReason = FText::FromString(FString::Printf(TEXT("主塔 %s 必须配置塔根和唯一含默认网格的 TowerBodyMesh。"), *Tower.GetPathName()));
		UE_LOG(LogMoving_Castle, Error, TEXT("%s"), *OutReason.ToString());
		return false;
	}
	// 只配置美术网格。双门组件稍后创建自己的 ECC_Pawn 地板，并保留中央断开。
	UStaticMeshComponent* Body = Meshes[0];
	Body->SetMobility(EComponentMobility::Movable);
	Body->SetCanEverAffectNavigation(false);
	Body->SetGenerateOverlapEvents(false);
	Body->SetCollisionResponseToAllChannels(ECR_Ignore);
	Body->SetCollisionResponseToChannel(ECC_Visibility, ECR_Block);
	Body->SetCollisionEnabled(ECollisionEnabled::QueryOnly);

	USceneComponent* Crown = NewObject<USceneComponent>(&Tower, TEXT("TowerCrownAnchor"));
	USceneComponent* Lift = NewObject<USceneComponent>(&Tower, TEXT("TowerBalloonAnchor"));
	for (USceneComponent* Anchor : {Crown, Lift})
	{
		Anchor->SetupAttachment(Root);
		Tower.AddInstanceComponent(Anchor);
		Anchor->RegisterComponent();
	}
	auto* Presentation = NewObject<UCastleMainTowerBalloonComponent>(&Tower, TEXT("TowerBalloons"));
	Tower.AddInstanceComponent(Presentation);
	Presentation->RegisterComponent();
	if (!Presentation->Initialize(Body, Crown, Lift, OutReason)
		|| !Presentation->PrepareTier(CurrentUnlockedLayers, OutReason))
	{
		return false;
	}

	Presentation->CommitPreparedTier(Health.CurrentHealth, Health.MaxHealth);
	if (!Health.AttachBalloonPresentation(Presentation, OutReason)) { return false; }
	TowerPresentation = Presentation;
	return true;
}

bool ACastleBoard::ExpandMainTowerLayers(const int32 TargetLayerCount, FText& OutReason)
{
	OutReason = FText::GetEmpty();
	const auto Reject = [&](const TCHAR* Detail)
	{
		OutReason = FText::FromString(FString::Printf(TEXT("棋盘 %s 无法将主塔 %s 扩层到 %d 层：%s。"),
			*GetPathName(), *GetPathNameSafe(MainTowerActor), TargetLayerCount, Detail));
		UE_LOG(LogMoving_Castle, Error, TEXT("%s"), *OutReason.ToString());
		return false;
	};
	if (!UsesProgressiveTowerLayers() || !IsValid(MainTowerActor) || !IsValid(TowerSideGrid) || !IsValid(TowerPresentation))
	{
		return Reject(TEXT("当前地图未启用扩层，或整塔表现、侧格未就绪"));
	}
	const int32 Tier = UCastleMainTowerBalloonComponent::FindTierIndex(TargetLayerCount);
	if (TargetLayerCount > MaxPlayableTowerLayers || Tier == INDEX_NONE)
	{
		return Reject(TEXT("主塔棋盘只开放 3、5、7、9 层"));
	}
	if (TargetLayerCount <= CurrentUnlockedLayers || TargetLayerCount > MaxTowerLayers)
	{
		return Reject(TEXT("目标层数必须严格大于当前开放层数且不得超过最大主塔层数"));
	}
	UCastleMainTowerComponent* Health = MainTowerActor->FindComponentByClass<UCastleMainTowerComponent>();
	if (!IsValid(Health)) { return Reject(TEXT("主塔生命组件缺失")); }
	const float NewShaftHeight = static_cast<float>(TargetLayerCount) * LayerHeight;
	FCastleTowerPrism ValidatedPrism;
	FString GeometryFailure;
	if (!FCastleTowerPrism::Build(MainTowerActor->GetActorTransform(),
		FCastleTowerPrism::DefaultShaftWidth, NewShaftHeight, ValidatedPrism, GeometryFailure))
	{
		return Reject(*FString::Printf(TEXT("目标塔身几何无效：%s"), *GeometryFailure));
	}

	// 扩层统一在静息坐标完成，退出后让新旧零件以同一相位恢复。
	const FScopedCastleSwayRest SwayRest(GetWorld(), true);
	// 先注册隐藏吊挂，再追加侧格。任一步失败都保留原等级网格、吊挂及旧房间索引。
	if (!TowerPresentation->PrepareTier(TargetLayerCount, OutReason)) { return false; }
	if (!TowerSideGrid->ExpandToLayerCount(TargetLayerCount, OutReason))
	{
		TowerPresentation->DiscardPreparedTier();
		return false;
	}
	if (!Health->SetTowerShaftDimensions(FCastleTowerPrism::DefaultShaftWidth, NewShaftHeight, GeometryFailure))
	{
		TowerPresentation->DiscardPreparedTier();
		return Reject(*FString::Printf(TEXT("提交主塔战斗塔身几何失败：%s"), *GeometryFailure));
	}

	FScopedCastleNavigationChange GeometryChange(GetWorld(), this);
	TowerPresentation->CommitPreparedTier(Health->CurrentHealth, Health->MaxHealth);
	CurrentUnlockedLayers = TargetLayerCount;
	UE_LOG(LogMoving_Castle, Display, TEXT("棋盘 %s 的主塔已切换为 %d 层整塔与配套吊挂。"), *GetPathName(), CurrentUnlockedLayers);
	return true;
}

bool ACastleBoard::SpawnInitialEnemies(FText& OutFailureReason)
{
	OutFailureReason = FText::GetEmpty();
	if (!IsValid(CombatData) || !CombatData->ValidateConfiguration(OutFailureReason))
	{
		return false;
	}
	if (!IsValid(MainTowerActor))
	{
		OutFailureReason = FText::FromString(TEXT("生成初始敌人前必须先生成主塔。"));
		return false;
	}
	if (IsValid(InitialEnemySpawner))
	{
		OutFailureReason = FText::FromString(TEXT("棋盘已经生成过初始敌人批次，不能重复生成。"));
		return false;
	}

	const FTransform SpawnerTransform(GetActorQuat(), GetActorLocation(), GetActorScale3D());
	ACastleMassEnemySpawner* Spawner = GetWorld()->SpawnActorDeferred<ACastleMassEnemySpawner>(
		ACastleMassEnemySpawner::StaticClass(), SpawnerTransform, this, nullptr,
		ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
	if (Spawner == nullptr)
	{
		OutFailureReason = FText::FromString(TEXT("World 延迟生成 Mass 敌人生成器失败。"));
		return false;
	}
	Spawner->Configuration = CombatData->EnemyConfiguration;
	Spawner->Count = CombatData->InitialEnemyCount;
	Spawner->InnerRadius = CombatData->EnemySpawnInnerRadius;
	Spawner->OuterRadius = CombatData->EnemySpawnOuterRadius;
	Spawner->HeightOffset = CombatData->EnemySpawnHeightOffset;
	Spawner->RandomSeed = CombatData->EnemySpawnSeed;
	Spawner->bSpawnOnBeginPlay = true;
	Spawner->FinishSpawning(SpawnerTransform);

	if (Spawner->SpawnedUnits.Num() != CombatData->InitialEnemyCount)
	{
		Spawner->Destroy();
		OutFailureReason = FText::FromString(TEXT("Mass 敌人生成器 BeginPlay 没有生成完整的初始批次。"));
		return false;
	}

	InitialEnemySpawner = Spawner;
	UE_LOG(LogMoving_Castle, Display, TEXT("已生成 %d 个主塔初始敌人，圆环范围 %.1f~%.1f cm。"),
		Spawner->SpawnedUnits.Num(), Spawner->InnerRadius, Spawner->OuterRadius);
	return true;
}

bool ACastleBoard::GenerateGround(FText& OutFailureReason)
{
	OutFailureReason = FText::GetEmpty();
	if (PlacementSurfaceMode != ECastlePlacementSurfaceMode::GroundBoard)
	{
		OutFailureReason = FText::FromString(TEXT("当前不是地面棋盘模式，不能生成地块。"));
		UE_LOG(LogMoving_Castle, Error, TEXT("棋盘 %s：%s"), *GetPathName(), *OutFailureReason.ToString());
		return false;
	}
	if (!ValidateBoardDimensions(OutFailureReason))
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("棋盘 %s 拒绝生成地面：%s"), *GetName(), *OutFailureReason.ToString());
		return false;
	}

	if (GroundGeneratorClass == nullptr)
	{
		OutFailureReason = FText::FromString(TEXT("棋盘没有配置地面生成策略类。"));
		return false;
	}

	if (GridSize.X <= 0 || GridSize.Y <= 0 || GridSize.Z <= 0)
	{
		OutFailureReason = FText::FromString(TEXT("棋盘尺寸必须在 X、Y、Z 三个方向都大于 0。"));
		return false;
	}

	if (BuildingByCoordinate.Num() > 0)
	{
		OutFailureReason = FText::FromString(TEXT("场上已经存在建筑，不能直接重新生成地面。"));
		return false;
	}

	UCastleGroundGenerator* Generator = NewObject<UCastleGroundGenerator>(this, GroundGeneratorClass);
	if (Generator == nullptr)
	{
		OutFailureReason = FText::FromString(TEXT("无法创建地面生成策略对象。"));
		return false;
	}

	FCastleGroundGenerationRequest Request;
	FIntPoint Min, Max;
	GetBoardExtent(Min, Max);
	Request.GridSize = FIntVector(Max.X-Min.X+1, Max.Y-Min.Y+1, GridSize.Z);
	Request.Origin = FIntVector(Min.X, Min.Y, GridOrigin.Z);
	Request.Seed = GroundSeed;

	const FCastleGroundGenerationResult Result = Generator->GenerateGround(Request);
	return ApplyGroundGenerationResult(Result, OutFailureReason);
}

bool ACastleBoard::ApplyGroundGenerationResult(const FCastleGroundGenerationResult& Result, FText& OutFailureReason)
{
	OutFailureReason = FText::GetEmpty();
	if (PlacementSurfaceMode != ECastlePlacementSurfaceMode::GroundBoard)
	{
		OutFailureReason = FText::FromString(TEXT("当前不是地面棋盘模式，不能接收地块。"));
		UE_LOG(LogMoving_Castle, Error, TEXT("棋盘 %s：%s"), *GetPathName(), *OutFailureReason.ToString());
		return false;
	}
	if (!ValidateBoardDimensions(OutFailureReason))
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("棋盘 %s 拒绝接收地面结果：%s"), *GetName(), *OutFailureReason.ToString());
		return false;
	}

	if (BuildingByCoordinate.Num() > 0)
	{
		OutFailureReason = FText::FromString(TEXT("场上已经存在建筑，不能替换现有地面结果。"));
		return false;
	}

	if (GridSize.X <= 0 || GridSize.Y <= 0 || GridSize.Z <= 0)
	{
		OutFailureReason = FText::FromString(TEXT("棋盘尺寸无效，无法接收地面结果。"));
		return false;
	}

	FIntPoint Min, Max;
	GetBoardExtent(Min, Max);
	if (!ValidateGroundResult(Result, Min, Max, OutFailureReason)) { return false; }

	// 数据和 Actor 都准备完成后才提交新地面，失败时保留原棋盘状态。
	const FScopedCastleNavigationChange NavigationChange(GetWorld(), this);
	if (!RebuildGroundVisualization(Result.Cells, OutFailureReason))
	{
		return false;
	}
	GeneratedGroundCells = Result.Cells;
	return true;
}

bool ACastleBoard::ValidateGroundResult(const FCastleGroundGenerationResult& Result, const FIntPoint Min,
	const FIntPoint Max, FText& OutFailureReason) const
{
	const int64 ExpectedCellCount = static_cast<int64>(Max.X - Min.X + 1) * (Max.Y - Min.Y + 1);
	if (Result.Cells.Num() != ExpectedCellCount)
	{
		OutFailureReason = FText::FromString(FString::Printf(TEXT("地面结果数量不完整：需要 %lld 个，实际收到 %d 个。"), ExpectedCellCount, Result.Cells.Num()));
		return false;
	}

	TSet<FIntVector> UniqueCoordinates;
	UniqueCoordinates.Reserve(Result.Cells.Num());

	for (const FCastleGroundCell& Cell : Result.Cells)
	{
		if (Cell.Coordinate.X < Min.X || Cell.Coordinate.X > Max.X
			|| Cell.Coordinate.Y < Min.Y || Cell.Coordinate.Y > Max.Y || Cell.Coordinate.Z != GridOrigin.Z)
		{
			OutFailureReason = FText::FromString(FString::Printf(TEXT("地面结果包含越界或非地面层坐标 (%d, %d, %d)。"), Cell.Coordinate.X, Cell.Coordinate.Y, Cell.Coordinate.Z));
			return false;
		}

		if (UniqueCoordinates.Contains(Cell.Coordinate))
		{
			OutFailureReason = FText::FromString(FString::Printf(TEXT("地面结果包含重复坐标 (%d, %d, %d)。"), Cell.Coordinate.X, Cell.Coordinate.Y, Cell.Coordinate.Z));
			return false;
		}
		UniqueCoordinates.Add(Cell.Coordinate);

		if (!CastleTileColors::IsPlayable(Cell.Color))
		{
			OutFailureReason = FText::FromString(FString::Printf(TEXT("地面坐标 (%d, %d, %d) 必须使用红、黄、蓝、绿之一，实际颜色=%d。"),
				Cell.Coordinate.X, Cell.Coordinate.Y, Cell.Coordinate.Z, static_cast<int32>(Cell.Color)));
			UE_LOG(LogMoving_Castle, Error, TEXT("棋盘 %s 拒绝非法地面：%s"), *GetName(), *OutFailureReason.ToString());
			return false;
		}
	}

	return true;
}

void ACastleBoard::SetGroundPresentationHidden(const bool bInHidden)
{
	if (bGroundPresentationHidden == bInHidden) { return; }
	// 先核对整份索引，损坏状态明确报错，不能静默略过丢失的地块。
	for (const auto& Pair : GroundTiles)
	{
		if (!IsValid(Pair.Value))
		{
			UE_LOG(LogMoving_Castle, Error, TEXT("棋盘 %s 无法切换地块显隐：坐标 %s 的 Actor 已失效。"),
				*GetName(), *Pair.Key.ToString());
			return;
		}
	}
	for (const auto& Pair : GroundTiles) { Pair.Value->SetGroundPresentationHidden(bInHidden); }
	bGroundPresentationHidden = bInHidden;
}

void ACastleBoard::GetBoardExtent(FIntPoint& OutMin, FIntPoint& OutMax) const
{
	OutMin = FIntPoint(GridOrigin.X - ExpansionRings, GridOrigin.Y - ExpansionRings);
	OutMax = FIntPoint(GridOrigin.X + GridSize.X - 1 + ExpansionRings, GridOrigin.Y + GridSize.Y - 1 + ExpansionRings);
}

bool ACastleBoard::ExpandBoard(FText& OutFailureReason)
{
	OutFailureReason = FText::GetEmpty();
	// 所有拒绝都发生在提交之前；既不临时改尺寸，也不重建已有 Actor。
	const auto Reject = [this, &OutFailureReason](const FString& Reason)
	{
		OutFailureReason = FText::FromString(Reason);
		UE_LOG(LogMoving_Castle, Error, TEXT("棋盘 %s 拒绝扩张：%s"), *GetName(), *Reason);
		return false;
	};
	if (PlacementSurfaceMode != ECastlePlacementSurfaceMode::GroundBoard)
	{
		return Reject(TEXT("地面扩张仅用于地面棋盘模式。"));
	}
	if (!ValidateBoardDimensions(OutFailureReason)) { return Reject(OutFailureReason.ToString()); }
	FIntPoint Min, Max;
	GetBoardExtent(Min, Max);
	if (Max.X - Min.X + 3 > MaxBoardSize || Max.Y - Min.Y + 3 > MaxBoardSize)
	{
		OutFailureReason = FText::FromString(FString::Printf(TEXT("当前尺寸 %d×%d，已达上限 %d×%d，不能再扩张一圈。"),
			Max.X-Min.X+1, Max.Y-Min.Y+1, MaxBoardSize, MaxBoardSize));
		UE_LOG(LogMoving_Castle, Warning, TEXT("棋盘 %s：%s"), *GetName(), *OutFailureReason.ToString());
		return false;
	}
	FCastleGroundGenerationResult Current;
	Current.Cells = GeneratedGroundCells;
	if (!ValidateGroundResult(Current, Min, Max, OutFailureReason)) { return Reject(OutFailureReason.ToString()); }
	if (GetWorld())
	{
		if (GroundTiles.Num() != GeneratedGroundCells.Num())
		{ return Reject(TEXT("已有地块 Actor 索引数量与地面数据不一致。")); }
		for (const FCastleGroundCell& Cell : GeneratedGroundCells)
		{
			const auto* Tile = GroundTiles.Find(Cell.Coordinate);
			if (!Tile || !IsValid(Tile->Get()))
			{ return Reject(FString::Printf(TEXT("已有地块 Actor 缺失或失效，坐标 %s。"), *Cell.Coordinate.ToString())); }
		}
	}
	if (!GroundGeneratorClass) { return Reject(TEXT("GroundGeneratorClass 未配置。")); }
	UCastleGroundGenerator* Generator = NewObject<UCastleGroundGenerator>(this, GroundGeneratorClass);
	if (!Generator) { return Reject(TEXT("GroundGeneratorClass 无法创建生成器。")); }
	FCastleGroundGenerationRequest Request;
	Request.Origin = FIntVector(Min.X-1, Min.Y-1, GridOrigin.Z);
	Request.GridSize = FIntVector(Max.X-Min.X+3, Max.Y-Min.Y+3, GridSize.Z);
	Request.Seed = GroundSeed;
	const auto Candidate = Generator->GenerateGround(Request);
	if (!ValidateGroundResult(Candidate, Min-FIntPoint(1,1), Max+FIntPoint(1,1), OutFailureReason))
	{ return Reject(OutFailureReason.ToString()); }
	for (const auto& Old : GeneratedGroundCells)
	{
		FCastleGroundCell New;
		if (!Candidate.FindCell(Old.Coordinate, New) || New.Color != Old.Color)
		{
			return Reject(FString::Printf(TEXT("生成器 %s 改变已有地块 (%d, %d, %d) 的颜色或数字。"),
				*GroundGeneratorClass->GetName(), Old.Coordinate.X, Old.Coordinate.Y, Old.Coordinate.Z));
		}
	}
	TArray<FCastleGroundCell> Added;
	for (const auto& Cell : Candidate.Cells)
	{
		// 明确的增量集合：旧范围已逐格校验，仅对外围格创建 Actor。
		if (Cell.Coordinate.X < Min.X || Cell.Coordinate.X > Max.X || Cell.Coordinate.Y < Min.Y || Cell.Coordinate.Y > Max.Y)
		{ Added.Add(Cell); }
	}
	TMap<FIntVector, TObjectPtr<ACastleGroundTileActor>> NewTiles;
	if (!CreateGroundTileActors(Added, NewTiles, OutFailureReason)) { return Reject(OutFailureReason.ToString()); }
	// 地块从不参与导航，因此扩张不能发起导航版本变化或让共享巡逻路线失效。
	GroundTiles.Append(NewTiles);
	GeneratedGroundCells.Append(Added);
	++ExpansionRings;
	GetBoardExtent(Min, Max);
	UE_LOG(LogMoving_Castle, Display, TEXT("棋盘 %s 扩张成功：范围 (%d,%d)～(%d,%d)，尺寸 %d×%d。"),
		*GetName(), Min.X, Min.Y, Max.X, Max.Y, Max.X-Min.X+1, Max.Y-Min.Y+1);
	OnBoardExpanded.Broadcast(this);
	return true;
}

bool ACastleBoard::TryGetGroundCell(const FIntVector& Coordinate, FCastleGroundCell& OutCell) const
{
	for (const FCastleGroundCell& Cell : GeneratedGroundCells)
	{
		if (Cell.Coordinate == Coordinate)
		{
			OutCell = Cell;
			return true;
		}
	}

	return false;
}

bool ACastleBoard::UsesProgressiveTowerLayers() const
{
	return PlacementSurfaceMode == ECastlePlacementSurfaceMode::MainTowerSides && bEnableProgressiveTowerLayers;
}

int32 ACastleBoard::GetUnlockedLayerCount() const
{
	return UsesProgressiveTowerLayers() ? CurrentUnlockedLayers : GridSize.Z;
}

bool ACastleBoard::IsCoordinateWithinBoard(const FIntVector& Coordinate) const
{
	const FIntVector RelativeCoordinate = Coordinate - GridOrigin;
	return RelativeCoordinate.X >= -ExpansionRings && RelativeCoordinate.X < GridSize.X + ExpansionRings
		&& RelativeCoordinate.Y >= -ExpansionRings && RelativeCoordinate.Y < GridSize.Y + ExpansionRings
		&& RelativeCoordinate.Z >= 0 && RelativeCoordinate.Z < GetUnlockedLayerCount();
}

bool ACastleBoard::CanPlaceBuilding(const FIntVector& Coordinate, const FCastleBuildingDescriptor& Descriptor, FText& OutFailureReason) const
{
	return CanPlaceBuildingInternal(Coordinate, Descriptor, nullptr, OutFailureReason);
}

bool ACastleBoard::CanPlaceBuildingAtCursor(const FCastleGridCursorTarget& CursorTarget, const FCastleBuildingDescriptor& Descriptor, FText& OutFailureReason) const
{
	FIntVector Coordinate;
	return TryResolvePlacementCoordinate(CursorTarget, Coordinate, OutFailureReason)
		&& CanPlaceBuildingInternal(Coordinate, Descriptor, &CursorTarget, OutFailureReason);
}

bool ACastleBoard::CanPlaceBuildingInternal(const FIntVector& Coordinate, const FCastleBuildingDescriptor& Descriptor, const FCastleGridCursorTarget* CursorTarget, FText& OutFailureReason) const
{
	OutFailureReason = FText::GetEmpty();

	if (!ValidateBuildingDescriptor(Descriptor, OutFailureReason))
	{
		return false;
	}

	FIntPoint Min, Max;
	GetBoardExtent(Min, Max);
	const int32 UnlockedLayers = GetUnlockedLayerCount();
	const TArray<FIntVector> Footprint = BuildPlacementFootprint(Coordinate, Descriptor.Level);
	for (const FIntVector& Cell : Footprint)
	{
		if (Cell.Z < GridOrigin.Z || Cell.Z >= GridOrigin.Z + UnlockedLayers)
		{
			OutFailureReason = FText::FromString(FString::Printf(TEXT("建筑高度超出当前开放的 %d 层。"), UnlockedLayers));
			return false;
		}
		if (Cell.X < Min.X-MaxOverhangCells || Cell.X > Max.X+MaxOverhangCells
			|| Cell.Y < Min.Y-MaxOverhangCells || Cell.Y > Max.Y+MaxOverhangCells)
		{
			OutFailureReason = FText::FromString(FString::Printf(TEXT("最多伸出棋盘边界 %d 格。"), MaxOverhangCells));
			return false;
		}
		// 原本的房间占用不能描述主塔，否则主塔会被计数、合成或当成 PCG 邻居。
		if (IsMainTowerCellReserved(Cell))
		{
			OutFailureReason = FText::FromString(TEXT("建筑不能占用主塔塔身。"));
			return false;
		}
		if (GetBuildingAt(Cell) != nullptr)
		{
			OutFailureReason = FText::FromString(TEXT("建筑占用范围中有格子已被占用。"));
			return false;
		}
	}
	// 多格建筑按本次实际占用的格数计量，恰好达到本级容量时仍可放置。
	const int64 ResultingCells = static_cast<int64>(GetOccupiedRoomCellCount()) + Footprint.Num();
	const auto WithinRoomLimit = [&](const int32 Limit, const UObject* Source)
	{
		if (Limit < 1)
		{
			OutFailureReason = INVTEXT("主塔房间上限无效，无法放置。");
			UE_LOG(LogMoving_Castle, Error, TEXT("棋盘 %s 的房间上限来源 %s 返回了无效容量 %d。"),
				*GetPathName(), *GetPathNameSafe(Source), Limit);
			return false;
		}
		if (ResultingCells > Limit)
		{
			OutFailureReason = FText::Format(INVTEXT("本次放置会超过当前主塔房间上限（{0} 格）。"), Limit);
			return false;
		}
		return true;
	};
	const UWorld* World = GetWorld();
	const auto* Director = World ? World->GetSubsystem<UCastleDirectorSubsystem>() : nullptr;
	if (Director && Director->IsRunning())
	{
		if (!WithinRoomLimit(Director->GetCurrentRoomLimit(), Director)) { return false; }
	}
	else
	{
		for (const UCastleShopComponent* Shop : BoundShops)
		{
			if (!IsValid(Shop))
			{
				OutFailureReason = INVTEXT("棋盘绑定的商店无效，无法读取房间上限。");
				UE_LOG(LogMoving_Castle, Error, TEXT("棋盘 %s 的绑定商店 %s 无效。"), *GetPathName(), *GetPathNameSafe(Shop));
				return false;
			}
			if (!WithinRoomLimit(Shop->RoomLimit, Shop)) { return false; }
		}
	}
	// 整座建筑只逐格检查高度、水平边界与占用，不要求下方存在地面或建筑。
	// 悬空和多格建筑部分悬空都允许；属性仍必须匹配当前选中的唯一来源面。
	return HasPlacementMatch(Coordinate, Descriptor, CursorTarget, OutFailureReason);
}

ACastleBuildingBase* ACastleBoard::PlaceBuilding(const FIntVector& Coordinate, const FCastleBuildingDescriptor& Descriptor, bool bTryMerge, FText& OutFailureReason)
{
	return PlaceBuildingInternal(Coordinate, Descriptor, bTryMerge, nullptr, OutFailureReason);
}

ACastleBuildingBase* ACastleBoard::PlaceBuildingAtCursor(const FCastleGridCursorTarget& CursorTarget,
	const FCastleBuildingDescriptor& Descriptor, const bool bTryMerge, FText& OutFailureReason)
{
	FIntVector Coordinate;
	return TryResolvePlacementCoordinate(CursorTarget, Coordinate, OutFailureReason)
		? PlaceBuildingInternal(Coordinate, Descriptor, bTryMerge, &CursorTarget, OutFailureReason) : nullptr;
}

ACastleBuildingBase* ACastleBoard::PlaceBuildingInternal(const FIntVector& Coordinate, const FCastleBuildingDescriptor& Descriptor, bool bTryMerge, const FCastleGridCursorTarget* CursorTarget, FText& OutFailureReason)
{
	OutFailureReason = FText::GetEmpty();

	if (!CanPlaceBuildingInternal(Coordinate, Descriptor, CursorTarget, OutFailureReason))
	{
		return nullptr;
	}

	const TArray<FIntVector> Footprint = BuildPlacementFootprint(Coordinate, Descriptor.Level);
	// 嵌套的 PCG 和动画提交共用这一轮静息姿态。
	const FScopedCastleSwayRest SwayRest(GetWorld(), true);
	// 在生成带碰撞的 Actor 之前暂停导航；动画观察继续持有暂停直到原有结束信号到达。
	const FScopedCastleNavigationChange NavigationChange(GetWorld(), this);
	ACastleBuildingBase* NewBuilding = SpawnBuildingActor(Descriptor, Footprint, OutFailureReason);
	if (NewBuilding == nullptr)
	{
		return nullptr;
	}

	if (!RegisterBuilding(NewBuilding, OutFailureReason))
	{
		NewBuilding->Destroy();
		return nullptr;
	}
	if (auto* PCG = GetWorld()->GetSubsystem<UCastleBuildingPCGSubsystem>()) { PCG->ObserveBoard(this); }

	if (GetWorld()->IsGameWorld())
	{
		// 格子立即占用，背包可立即扣除；视觉和实际等级替换严格等待原有飞入组件完成。
		// 每次放置都播放，即便调用者本次不希望自动合并，也不能跳过首次入场。
		NewBuilding->SetPlacementComplete(false);
		FPendingPlacement Request;
		Request.bTryMerge = bTryMerge;
		Request.Origin = bUseSharedVisualChangeOrigin ? VisualChangeOrigin : NewBuilding->GetActorLocation();
		PendingPlacements.Add(NewBuilding, Request);
		NewBuilding->AssemblyFlight->OnAssemblyFinishedNative.AddUObject(this, &ACastleBoard::HandlePlacementFinished);
		if (!NewBuilding->AssemblyFlight->StartAssembly())
		{
			// 起播前校验失败视为本次放置失败，移除占用并让背包入口恢复卡牌，不改为瞬间出现。
			OutFailureReason = FText::FromString(NewBuilding->AssemblyFlight->LastError);
			ForgetPlacement(NewBuilding);
			FText UnregisterReason;
			if (!UnregisterBuilding(NewBuilding, UnregisterReason))
			{
				UE_LOG(LogMoving_Castle, Error, TEXT("飞入起播失败后的占用清理失败：%s"), *UnregisterReason.ToString());
			}
			NewBuilding->Destroy();
			return nullptr;
		}
		// 放置校验、占格提交且飞入动画成功起播后立即触发建造音效，避免等待飞入结束造成体感滞后。
		UCastleAudioSubsystem::PlaySFX(GetWorld(), ECastleSFXEvent::Build);
		return NewBuilding;
	}

	// 编辑器世界只支持摆放/规则编辑，不执行游戏动画；实际游戏入口始终走上述完成事件。
	NewBuilding->SetPlacementComplete(true);
	if (!bTryMerge)
	{
		return NewBuilding;
	}

	// 合成失败不会撤销已经合法放置的建筑；只有在替换流程确实出错时记录原因。
	return TryMergePlacedBuilding(NewBuilding, bUseSharedVisualChangeOrigin ? VisualChangeOrigin : NewBuilding->GetActorLocation(), OutFailureReason);
}

void ACastleBoard::HandlePlacementFinished(UAssemblyFlightComponent* Flight, const bool bCompleted)
{
	ACastleBuildingBase* Building = Cast<ACastleBuildingBase>(Flight->GetOwner());
	// 新房落定或直接合并后，在最外层提交一次表现快照。
	const FScopedCastleSwayRest SwayRest(GetWorld(), true);
	const FPendingPlacement* Found = PendingPlacements.Find(Building);
	if (!Found) { return; }
	const FPendingPlacement Request = *Found;
	ForgetPlacement(Building);
	if (!bCompleted)
	{
		// Reset/失败只清理请求，不将不完整建筑标成可合并。重新放置即可重新进入完整流程。
		const FString Detail = Flight->LastError.IsEmpty() ? TEXT("放置飞入已取消。") : Flight->LastError;
		UE_LOG(LogMoving_Castle, Warning, TEXT("放置中止，不触发合并 [%s]：%s"), *GetNameSafe(Building), *Detail);
		ShowPrototypeMessage(Detail, FColor::Yellow);
		return;
	}
	if (!IsValid(Building) || Building->GetOccupiedCoordinates().IsEmpty()
		|| GetBuildingAt(Building->GetOccupiedCoordinates()[0]) != Building)
	{
		return;
	}
	Building->SetPlacementComplete(true);
	UE_LOG(LogMoving_Castle, Display, TEXT("放置飞入完成，开始检查合并 [%s]。"), *Building->GetName());
	if (Request.bTryMerge) { ReadyMergeRequests.Add(Building, Request.Origin); }
	ResolveReadyMerges();
	OnLayoutCommitted.Broadcast(this, Request.Origin);
}

void ACastleBoard::ResolveReadyMerges()
{
	// 完成顺序可以与放置顺序不同。所有仍有效的自动合并请求重新检查，双方都就绪才允许升级。
	TArray<TWeakObjectPtr<ACastleBuildingBase>> Requests;
	ReadyMergeRequests.GenerateKeyArray(Requests);
	Requests.Sort([](const TWeakObjectPtr<ACastleBuildingBase>& A, const TWeakObjectPtr<ACastleBuildingBase>& B)
	{
		return A.GetEvenIfUnreachable()->GetUniqueID() < B.GetEvenIfUnreachable()->GetUniqueID();
	});
	for (const TWeakObjectPtr<ACastleBuildingBase>& Request : Requests)
	{
		ACastleBuildingBase* Building = Request.Get();
		const FVector* Origin = ReadyMergeRequests.Find(Request);
		if (!IsValid(Building) || !Origin)
		{
			ReadyMergeRequests.Remove(Request);
			continue;
		}
		FText Reason;
		const FVector CapturedOrigin = *Origin;
		ACastleBuildingBase* Result = TryMergePlacedBuilding(Building, CapturedOrigin, Reason);
		if (!Reason.IsEmpty())
		{
			UE_LOG(LogMoving_Castle, Error, TEXT("放置完成后的合并失败：%s"), *Reason.ToString());
			ShowPrototypeMessage(Reason.ToString(), FColor::Red);
		}
		else if (Result != Building)
		{
			ShowPrototypeMessage(FString::Printf(TEXT("合成完成：Lv%d，占用 %d 格。"), Result->GetBuildingLevel(), Result->GetOccupiedCoordinates().Num()), FColor::Green);
			// 若更高等级邻居仍在放置，保留这次操作上下文，等待它完成后可继续升级。
			if (Result->CanMergeToNextLevel()) { ReadyMergeRequests.Add(Result, CapturedOrigin); }
		}
		else if (!Building->CanMergeToNextLevel())
		{
			ReadyMergeRequests.Remove(Request);
		}
	}
}

void ACastleBoard::ForgetPlacement(ACastleBuildingBase* Building)
{
	if (!Building) { return; }
	Building->AssemblyFlight->OnAssemblyFinishedNative.RemoveAll(this);
	PendingPlacements.Remove(Building);
	ReadyMergeRequests.Remove(Building);
}

void ACastleBoard::HandleBuildingDestroyed(AActor* Actor)
{
	// 直接销毁也会改变视觉快照，避免下帧读到已经拆除的部件。
	const FScopedCastleSwayRest SwayRest(GetWorld(), true);
	const FScopedCastleNavigationChange NavigationChange(GetWorld(), this);
	ACastleBuildingBase* Building = CastChecked<ACastleBuildingBase>(Actor);
	Building->BuildingEffect->OnBoardUnregistered(*this);
	if (auto* Triggers = GetWorld()->GetSubsystem<UCastleBuildingTriggerSubsystem>()) { Triggers->UnregisterBuilding(Building); }
	ForgetPlacement(Building);
	// 也覆盖关卡代码直接 Destroy 的中途取消；合并路径已先注销，不能删除新结果的坐标。
	bool bRemovedOccupancy = false;
	for (const FIntVector& Coordinate : Building->GetOccupiedCoordinates())
	{
		if (GetBuildingAt(Coordinate) == Building)
		{
			BuildingByCoordinate.Remove(Coordinate);
			bRemovedOccupancy = true;
		}
	}
	if (bRemovedOccupancy && !IsActorBeingDestroyed() && !GetWorld()->bIsTearingDown) { OnLayoutCommitted.Broadcast(this, Building->GetActorLocation()); }
}

void ACastleBoard::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	// 棋盘退场前先清理表现登记，避免随后销毁主塔留下失效快照。
	if (auto* Sway = GetWorld()->GetSubsystem<UCastleFloatingSwaySubsystem>()) { Sway->UnregisterBoard(*this); }
	for (const auto& Pair : BuildingByCoordinate)
	{
		if (ACastleBuildingBase* Building = Pair.Value.Get(); IsValid(Building))
		{
			Building->BuildingEffect->OnBoardUnregistered(*this);
			// 流送移除棋盘时不留下无人管理的触发区域；多格重复清理由子系统保持幂等。
			if (auto* Triggers = GetWorld()->GetSubsystem<UCastleBuildingTriggerSubsystem>()) { Triggers->UnregisterBuilding(Building); }
			Building->AssemblyFlight->OnAssemblyFinishedNative.RemoveAll(this);
			Building->OnDestroyed.RemoveDynamic(this, &ACastleBoard::HandleBuildingDestroyed);
		}
	}
	PendingPlacements.Reset();
	ReadyMergeRequests.Reset();
	DestroyGroundTileActors();
	// 塔侧格随主塔回收；单独移除棋盘时也不能留下可被射线命中的幽灵侧格。
	if (IsValid(TowerSideGrid) && IsValid(MainTowerActor) && EndPlayReason == EEndPlayReason::Destroyed)
	{
		MainTowerActor->Destroy();
	}
	TowerSideGrid = nullptr;
	Super::EndPlay(EndPlayReason);
}

ACastleBuildingBase* ACastleBoard::PlaceBuildingFromBackpack(const FIntVector& Coordinate, UCastleBackpackComponent* Backpack, int32 BackpackIndex, bool bTryMerge, FText& OutFailureReason)
{
	return PlaceBuildingFromBackpackInternal(Coordinate, Backpack, BackpackIndex, bTryMerge, nullptr, OutFailureReason);
}

ACastleBuildingBase* ACastleBoard::PlaceBuildingFromBackpackInternal(const FIntVector& Coordinate, UCastleBackpackComponent* Backpack, int32 BackpackIndex, bool bTryMerge, const FCastleGridCursorTarget* CursorTarget, FText& OutFailureReason)
{
	OutFailureReason = FText::GetEmpty();

	if (Backpack == nullptr)
	{
		OutFailureReason = FText::FromString(TEXT("放置建筑时没有提供背包组件。"));
		return nullptr;
	}

	FCastleBuildingDescriptor Descriptor;
	if (!Backpack->TryGetItemAt(BackpackIndex, Descriptor))
	{
		OutFailureReason = FText::FromString(TEXT("指定的背包槽位不存在。"));
		return nullptr;
	}
	if (Descriptor.Level != 1)
	{
		OutFailureReason = INVTEXT("只能从建筑栏放置一级单格建筑卡。");
		UE_LOG(LogMoving_Castle, Error, TEXT("棋盘 %s 拒绝从背包放置资产 %s（Lv%d）：%s"),
			*GetPathName(), *GetPathNameSafe(Descriptor.Definition.Get()), Descriptor.Level, *OutFailureReason.ToString());
		return nullptr;
	}

	// 先做完整校验，再取出卡牌；这样失败时背包不会发生任何变化。
	if (!CanPlaceBuildingInternal(Coordinate, Descriptor, CursorTarget, OutFailureReason))
	{
		return nullptr;
	}

	FCastleBuildingDescriptor RemovedDescriptor;
	FText RemoveReason;
	if (!Backpack->TryRemoveItemAt(BackpackIndex, RemovedDescriptor, RemoveReason))
	{
		OutFailureReason = RemoveReason;
		return nullptr;
	}

	ACastleBuildingBase* PlacedBuilding = PlaceBuildingInternal(Coordinate, RemovedDescriptor, bTryMerge, CursorTarget, OutFailureReason);
	if (PlacedBuilding != nullptr)
	{
		// 建筑放置成功后才提交消费，失败时仍可将卡牌回插原槽。
		Backpack->CommitAutoRefillFromTempBar();
		return PlacedBuilding;
	}

	// 生成失败时恢复卡牌；恢复失败属于严重状态错误，必须显式记录而不是静默丢牌。
	FText RestoreReason;
	if (!Backpack->TryInsertItemAt(BackpackIndex, RemovedDescriptor, RestoreReason))
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("从背包放置失败后的卡牌恢复失败：%s"), *RestoreReason.ToString());
	}

	return nullptr;
}

bool ACastleBoard::RemoveBuilding(ACastleBuildingBase* Building, FText& OutFailureReason)
{
	// 拆除及相邻 PCG 更新时，原件与新件均按静息姿态比较。
	const FScopedCastleSwayRest SwayRest(GetWorld(), true);
	OutFailureReason = FText::GetEmpty();

	if (Building == nullptr)
	{
		OutFailureReason = FText::FromString(TEXT("要移除的建筑为空。"));
		return false;
	}

	const FScopedCastleNavigationChange NavigationChange(GetWorld(), this);
	if (!UnregisterBuilding(Building, OutFailureReason))
	{
		return false;
	}

	const FVector RemovalOrigin = bUseSharedVisualChangeOrigin ? VisualChangeOrigin : Building->GetActorLocation();
	if (!Building->Destroy())
	{
		OutFailureReason = FText::FromString(TEXT("建筑已从棋盘索引移除，但 Actor 销毁失败。"));
		return false;
	}
	OnLayoutCommitted.Broadcast(this, RemovalOrigin);
	return true;
}

int32 ACastleBoard::GetPlacedBuildingCount() const
{
	TSet<ACastleBuildingBase*> UniqueBuildings;
	for (const TPair<FIntVector, TObjectPtr<ACastleBuildingBase>>& Pair : BuildingByCoordinate)
	{
		if (Pair.Value != nullptr)
		{
			UniqueBuildings.Add(Pair.Value.Get());
		}
	}

	return UniqueBuildings.Num();
}

TArray<ACastleBuildingBase*> ACastleBoard::GetPlacedBuildings() const
{
	TSet<ACastleBuildingBase*> UniqueBuildings;
	for (const TPair<FIntVector, TObjectPtr<ACastleBuildingBase>>& Pair : BuildingByCoordinate)
	{
		if (Pair.Value != nullptr)
		{
			UniqueBuildings.Add(Pair.Value.Get());
		}
	}

	TArray<ACastleBuildingBase*> Result;
	Result.Reserve(UniqueBuildings.Num());
	for (ACastleBuildingBase* Building : UniqueBuildings)
	{
		Result.Add(Building);
	}

	return Result;
}

bool ACastleBoard::IsHighwayCellActive(const FIntVector& Coordinate) const
{
	const ACastleBuildingBase* Building = GetBuildingAt(Coordinate);
	return IsValid(Building) && Building->GetRoomTrait() == ECastleRoomTrait::Highway
		&& Building->CanReceiveBuildingTrigger() && GetBuildingAt(Coordinate + FIntVector(0, 0, 1)) == nullptr;
}

TArray<FIntVector> ACastleBoard::GetActiveHighwayCells() const
{
	// 只在导航编译时读取占用。施工中的上层建筑已占格，因此能立即遮盖下层道路。
	TArray<FIntVector> Cells;
	for (const auto& Entry : BuildingByCoordinate)
	{
		if (IsHighwayCellActive(Entry.Key)) { Cells.Add(Entry.Key); }
	}
	return Cells;
}

ACastleBoard* ACastleBoard::FindBoardForBuilding(const ACastleBuildingBase* Building)
{
	if (!IsValid(Building) || !Building->GetWorld()) { return nullptr; }
	const TArray<FIntVector> Cells = Building->GetOccupiedCoordinates();
	if (Cells.IsEmpty()) { return nullptr; }
	for (TActorIterator<ACastleBoard> It(Building->GetWorld()); It; ++It)
	{
		if (It->GetBuildingAt(Cells[0]) == Building) { return *It; }
	}
	return nullptr;
}

bool ACastleBoard::ValidateEffectQuerySource(const ACastleBuildingBase* Source) const
{
	if (!IsValid(Source) || Source->GetWorld() != GetWorld() || !Source->CanReceiveBuildingTrigger()
		|| Source->GetOccupiedCoordinates().IsEmpty())
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("棋盘 %s 空间查询失败：源建筑 %s 无效、未初始化或未完成建造。"),
			*GetPathName(), *GetPathNameSafe(Source));
		return false;
	}
	for (const FIntVector& Cell : Source->GetOccupiedCoordinates())
	{
		if (GetBuildingAt(Cell) != Source)
		{
			UE_LOG(LogMoving_Castle, Error, TEXT("棋盘 %s 空间查询失败：源建筑 %s 的占用索引不完整。"), *GetPathName(), *Source->GetPathName());
			return false;
		}
	}
	return true;
}

bool ACastleBoard::GetBuildingsBelow(const ACastleBuildingBase* Source, int32 LayerCount,
	TArray<ACastleBuildingBase*>& OutBuildings) const
{
	OutBuildings.Reset();
	if (!ValidateEffectQuerySource(Source)) { return false; }
	if (LayerCount < -1)
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("棋盘 %s 下层查询失败：建筑 %s 的层数 %d 非法。"), *GetPathName(), *Source->GetPathName(), LayerCount);
		return false;
	}
	FIntVector Min = Source->GetOccupiedCoordinates()[0], Max = Min;
	for (const FIntVector& Cell : Source->GetOccupiedCoordinates()) { Min = Min.ComponentMin(Cell); Max = Max.ComponentMax(Cell); }
	TSet<ACastleBuildingBase*> Unique;
	for (const auto& Pair : BuildingByCoordinate)
	{
		const FIntVector& Cell = Pair.Key;
		// D6 定义的集合只有正下方若干层；地面不在建筑占用索引中，多格建筑只贡献一次数字。
		if (Cell.X < Min.X || Cell.X > Max.X || Cell.Y < Min.Y || Cell.Y > Max.Y || Cell.Z >= Min.Z
			|| (LayerCount >= 0 && static_cast<int64>(Min.Z) - Cell.Z > LayerCount)) { continue; }
		if (!IsValid(Pair.Value))
		{
			UE_LOG(LogMoving_Castle, Error, TEXT("棋盘 %s 下层查询遇到失效建筑索引，源=%s，格=%s。"), *GetPathName(), *Source->GetPathName(), *Cell.ToString());
			return false;
		}
		if (Pair.Value != Source && Pair.Value->CanReceiveBuildingTrigger()) { Unique.Add(Pair.Value); }
	}
	OutBuildings = Unique.Array();
	return true;
}

bool ACastleBoard::GetBuildingsInExpandedBounds(const ACastleBuildingBase* Source, const FIntVector& Expansion,
	TArray<ACastleBuildingBase*>& OutBuildings) const
{
	OutBuildings.Reset();
	if (!ValidateEffectQuerySource(Source)) { return false; }
	if (Expansion.X < 0 || Expansion.Y < 0 || Expansion.Z < 0)
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("棋盘 %s 外扩查询失败：建筑 %s 的外扩量 %s 不能为负。"), *GetPathName(), *Source->GetPathName(), *Expansion.ToString());
		return false;
	}
	FIntVector Min = Source->GetOccupiedCoordinates()[0], Max = Min;
	for (const FIntVector& Cell : Source->GetOccupiedCoordinates()) { Min = Min.ComponentMin(Cell); Max = Max.ComponentMax(Cell); }
	TSet<ACastleBuildingBase*> Unique;
	for (const auto& Pair : BuildingByCoordinate)
	{
		const FIntVector& Cell = Pair.Key;
		// 使用 int64 比较外扩边界，避免位于 int32 边缘的棋盘坐标在加减时回绕。
		if (static_cast<int64>(Cell.X) < static_cast<int64>(Min.X) - Expansion.X || static_cast<int64>(Cell.X) > static_cast<int64>(Max.X) + Expansion.X
			|| static_cast<int64>(Cell.Y) < static_cast<int64>(Min.Y) - Expansion.Y || static_cast<int64>(Cell.Y) > static_cast<int64>(Max.Y) + Expansion.Y
			|| static_cast<int64>(Cell.Z) < static_cast<int64>(Min.Z) - Expansion.Z || static_cast<int64>(Cell.Z) > static_cast<int64>(Max.Z) + Expansion.Z) { continue; }
		if (!IsValid(Pair.Value))
		{
			UE_LOG(LogMoving_Castle, Error, TEXT("棋盘 %s 外扩查询遇到失效建筑索引，源=%s，格=%s。"), *GetPathName(), *Source->GetPathName(), *Cell.ToString());
			return false;
		}
		if (Pair.Value->CanReceiveBuildingTrigger()) { Unique.Add(Pair.Value); }
	}
	OutBuildings = Unique.Array();
	return true;
}

bool ACastleBoard::GetConnectedBuildings(const ACastleBuildingBase* Source, const TArray<ACastleBuildingBase*>& Candidates,
	TArray<ACastleBuildingBase*>& OutBuildings) const
{
	OutBuildings.Reset();
	if (!ValidateEffectQuerySource(Source)) { return false; }
	TSet<ACastleBuildingBase*> Allowed;
	for (ACastleBuildingBase* Candidate : Candidates)
	{
		if (!IsValid(Candidate))
		{
			UE_LOG(LogMoving_Castle, Error, TEXT("棋盘 %s 连通查询失败：源 %s 的候选集合包含失效建筑。"), *GetPathName(), *Source->GetPathName());
			return false;
		}
		// D6 只允许已完成建造的实例参与连通，不能借建造中的建筑跨过空隙。
		if (!Candidate->CanReceiveBuildingTrigger()) { continue; }
		if (!ValidateEffectQuerySource(Candidate)) { return false; }
		Allowed.Add(Candidate);
	}
	if (!Allowed.Contains(const_cast<ACastleBuildingBase*>(Source)))
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("棋盘 %s 连通查询失败：候选集合没有源建筑 %s。"), *GetPathName(), *Source->GetPathName());
		return false;
	}
	TSet<ACastleBuildingBase*> Visited;
	OutBuildings.Add(const_cast<ACastleBuildingBase*>(Source));
	Visited.Add(const_cast<ACastleBuildingBase*>(Source));
	for (int32 Head = 0; Head < OutBuildings.Num(); ++Head)
	{
		for (const FIntVector& Cell : OutBuildings[Head]->GetOccupiedCoordinates())
		{
			TArray<FIntVector> Neighbors;
			GetFaceNeighborCoordinates(Cell, Neighbors);
			for (const FIntVector& Neighbor : Neighbors)
			{
				ACastleBuildingBase* Building = GetBuildingAt(Neighbor);
				if (Allowed.Contains(Building) && !Visited.Contains(Building))
				{
					Visited.Add(Building);
					OutBuildings.Add(Building);
				}
			}
		}
	}
	return true;
}

bool ACastleBoard::GetFaceAdjacentBuildings(const ACastleBuildingBase* Source, const bool bRequirePassage,
	TArray<ACastleBuildingBase*>& OutBuildings) const
{
	OutBuildings.Reset();
	if (!ValidateEffectQuerySource(Source)) { return false; }
	TMap<ACastleBuildingBase*, FIntVector> NeighborCells;
	auto CellLess = [](const FIntVector& A, const FIntVector& B)
	{
		return A.X != B.X ? A.X < B.X : (A.Y != B.Y ? A.Y < B.Y : A.Z < B.Z);
	};
	for (const FIntVector& Cell : Source->GetOccupiedCoordinates())
	{
		TArray<FIntVector> Neighbors;
		GetFaceNeighborCoordinates(Cell, Neighbors);
		for (const FIntVector& Neighbor : Neighbors)
		{
			const auto* Entry = BuildingByCoordinate.Find(Neighbor);
			if (!Entry || Entry->Get() == Source) { continue; }
			ACastleBuildingBase* Building = Entry->Get();
			if (!IsValid(Building))
			{
				UE_LOG(LogMoving_Castle, Error, TEXT("棋盘 %s：建筑 %s 邻格 %s 的占用索引失效。"),
					*GetPathName(), *Source->GetPathName(), *Neighbor.ToString());
				return false;
			}
			// 未落成不会参与联动。通行查询只接纳同色贯通或同功能门/梯；炮击邻接不要求通行。
			if (!Building->CanReceiveBuildingTrigger() || (bRequirePassage && !CastlePlacementRules::MatchesBuildingAdjacency(
				Building->GetBuildingColor(), Building->GetBuildingType(), Source->GetBuildingColor(), Source->GetBuildingType()))) { continue; }
			const FIntVector* Previous = NeighborCells.Find(Building);
			if (!Previous || CellLess(Neighbor, *Previous)) { NeighborCells.Add(Building, Neighbor); }
		}
	}
	NeighborCells.GenerateKeyArray(OutBuildings);
	OutBuildings.Sort([&](const ACastleBuildingBase& A, const ACastleBuildingBase& B)
	{
		return CellLess(NeighborCells.FindChecked(const_cast<ACastleBuildingBase*>(&A)), NeighborCells.FindChecked(const_cast<ACastleBuildingBase*>(&B)));
	});
	return true;
}

FVector ACastleBoard::GetGridWorldLocation(const FIntVector& Coordinate) const
{
	const FIntVector RelativeCoordinate = Coordinate - GridOrigin;
	const FVector LocalGridLocation(
		static_cast<float>(RelativeCoordinate.X) * CellSize,
		static_cast<float>(RelativeCoordinate.Y) * CellSize,
		WorldBaseHeight + static_cast<float>(RelativeCoordinate.Z) * LayerHeight);

	// 使用棋盘 Actor 的完整变换，保证棋盘被旋转或缩放时逻辑坐标与占位表现仍一致。
	return GetActorTransform().TransformPosition(LocalGridLocation);
}

bool ACastleBoard::TryResolveGridCursorTarget(const FVector& RayStart, const FVector& RayEnd, FCastleGridCursorTarget& OutTarget) const
{
	OutTarget = FCastleGridCursorTarget();

	if (GetWorld() == nullptr || RayStart.Equals(RayEnd))
	{
		return false;
	}

	// 使用首个真实遮挡命中；不能穿过建筑去选它后面的塔侧格。
	FCollisionQueryParams QueryParams(SCENE_QUERY_STAT(CastleGridCursor), true);
	FHitResult HitResult;
	if (!GetWorld()->LineTraceSingleByChannel(HitResult, RayStart, RayEnd, ECC_Visibility, QueryParams))
	{
		return false;
	}

	// 真的 Visibility 交点用于遮挡和命中身份。最近格、面方向和全息盒仍在静息坐标中计算。
	const auto* Sway = GetWorld()->GetSubsystem<UCastleFloatingSwaySubsystem>();
	const FTransform HitSway = Sway ? Sway->GetHitSway(HitResult.GetComponent()) : FTransform::Identity;
	if (PlacementSurfaceMode == ECastlePlacementSurfaceMode::MainTowerSides && HitResult.GetActor() == MainTowerActor)
	{
		// 主塔装饰和其它模型碰撞不是侧格；侧格组件自行验证唯一身份和正面法线。
		if (!IsValid(TowerSideGrid) || !TowerSideGrid->TryResolveHit(HitResult, OutTarget)) { return false; }
		OutTarget.WorldNormal = HitSway.InverseTransformVectorNoScale(OutTarget.WorldNormal);
		return true;
	}

	FIntVector HitCell = FIntVector::ZeroValue;
	bool bFoundCell = false;
	bool bHitGroundTile = false;

	if (const ACastleGroundTileActor* HitGroundTile = Cast<ACastleGroundTileActor>(HitResult.GetActor()))
	{
		const TObjectPtr<ACastleGroundTileActor>* RegisteredTile = GroundTiles.Find(HitGroundTile->GetGroundCell().Coordinate);
		if (PlacementSurfaceMode == ECastlePlacementSurfaceMode::GroundBoard
			&& RegisteredTile != nullptr && RegisteredTile->Get() == HitGroundTile
			&& HitResult.GetComponent() == HitGroundTile->GetTileMeshComponent())
		{
			HitCell = HitGroundTile->GetGroundCell().Coordinate;
			bFoundCell = true;
			bHitGroundTile = true;
		}
	}

	// 建筑网格可以覆盖多个坐标，取距离命中点最近的占用格作为当前面所属格子。
	if (!bFoundCell)
	{
		// 模型组件现在由建筑自身直接拥有，射线命中的 Actor 就是棋盘里的建筑。
		if (const ACastleBuildingBase* HitBuilding = Cast<ACastleBuildingBase>(HitResult.GetActor()))
		{
			const FVector RestImpact = HitSway.InverseTransformPosition(HitResult.ImpactPoint);
			float BestDistanceSquared = TNumericLimits<float>::Max();
			for (const FIntVector& OccupiedCoordinate : HitBuilding->GetOccupiedCoordinates())
			{
				if (GetBuildingAt(OccupiedCoordinate) != HitBuilding) { continue; }
				const float DistanceSquared = FVector::DistSquared(RestImpact, GetGridWorldLocation(OccupiedCoordinate));
				if (DistanceSquared < BestDistanceSquared)
				{
					BestDistanceSquared = DistanceSquared;
					HitCell = OccupiedCoordinate;
					bFoundCell = true;
				}
			}
		}
	}

	if (!bFoundCell)
	{
		return false;
	}

	const FTransform BoardTransform = GetActorTransform();
	const FVector RestNormal = HitSway.InverseTransformVectorNoScale(HitResult.ImpactNormal);
	const FVector LocalNormal = BoardTransform.InverseTransformVectorNoScale(RestNormal).GetSafeNormal();
	if (LocalNormal.IsNearlyZero())
	{
		return false;
	}
	// 地面只提供建筑的支撑顶面；薄地块侧面和底面不能作为悬空建造目标。
	if (bHitGroundTile && GetGridFaceFromNormal(LocalNormal) != ECastleGridFace::Up)
	{
		return false;
	}

	BuildGridCursorTarget(HitCell, LocalNormal, bHitGroundTile, OutTarget);
	OutTarget.Surface = bHitGroundTile ? ECastleGridCursorSurface::Ground : ECastleGridCursorSurface::Building;
	return OutTarget.bValid;
}

void ACastleBoard::BuildGridCursorTarget(const FIntVector& Cell, const FVector& LocalNormal,
	const bool bGroundTarget, FCastleGridCursorTarget& OutTarget) const
{
	if (!IsCoordinateWithinBoard(Cell) && !IsValid(GetBuildingAt(Cell)))
	{
		return;
	}

	const ECastleGridFace Face = GetGridFaceFromNormal(LocalNormal);
	const FIntVector AdjacentCell = Cell + GetGridFaceOffset(Face);
	const FIntVector PlacementCoordinate = bGroundTarget ? Cell : AdjacentCell;
	const FIntVector RelativePlacementCoordinate = PlacementCoordinate - GridOrigin;
	const FVector LocalBoxCenter(
		static_cast<float>(RelativePlacementCoordinate.X) * CellSize,
		static_cast<float>(RelativePlacementCoordinate.Y) * CellSize,
		WorldBaseHeight + static_cast<float>(RelativePlacementCoordinate.Z) * LayerHeight);
	// 三维盒略小于完整格距，避免与地面、相邻建筑或主塔墙面共面闪烁。
	const FVector LocalBoxSize(CellSize * 0.98f, CellSize * 0.98f, LayerHeight * 0.98f);

	const FTransform BoardTransform = GetActorTransform();
	OutTarget.Cell = Cell;
	OutTarget.Face = Face;
	OutTarget.AdjacentCell = AdjacentCell;
	OutTarget.WorldNormal = BoardTransform.TransformVectorNoScale(LocalNormal).GetSafeNormal();
	OutTarget.IndicatorTransform = FTransform(
		BoardTransform.GetRotation(),
		BoardTransform.TransformPosition(LocalBoxCenter),
		LocalBoxSize * BoardTransform.GetScale3D() / 100.0f);
	OutTarget.bValid = true;
}

TArray<FIntVector> ACastleBoard::BuildPlacementFootprint(const FIntVector& Coordinate, int32 Level)
{
	// 卡牌直接放置仍采用标准朝向：二级沿 X 两格，三级 XY 平面四格，四级两层八格。
	// 自动合成使用两座建筑的实际联合占用，不能在升级时调用这里而丢掉垂直形状。
	const int32 Width = Level >= 2 && Level <= 4 ? 2 : 1;
	const int32 Depth = Level >= 3 && Level <= 4 ? 2 : 1;
	const int32 Height = Level == 4 ? 2 : 1;
	TArray<FIntVector> Result;
	for (int32 X = 0; X < Width; ++X)
	{
		for (int32 Y = 0; Y < Depth; ++Y)
		{
			for (int32 Z = 0; Z < Height; ++Z)
			{
				Result.Add(Coordinate + FIntVector(X, Y, Z));
			}
		}
	}
	return Result;
}

void ACastleBoard::GetFaceNeighborCoordinates(const FIntVector& Coordinate, TArray<FIntVector>& OutNeighbors) const
{
	OutNeighbors.Reset(6);
	OutNeighbors.Add(Coordinate + FIntVector(1, 0, 0));
	OutNeighbors.Add(Coordinate + FIntVector(-1, 0, 0));
	OutNeighbors.Add(Coordinate + FIntVector(0, 1, 0));
	OutNeighbors.Add(Coordinate + FIntVector(0, -1, 0));
	OutNeighbors.Add(Coordinate + FIntVector(0, 0, 1));
	OutNeighbors.Add(Coordinate + FIntVector(0, 0, -1));
}

ACastleBuildingBase* ACastleBoard::GetBuildingAt(const FIntVector& Coordinate) const
{
	if (const TObjectPtr<ACastleBuildingBase>* FoundBuilding = BuildingByCoordinate.Find(Coordinate))
	{
		return FoundBuilding->Get();
	}

	return nullptr;
}

bool ACastleBoard::RegisterBuilding(ACastleBuildingBase* Building, FText& OutFailureReason)
{
	OutFailureReason = FText::GetEmpty();

	if (Building == nullptr)
	{
		OutFailureReason = FText::FromString(TEXT("不能注册空建筑。"));
		return false;
	}

	const TArray<FIntVector> OccupiedCoordinates = Building->GetOccupiedCoordinates();
	if (OccupiedCoordinates.Num() == 0)
	{
		OutFailureReason = FText::FromString(TEXT("建筑没有占用坐标，不能写入棋盘索引。"));
		return false;
	}

	TSet<FIntVector> UniqueCoordinates;
	for (const FIntVector& Coordinate : OccupiedCoordinates)
	{
		// 登记与放置使用同一允许范围；合成与回收再放置也不能退回旧棋盘边界。
		FIntPoint Min, Max;
		GetBoardExtent(Min, Max);
		if (Coordinate.X < Min.X-MaxOverhangCells || Coordinate.X > Max.X+MaxOverhangCells
			|| Coordinate.Y < Min.Y-MaxOverhangCells || Coordinate.Y > Max.Y+MaxOverhangCells
			|| Coordinate.Z < GridOrigin.Z || Coordinate.Z >= GridOrigin.Z+GetUnlockedLayerCount())
		{
			OutFailureReason = FText::FromString(TEXT("建筑占用坐标超出允许的棋盘越界范围或层高。"));
			return false;
		}

		// 合成和内部注册也走同样禁区，避免绕过手牌预判写进塔身。
		if (IsMainTowerCellReserved(Coordinate))
		{
			OutFailureReason = FText::FromString(TEXT("建筑占用坐标与主塔塔身重叠。"));
			return false;
		}
		if (UniqueCoordinates.Contains(Coordinate))
		{
			OutFailureReason = FText::FromString(TEXT("建筑占用坐标存在重复值。"));
			return false;
		}
		UniqueCoordinates.Add(Coordinate);

		if (GetBuildingAt(Coordinate) != nullptr)
		{
			OutFailureReason = FText::FromString(TEXT("建筑占用坐标与现有建筑重叠。"));
			return false;
		}
	}

	if (auto* Triggers = GetWorld()->GetSubsystem<UCastleBuildingTriggerSubsystem>())
	{
		// 占用规则是触发区域的唯一来源，使用棋盘局部坐标，避免美术屋檐、模型缩放改变范围。
		TArray<FBox> Boxes;
		const FVector Extent(CellSize * 0.5, CellSize * 0.5, LayerHeight * 0.5);
		for (const FIntVector& Coordinate : OccupiedCoordinates)
		{
			const FIntVector Relative = Coordinate - GridOrigin;
			const FVector Center(Relative.X * CellSize, Relative.Y * CellSize, WorldBaseHeight + Relative.Z * LayerHeight);
			Boxes.Emplace(Center - Extent, Center + Extent);
		}
		if (!Triggers->RegisterBuilding(Building, GetActorTransform(), MoveTemp(Boxes), OutFailureReason)) { return false; }
	}
	for (const FIntVector& Coordinate : OccupiedCoordinates)
	{
		BuildingByCoordinate.Add(Coordinate, Building);
	}
	Building->OnDestroyed.AddUniqueDynamic(this, &ACastleBoard::HandleBuildingDestroyed);
	Building->BuildingEffect->OnBoardRegistered(*this);
	return true;
}

bool ACastleBoard::UnregisterBuilding(ACastleBuildingBase* Building, FText& OutFailureReason)
{
	OutFailureReason = FText::GetEmpty();

	if (Building == nullptr)
	{
		OutFailureReason = FText::FromString(TEXT("不能注销空建筑。"));
		return false;
	}

	const TArray<FIntVector> OccupiedCoordinates = Building->GetOccupiedCoordinates();
	for (const FIntVector& Coordinate : OccupiedCoordinates)
	{
		if (GetBuildingAt(Coordinate) != Building)
		{
			OutFailureReason = FText::FromString(TEXT("建筑坐标索引不完整，拒绝注销以避免破坏棋盘状态。"));
			return false;
		}
	}

	Building->BuildingEffect->OnBoardUnregistered(*this);
	if (auto* Triggers = GetWorld()->GetSubsystem<UCastleBuildingTriggerSubsystem>()) { Triggers->UnregisterBuilding(Building); }
	for (const FIntVector& Coordinate : OccupiedCoordinates)
	{
		BuildingByCoordinate.Remove(Coordinate);
	}
	return true;
}

ACastleBuildingBase* ACastleBoard::SpawnBuildingActor(const FCastleBuildingDescriptor& Descriptor, const TArray<FIntVector>& OccupiedCoordinates, FText& OutFailureReason,
	const TMap<FIntVector, ECastleItemRarity>* MergedRarities)
{
	OutFailureReason = FText::GetEmpty();

	// 合并和拆分必须完整提供预期占格的原稀有度；直接放置则使用卡面稀有度。
	if (MergedRarities && (MergedRarities->Num() != OccupiedCoordinates.Num()
		|| OccupiedCoordinates.ContainsByPredicate([&](const FIntVector& Cell) { return !MergedRarities->Contains(Cell); })))
	{
		OutFailureReason = INVTEXT("生成建筑时逐格稀有度的键集与占格不一致。");
		UE_LOG(LogMoving_Castle, Error, TEXT("建筑 %s：%s"), *GetPathNameSafe(Descriptor.Definition.Get()), *OutFailureReason.ToString());
		return nullptr;
	}

	if (!Descriptor.Validate(OutFailureReason))
	{
		return nullptr;
	}

	if (OccupiedCoordinates.Num() != ACastleBuildingBase::GetExpectedFootprintCellCount(Descriptor.Level))
	{
		OutFailureReason = FText::FromString(TEXT("生成建筑 Actor 时提供的占用格数量与等级不一致。"));
		return nullptr;
	}

	// 建筑以整个占用范围的底面中心为原点；多层建筑仍以最低格为基准，不能取各层高度的平均值。
	FIntVector Minimum = OccupiedCoordinates[0];
	FIntVector Maximum = OccupiedCoordinates[0];
	for (const FIntVector& Coordinate : OccupiedCoordinates)
	{
		Minimum = Minimum.ComponentMin(Coordinate);
		Maximum = Maximum.ComponentMax(Coordinate);
	}
	const FIntVector Dimensions = Maximum - Minimum + FIntVector(1, 1, 1);
	const TSubclassOf<ACastleBuildingBase> BuildingClass = Descriptor.Definition->ResolveBuildingClassForDimensions(Descriptor.Level, Dimensions);
	if (BuildingClass == nullptr)
	{
		OutFailureReason = FText::FromString(FString::Printf(
			TEXT("建筑定义 %s 没有提供等级 %d 对应占格尺寸 (%d, %d, %d) 的生成类。"),
			*Descriptor.Definition->DisplayName.ToString(), Descriptor.Level, Dimensions.X, Dimensions.Y, Dimensions.Z));
		UE_LOG(LogMoving_Castle, Error, TEXT("棋盘生成建筑失败：%s"), *OutFailureReason.ToString());
		return nullptr;
	}
	// X/Y 位于占格范围中点，Z 从最低格中心下降半个层高；偏移跟随棋盘的旋转与缩放。
	const FVector LocalBottomCenterOffset(
		(Maximum.X - Minimum.X) * CellSize * 0.5f,
		(Maximum.Y - Minimum.Y) * CellSize * 0.5f,
		-LayerHeight * 0.5f);
	const FVector SpawnLocation = GetGridWorldLocation(Minimum)
		+ GetActorTransform().TransformVector(LocalBottomCenterOffset);

	if (GetWorld() == nullptr)
	{
		OutFailureReason = FText::FromString(TEXT("棋盘不在有效 World 中，无法生成建筑 Actor。"));
		return nullptr;
	}

	FActorSpawnParameters SpawnParameters;
	SpawnParameters.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	// 生成等级蓝图自身，并显式保留它的根缩放；棋盘的缩放在此基础上叠乘。
	SpawnParameters.TransformScaleMethod = ESpawnActorScaleMethod::MultiplyWithRoot;
	FQuat SpawnRotation = GetActorQuat();
	if ((Descriptor.Level == 2 && Dimensions == FIntVector(1, 2, 1))
		|| (Descriptor.Level == 3 && Dimensions == FIntVector(1, 2, 2)))
	{
		// 标准二级蓝图沿 X 轴制作，沿 Y 合成时旋转整个建筑，不再依赖模型载体节点。
		// 垂直两格的 X/Y 都相同，不能仅凭 X 相同误判为沿 Y；垂直合成保留模型直立朝向。
		SpawnRotation *= FQuat(FVector::UpVector, HALF_PI);
	}
	ACastleBuildingBase* NewBuilding = GetWorld()->SpawnActor<ACastleBuildingBase>(BuildingClass,
		FTransform(SpawnRotation, SpawnLocation, GetActorScale3D()), SpawnParameters);
	if (NewBuilding == nullptr)
	{
		OutFailureReason = FText::FromString(TEXT("World 生成建筑 Actor 失败。"));
		return nullptr;
	}

	const bool bInitialized = MergedRarities ? NewBuilding->InitializeMergedBuilding(Descriptor, *MergedRarities)
		: NewBuilding->InitializeBuilding(Descriptor, OccupiedCoordinates);
	if (!bInitialized)
	{
		NewBuilding->Destroy();
		OutFailureReason = FText::FromString(TEXT("建筑 Actor 初始化数据失败。"));
		return nullptr;
	}

	// 模型、占位和标签都由同一资产生成；失败时不提交棋盘占用或消耗卡牌。
	if (!NewBuilding->ConfigureBuildingVisual(CellSize, LayerHeight, OutFailureReason))
	{
		NewBuilding->Destroy();
		return nullptr;
	}
	if (!NewBuilding->ConfigureFloorDecals(*this, OutFailureReason))
	{
		NewBuilding->Destroy();
		return nullptr;
	}

	return NewBuilding;
}

ACastleBuildingBase* ACastleBoard::TryMergePlacedBuilding(ACastleBuildingBase* Building, const FVector& ChangeOrigin, FText& OutFailureReason)
{
	if (Building == nullptr || !Building->bHasCompletedPlacement)
	{
		return nullptr;
	}

	// 连续合并必须在注销旧建筑前还原其表现，后续才能采样旧建筑。
	const FScopedCastleSwayRest SwayRest(GetWorld(), true);
	// 连续升级的中间 Actor 不触发生成，最后一次重组的结束信号统一释放导航。
	const FScopedCastleNavigationChange NavigationChange(GetWorld(), this);
	ACastleBuildingBase* CurrentBuilding = Building;
	// 一次放置可能连续升级。先完成全部逻辑替换，再用真正参与的原建筑播放一次重组。
	// 原建筑暂时保留到抓取完成；中间等级只更新索引，不会闪现或反复播多轮动画。
	TArray<AActor*> MergeSources = { Building };
	bool bHasMerged = false;
	while (CurrentBuilding != nullptr && CurrentBuilding->CanMergeToNextLevel())
	{
		ACastleBuildingBase* MergePartner = FindMergePartner(CurrentBuilding);
		if (MergePartner == nullptr)
		{
			break;
		}

		TArray<FIntVector> MergedFootprint;
		if (!BuildMergedFootprint(CurrentBuilding, MergePartner, MergedFootprint))
		{
			// FindMergePartner 已经做过同样检查，走到这里说明索引状态被外部破坏。
			OutFailureReason = FText::FromString(TEXT("合成占用形状校验失败，棋盘索引可能已被外部修改。"));
			break;
		}

		FText MergeReason;
		ACastleBuildingBase* MergedBuilding = MergeBuildings(CurrentBuilding, MergePartner, MergedFootprint, MergeReason);
		if (MergedBuilding == nullptr)
		{
			OutFailureReason = MergeReason;
			// 合成替换失败时保留合法的原有建筑，避免静默丢失场上对象。
			break;
		}

		MergeSources.Add(MergePartner);
		if (bHasMerged)
		{
			// 上一轮生成的中间等级并非真实输入零件，不加入表现快照。
			CurrentBuilding->Destroy();
		}
		CurrentBuilding = MergedBuilding;
		bHasMerged = true;
	}

	if (bHasMerged)
	{
		UBuildingMergeComponent* Transition = CurrentBuilding->BuildingMerge;
		Transition->PartCatalog = CurrentBuilding->GetBuildingDefinition()->PartCatalog;
		// 双方已经完整飞入，合并只表现从现有位置到新位置的局部调整，不再让新建筑飞第二遍。
		Transition->IncomingSourceActor = nullptr;
		Transition->bUseSharedChangeOrigin = true;
		Transition->ChangeOrigin = ChangeOrigin;
		// 放置飞入已完成；合并阶段沿新旧格子方向做局部变化，不再重复播放场外飞入。
		FVector PreviousCenter = FVector::ZeroVector;
		for (int32 Index = 1; Index < MergeSources.Num(); ++Index)
		{
			PreviousCenter += MergeSources[Index]->GetActorLocation();
		}
		PreviousCenter /= MergeSources.Num() - 1;
		Transition->ArrivalDirection = Building->GetActorLocation() - PreviousCenter;
		if (GetWorld()->IsGameWorld() && !CurrentBuilding->BuildingMerge->StartMerge(MergeSources))
		{
			// 规则替换已经完成，表现错误明确传回并由组件输出 Error，不能静默改播其他效果。
			OutFailureReason = FText::FromString(CurrentBuilding->BuildingMerge->LastError);
		}
		for (AActor* Source : MergeSources)
		{
			Source->Destroy();
		}
	}
	return CurrentBuilding;
}

ACastleBuildingBase* ACastleBoard::FindMergePartner(ACastleBuildingBase* Building) const
{
	if (Building == nullptr || !Building->bHasCompletedPlacement || !Building->CanMergeToNextLevel())
	{
		return nullptr;
	}

	TSet<ACastleBuildingBase*> Candidates;
	const TArray<FIntVector> OccupiedCoordinates = Building->GetOccupiedCoordinates();
	for (const FIntVector& Coordinate : OccupiedCoordinates)
	{
		TArray<FIntVector> Neighbors;
		GetFaceNeighborCoordinates(Coordinate, Neighbors);
		for (const FIntVector& NeighborCoordinate : Neighbors)
		{
			ACastleBuildingBase* Candidate = GetBuildingAt(NeighborCoordinate);
			if (Candidate != nullptr && Candidate != Building)
			{
				Candidates.Add(Candidate);
			}
		}
	}

	for (ACastleBuildingBase* Candidate : Candidates)
	{
		TArray<FIntVector> MergedFootprint;
		if (Candidate->bHasCompletedPlacement && Building->CanMergeWith(Candidate) && BuildMergedFootprint(Building, Candidate, MergedFootprint))
		{
			return Candidate;
		}
	}

	return nullptr;
}

TConstArrayView<FIntVector> ACastleBoard::GetMergedShapeDimensions(const int32 ResultLevel)
{
	// 数组顺序也是拆除重组的优先级。正常合成只检查形状是否属于对应等级。
	static const FIntVector Level2[] = {{2, 1, 1}, {1, 2, 1}, {1, 1, 2}};
	static const FIntVector Level3[] = {{2, 2, 1}, {2, 1, 2}, {1, 2, 2}};
	static const FIntVector Level4[] = {{2, 2, 2}};
	switch (ResultLevel)
	{
	case 2: return MakeArrayView(Level2);
	case 3: return MakeArrayView(Level3);
	case 4: return MakeArrayView(Level4);
	default: return {};
	}
}

bool ACastleBoard::BuildMergedFootprint(const ACastleBuildingBase* First, const ACastleBuildingBase* Second, TArray<FIntVector>& OutFootprint) const
{
	OutFootprint.Reset();

	if (First == nullptr || Second == nullptr || !First->CanMergeWith(Second))
	{
		return false;
	}

	const int32 CurrentLevel = First->GetBuildingLevel();
	if (CurrentLevel < 1 || CurrentLevel > 3)
	{
		return false;
	}

	const int32 ExpectedSingleCount = ACastleBuildingBase::GetExpectedFootprintCellCount(CurrentLevel);
	const TArray<FIntVector> FirstCoordinates = First->GetOccupiedCoordinates();
	const TArray<FIntVector> SecondCoordinates = Second->GetOccupiedCoordinates();
	if (FirstCoordinates.Num() != ExpectedSingleCount || SecondCoordinates.Num() != ExpectedSingleCount)
	{
		return false;
	}

	TSet<FIntVector> UniqueCoordinates;
	for (const FIntVector& Coordinate : FirstCoordinates)
	{
		UniqueCoordinates.Add(Coordinate);
	}
	for (const FIntVector& Coordinate : SecondCoordinates)
	{
		if (UniqueCoordinates.Contains(Coordinate))
		{
			return false;
		}
		UniqueCoordinates.Add(Coordinate);
	}

	const int32 ExpectedMergedCount = ExpectedSingleCount * 2;
	if (UniqueCoordinates.Num() != ExpectedMergedCount)
	{
		return false;
	}

	FIntVector Minimum = *UniqueCoordinates.CreateConstIterator();
	FIntVector Maximum = Minimum;
	for (const FIntVector& Coordinate : UniqueCoordinates)
	{
		Minimum.X = FMath::Min(Minimum.X, Coordinate.X);
		Minimum.Y = FMath::Min(Minimum.Y, Coordinate.Y);
		Minimum.Z = FMath::Min(Minimum.Z, Coordinate.Z);
		Maximum.X = FMath::Max(Maximum.X, Coordinate.X);
		Maximum.Y = FMath::Max(Maximum.Y, Coordinate.Y);
		Maximum.Z = FMath::Max(Maximum.Z, Coordinate.Z);
	}

	const FIntVector Dimensions = Maximum - Minimum + FIntVector(1, 1, 1);
	if (!GetMergedShapeDimensions(CurrentLevel + 1).Contains(Dimensions))
	{
		return false;
	}

	for (int32 X = Minimum.X; X <= Maximum.X; ++X)
	{
		for (int32 Y = Minimum.Y; Y <= Maximum.Y; ++Y)
		{
			for (int32 Z = Minimum.Z; Z <= Maximum.Z; ++Z)
			{
				if (!UniqueCoordinates.Contains(FIntVector(X, Y, Z)))
				{
					return false;
				}
			}
		}
	}

	OutFootprint = UniqueCoordinates.Array();
	OutFootprint.Sort([](const FIntVector& Left, const FIntVector& Right)
	{
		if (Left.X != Right.X)
		{
			return Left.X < Right.X;
		}
		if (Left.Y != Right.Y)
		{
			return Left.Y < Right.Y;
		}
		return Left.Z < Right.Z;
	});
	return true;
}

ACastleBuildingBase* ACastleBoard::MergeBuildings(ACastleBuildingBase* First, ACastleBuildingBase* Second, const TArray<FIntVector>& MergedFootprint, FText& OutFailureReason)
{
	OutFailureReason = FText::GetEmpty();

	TArray<FIntVector> VerifiedFootprint;
	if (First == nullptr || Second == nullptr || !BuildMergedFootprint(First, Second, VerifiedFootprint) || VerifiedFootprint != MergedFootprint)
	{
		OutFailureReason = FText::FromString(TEXT("合成替换收到无效的建筑或占用形状。"));
		return nullptr;
	}

	const int32 NextLevel = First->GetBuildingLevel() + 1;
	FIntVector MergedMinimum = MergedFootprint[0];
	FIntVector MergedMaximum = MergedFootprint[0];
	for (const FIntVector& Coordinate : MergedFootprint)
	{
		MergedMinimum = MergedMinimum.ComponentMin(Coordinate);
		MergedMaximum = MergedMaximum.ComponentMax(Coordinate);
	}
	const FIntVector MergedDimensions = MergedMaximum - MergedMinimum + FIntVector(1, 1, 1);
	const TSubclassOf<ACastleBuildingBase> NextBuildingClass = First->GetBuildingDefinition()
		? First->GetBuildingDefinition()->ResolveBuildingClassForDimensions(NextLevel, MergedDimensions)
		: nullptr;
	if (NextBuildingClass == nullptr)
	{
		OutFailureReason = FText::FromString(FString::Printf(
			TEXT("当前建筑族没有提供等级 %d 对应占格尺寸 (%d, %d, %d) 的具体 Actor 类。"),
			NextLevel, MergedDimensions.X, MergedDimensions.Y, MergedDimensions.Z));
		return nullptr;
	}

	for (const FIntVector& Coordinate : First->GetOccupiedCoordinates())
	{
		if (GetBuildingAt(Coordinate) != First)
		{
			OutFailureReason = FText::FromString(TEXT("合成前第一个建筑的坐标索引不完整。"));
			return nullptr;
		}
	}
	for (const FIntVector& Coordinate : Second->GetOccupiedCoordinates())
	{
		if (GetBuildingAt(Coordinate) != Second)
		{
			OutFailureReason = FText::FromString(TEXT("合成前第二个建筑的坐标索引不完整。"));
			return nullptr;
		}
	}

	FCastleBuildingDescriptor MergedDescriptor;
	MergedDescriptor.Definition = First->GetBuildingDefinition();
	MergedDescriptor.Color = First->GetBuildingColor();
	MergedDescriptor.Rarity = FMath::Max(First->GetHighestCellRarity(), Second->GetHighestCellRarity());
	TMap<FIntVector, ECastleItemRarity> MergedRarities;
	// 两个旧建筑在新 Actor 初始化并注册完成前仍保留，任何坏来源都能中止整笔替换。
	for (const ACastleBuildingBase* Material : {First, Second})
	{
		for (const FIntVector& Cell : Material->GetOccupiedCoordinates())
		{
			ECastleItemRarity Rarity;
			if (MergedRarities.Contains(Cell) || !Material->TryGetCellRarity(Cell, Rarity))
			{
				OutFailureReason = INVTEXT("合成材料的占格重叠或缺少有效稀有度。");
				UE_LOG(LogMoving_Castle, Error, TEXT("建筑 %s，占格 %s：%s"),
					*Material->GetPathName(), *Cell.ToString(), *OutFailureReason.ToString());
				return nullptr;
			}
			MergedRarities.Add(Cell, Rarity);
		}
	}
	MergedDescriptor.Level = NextLevel;

	// 先准备本次功能塔升级的整批赠牌。候选有任何错误时不替换原塔，也不写背包。
	TArray<FCastleBuildingDescriptor> RewardCards;
	const UCastleBadgeSubsystem* Badges = UCastleBadgeSubsystem::GetForWorld(GetWorld());
	const int64 RewardCount = Badges ? Badges->GetUpgradeBonusRoomCards() : 0;
	if (RewardCount > 0 && First->GetBuildingType() != ECastleBuildingType::NormalRoom)
	{
		if (RewardCount > MAX_int32)
		{
			OutFailureReason = INVTEXT("合成徽章赠牌张数超过库存数组的容量。");
			UE_LOG(LogMoving_Castle, Error, TEXT("合成资产 %s 的奖励张数 %lld 无法入库。"),
				*GetPathNameSafe(MergedDescriptor.Definition), RewardCount);
			return nullptr;
		}
		const UCastleDirectorSubsystem* Director = GetWorld()->GetSubsystem<UCastleDirectorSubsystem>();
		if (!Director || !Director->IsRunning() || !IsValid(PrototypeBackpack) || !ValidateBuildingDefinitions(OutFailureReason))
		{
			if (OutFailureReason.IsEmpty()) { OutFailureReason = INVTEXT("徽章赠牌需要运行中的导演和有效背包。"); }
			UE_LOG(LogMoving_Castle, Error, TEXT("棋盘 %s 合成资产 %s 的徽章赠牌准备失败：%s"),
				*GetPathName(), *GetPathNameSafe(MergedDescriptor.Definition), *OutFailureReason.ToString());
			return nullptr;
		}
		// 合成赠牌使用与商店相同的四种玩法色，避免奖励产生不可摆放的牌。
		const TConstArrayView<ECastleTileColor> Colors = CastleTileColors::GetPlayable();
		FRandomStream Random(FMath::Rand());
		for (int32 Index = 0; Index < RewardCount; ++Index)
		{
			const UCastleBuildingDefinition* Definition = BuildingDefinitions[Random.RandRange(0, BuildingDefinitions.Num() - 1)];
			const ECastleTileColor Color = Colors[Random.RandRange(0, Colors.Num() - 1)];
			ECastleItemRarity Rarity = ECastleItemRarity::None;
			if ((Definition->BuildingType != ECastleBuildingType::NormalRoom
				&& !CastleAffixRules::TrySampleRarityByWeights(Director->GetCurrentShopRarityWeights(), Random, Rarity, OutFailureReason))
				|| !Definition->CreateDescriptor(1, Color, Rarity, RewardCards.AddDefaulted_GetRef(), OutFailureReason))
			{
				UE_LOG(LogMoving_Castle, Error, TEXT("合成赠牌资产 %s 无法创建一级卡牌：%s"), *Definition->GetPathName(), *OutFailureReason.ToString());
				return nullptr;
			}
		}
	}

	// 先生成新 Actor，成功后才注销和销毁旧 Actor，避免生成失败时丢失原建筑。
	ACastleBuildingBase* MergedBuilding = SpawnBuildingActor(MergedDescriptor, MergedFootprint, OutFailureReason, &MergedRarities);
	if (MergedBuilding == nullptr)
	{
		return nullptr;
	}

	FText UnregisterReason;
	if (!UnregisterBuilding(First, UnregisterReason))
	{
		MergedBuilding->Destroy();
		OutFailureReason = UnregisterReason;
		return nullptr;
	}
	if (!UnregisterBuilding(Second, UnregisterReason))
	{
		// 第一个建筑已经注销时恢复它的索引；旧 Actor 仍然存活，因此可以安全恢复。
		FText RestoreReason;
		RegisterBuilding(First, RestoreReason);
		MergedBuilding->Destroy();
		OutFailureReason = UnregisterReason;
		return nullptr;
	}

	FText RegisterReason;
	if (!RegisterBuilding(MergedBuilding, RegisterReason))
	{
		FText RestoreFirstReason;
		FText RestoreSecondReason;
		RegisterBuilding(First, RestoreFirstReason);
		RegisterBuilding(Second, RestoreSecondReason);
		MergedBuilding->Destroy();
		OutFailureReason = RegisterReason;
		return nullptr;
	}
	if (!RewardCards.IsEmpty() && !PrototypeBackpack->TryAddItemsAllowOverflow(RewardCards, OutFailureReason))
	{
		// 发牌入口一次校验完整批次，失败时库存未变，因此可以恢复双方原有占用。
		FText RestoreReason;
		const bool bRemoved = UnregisterBuilding(MergedBuilding, RestoreReason);
		const bool bFirstRestored = RegisterBuilding(First, RestoreReason);
		const bool bSecondRestored = RegisterBuilding(Second, RestoreReason);
		if (!bRemoved || !bFirstRestored || !bSecondRestored)
		{
			UE_LOG(LogMoving_Castle, Error, TEXT("棋盘 %s 合成赠牌失败后无法恢复原占用：%s"), *GetPathName(), *RestoreReason.ToString());
		}
		MergedBuilding->Destroy();
		return nullptr;
	}
	if (!RewardCards.IsEmpty())
	{
		UE_LOG(LogMoving_Castle, Display, TEXT("功能塔 %s 升级徽章赠送 %d 张一级房间卡。"), *MergedBuilding->GetPathName(), RewardCards.Num());
	}

	// 调用方完成连续合成并抓取所有真实输入零件后统一销毁旧 Actor。
	return MergedBuilding;
}

bool ACastleBoard::ValidateBuildingDescriptor(const FCastleBuildingDescriptor& Descriptor, FText& OutFailureReason) const
{
	return Descriptor.Validate(OutFailureReason);
}

bool ACastleBoard::ValidateBuildingDefinitions(FText& OutFailureReason) const
{
	OutFailureReason = FText::GetEmpty();
	if (BuildingDefinitions.IsEmpty())
	{
		OutFailureReason = FText::FromString(TEXT("棋盘没有配置可用建筑 Data Asset，无法生成卡牌或商店商品。"));
		return false;
	}
	TSet<const UCastleBuildingDefinition*> SeenDefinitions;
	for (const UCastleBuildingDefinition* Definition : BuildingDefinitions)
	{
		if (!IsValid(Definition) || SeenDefinitions.Contains(Definition))
		{
			OutFailureReason = FText::FromString(TEXT("棋盘建筑定义池包含空引用或重复资产。"));
			return false;
		}
		if (!Definition->ValidateConfiguration(OutFailureReason))
		{
			return false;
		}
		SeenDefinitions.Add(Definition);
	}
	return true;
}

UCastleBuildingDefinition* ACastleBoard::FindBuildingDefinition(ECastleBuildingType BuildingType) const
{
	for (UCastleBuildingDefinition* Definition : BuildingDefinitions)
	{
		if (IsValid(Definition) && Definition->BuildingType == BuildingType)
		{
			return Definition;
		}
	}
	return nullptr;
}

bool ACastleBoard::TryGetGroundCellAtPlane(const FIntVector& Coordinate, FCastleGroundCell& OutCell) const
{
	if (Coordinate.Z != GridOrigin.Z)
	{
		return false;
	}

	return TryGetGroundCell(Coordinate, OutCell);
}

bool ACastleBoard::ValidateBoardDimensions(FText& OutFailureReason) const
{
	OutFailureReason = FText::GetEmpty();
	if (GridSize.X < 1 || GridSize.Y < 1 || GridSize.Z < 1 || MaxBoardSize < GridSize.X
		|| MaxBoardSize < GridSize.Y || MaxBoardSize > 64 || MaxOverhangCells < 0 || MaxOverhangCells > 8)
	{
		OutFailureReason = FText::FromString(FString::Printf(TEXT("非法棋盘配置：GridSize=(%d,%d,%d)，MaxBoardSize=%d（须不小于起始 XY 且不大于 64），MaxOverhangCells=%d（须为 0～8）。"),
			GridSize.X, GridSize.Y, GridSize.Z, MaxBoardSize, MaxOverhangCells));
		return false;
	}
	const bool bValidGroundTileSize = FMath::IsFinite(GroundTileSize) && GroundTileSize > 1.0f && GroundTileSize <= 10000.0f;
	const bool bValidGroundTileGap = FMath::IsFinite(GroundTileGap) && GroundTileGap >= 0.0f && GroundTileGap <= 1000.0f;
	const bool bValidCellSize = FMath::IsFinite(CellSize) && CellSize > 0.0f;
	const bool bValidLayerHeight = FMath::IsFinite(LayerHeight) && LayerHeight > 1.0f && LayerHeight <= 10000.0f;
	const bool bValidWorldBaseHeight = FMath::IsFinite(WorldBaseHeight) && WorldBaseHeight >= 0.0f && WorldBaseHeight <= 10000.0f;
	if (!bValidGroundTileSize || !bValidGroundTileGap || !bValidCellSize
		|| !bValidLayerHeight || !bValidWorldBaseHeight)
	{
		OutFailureReason = FText::FromString(TEXT("棋盘格实体尺寸、间隙、中心距、层高或基准高度超出合法范围。"));
		return false;
	}
	if (!FMath::IsNearlyEqual(CellSize, GroundTileSize + GroundTileGap, 0.01f))
	{
		OutFailureReason = FText::FromString(FString::Printf(
			TEXT("棋盘中心距必须等于实体格边长加间隙：当前 %.3f != %.3f + %.3f。"),
			CellSize, GroundTileSize, GroundTileGap));
		return false;
	}
	return true;
}

bool ACastleBoard::TryResolvePlacementCoordinate(const FCastleGridCursorTarget& CursorTarget, FIntVector& OutCoordinate, FText& OutFailureReason) const
{
	OutFailureReason = FText::GetEmpty();
	const FIntVector FaceOffset = GetGridFaceOffset(CursorTarget.Face);
	if (!CursorTarget.bValid || FaceOffset == FIntVector::ZeroValue
		|| CursorTarget.AdjacentCell != CursorTarget.Cell + FaceOffset)
	{
		OutFailureReason = FText::FromString(TEXT("放置失败：当前指向的格面无效，请重新对准建造面。"));
		return false;
	}

	if (CursorTarget.Surface == ECastleGridCursorSurface::MainTowerSide)
	{
		if (!FindTowerSideCell(CursorTarget.Cell, CursorTarget.Face) || TowerSideGrid->IsPresentationHidden())
		{
			OutFailureReason = FText::FromString(TEXT("放置失败：指向的主塔侧格不可用，请重新选择格面。"));
			return false;
		}
		OutCoordinate = CursorTarget.AdjacentCell;
		return true;
	}
	if (CursorTarget.Surface == ECastleGridCursorSurface::Ground)
	{
		// 地块的顶面支撑首层建筑，落点仍是地块所在格；地块侧面不允许用于建造。
		FCastleGroundCell GroundCell;
		if (PlacementSurfaceMode != ECastlePlacementSurfaceMode::GroundBoard
			|| !IsCoordinateWithinBoard(CursorTarget.Cell) || CursorTarget.Face != ECastleGridFace::Up || !TryGetGroundCellAtPlane(CursorTarget.Cell, GroundCell)
			|| GetBuildingAt(CursorTarget.Cell) != nullptr)
		{
			OutFailureReason = FText::FromString(TEXT("放置失败：指向的地面顶面已不可用，请重新选择。"));
			return false;
		}
		OutCoordinate = CursorTarget.Cell;
		return true;
	}

	// 建筑的任一面都指向其外侧邻格；建筑消失后不能改用同坐标的地面作为匹配来源。
	if (CursorTarget.Surface != ECastleGridCursorSurface::Building || !IsValid(GetBuildingAt(CursorTarget.Cell)))
	{
		OutFailureReason = FText::FromString(TEXT("放置失败：指向的建筑已不存在，请重新选择格面。"));
		return false;
	}
	OutCoordinate = CursorTarget.AdjacentCell;
	return true;
}

bool ACastleBoard::HasPlacementMatch(const FIntVector& Coordinate, const FCastleBuildingDescriptor& Descriptor, const FCastleGridCursorTarget* CursorTarget, FText& OutFailureReason) const
{
	// 无视线来源的坐标接口仍只用正下方顶面提供属性匹配，不扫描其他邻居。
	// 这是坐标入口的来源约定，不代表整座建筑需要下方支撑；侧向悬空建造使用光标入口。
	FCastleGridCursorTarget SupportTarget;
	if (CursorTarget == nullptr)
	{
		SupportTarget.bValid = true;
		const bool bUsesGround = PlacementSurfaceMode == ECastlePlacementSurfaceMode::GroundBoard && Coordinate.Z == GridOrigin.Z;
		SupportTarget.Surface = bUsesGround ? ECastleGridCursorSurface::Ground : ECastleGridCursorSurface::Building;
		SupportTarget.Cell = bUsesGround ? Coordinate : Coordinate - FIntVector(0, 0, 1);
		SupportTarget.Face = ECastleGridFace::Up;
		SupportTarget.AdjacentCell = SupportTarget.Cell + FIntVector(0, 0, 1);
		CursorTarget = &SupportTarget;
	}

	// 地面模式保留原有越界约束：不能靠地面匹配让多格卡跨越地块边界。
	if (CursorTarget->Surface == ECastleGridCursorSurface::Ground)
	{
		for (const FIntVector& Cell : BuildPlacementFootprint(Coordinate, Descriptor.Level))
		{
			if (!IsCoordinateWithinBoard(Cell))
			{
				OutFailureReason = FText::FromString(TEXT("棋盘外的占用格必须依附建筑面放置，不能使用地面作为匹配来源。"));
				return false;
			}
		}
	}
	FIntVector ResolvedCoordinate;
	if (!TryResolvePlacementCoordinate(*CursorTarget, ResolvedCoordinate, OutFailureReason)) { return false; }
	if (ResolvedCoordinate != Coordinate)
	{
		OutFailureReason = FText::FromString(TEXT("放置失败：落点与当前高亮面不一致。"));
		return false;
	}

	// 只读取确切命中面。地面和侧格按颜色，建筑面按颜色或功能。
	bool bMatches = false;
	if (CursorTarget->Surface == ECastleGridCursorSurface::MainTowerSide)
	{
		const FCastleTowerSideCell* Cell = FindTowerSideCell(CursorTarget->Cell, CursorTarget->Face);
		// TryResolvePlacementCoordinate 已在本次同步调用中确认该侧格身份和可用状态。
		bMatches = CastlePlacementRules::MatchesColorOnlySurface(Cell->Color, Descriptor.Color);
	}
	else if (CursorTarget->Surface == ECastleGridCursorSurface::Ground)
	{
		FCastleGroundCell GroundCell;
		if (!TryGetGroundCellAtPlane(CursorTarget->Cell, GroundCell)) { return false; }
		bMatches = CastlePlacementRules::MatchesColorOnlySurface(GroundCell.Color, Descriptor.Color);
	}
	else
	{
		const ACastleBuildingBase* Source = GetBuildingAt(CursorTarget->Cell);
		bMatches = CastlePlacementRules::MatchesBuildingAdjacency(
			Source->GetBuildingColor(), Source->GetBuildingType(), Descriptor.Color, Descriptor.GetBuildingType());
	}
	if (bMatches) { return true; }
	OutFailureReason = CursorTarget->Surface == ECastleGridCursorSurface::Building
		? INVTEXT("放置失败：卡牌须与当前建筑同色或同功能。")
		: INVTEXT("放置失败：卡牌须与当前格面同色。");
	return false;
}

bool ACastleBoard::InitializeTowerSideStarterDeck(FText& OutReason)
{
	constexpr int32 HandSize = 5;
	if (PrototypeBackpack->GetItemCount() != 0 || PrototypeBackpack->GetTempItemCount() != 0
		|| !PrototypeBackpack->HasFreeSlots(HandSize))
	{
		OutReason = INVTEXT("开局建筑栏和临时栏须为空，建筑栏须至少有五个空槽。");
		return false;
	}
	if (!ValidatePlacementSurface(OutReason) || !ValidateBuildingDefinitions(OutReason)) { return false; }

	const FIntVector Base = GetBoardCenterCoordinate();
	const ECastleGridFace Faces[] = {ECastleGridFace::PositiveX, ECastleGridFace::NegativeX,
		ECastleGridFace::PositiveY, ECastleGridFace::NegativeY};
	ECastleTileColor Sides[UE_ARRAY_COUNT(Faces)];
	for (int32 Index = 0; Index < UE_ARRAY_COUNT(Faces); ++Index)
	{
		const FCastleTowerSideCell* Cell = FindTowerSideCell(Base, Faces[Index]);
		if (!Cell || !CastleTileColors::IsPlayable(Cell->Color))
		{
			OutReason = FText::Format(INVTEXT("塔底坐标 {0} 的面 {1} 缺少有效玩法色。"),
				FText::FromString(Base.ToString()), static_cast<int32>(Faces[Index]));
			return false;
		}
		Sides[Index] = Cell->Color;
	}

	// 这四类一级房均可通行。整池必须具备，抽牌前逐一校验，避免随机数决定是否暴露缺失定义。
	const ECastleBuildingType Types[] = {ECastleBuildingType::NormalRoom, ECastleBuildingType::ArcherTower,
		ECastleBuildingType::CannonTower, ECastleBuildingType::Farm};
	UCastleBuildingDefinition* Definitions[UE_ARRAY_COUNT(Types)];
	for (int32 Index = 0; Index < UE_ARRAY_COUNT(Types); ++Index)
	{
		Definitions[Index] = FindBuildingDefinition(Types[Index]);
		if (!IsValid(Definitions[Index]))
		{
			OutReason = FText::Format(INVTEXT("缺少 {0} 的一级可通行建筑定义。"),
				StaticEnum<ECastleBuildingType>()->GetDisplayNameTextByValue(static_cast<int64>(Types[Index])));
			return false;
		}
	}

	// 固定测试种子派生出独立手牌流；正式每局使用独立新种子。
	constexpr uint32 StarterDeckSeedSalt = 0x3b9a19d5u;
	FRandomStream Random(bUseFixedTowerSideSeed ? static_cast<int32>(static_cast<uint32>(FixedTowerSideSeed) ^ StarterDeckSeedSalt)
		: static_cast<int32>(GetTypeHash(FGuid::NewGuid())));
	struct FStarterCard
	{
		ECastleTileColor Color;
		int32 DefinitionIndex;
	};
	const ECastleTileColor Front = Sides[0];
	const ECastleTileColor Back = Sides[1];
	const ECastleTileColor Flank = Sides[Random.RandRange(2, 3)];
	int32 Anchors[] = {Random.RandRange(0, 3), Random.RandRange(0, 3), Random.RandRange(0, 3)};
	// 三张贴塔牌中指定一个普通房；两张桥接牌各继承一边的颜色与另一边的功能。
	Anchors[Random.RandRange(0, 2)] = 0;
	const FStarterCard Chain[HandSize] = {
		{Front, Anchors[0]},
		Random.RandRange(0, 1) == 0 ? FStarterCard{Front, Anchors[1]} : FStarterCard{Flank, Anchors[0]},
		{Flank, Anchors[1]},
		Random.RandRange(0, 1) == 0 ? FStarterCard{Flank, Anchors[2]} : FStarterCard{Back, Anchors[1]},
		{Back, Anchors[2]}
	};
	bool bValidChain = CastlePlacementRules::MatchesColorOnlySurface(Front, Chain[0].Color)
		&& CastlePlacementRules::MatchesColorOnlySurface(Flank, Chain[2].Color)
		&& CastlePlacementRules::MatchesColorOnlySurface(Back, Chain[4].Color);
	for (int32 Index = 1; Index < HandSize; ++Index)
	{
		const FStarterCard& A = Chain[Index - 1];
		const FStarterCard& B = Chain[Index];
		bValidChain &= CastlePlacementRules::MatchesBuildingAdjacency(A.Color, Types[A.DefinitionIndex], B.Color, Types[B.DefinitionIndex]);
	}
	if (!bValidChain)
	{
		OutReason = INVTEXT("开局五张建筑牌的门到门连通自检失败。");
		UE_LOG(LogMoving_Castle, Error, TEXT("棋盘 %s：%s"), *GetPathName(), *OutReason.ToString());
		return false;
	}

	const FCastleShopRarityWeights Weights = CastleAffixRules::GetDefaultTowerLevelRarityWeights(1);
	TArray<FCastleBuildingDescriptor> Hand;
	Hand.Reserve(HandSize);
	for (const FStarterCard& Entry : Chain)
	{
		const UCastleBuildingDefinition* Definition = Definitions[Entry.DefinitionIndex];
		ECastleItemRarity Rarity = ECastleItemRarity::None;
		if ((Definition->BuildingType != ECastleBuildingType::NormalRoom
			&& !CastleAffixRules::TrySampleRarityByWeights(Weights, Random, Rarity, OutReason))
			|| !Definition->CreateDescriptor(1, Entry.Color, Rarity, Hand.AddDefaulted_GetRef(), OutReason))
		{
			OutReason = FText::Format(INVTEXT("建筑定义 {0} 无法生成开局牌：{1}"),
				FText::FromString(Definition->GetPathName()), OutReason);
			return false;
		}
	}
	Algo::RandomShuffle(Hand, Random);
	// 已检查主栏容量且两栏均为空，批量写入只占主栏，并一次发布背包变动。
	if (!PrototypeBackpack->TryAddItemsAllowOverflow(Hand, OutReason)) { return false; }
	PrototypePalette = MoveTemp(Hand);
	SelectedPrototypeSlot = 0;
	return true;
}

void ACastleBoard::InitializePrototypeDeck()
{
	PrototypePalette.Reset();

	if (PrototypeBackpack == nullptr)
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("棋盘原型卡组初始化失败：PrototypeBackpack 为空。"));
		return;
	}

	if (PlacementSurfaceMode == ECastlePlacementSurfaceMode::MainTowerSides)
	{
		FText FailureReason;
		if (!InitializeTowerSideStarterDeck(FailureReason))
		{
			UE_LOG(LogMoving_Castle, Error, TEXT("棋盘 %s 的主塔 %s 开局发牌失败：%s"),
				*GetPathName(), *GetPathNameSafe(MainTowerActor.Get()), *FailureReason.ToString());
		}
		return;
	}

	if (PrototypeBackpack->GetItemCount() > 0)
	{
		// 允许关卡蓝图预先配置背包；检测到已有卡牌时不再偷偷追加样例卡。
		UE_LOG(LogMoving_Castle, Log, TEXT("棋盘检测到预先配置的原型背包，跳过自动样例卡组。"));
		return;
	}

	// 旧地面模式的样例顺序和小棋盘行为保持原样。
	ECastleTileColor Matches[3];
	const TArray<FCastleGroundCell>& FunctionalCells = GeneratedGroundCells;
	if (FunctionalCells.IsEmpty())
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("棋盘 %s 原型卡组初始化失败：生成结果中没有功能地面格。"), *GetPathName());
		return;
	}
	for (int32 Index = 0; Index < UE_ARRAY_COUNT(Matches); ++Index)
	{
		const FCastleGroundCell& Cell = FunctionalCells[FMath::Min(Index, FunctionalCells.Num() - 1)];
		Matches[Index] = Cell.Color;
	}

	FText DefinitionReason;
	if (!ValidateBuildingDefinitions(DefinitionReason))
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("开局卡组配置错误：%s"), *DefinitionReason.ToString());
		return;
	}
	const ECastleBuildingType Types[] = { ECastleBuildingType::NormalRoom, ECastleBuildingType::ArcherTower,
		ECastleBuildingType::CannonTower, ECastleBuildingType::Farm, ECastleBuildingType::ShieldTower };
	const ECastleTileColor Cells[] = { Matches[0], Matches[0], Matches[1], Matches[2], Matches[0] };
	for (int32 Index = 0; Index < UE_ARRAY_COUNT(Types); ++Index)
	{
		UCastleBuildingDefinition* Definition = FindBuildingDefinition(Types[Index]);
		FCastleBuildingDescriptor Descriptor;
		if (Definition == nullptr || !Definition->CreateDescriptor(1, Cells[Index], Types[Index] == ECastleBuildingType::NormalRoom
			? ECastleItemRarity::None : ECastleItemRarity::Common, Descriptor, DefinitionReason))
		{
			UE_LOG(LogMoving_Castle, Error, TEXT("开局卡组缺少有效的 %d 类建筑定义：%s"), static_cast<int32>(Types[Index]), *DefinitionReason.ToString());
			PrototypePalette.Reset();
			return;
		}
		PrototypePalette.Add(Descriptor);
	}

	// 五种样例卡各放两张，盾塔位于第 9、10 槽；同属性盾塔可直接验证一级升二级。
	for (int32 PaletteIndex = 0; PaletteIndex < PrototypePalette.Num(); ++PaletteIndex)
	{
		const int32 CardCount = 2;
		for (int32 CardIndex = 0; CardIndex < CardCount; ++CardIndex)
		{
			int32 AddedIndex = INDEX_NONE;
			FText AddReason;
			if (!PrototypeBackpack->TryAddItem(PrototypePalette[PaletteIndex], AddedIndex, AddReason))
			{
				UE_LOG(LogMoving_Castle, Error, TEXT("棋盘原型卡组加入失败：%s"), *AddReason.ToString());
			}
		}
	}

	SelectedPrototypeSlot = 0;
	// 开局卡牌操作说明仅写入日志，避免覆盖建造栏。
	UE_LOG(LogMoving_Castle, Log, TEXT("原型操作：测试卡牌已准备：滚轮或数字键 1-9、0 选择建造卡牌，左键放置，B 打开房间商店。"));
}

ACastleBuildingBase* ACastleBoard::PlacePrototypeBuildingAtCursor(const FCastleGridCursorTarget& CursorTarget, FText& OutFailureReason)
{
	OutFailureReason = FText::GetEmpty();
	if (!CursorTarget.bValid)
	{
		OutFailureReason = FText::FromString(TEXT("屏幕中心没有对准棋盘格面。"));
		ShowPrototypeMessage(OutFailureReason.ToString(), FColor::Yellow);
		return nullptr;
	}

	if (!PrototypePalette.IsValidIndex(SelectedPrototypeSlot) || PrototypeBackpack == nullptr)
	{
		OutFailureReason = FText::FromString(TEXT("当前没有可用的样例卡牌。"));
		ShowPrototypeMessage(OutFailureReason.ToString(), FColor::Red);
		return nullptr;
	}

	const FCastleBuildingDescriptor& SelectedDescriptor = PrototypePalette[SelectedPrototypeSlot];
	const int32 BackpackIndex = FindPrototypeCardIndex(SelectedDescriptor);
	if (BackpackIndex == INDEX_NONE)
	{
		OutFailureReason = FText::FromString(TEXT("当前样例卡已经用完，请切换数字键选择其他卡牌。"));
		ShowPrototypeMessage(OutFailureReason.ToString(), FColor::Yellow);
		return nullptr;
	}
	return PlaceBackpackBuildingAtCursor(CursorTarget, BackpackIndex, OutFailureReason);
}

ACastleBuildingBase* ACastleBoard::PlaceBackpackBuildingAtCursor(const FCastleGridCursorTarget& CursorTarget, int32 BackpackIndex, FText& OutFailureReason)
{
	OutFailureReason = FText::GetEmpty();
	FCastleBuildingDescriptor SelectedDescriptor;
	if (!CursorTarget.bValid || PrototypeBackpack == nullptr || !PrototypeBackpack->TryGetItemAt(BackpackIndex, SelectedDescriptor))
	{
		OutFailureReason = FText::FromString(TEXT("放置失败：请先选择有效背包卡牌，并将中心指针对准建造面。"));
		ShowPrototypeMessage(OutFailureReason.ToString(), FColor::Yellow);
		return nullptr;
	}

	FIntVector TargetCoordinate;
	if (!TryResolvePlacementCoordinate(CursorTarget, TargetCoordinate, OutFailureReason))
	{
		ShowPrototypeMessage(OutFailureReason.ToString(), FColor::Red);
		return nullptr;
	}

	// 预览、取牌前校验和真正生成始终携带同一个面，不能退回只知道落点的坐标接口。
	ACastleBuildingBase* PlacedBuilding = PlaceBuildingFromBackpackInternal(TargetCoordinate, PrototypeBackpack, BackpackIndex, true, &CursorTarget, OutFailureReason);
	if (PlacedBuilding == nullptr)
	{
		ShowPrototypeMessage(OutFailureReason.ToString(), FColor::Red);
		return nullptr;
	}

	if (PlacedBuilding->GetBuildingLevel() > SelectedDescriptor.Level)
	{
		ShowPrototypeMessage(FString::Printf(TEXT("合成完成：新 Actor 为 Lv%d，占用 %d 格。"), PlacedBuilding->GetBuildingLevel(), PlacedBuilding->GetOccupiedCoordinates().Num()), FColor::Green);
	}
	else
	{
		ShowPrototypeMessage(FString::Printf(TEXT("放置成功：%s，坐标 (%d, %d, %d)。"), *PlacedBuilding->GetBuildingDefinition()->DisplayName.ToString(), TargetCoordinate.X, TargetCoordinate.Y, TargetCoordinate.Z), FColor::Green);
	}
	return PlacedBuilding;
}

void ACastleBoard::SelectPrototypeSlot(int32 SlotIndex)
{
	if (!PrototypePalette.IsValidIndex(SlotIndex))
	{
		ShowPrototypeMessage(TEXT("无效的样例卡槽位。"), FColor::Red);
		return;
	}

	SelectedPrototypeSlot = SlotIndex;
	const FCastleBuildingDescriptor& Descriptor = PrototypePalette[SlotIndex];
	const int32 RemainingCount = FindPrototypeCardIndex(Descriptor) == INDEX_NONE ? 0 : 1;
	ShowPrototypeMessage(FString::Printf(TEXT("已选择样例槽 %d：类型 %d，颜色 %d，稀有度 %d，可用卡牌至少 %d 张。"), SlotIndex + 1, static_cast<int32>(Descriptor.GetBuildingType()), static_cast<int32>(Descriptor.Color), static_cast<int32>(Descriptor.Rarity), RemainingCount), FColor::Cyan);
}

int32 ACastleBoard::FindPrototypeCardIndex(const FCastleBuildingDescriptor& Descriptor) const
{
	if (PrototypeBackpack == nullptr)
	{
		return INDEX_NONE;
	}

	const TArray<FCastleBuildingDescriptor> Items = PrototypeBackpack->GetItems();
	for (int32 Index = 0; Index < Items.Num(); ++Index)
	{
		const FCastleBuildingDescriptor& Item = Items[Index];
		if (Item.Definition == Descriptor.Definition
			&& Item.Color == Descriptor.Color
			&& Item.Rarity == Descriptor.Rarity
			&& Item.Level == Descriptor.Level)
		{
			return Index;
		}
	}

	return INDEX_NONE;
}

bool ACastleBoard::RebuildGroundVisualization(const TArray<FCastleGroundCell>& Cells, FText& OutFailureReason)
{
	TMap<FIntVector, TObjectPtr<ACastleGroundTileActor>> NewTiles;
	if (!CreateGroundTileActors(Cells, NewTiles, OutFailureReason)) { return false; }
	DestroyGroundTileActors();
	GroundTiles = MoveTemp(NewTiles);
	return true;
}

bool ACastleBoard::CreateGroundTileActors(const TArray<FCastleGroundCell>& Cells,
	TMap<FIntVector, TObjectPtr<ACastleGroundTileActor>>& OutTiles, FText& OutFailureReason)
{
	OutFailureReason = FText::GetEmpty();
	if (GetWorld() == nullptr)
	{
		// 纯数据自动化测试允许没有 World；生成数据仍可由棋盘单独校验和接收。
		return true;
	}

	TMap<FIntVector, TObjectPtr<ACastleGroundTileActor>> NewGroundTiles;
	TArray<TObjectPtr<ACastleGroundTileActor>> SpawnedTiles;
	const FTransform BoardTransform = GetActorTransform();
	for (const FCastleGroundCell& Cell : Cells)
	{
		const FIntVector RelativeCoordinate = Cell.Coordinate - GridOrigin;
		const FVector LocalTileCenter(
			static_cast<float>(RelativeCoordinate.X) * CellSize,
			static_cast<float>(RelativeCoordinate.Y) * CellSize,
			WorldBaseHeight + static_cast<float>(RelativeCoordinate.Z) * LayerHeight - LayerHeight * 0.45f);
		const FTransform TileTransform(BoardTransform.GetRotation(), BoardTransform.TransformPosition(LocalTileCenter), BoardTransform.GetScale3D());
		FActorSpawnParameters SpawnParameters;
		SpawnParameters.Owner = this;
		SpawnParameters.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		ACastleGroundTileActor* TileActor = GetWorld()->SpawnActor<ACastleGroundTileActor>(
			ACastleGroundTileActor::StaticClass(), TileTransform, SpawnParameters);
		if (TileActor == nullptr)
		{
			OutFailureReason = FText::FromString(FString::Printf(TEXT("棋盘格 Actor 生成失败，坐标 (%d, %d, %d)。"),
				Cell.Coordinate.X, Cell.Coordinate.Y, Cell.Coordinate.Z));
			for (ACastleGroundTileActor* SpawnedTile : SpawnedTiles)
			{
				if (IsValid(SpawnedTile)) { SpawnedTile->Destroy(); }
			}
			return false;
		}

		SpawnedTiles.Add(TileActor);
		if (!TileActor->InitializeGroundCell(Cell, GroundTileSize, LayerHeight))
		{
			OutFailureReason = FText::FromString(FString::Printf(TEXT("棋盘格 Actor 初始化失败，坐标 (%d, %d, %d)。"),
				Cell.Coordinate.X, Cell.Coordinate.Y, Cell.Coordinate.Z));
			for (ACastleGroundTileActor* SpawnedTile : SpawnedTiles)
			{
				if (IsValid(SpawnedTile)) { SpawnedTile->Destroy(); }
			}
			return false;
		}
		TileActor->SetGroundPresentationHidden(bGroundPresentationHidden);
		NewGroundTiles.Add(Cell.Coordinate, TileActor);
	}

	OutTiles = MoveTemp(NewGroundTiles);
	return true;
}

void ACastleBoard::DestroyGroundTileActors()
{
	for (const TPair<FIntVector, TObjectPtr<ACastleGroundTileActor>>& Pair : GroundTiles)
	{
		if (ACastleGroundTileActor* Tile = Pair.Value.Get(); IsValid(Tile))
		{
			Tile->Destroy();
		}
	}
	GroundTiles.Reset();
}

void ACastleBoard::ShowPrototypeMessage(const FString& Message, const FColor& Color) const
{
	UE_LOG(LogMoving_Castle, Log, TEXT("原型操作：%s"), *Message);
	if (GEngine != nullptr)
	{
		GEngine->AddOnScreenDebugMessage(20261107, 5.0f, Color, Message);
	}
}

