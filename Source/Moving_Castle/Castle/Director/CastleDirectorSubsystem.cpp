// Copyright Epic Games, Inc. All Rights Reserved.
#include "CastleDirectorSubsystem.h"
#include "Castle/Loading/CastleLoadingScreenSubsystem.h"
#include "Castle/SkyIslands/CastleSkyIslandWeightsDataAsset.h"
#include "Audio/CastleAudioSubsystem.h"
#include "Castle/MainMenu/CastleMenuModel.h"
#include "Castle/Support/CastleSupportTowerSubsystem.h"
#include "Castle/Items/CastleBadgeSubsystem.h"
#include "Castle/Items/CastleItemGrantLibrary.h"
#include "Castle/Items/CastlePendingRoomReward.h"
#include "Castle/Items/CastleRoomTraitComponent.h"
#include "Castle/UI/Director/CastleTowerUpgradeRewardWidget.h"
#include "Castle/UI/Items/CastleWildcardRoomPickerWidget.h"
#include "Castle/SkyIslands/CastleSkyIslandBase.h"
#include "Castle/SkyIslands/CastleSkyIslandTestFixture.h"

#include "Castle/Director/CastleDirectorConfigDataAsset.h"
#include "Castle/Dialogue/CastleDialogueScriptDataAsset.h"
#include "Castle/Dialogue/CastleDialogueSubsystem.h"
#include "Castle/Dialogue/CastleDialogueWidget.h"
#include "Engine/GameInstance.h"
#include "Castle/Director/CastleDirectorNodeActor.h"
#include "Castle/Director/CastleDirectorSettings.h"
#include "CastleBoard.h"
#include "CastlePlayerController.h"
#include "CastleMainTowerComponent.h"
#include "CastleShopComponent.h"
#include "CastleBackpackComponent.h"
#include "CastleEconomyComponent.h"
#include "CastleBuildingBase.h"
#include "CastleBuildingDefinition.h"
#include "CastleNavigationSubsystem.h"
#include "Blueprint/UserWidget.h"
#include "Castle/UI/Director/CastleDirectorWidgets.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PawnMovementComponent.h"
#include "Kismet/GameplayStatics.h"
#include "Moving_Castle.h"
#include "Castle/Combat/CastleCombatSubsystem.h"
#include "Units/Mass/CastleMassUnitSubsystem.h"
#include "Units/Navigation/CastleTowerDispatchSubsystem.h"
#include "Units/Navigation/Interaction/CastlePatrolRoute.h"
#include "MassEntitySubsystem.h"
#include "MassEntityConfigAsset.h"
#include "UObject/StrongObjectPtr.h"

bool UCastleDirectorSubsystem::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

TStatId UCastleDirectorSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UCastleDirectorSubsystem, STATGROUP_Tickables);
}

void UCastleDirectorSubsystem::Tick(const float DeltaTime)
{
	Super::Tick(DeltaTime);
	// Tickable 对象在初始化后即可 Tick；只在世界真正开始游戏后执行一次启动尝试。
	if (!bStartAttempted && GetWorld()->HasBegunPlay()) { TryAutoStart(); }
	if (bDepartureRequested)
	{
		// 离开委托只记录意图，在交互调用栈返回后才可销毁传送门所属 Actor。
		bDepartureRequested = false;
		FText Failure;
		if (!TryDepartSkyIsland(Failure)) { ShowMessage(Failure, true); }
	}
	// 返编辑的同一帧先检查成长。若弹出领奖，待领奖结束后再消费已排队的节点。
	FText UpgradeReason;
	TryCheckTowerUpgrade(UpgradeReason);
	if (PendingNode.IsValid() && UpgradeRewards.IsEmpty() && !WildcardPicker)
	{
		// 回调可能由 Mass 处理中的碰撞触发；直到世界子系统 Tick 才消费唯一选择。
		ACastleDirectorNodeActor* Selected = PendingNode.Get();
		PendingNode.Reset();
		FText Reason;
		if (Selected->GetKind() == ECastleDirectorNodeKind::RewardIsland || Selected->GetKind() == ECastleDirectorNodeKind::RestIsland)
		{
			if (!TryEnterSkyIsland(*Selected, *Config, Reason)) { ShowMessage(Reason, true); }
		}
		else { TryStartSelectedBattle(Selected, Reason); }
	}
}

void UCastleDirectorSubsystem::TryAutoStart()
{
	bStartAttempted = true;
	const UCastleDirectorSettings* Settings = GetDefault<UCastleDirectorSettings>();
	// 设置保存正式地图资产路径；PIE 的包名前缀不属于地图身份，比较前由引擎接口移除。
	FString MapName = GetWorld()->GetOutermost()->GetName();
	MapName = UWorld::RemovePIEPrefix(MapName);
	bool bAutoStart = false;
	for (const FSoftObjectPath& Path : Settings->AutoStartMaps)
	{
		if (Path.GetLongPackageName() == MapName) { bAutoStart = true; break; }
	}
	if (!bAutoStart)
	{
		UE_LOG(LogMoving_Castle, Display, TEXT("导演未启动：地图 %s 不在 AutoStartMaps 中。"), *MapName);
		return;
	}
	Config = Settings->DirectorConfig.LoadSynchronous();
	FText Reason;
	if (!StartDirector(Reason))
	{
		// 启动后半段失败时撤下已准备的界面，不留下 HUD 或模态输入的半启动状态。
		for (UUserWidget* Widget : {HUDWidget.Get(), RewardWidget.Get(), GameOverWidget.Get(), static_cast<UUserWidget*>(TowerUpgradeWidget.Get())}) { if (Widget) { Widget->RemoveFromParent(); } }
		HUDWidget = nullptr;
		RewardWidget = nullptr;
		GameOverWidget = nullptr;
		TowerUpgradeWidget = nullptr;
		ShowMessage(FText::FromString(TEXT("导演系统未启动：") + Reason.ToString()), true);
		UE_LOG(LogMoving_Castle, Error, TEXT("%s"), *StatusMessage.ToString());
	}
}

bool UCastleDirectorSubsystem::StartDirector(FText& OutReason)
{
	if (!IsValid(Config))
	{
		OutReason = FText::FromString(FString::Printf(TEXT("配置资产 %s 加载失败。"), *GetDefault<UCastleDirectorSettings>()->DirectorConfig.ToString()));
		return false;
	}
	if (!Config->ValidateConfig(OutReason)) { return false; }
	Combat = GetWorld()->GetSubsystem<UCastleCombatSubsystem>();
	if (!IsValid(Combat) || !Combat->InitializeCombat(Config->CombatConfig, OutReason))
	{
		if (!IsValid(Combat)) { OutReason = FText::FromString(TEXT("本世界缺少 CastleCombatSubsystem。")); }
		return false;
	}
	int32 BoardCount = 0;
	for (TActorIterator<ACastleBoard> It(GetWorld()); It; ++It) { Board = *It; ++BoardCount; }
	if (BoardCount != 1)
	{
		OutReason = FText::FromString(FString::Printf(TEXT("需要唯一的城堡棋盘，当前棋盘数 %d。"), BoardCount));
		return false;
	}
	// MainMap 的开局依赖主塔侧格；旧地图仍可以显式使用地面格。
	if (!Board->ValidatePlacementSurface(OutReason)) { return false; }
	// 棋盘先生成开局侧格和手牌，导演在发布节点前核对完整四档配置。
	for (int32 Tier = 0; Tier < Config->TowerLevels.Num(); ++Tier)
	{
		if (Board->TowerMaxNumberByTier.Num() != 4 || Board->TowerMaxNumberByTier[Tier] != Config->TowerLevels[Tier].MaxShopNumber)
		{
			OutReason = FText::FromString(FString::Printf(TEXT("棋盘 %s 的 Lv%d 数字上限与导演资产 %s 不一致。"),
				*Board->GetPathName(), Tier + 1, *Config->GetPathName()));
			UE_LOG(LogMoving_Castle, Error, TEXT("%s"), *OutReason.ToString());
			return false;
		}
	}
	Tower = GetWorld()->GetSubsystem<UCastleMainTowerSubsystem>()->GetRegisteredMainTower();
	Controller = Cast<ACastlePlayerController>(GetWorld()->GetFirstPlayerController());
	if (!IsValid(Tower) || !IsValid(Controller) || !Controller->IsLocalController())
	{
		OutReason = FText::FromString(TEXT("主塔未注册，或本地控制器不是 CastlePlayerController。"));
		return false;
	}
	if (!EnsurePresentation(OutReason)) { return false; }
	PatrolRoute = Cast<ACastlePatrolRoute>(UGameplayStatics::GetActorOfClass(GetWorld(), ACastlePatrolRoute::StaticClass()));
	auto* Dispatch = GetWorld()->GetSubsystem<UCastleTowerDispatchSubsystem>();
	const FCastleTowerLevelConfig& Initial = Config->TowerLevels[0];
	if (!IsValid(PatrolRoute) || !Dispatch || Board->GetUnlockedLayerCount() != Initial.UnlockedLayers)
	{
		OutReason = INVTEXT("正式关卡缺少路线、出兵子系统或初始主塔层数与 Lv1 成长表不符。");
		return false;
	}
	if (!Dispatch->Configure(Config->DispatchConfig, OutReason)
		|| !Controller->BindSkyIslandInput(Config->SkyIslandInteractKey, OutReason)
		|| !PatrolRoute->SetMaxPlayerWaypoints(Config->InitialPathPointLimit)) { return false; }
	if (const TArray<FVector> Points = GetWorld()->GetSubsystem<UCastleNavigationSubsystem>()->GetRequestedWaypoints(); !Points.IsEmpty())
	{
		if (!GetWorld()->GetSubsystem<UCastleNavigationSubsystem>()->RequestTowerDispatchRoute(Points, OutReason)) { return false; }
	}
	ActiveRunSeed = SelectRunSeed(*Config);
	// 候选节点保持隐藏且无碰撞，只有所有启动依赖准备成功后才一起激活。
	TArray<TObjectPtr<ACastleDirectorNodeActor>> Candidates;
	if (!PrepareNodes(1, Candidates, OutReason)) { return false; }
	if (!Controller->GetShop()->TrySetRoomLimit(Initial.RoomLimit, OutReason)
		|| !Controller->GetShop()->TrySetOfferNumberRange(1, Initial.MaxShopNumber, OutReason)
		|| !Tower->SetTowerBalloonTier(Initial.BalloonCount, Initial.BaseMaxHealth, true, OutReason)
		|| !Controller->MountDirectorItemHUD(Board->PrototypeBackpack, true, OutReason))
	{
		for (ACastleDirectorNodeActor* Node : Candidates) { Node->Destroy(); }
		return false;
	}
	// 正式地图的外观槽属于本局启动事务。写入失败时走导演已有的报错出口并撤销待发布节点。
	if (UWorld::RemovePIEPrefix(GetWorld()->GetOutermost()->GetName()) == TEXT("/Game/MovingCastle/Maps/MainMap"))
	{
		MenuRecorder = NewObject<UCastleMenuRecorder>(this);
		FString Error;
		if (!MenuRecorder->Start(*Board, Error))
		{
			OutReason = FText::FromString(Error);
			for (ACastleDirectorNodeActor* Node : Candidates) { Node->Destroy(); }
			return false;
		}
	}
	Level = 1;
	RunNPCCount = Config->InitialNPCCount;
	ClearedSteps = 0;
	bRunning = true;
	UE_LOG(LogMoving_Castle, Display, TEXT("导演配置 %s 已启动本局，ActiveRunSeed=%d（固定=%s）。"),
		*Config->GetPathName(), ActiveRunSeed, Config->bUseFixedRunSeed ? TEXT("是") : TEXT("否"));
	BattleClearedHandle = Combat->OnBattleCleared.AddUObject(this, &UCastleDirectorSubsystem::HandleBattleCleared);
	BattleFailedHandle = Combat->OnBattleFailed.AddUObject(this, &UCastleDirectorSubsystem::HandleBattleFailed);
	Controller->GetShop()->CloseShop();
	Nodes = MoveTemp(Candidates);
	Tower->OnHealthChanged.AddUniqueDynamic(this, &UCastleDirectorSubsystem::HandleTowerHealthChanged);
	if (UCastleBadgeSubsystem* Badges = UCastleBadgeSubsystem::GetForWorld(GetWorld()))
	{
		Badges->OnBadgesChanged.AddUniqueDynamic(this, &UCastleDirectorSubsystem::HandleBadgesChanged);
		HandleBadgesChanged();
	}
	// 开局订阅者读取已准备的本局依赖，并可在第一次编辑阶段初始化配额之前发放初始奖励。
	OnRunStarted.Broadcast();
	SetPhase(ECastleDirectorPhase::Editing);
	for (ACastleDirectorNodeActor* Node : Nodes) { Node->ActivateNode(); }
	// 下一关指引由 WBP HUD 读取，避免同一句话叠加到屏幕调试层。
	StatusMessage = FText::FromString(TEXT("飞向节点进入下一关"));
	UE_LOG(LogMoving_Castle, Display, TEXT("导演启动：编辑阶段，第 1 关，主塔 Lv1，房间上限 %d。"), Initial.RoomLimit);
	if (Tower->CurrentHealth <= 0.0f) { EnterGameOver(FText::GetEmpty()); }
	return true;
}

int32 UCastleDirectorSubsystem::SelectRunSeed(const UCastleDirectorConfigDataAsset& InConfig)
{
	return InConfig.bUseFixedRunSeed ? InConfig.RunSeed : static_cast<int32>(GetTypeHash(FGuid::NewGuid()));
}

int32 UCastleDirectorSubsystem::GetNodeCountForStep(const UCastleDirectorConfigDataAsset& InConfig, const int32 Step)
{
	// 只使用明确定义的无符号运算组合种子，避免平台 Hash 或有符号溢出导致不可复现。
	const uint32 Seed = static_cast<uint32>(InConfig.RunSeed) ^ (static_cast<uint32>(Step) * 0x9e3779b9u);
	FRandomStream Stream(static_cast<int32>(Seed));
	return Stream.RandRange(InConfig.NodeCountMin, InConfig.NodeCountMax);
}

ECastleDirectorNodeKind UCastleDirectorSubsystem::GetNodeKindForStep(const UCastleDirectorConfigDataAsset& InConfig, const int32 Step)
{
	return CastleCombat::GetBattleKindForStage(Step, InConfig.EliteEveryNSteps) == ECastleBattleKind::Elite
		? ECastleDirectorNodeKind::Elite : ECastleDirectorNodeKind::Normal;
}

TArray<ECastleDirectorNodeKind> UCastleDirectorSubsystem::GetNodeKindsForStep(
	const UCastleDirectorConfigDataAsset& InConfig, const int32 Step)
{
	return GetNodeKindsForStep(InConfig, Step, InConfig.RunSeed);
}

TArray<ECastleDirectorNodeKind> UCastleDirectorSubsystem::GetNodeKindsForStep(
	const UCastleDirectorConfigDataAsset& InConfig, const int32 Step, const int32 RunSeed)
{
	// 节点数与抽样共用同一个确定性流，所有平台按同一顺序消费。
	const uint32 Seed = static_cast<uint32>(RunSeed) ^ (static_cast<uint32>(Step) * 0x9e3779b9u);
	FRandomStream Stream(static_cast<int32>(Seed));
	const int32 Count = Stream.RandRange(InConfig.NodeCountMin, InConfig.NodeCountMax);
	const ECastleDirectorNodeKind First = GetNodeKindForStep(InConfig, Step);
	TArray<ECastleDirectorNodeKind> Kinds;
	if (Step == 1 || First == ECastleDirectorNodeKind::Elite)
	{
		Kinds.Init(First, Count);
		return Kinds;
	}
	Kinds.Add(First);
	int32 RestWeight = InConfig.RestNodeWeight;
	const int64 FightOrRewardWeight = static_cast<int64>(InConfig.NormalNodeWeight) + InConfig.RewardNodeWeight;
	while (Kinds.Num() < Count)
	{
		const int64 TotalWeight = FightOrRewardWeight + RestWeight;
		if (TotalWeight <= 0)
		{
			// 配置无法填满全部节点时，交由生成事务拒绝发布节点批次。
			return {};
		}
		const double Draw = static_cast<double>(Stream.GetFraction()) * TotalWeight;
		if (Draw < InConfig.NormalNodeWeight) { Kinds.Add(ECastleDirectorNodeKind::Normal); }
		else if (Draw < FightOrRewardWeight) { Kinds.Add(ECastleDirectorNodeKind::RewardIsland); }
		else
		{
			Kinds.Add(ECastleDirectorNodeKind::RestIsland);
			RestWeight = 0;
		}
	}
	return Kinds;
}

bool UCastleDirectorSubsystem::PrepareNodes(const int32 Step, TArray<TObjectPtr<ACastleDirectorNodeActor>>& OutNodes, FText& OutReason)
{
	OutNodes.Reset();
	if (bAutomation) { return true; }
	if (!IsValid(Board) || !IsValid(Tower) || !IsValid(Tower->GetOwner()))
	{
		OutReason = FText::FromString(TEXT("节点生成失败：棋盘或主塔已失效。"));
		return false;
	}
	const TArray<ECastleDirectorNodeKind> Kinds = GetNodeKindsForStep(*Config, Step, ActiveRunSeed);
	const int32 Count = Kinds.Num();
	if (Count < 2)
	{
		OutReason = FText::Format(INVTEXT("配置 {0} 无法为第 {1} 步抽满节点。"), FText::FromString(Config->GetPathName()), Step);
		UE_LOG(LogMoving_Castle, Error, TEXT("%s"), *OutReason.ToString());
		return false;
	}
	const FVector Center = Tower->GetTargetLocation();
	const float CenterYaw = Board->GetActorForwardVector().Rotation().Yaw;
	for (int32 Index = 0; Index < Count; ++Index)
	{
		const float Angle = CenterYaw - Config->NodeArcDegrees * 0.5f + Config->NodeArcDegrees * Index / (Count - 1);
		const FVector Direction = FRotator(0.0f, Angle, 0.0f).Vector();
		FVector Position = Center + Direction * Config->NodeRingRadius;
		Position.Z = Tower->GetOwner()->GetActorLocation().Z + Config->NodeHeightOffset;
		const FTransform Transform((Center - Position).Rotation(), Position);
		ACastleDirectorNodeActor* Node = GetWorld()->SpawnActorDeferred<ACastleDirectorNodeActor>(
			ACastleDirectorNodeActor::StaticClass(), Transform, nullptr, nullptr, ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
		if (!Node)
		{
			for (ACastleDirectorNodeActor* Candidate : OutNodes) { Candidate->Destroy(); }
			OutNodes.Reset();
			OutReason = FText::FromString(FString::Printf(TEXT("节点生成失败：第 %d 个 Actor 无法创建。"), Index + 1));
			return false;
		}
		if (!Node->Configure(*Config, Step, Kinds[Index]))
		{
			Node->Destroy();
			for (ACastleDirectorNodeActor* Candidate : OutNodes) { Candidate->Destroy(); }
			OutNodes.Reset();
			OutReason = FText::FromString(FString::Printf(TEXT("节点标签配置失败：第 %d 个节点的配置资产 %s 无效。"), Index + 1, *Config->GetPathName()));
			UE_LOG(LogMoving_Castle, Error, TEXT("%s"), *OutReason.ToString());
			return false;
		}
		Node->FinishSpawning(Transform);
		if (!Node->IsLabelReady())
		{
			Node->Destroy();
			for (ACastleDirectorNodeActor* Candidate : OutNodes) { Candidate->Destroy(); }
			OutNodes.Reset();
			OutReason = FText::FromString(FString::Printf(TEXT("节点标签实例化失败：第 %d 个节点的WBP %s 缺失或绑定无效。"),
				Index + 1, *GetPathNameSafe(Config->NodeLabelWidgetClass.Get())));
			UE_LOG(LogMoving_Castle, Error, TEXT("%s"), *OutReason.ToString());
			return false;
		}
		OutNodes.Add(Node);
	}
	return true;
}

void UCastleDirectorSubsystem::DestroyNodes()
{
	for (ACastleDirectorNodeActor* Node : Nodes) { if (IsValid(Node)) { Node->Destroy(); } }
	Nodes.Reset();
}

bool UCastleDirectorSubsystem::IsEditingAllowed(FText& OutReason) const
{
	OutReason = FText::GetEmpty();
	if (!bRunning || (Phase == ECastleDirectorPhase::Editing && UpgradeRewards.IsEmpty() && !WildcardPicker)) { return true; }
	if (Phase == ECastleDirectorPhase::Editing)
	{
		OutReason = INVTEXT("请先结束本次主塔升级领奖。");
		return false;
	}
	if (Phase == ECastleDirectorPhase::SkyIsland)
	{
		OutReason = INVTEXT("在空岛停留期间不能编辑主塔。");
		return false;
	}
	OutReason = FText::FromString(Phase == ECastleDirectorPhase::Battle ? TEXT("战斗中无法编辑")
		: Phase == ECastleDirectorPhase::Reward ? TEXT("选择奖励时无法编辑") : TEXT("游戏结束后无法编辑"));
	return false;
}

bool UCastleDirectorSubsystem::IsShopAccessAllowed(FText& OutReason) const
{
	if (Phase == ECastleDirectorPhase::SkyIsland)
	{
		OutReason = INVTEXT("请通过空岛商店交互打开房间商店。");
		return false;
	}
	if (!IsEditingAllowed(OutReason))
	{
		OutReason = FText::FromString(Phase == ECastleDirectorPhase::Battle ? TEXT("战斗中无法使用商店")
			: Phase == ECastleDirectorPhase::Reward ? TEXT("选择奖励时无法使用商店") : TEXT("游戏结束后无法使用商店"));
		return false;
	}
	return true;
}

void UCastleDirectorSubsystem::HandleNodeTouched(ACastleDirectorNodeActor* Node)
{
	if (!bRunning || Phase != ECastleDirectorPhase::Editing || !UpgradeRewards.IsEmpty() || WildcardPicker
		|| !Nodes.Contains(Node) || PendingNode.IsValid() || LastNodeSelectionFrame == GFrameCounter) { return; }
	LastNodeSelectionFrame = GFrameCounter;
	PendingNode = Node;
}

bool UCastleDirectorSubsystem::TryStartSelectedBattle(ACastleDirectorNodeActor* Node, FText& OutReason)
{
	if (!bRunning || Phase != ECastleDirectorPhase::Editing || !IsValid(Node) || !Nodes.Contains(Node))
	{
		OutReason = FText::FromString(TEXT("节点选择已失效或当前阶段不是编辑。"));
		UE_LOG(LogMoving_Castle, Error, TEXT("导演开战拒绝：节点 %s，%s"), *GetPathNameSafe(Node), *OutReason.ToString());
		return false;
	}
	if (Node->GetKind() != ECastleDirectorNodeKind::Normal && Node->GetKind() != ECastleDirectorNodeKind::Elite)
	{
		OutReason = INVTEXT("空岛节点不能作为战斗节点启动。");
		UE_LOG(LogMoving_Castle, Error, TEXT("%s %s"), *Node->GetPathName(), *OutReason.ToString());
		return false;
	}
	// 节点、难度配置与战斗结果统一使用导演的当前关号。
	const int32 Stage = GetNextStep();
	UE_LOG(LogMoving_Castle, Display, TEXT("选择导演节点 %s：第 %d 关，类型 %d。"), *GetPathNameSafe(Node), Stage, static_cast<int32>(Node->GetKind()));
	UCastleNavigationSubsystem* Navigation = GetWorld()->GetSubsystem<UCastleNavigationSubsystem>();
	const auto Path = Navigation ? Navigation->AcquireSharedPath() : nullptr;
	if (!Path || !Path->bValid || Path->bClosedLoop || !Path->bTowerDispatch || Path->Length <= UE_DOUBLE_SMALL_NUMBER)
	{
		const FString Reason = !Navigation || Navigation->LastFailure.IsEmpty() ? TEXT("正式门到门开环路线未就绪") : Navigation->LastFailure.ToString();
		OutReason = FText::FromString(TEXT("无法开战：") + Reason);
		ShowMessage(OutReason, false);
		UE_LOG(LogMoving_Castle, Warning, TEXT("%s"), *StatusMessage.ToString());
		return false;
	}
	const auto Reject = [this, &OutReason](const FString& Reason)
	{
		OutReason = FText::FromString(Reason);
		ShowMessage(OutReason, true);
		UE_LOG(LogMoving_Castle, Error, TEXT("导演开战失败：配置 %s，%s"), *GetPathNameSafe(Config), *Reason);
		return false;
	};
	auto* Mass = GetWorld()->GetSubsystem<UMassEntitySubsystem>();
	if (!Mass || Mass->GetEntityManager().IsProcessing()) { return Reject(TEXT("Mass 不可用或正在处理，拒绝本次选择。")); }
	auto* Dispatch = GetWorld()->GetSubsystem<UCastleTowerDispatchSubsystem>();
	if (!IsValid(Board) || !IsValid(Controller) || !IsValid(Combat) || !IsValid(Config) || !Dispatch || Dispatch->IsSessionActive())
	{
		return Reject(TEXT("棋盘、控制器、战斗系统、配置无效，或上场 NPC 尚未回收。"));
	}
	const ECastleBattleKind Kind = Node->GetKind() == ECastleDirectorNodeKind::Elite ? ECastleBattleKind::Elite : ECastleBattleKind::Normal;
	FText Failure;
	FTransform TowerView;
	if (!PrepareTowerOverview(TowerView, Failure)) { return Reject(Failure.ToString()); }
	// 显隐校验在撤下商店和巡逻草稿之前，失败不得推进开战事务。
	if (!Board->SetPlacementSurfacePresentationHidden(true, Failure)) { return Reject(Failure.ToString()); }
	const bool bShopWasOpen = Controller->GetShop()->IsShopOpen();
	Controller->GetShop()->CloseShop();
	for (TActorIterator<ACastlePatrolRoute> It(GetWorld()); It; ++It) { It->CancelEditingDraft(); }
	Controller->HideDirectorEditingPresentation();
	// 会话只登记待命池。玩家点击主塔或开启自动出兵后，NPC 才沿门到门快照派出。
	const bool bNPCsReady = Dispatch->StartBattleDispatchSession(Config->NPCConfiguration, RunNPCCount, Failure);
	if (!bNPCsReady || !Combat->StartStageBattle(Kind, Stage, Config->EliteEveryNSteps, Failure))
	{
		FText CleanupFailure;
		const bool bRecalled = RecallBattleNPCs(CleanupFailure);
		FText SurfaceFailure;
		const bool bSurfaceRestored = Board->SetPlacementSurfacePresentationHidden(false, SurfaceFailure);
		if (bShopWasOpen) { Controller->ToggleShop(); }
		return Reject(Failure.ToString() + (bRecalled ? FString() : TEXT("；NPC 回收失败：") + CleanupFailure.ToString())
			+ (bSurfaceRestored ? FString() : TEXT("；建造面恢复失败：") + SurfaceFailure.ToString()));
	}
	DestroyNodes();
	SetPhase(ECastleDirectorPhase::Battle);
	// 开战和 NPC 会话已提交，只有销毁该批门户后才移动玩家，避免视角移动引发一次重复选择。
	if (!TeleportPlayerToTowerOverview(TowerView, Failure))
	{
		OutReason = FText::Format(INVTEXT("第 {0} 关战斗已开始。{1}"), Stage, Failure);
		ShowMessage(OutReason, true);
		return false;
	}
	const FText BattleLabel = Kind == ECastleBattleKind::Elite ? INVTEXT("精英战斗开始") : INVTEXT("普通战斗开始");
	ShowMessage(FText::Format(INVTEXT("第 {0} 关 · {1}"), Stage, BattleLabel), false);
	UE_LOG(LogMoving_Castle, Display, TEXT("导演开战提交：第 %d 关，门到门待命池 %d 个 NPC。"), Stage, RunNPCCount);
	return true;
}

bool UCastleDirectorSubsystem::RecallBattleNPCs(FText& OutReason)
{
	auto* Dispatch = GetWorld()->GetSubsystem<UCastleTowerDispatchSubsystem>();
	auto* Support = GetWorld()->GetSubsystem<UCastleSupportTowerSubsystem>();
	if (!Dispatch || !Support)
	{
		OutReason = INVTEXT("缺少出兵或支援塔子系统，无法回收本场 NPC。");
		UE_LOG(LogMoving_Castle, Error, TEXT("%s"), *OutReason.ToString());
		return false;
	}
	if (!Support->EndBattleSupport())
	{
		OutReason = INVTEXT("支援塔的本场增援或飞行对象未能回收。");
		return false;
	}
	return !Dispatch->IsSessionActive() || Dispatch->EndBattleDispatchSession(OutReason);
}

bool UCastleDirectorSubsystem::TryEnterSkyIsland(ACastleDirectorNodeActor& Node,
	const UCastleDirectorConfigDataAsset& IslandConfig, FText& OutReason)
{
	ECastleSkyIslandType Type;
	int32 Seed;
	return TryResolveSkyIslandNode(Node, IslandConfig, Type, Seed, OutReason)
		&& TryEnterConfiguredSkyIsland(IslandConfig, Type, Seed, &Node, OutReason);
}

int32 UCastleDirectorSubsystem::GetSkyIslandNodeSeed(const int32 RunSeed, const int32 Step, const int32 NodeIndex)
{
	const uint32 Seed = static_cast<uint32>(RunSeed) ^ (static_cast<uint32>(Step) * 0x9e3779b9u)
		^ (static_cast<uint32>(NodeIndex) * 0x85ebca6bu);
	return static_cast<int32>(Seed);
}

bool UCastleDirectorSubsystem::TryResolveSkyIslandNode(const ACastleDirectorNodeActor& Node,
	const UCastleDirectorConfigDataAsset& IslandConfig, ECastleSkyIslandType& OutType, int32& OutSeed, FText& OutReason) const
{
	const int32 NodeIndex = Nodes.IndexOfByKey(&Node);
	if (NodeIndex == INDEX_NONE
		|| (Node.GetKind() != ECastleDirectorNodeKind::RewardIsland && Node.GetKind() != ECastleDirectorNodeKind::RestIsland))
	{
		OutReason = INVTEXT("当前节点批次中没有该空岛节点。");
		UE_LOG(LogMoving_Castle, Error, TEXT("导演配置 %s 空岛节点 %s 进入失败：%s"),
			*IslandConfig.GetPathName(), *Node.GetPathName(), *OutReason.ToString());
		return false;
	}
	// 仅用本局种子、关数和节点序号决策；拒绝进入或再次选择不推进随机流。
	FRandomStream Random(GetSkyIslandNodeSeed(ActiveRunSeed, GetNextStep(), NodeIndex));
	if (!IsValid(IslandConfig.SkyIslandWeights))
	{
		OutReason = INVTEXT("缺少必填的空岛概率资产 SkyIslandWeights。");
		UE_LOG(LogMoving_Castle, Error, TEXT("导演配置 %s：%s"), *IslandConfig.GetPathName(), *OutReason.ToString());
		return false;
	}
	// 休息节点由节点类型直接决定，仍校验正式资产，且保留原来不消耗随机流的顺序。
	if (Node.GetKind() == ECastleDirectorNodeKind::RestIsland)
	{
		if (!IslandConfig.SkyIslandWeights->ValidateConfiguration(OutReason)) { return false; }
		OutType = ECastleSkyIslandType::Rest;
	}
	else if (!IslandConfig.SkyIslandWeights->TrySelectRewardSkyIsland(Random, OutType, OutReason))
	{
		return false;
	}
	OutSeed = Random.GetCurrentSeed();
	return true;
}

bool UCastleDirectorSubsystem::TryEnterConfiguredSkyIsland(const UCastleDirectorConfigDataAsset& IslandConfig,
	const ECastleSkyIslandType Type, const int32 Seed, const ACastleDirectorNodeActor* Node, FText& OutReason,
	ACastleBuildingBase* PortalRoom)
{
	OutReason = FText::GetEmpty();
	const FText TypeName = StaticEnum<ECastleSkyIslandType>()->GetDisplayNameTextByValue(static_cast<int64>(Type));
	const auto Reject = [&](const FText& Reason)
	{
		OutReason = Reason;
		UE_LOG(LogMoving_Castle, Error, TEXT("导演配置 %s 空岛类型 %s，入口 %s：%s"),
			*IslandConfig.GetPathName(), *TypeName.ToString(),
			PortalRoom ? *PortalRoom->GetPathName() : (Node ? *Node->GetPathName() : TEXT("CastleEnterSkyIsland")),
			*Reason.ToString());
		return false;
	};
	// 待领奖励或已激活的空岛仍占用单局事务，任何入口都必须先通过同一组编辑阶段检查。
	APawn* Pawn = IsValid(Controller) ? Controller->GetPawn() : nullptr;
	if (!bRunning || Phase != ECastleDirectorPhase::Editing || bEnteringSkyIsland || !UpgradeRewards.IsEmpty() || WildcardPicker
		|| !IsValid(Pawn) || !Pawn->GetMovementComponent() || !IsValid(Board) || !IsValid(Tower) || !IsValid(Tower->GetOwner())
		|| !IsValid(PatrolRoute) || ActiveSkyIsland)
	{
		return Reject(INVTEXT("只有可操作的编辑阶段且玩家、主塔与路线有效时才能进入空岛。"));
	}
	TGuardValue<bool> EntryGuard(bEnteringSkyIsland, true);
	UClass* Class = IslandConfig.SkyIslandClasses.FindRef(Type).Get();
	if (!IsValid(Class) || Class->HasAnyClassFlags(CLASS_Abstract | CLASS_Deprecated | CLASS_NewerVersionExists))
	{
		return Reject(FText::Format(INVTEXT("空岛类型 {0} 尚未配置具体玩法类，或已登记的类无效：{1}。"),
			TypeName, FText::FromString(GetPathNameSafe(Class))));
	}
	// 首访剧情只属于正式地图。先校验依赖，避免因数据缺失而传送玩家或消耗访问机会。
	const bool bRequiresDialogue = Type != ECastleSkyIslandType::Rest
		&& UWorld::RemovePIEPrefix(GetWorld()->GetOutermost()->GetName()) == TEXT("/Game/MovingCastle/Maps/MainMap");
	auto* GameInstance = GetWorld()->GetGameInstance();
	auto* Dialogue = bRequiresDialogue && GameInstance ? GameInstance->GetSubsystem<UCastleDialogueSubsystem>() : nullptr;
	UCastleDialogueScriptDataAsset* ArrivalScript = IslandConfig.SkyIslandArrivalDialogues.FindRef(Type).Get();
	if (bRequiresDialogue && (!Dialogue || !IsValid(ArrivalScript)))
	{
		return Reject(INVTEXT("缺少对话子系统或空岛类型对应的 SkyIslandArrivalDialogues 剧本。"));
	}
	// 所有玩法依赖由空岛初始化验证。准备失败的岛立即销毁，玩家和当前节点留在主塔。
	const FVector Origin = Tower->GetOwner()->GetActorLocation() + Board->GetActorForwardVector() * IslandConfig.SkyIslandSpawnDistance
		+ FVector::UpVector * IslandConfig.SkyIslandHeightOffset;
	const FRotator Rotation(0, Board->GetActorRotation().Yaw, 0);
	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	ACastleSkyIslandBase* Island = GetWorld()->SpawnActor<ACastleSkyIslandBase>(Class, Origin, Rotation, Params);
	if (!IsValid(Island)) { return Reject(INVTEXT("已登记的空岛类无法生成。")); }
	const FCastleSkyIslandContext Context{this, Controller.Get(), Type, GetNextStep(), Seed};
	if (!Island->InitializeIsland(Context, OutReason) || !Board->SetPlacementSurfacePresentationHidden(true, OutReason))
	{
		Island->Destroy();
		return Reject(OutReason);
	}
	UCastleDialogueWidget* ArrivalWidget = nullptr;
	if (bRequiresDialogue && !Dialogue->HasPlayedFirstVisitSkyIslandDialogue(Type))
	{
		// 校验台词、类和实际 BindWidget，并在传送前完成可失败的视口挂载。
		ArrivalWidget = Dialogue->PrepareScript(ArrivalScript, Controller.Get(), OutReason);
		if (!ArrivalWidget)
		{
			Island->Destroy();
			FText RestoreReason;
			if (!Board->SetPlacementSurfacePresentationHidden(false, RestoreReason)) { return Reject(RestoreReason); }
			return Reject(OutReason);
		}
	}
	const FTransform Arrival = Island->GetPlayerArrivalTransform();
	if (!Pawn->TeleportTo(Arrival.GetLocation(), Arrival.Rotator()))
	{
		if (ArrivalWidget) { ArrivalWidget->RemoveFromParent(); }
		Island->Destroy();
		FText RestoreReason;
		if (!Board->SetPlacementSurfacePresentationHidden(false, RestoreReason)) { return Reject(RestoreReason); }
		return Reject(INVTEXT("玩家无法传送至空岛到达锚点。"));
	}
	// 传送成功后再处理节点。额外空岛暂时隐藏原节点，正式空岛消耗节点批次。
	Pawn->GetMovementComponent()->StopMovementImmediately();
	Controller->SetControlRotation(Arrival.Rotator());
	Controller->GetShop()->CloseShop();
	PatrolRoute->CancelEditingDraft();
	Controller->HideDirectorEditingPresentation();
	ActiveSkyIsland = Island;
	bIslandShopGranted = false;
	bCurrentIslandIsBonus = PortalRoom != nullptr;
	Island->OnDepartureRequested.AddWeakLambda(this, [this] { bDepartureRequested = true; });
	PendingNode.Reset();
	if (bCurrentIslandIsBonus)
	{
		for (ACastleDirectorNodeActor* Current : Nodes)
		{
			Current->SetActorEnableCollision(false);
			Current->SetActorHiddenInGame(true);
		}
		PortalRoom->ConsumeSkyIslandPortal();
		++BonusSkyIslandVisitCount;
		UE_LOG(LogMoving_Castle, Display, TEXT("传送门房间 %s 已消耗门体，保留第 %d 步的节点。"),
			*PortalRoom->GetPathName(), GetNextStep());
	}
	else { DestroyNodes(); }
	SetPhase(ECastleDirectorPhase::SkyIsland);
	if (ArrivalWidget) { Dialogue->StartPreparedSkyIslandDialogue(Type, *ArrivalScript, *Controller.Get(), *ArrivalWidget); }
	if (Controller->GetControlMode() == ECastleControlMode::Design)
	{
		// 设计模式的物件交互使用当前主交互键，避免继续提示已被升降占用的 E 键。
		ShowMessage(FText::Format(INVTEXT("已到达空岛。将鼠标对准物件并按{0}交互。"),
			Controller->GetPrimaryPlaceInteractKeyDisplayText()), false);
	}
	else
	{
		ShowMessage(FText::Format(INVTEXT("已到达空岛。瞄准物件并按 {0} 交互。"), IslandConfig.SkyIslandInteractKey.GetDisplayName()), false);
	}
	UE_LOG(LogMoving_Castle, Display, TEXT("导演进入空岛 %s，第 %d 步。"), *Island->GetPathName(), GetNextStep());
	return true;
}

bool UCastleDirectorSubsystem::TryDepartSkyIsland(FText& OutReason)
{
	if (!ValidateIslandAction(ActiveSkyIsland, OutReason)) { return false; }
	if (!bCurrentIslandIsBonus && GetNextStep() >= MAX_int32)
	{
		OutReason = INVTEXT("下一步编号无效，无法离岛。");
		UE_LOG(LogMoving_Castle, Error, TEXT("空岛 %s：%s"), *ActiveSkyIsland->GetPathName(), *OutReason.ToString());
		return false;
	}
	FTransform TowerView;
	if (!PrepareTowerOverview(TowerView, OutReason)) { return false; }
	// 正式空岛先准备下一步批次；额外空岛核对本步藏起的原节点，返塔时重新启用。
	const bool bReturningFromBonusIsland = bCurrentIslandIsBonus;
	TArray<TObjectPtr<ACastleDirectorNodeActor>> Candidates;
	if (bReturningFromBonusIsland)
	{
		if (Nodes.ContainsByPredicate([](const auto& Node) { return !IsValid(Node.Get()); }))
		{
			OutReason = INVTEXT("额外空岛暂存的原节点已失效，无法返塔。");
			UE_LOG(LogMoving_Castle, Error, TEXT("空岛 %s：%s"), *ActiveSkyIsland->GetPathName(), *OutReason.ToString());
			return false;
		}
	}
	else if (!PrepareNodes(GetNextStep() + 1, Candidates, OutReason)) { return false; }
	if (!Board->SetPlacementSurfacePresentationHidden(false, OutReason))
	{
		for (ACastleDirectorNodeActor* Candidate : Candidates) { Candidate->Destroy(); }
		return false;
	}
	if (!TeleportPlayerToTowerOverview(TowerView, OutReason))
	{
		// 返塔未提交，撤销这次准备的节点与建造面显隐。原空岛及关号仍属于本次访问。
		for (ACastleDirectorNodeActor* Candidate : Candidates) { Candidate->Destroy(); }
		FText RestoreReason;
		if (!Board->SetPlacementSurfacePresentationHidden(true, RestoreReason))
		{
			UE_LOG(LogMoving_Castle, Error, TEXT("空岛 %s 返塔回滚失败：%s"), *ActiveSkyIsland->GetPathName(), *RestoreReason.ToString());
			OutReason = FText::Format(INVTEXT("{0} 建造面恢复失败：{1}"), OutReason, RestoreReason);
		}
		return false;
	}
	Controller->GetShop()->CloseShop();
	ActiveSkyIsland->Destroy();
	ActiveSkyIsland = nullptr;
	// 返塔成功才清除本次岛屿的临时商店领取状态。
	bIslandShopGranted = false;
	bCurrentIslandIsBonus = false;
	if (!bReturningFromBonusIsland)
	{
		++ClearedSteps;
		Nodes = MoveTemp(Candidates);
	}
	// 只有成功返塔后才切回编辑阶段，此时普通商店按常驻规则重新可用。
	SetPhase(ECastleDirectorPhase::Editing);
	for (ACastleDirectorNodeActor* Candidate : Nodes)
	{
		// ActivateNode 先登记回到塔上的 Pawn，再为原节点恢复碰撞，避免落在节点内时自动选中。
		Candidate->ActivateNode();
		if (bReturningFromBonusIsland) { Candidate->SetActorEnableCollision(true); }
	}
	ShowMessage(bReturningFromBonusIsland ? INVTEXT("已返回主塔，可继续选择当前节点。")
		: INVTEXT("已离开空岛，飞向节点进入下一步。"), false);
	UE_LOG(LogMoving_Castle, Display, TEXT("导演离开空岛，已完成 %d 步。"), ClearedSteps);
	return true;
}

bool UCastleDirectorSubsystem::PrepareTowerOverview(FTransform& OutView, FText& OutReason) const
{
	const AActor* TowerActor = IsValid(Tower) ? Tower->GetOwner() : nullptr;
	const APawn* Pawn = IsValid(Controller) ? Controller->GetPawn() : nullptr;
	const auto Reject = [&](const FText& Reason)
	{
		OutReason = Reason;
		UE_LOG(LogMoving_Castle, Error, TEXT("棋盘 %s、主塔 %s、Pawn %s 无法准备塔顶俯瞰位：%s"),
			*GetPathNameSafe(Board), *GetPathNameSafe(TowerActor), *GetPathNameSafe(Pawn), *Reason.ToString());
		return false;
	};
	if (!IsValid(Board) || !IsValid(TowerActor) || !IsValid(Pawn) || !IsValid(Pawn->GetMovementComponent()))
	{
		return Reject(INVTEXT("棋盘、主塔或玩家移动组件无效。"));
	}
	const int32 Layers = Board->GetUnlockedLayerCount();
	if (Layers <= 0 || !FMath::IsFinite(Board->LayerHeight) || Board->LayerHeight <= 0.0f)
	{
		return Reject(INVTEXT("主塔当前开放层数或层高无效。"));
	}
	// 棋盘正面朝向当前节点圆弧。高度须越过塔冠尖顶与主气球（檐口上方约 2500 cm），
	// 并沿反方向水平退开 1800 cm，以 32 度俯角越过塔顶清晰俯瞰城堡与前方战场/节点。
	const FRotator Facing(0.0, Board->GetActorRotation().Yaw, 0.0);
	const FVector Location = TowerActor->GetActorLocation() - Facing.Vector() * 1800.0
		+ FVector::UpVector * (Layers * Board->LayerHeight + 2500.0);
	const FRotator View(-32.0, Facing.Yaw, 0.0);
	if (Location.ContainsNaN() || View.ContainsNaN())
	{
		return Reject(INVTEXT("俯瞰坐标或朝向包含非有限值。"));
	}
	OutView = FTransform(View, Location);
	return true;
}

bool UCastleDirectorSubsystem::TeleportPlayerToTowerOverview(const FTransform& View, FText& OutReason)
{
	APawn* Pawn = IsValid(Controller) ? Controller->GetPawn() : nullptr;
	UPawnMovementComponent* Movement = IsValid(Pawn) ? Pawn->GetMovementComponent() : nullptr;
	if (!IsValid(Movement) || !Pawn->TeleportTo(View.GetLocation(), View.Rotator(), false, true))
	{
		OutReason = INVTEXT("玩家无法传送至主塔塔顶俯瞰位。");
		UE_LOG(LogMoving_Castle, Error, TEXT("Pawn %s 传送至主塔 %s 的俯瞰位 %s 失败。"),
			*GetPathNameSafe(Pawn), *GetPathNameSafe(Tower), *View.GetLocation().ToString());
		return false;
	}
	Movement->StopMovementImmediately();
	Pawn->ConsumeMovementInputVector();
	Controller->SetControlRotation(View.Rotator());
	return true;
}

bool UCastleDirectorSubsystem::ValidateIslandAction(const ACastleSkyIslandBase* Island, FText& OutReason) const
{
	OutReason = FText::GetEmpty();
	if (Phase != ECastleDirectorPhase::SkyIsland || !IsValid(Island) || Island != ActiveSkyIsland || !IsValid(Controller))
	{
		OutReason = INVTEXT("空岛交互只接受当前单局激活的空岛。");
		UE_LOG(LogMoving_Castle, Error, TEXT("空岛 %s：%s"), *GetPathNameSafe(Island), *OutReason.ToString());
		return false;
	}
	return true;
}

bool UCastleDirectorSubsystem::TryEnterBonusSkyIslandFromPortal(ACastleBuildingBase* PortalRoom, FText& OutReason)
{
	const auto Reject = [&](const FText& Reason)
	{
		OutReason = Reason;
		UE_LOG(LogMoving_Castle, Error, TEXT("房间 %s 无法进入额外空岛（配置 %s）：%s"),
			*GetPathNameSafe(PortalRoom), *GetPathNameSafe(Config), *Reason.ToString());
		return false;
	};
	if (!IsInGameThread() || !bRunning || Phase != ECastleDirectorPhase::Editing || !IsValid(Config)
		|| !IsValid(Board) || PendingNode.IsValid() || Nodes.ContainsByPredicate([](const auto& Node) { return !IsValid(Node.Get()); }))
	{
		return Reject(INVTEXT("额外空岛需要正式编辑阶段、有效棋盘和配置，且当前节点没有待处理的选择。"));
	}
	if (!IsValid(PortalRoom) || PortalRoom->GetRoomTrait() != ECastleRoomTrait::SkyIslandPortal
		|| !PortalRoom->CanReceiveBuildingTrigger() || ACastleBoard::FindBoardForBuilding(PortalRoom) != Board.Get()
		|| !IsValid(PortalRoom->GetRoomTraitComponent()) || !PortalRoom->GetRoomTraitComponent()->IsPortalAvailable())
	{
		return Reject(INVTEXT("只有当前棋盘已建成、且尚有门体的传送门房间可以进入额外空岛。"));
	}
	static constexpr ECastleSkyIslandType Types[] = {
		ECastleSkyIslandType::Shop, ECastleSkyIslandType::NPC, ECastleSkyIslandType::Gamble, ECastleSkyIslandType::Rest
	};
	for (const ECastleSkyIslandType Type : Types)
	{
		const UClass* Class = Config->SkyIslandClasses.FindRef(Type).Get();
		if (!IsValid(Class) || Class->HasAnyClassFlags(CLASS_Abstract | CLASS_Deprecated | CLASS_NewerVersionExists))
		{
			return Reject(FText::Format(INVTEXT("四种空岛必须全部配置具体玩法类，当前缺少有效的 {0}：{1}。"),
				StaticEnum<ECastleSkyIslandType>()->GetDisplayNameTextByValue(static_cast<uint8>(Type)),
				FText::FromString(GetPathNameSafe(Class))));
		}
	}
	// 额外空岛使用自己的抽样序列，与正常节点随机和步数推进无关。失败时计数不会递增。
	const uint32 Seed = static_cast<uint32>(ActiveRunSeed) ^ (static_cast<uint32>(GetNextStep()) * 0x9e3779b9u)
		^ ((BonusSkyIslandVisitCount + 1u) * 0x85ebca6bu);
	FRandomStream Random(static_cast<int32>(Seed));
	if (!IsValid(Config->SkyIslandWeights)) { return Reject(INVTEXT("缺少必填的空岛概率资产 SkyIslandWeights。")); }
	ECastleSkyIslandType Type;
	if (!Config->SkyIslandWeights->TrySelectBonusSkyIsland(Random, Type, OutReason)) { return false; }
	return TryEnterConfiguredSkyIsland(*Config, Type, Random.GetCurrentSeed(), nullptr, OutReason, PortalRoom);
}

bool UCastleDirectorSubsystem::TryInteractWithSkyIsland(
	const FVector& Start, const FVector& End, FText& OutReason, bool bShowMissPrompt)
{
	if (!ValidateIslandAction(ActiveSkyIsland, OutReason)) { return false; }
	FHitResult Hit;
	FCollisionQueryParams Params(SCENE_QUERY_STAT(CastleSkyIslandInteract), false, Controller->GetPawn());
	GetWorld()->LineTraceSingleByChannel(Hit, Start, End, ECC_Visibility, Params);
	ICastleSkyIslandInteractable* Target = Cast<ICastleSkyIslandInteractable>(Hit.GetComponent());
	if (!Target) { Target = Cast<ICastleSkyIslandInteractable>(Hit.GetActor()); }
	if (!Target)
	{
		// 活动岛校验成功时已清空原因，只在经典准星交互未命中时填入引导提示。
		if (bShowMissPrompt) { OutReason = INVTEXT("请将中心准星对准可交互的空岛物件。"); }
		return false;
	}
	const FCastleSkyIslandInteractContext Context{ActiveSkyIsland.Get(), Controller.Get(), Hit};
	const bool bInteracted = Target->CanInteract(Context, OutReason) && Target->ExecuteInteract(Context, OutReason);
	if (bInteracted) { UCastleAudioSubsystem::PlaySFX(GetWorld(), ECastleSFXEvent::Interact); }
	return bInteracted;
}

bool UCastleDirectorSubsystem::RequestIslandRoomShop(ACastleSkyIslandBase* Island, FText& OutReason)
{
	if (!ValidateIslandAction(Island, OutReason)) { return false; }
	if (bIslandShopGranted)
	{
		OutReason = INVTEXT("这座空岛的免费商店批次已领取。");
		UE_LOG(LogMoving_Castle, Error, TEXT("空岛 %s：%s"), *Island->GetPathName(), *OutReason.ToString());
		return false;
	}
	if (!Controller->GetShop()->TryOpenForReward(Controller->GetEconomy(), Board, OutReason)) { return false; }
	bIslandShopGranted = true;
	return true;
}

bool UCastleDirectorSubsystem::RequestIslandRoomReward(ACastleSkyIslandBase* Island,
	UCastlePendingRoomReward* Reward, FText& OutReason)
{
	return ValidateIslandAction(Island, OutReason) && OpenWildcardPicker(Reward, OutReason);
}

bool UCastleDirectorSubsystem::RequestIslandBadgeReward(ACastleSkyIslandBase* Island,
	const UCastleBadgeDataAsset& Badge, FText& OutReason)
{
	if (!ValidateIslandAction(Island, OutReason)) { return false; }
	auto* Badges = UCastleBadgeSubsystem::GetForWorld(GetWorld());
	if (!Badges)
	{
		OutReason = INVTEXT("当前 GameInstance 缺少徽章子系统。");
		UE_LOG(LogMoving_Castle, Error, TEXT("%s"), *OutReason.ToString());
		return false;
	}
	bool bNeedsReplacement = false;
	// 由与调试发放相同的资产入口校验。本局 HUD 监听库存并接管第七枚的替换输入。
	return UCastleItemGrantLibrary::TryGrantBadge(&Badge, Badges, bNeedsReplacement, OutReason);
}

#if !UE_BUILD_SHIPPING
bool UCastleDirectorSubsystem::TryEnterSkyIslandByTypeForDebug(const ECastleSkyIslandType Type, FText& OutReason)
{
	if (!IsValid(Config))
	{
		const FString ConfigPath = GetDefault<UCastleDirectorSettings>()->DirectorConfig.ToString();
		OutReason = FText::FromString(FString::Printf(TEXT("正式导演配置 %s 未加载。"), *ConfigPath));
		UE_LOG(LogMoving_Castle, Error, TEXT("CastleEnterSkyIsland：%s"), *OutReason.ToString());
		return false;
	}
	// 调试入口无需场上有奖励节点，按本局种子和步数生成稳定的玩法种子。
	// 指定岛型的开发入口保留配置种子，便于复现商品和岛内布局。它不会参与正式节点或传送门抽样。
	const uint32 Seed = static_cast<uint32>(Config->RunSeed) ^ (static_cast<uint32>(GetNextStep()) * 0x9e3779b9u);
	return TryEnterConfiguredSkyIsland(*Config, Type, static_cast<int32>(Seed), nullptr, OutReason);
}

bool UCastleDirectorSubsystem::TryPreviewSkyIsland(const ACastleDirectorNodeActor& Node, ECastleSkyIslandType& OutType, FText& OutReason) const
{
	if (!IsValid(Config))
	{
		OutReason = INVTEXT("缺少导演配置，无法查询空岛节点。");
		UE_LOG(LogMoving_Castle, Error, TEXT("%s：%s"), *GetPathName(), *OutReason.ToString());
		return false;
	}
	int32 Seed;
	return TryResolveSkyIslandNode(Node, *Config, OutType, Seed, OutReason);
}

bool UCastleDirectorSubsystem::TryEnterSkyIslandFixture(FText& OutReason)
{
	ACastleDirectorNodeActor* Selected = nullptr;
	for (ACastleDirectorNodeActor* Node : Nodes)
	{
		if (Node->GetKind() == ECastleDirectorNodeKind::RewardIsland || Node->GetKind() == ECastleDirectorNodeKind::RestIsland)
		{
			Selected = Node;
			break;
		}
	}
	if (!Selected)
	{
		OutReason = INVTEXT("本步没有空岛节点。先进行战斗，直到节点标签显示空岛或休息。");
		UE_LOG(LogMoving_Castle, Display, TEXT("%s"), *OutReason.ToString());
		return false;
	}
	TStrongObjectPtr<UCastleDirectorConfigDataAsset> FixtureConfig(DuplicateObject(Config.Get(), GetTransientPackage()));
	for (const auto Type : {ECastleSkyIslandType::Shop, ECastleSkyIslandType::NPC, ECastleSkyIslandType::Gamble, ECastleSkyIslandType::Rest})
	{
		FixtureConfig->SkyIslandClasses.Add(Type, ACastleSkyIslandTestFixture::StaticClass());
	}
	return TryEnterSkyIsland(*Selected, *FixtureConfig, OutReason);
}
#endif

void UCastleDirectorSubsystem::HandleBattleCleared(const ECastleBattleKind Kind, const int32 Stage)
{
	// 清场前当前关号保持稳定，只接受该关的战斗结果。
	if (!bRunning || Phase != ECastleDirectorPhase::Battle || Stage != GetNextStep() || !IsValid(Config) || Config->EliteEveryNSteps < 2
		|| Kind != CastleCombat::GetBattleKindForStage(Stage, Config->EliteEveryNSteps))
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("导演拒绝非法或重复清场通知：配置 %s，阶段 %d，收到类型 %d/关号 %d，当前关号 %d。"),
			*GetPathNameSafe(Config), static_cast<int32>(Phase), static_cast<int32>(Kind), Stage, GetNextStep());
		return;
	}
	FText Failure;
	if (Kind == ECastleBattleKind::Elite)
	{
		// 精英的关号在三项奖励均可提交后才推进。金币预检失败时仍保持原战斗阶段。
		if (!TryCommitRewards(true, true, true, Failure, Stage)) { return; }
		UCastleAudioSubsystem::PlaySFX(GetWorld(), ECastleSFXEvent::Victory);
		return;
	}
	if (!RecallBattleNPCs(Failure)) { EnterGameOver(FText::FromString(TEXT("战斗系统出错：") + Failure.ToString())); return; }
	// 战斗结束时立即恢复 1x 倍速与未暂停状态，避免奖励和编辑阶段沿用战斗倍速。
	ResetBattleControls(true);
	ClearedSteps = Stage;
	bSelfOrbitingRoundPending = true;
	// 普通清场的道具事件属于本次胜利，结算一次后才进入三选一。
	OnBattleClearedForItems.Broadcast(Kind, Stage);
	// 打开面板时已能读取本阶段提示和复制资格，首帧也显示完整的三项状态。
	ShowMessage(INVTEXT("通关奖励：请选择一项"), false);
	SetPhase(ECastleDirectorPhase::Reward);
	UCastleAudioSubsystem::PlaySFX(GetWorld(), ECastleSFXEvent::Victory);
	UE_LOG(LogMoving_Castle, Display, TEXT("导演清场：已通过 %d 关，进入三选一，建造面保持隐藏。"), ClearedSteps);
}

void UCastleDirectorSubsystem::HandleBattleFailed(const ECastleBattleKind Kind, const int32 BattleNumber, const FText& Reason)
{
	UE_LOG(LogMoving_Castle, Error, TEXT("导演收到战斗失败：配置 %s，类型 %d，战斗编号 %d，%s"),
		*GetPathNameSafe(Config), static_cast<int32>(Kind), BattleNumber, *Reason.ToString());
	EnterGameOver(FText::FromString(TEXT("战斗系统出错：") + Reason.ToString()));
}

bool UCastleDirectorSubsystem::CollectCopyRewardBuildings(TArray<ACastleBuildingBase*>& OutBuildings, FText& OutReason) const
{
	OutBuildings.Reset();
	OutReason = FText::GetEmpty();
	if (!IsValid(Board))
	{
		OutReason = FText::Format(INVTEXT("棋盘 {0} 无效，无法收集可复制的功能建筑。"),
			FText::FromString(GetPathNameSafe(Board)));
		return false;
	}
	// 棋盘返回已登记且去重的 Actor。多格建筑只投一份权重，施工中和普通房按奖励资格排除。
	for (ACastleBuildingBase* Building : Board->GetPlacedBuildings())
	{
		if (!IsValid(Building))
		{
			OutReason = FText::Format(INVTEXT("棋盘 {0} 登记的建筑 {1} 已失效。"),
				FText::FromString(Board->GetPathName()), FText::FromString(GetPathNameSafe(Building)));
			return false;
		}
		if (Building->CanReceiveBuildingTrigger() && Building->GetBuildingType() != ECastleBuildingType::NormalRoom)
		{
			if (Building->GetOccupiedCoordinates().IsEmpty())
			{
				OutReason = FText::Format(INVTEXT("功能建筑 {0} 已登记但没有占格。"), FText::FromString(Building->GetPathName()));
				return false;
			}
			OutBuildings.Add(Building);
		}
	}
	return true;
}

bool UCastleDirectorSubsystem::CanChooseCopyFunctionalBuildingReward(FText& OutReason) const
{
	TArray<ACastleBuildingBase*> Buildings;
	if (!CollectCopyRewardBuildings(Buildings, OutReason))
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("导演配置 %s 无法查询复制奖励：%s"),
			*GetPathNameSafe(Config), *OutReason.ToString());
		return false;
	}
	if (!Buildings.IsEmpty()) { return true; }
	OutReason = INVTEXT("当前没有可复制的功能建筑");
	return false;
}

bool UCastleDirectorSubsystem::PrepareCopyRewardCards(TArray<ACastleBuildingBase*>& Buildings, const int32 RewardStage,
	TArray<FCastleBuildingDescriptor>& OutCards, FText& OutReason) const
{
	// 按棋盘锚点固定抽样顺序，避免 TSet 的遍历顺序影响同一局同一关的重试结果。
	Buildings.Sort([](const ACastleBuildingBase& Left, const ACastleBuildingBase& Right)
	{
		const FIntVector A = Left.GetOccupiedCoordinates()[0];
		const FIntVector B = Right.GetOccupiedCoordinates()[0];
		if (A.X != B.X) { return A.X < B.X; }
		if (A.Y != B.Y) { return A.Y < B.Y; }
		return A.Z < B.Z;
	});
	// 复制与自环绕各自派生随机流，发放其中之一不会挪动另一项的抽取位置。
	const uint32 Seed = static_cast<uint32>(ActiveRunSeed) ^ (static_cast<uint32>(RewardStage) * 0xc2b2ae35u);
	FRandomStream Random(static_cast<int32>(Seed));
	const int32 Count = GetCopyRewardCardCount();
	OutCards.Reserve(Count);
	for (int32 CardIndex = 0; CardIndex < Count; ++CardIndex)
	{
		const ACastleBuildingBase* Source = Buildings[Random.RandRange(0, Buildings.Num() - 1)];
		const UCastleBuildingDefinition* Definition = Source->GetBuildingDefinition();
		FCastleBuildingDescriptor Card;
		// 用原资产重新创建一级描述，保留色号。CreateDescriptor 校验牌面，新描述的特质及轮数均为空。
		if (!IsValid(Definition) || Definition->BuildingType != Source->GetBuildingType()
			|| !Definition->CreateDescriptor(1, Source->GetBuildingColor(), Source->GetBuildingNumber(), Card, OutReason))
		{
			OutReason = FText::Format(INVTEXT("无法复制建筑 {0}（定义 {1}）：{2}"),
				FText::FromString(Source->GetPathName()), FText::FromString(GetPathNameSafe(Definition)),
				OutReason.IsEmpty() ? INVTEXT("建筑定义缺失或类别不一致。") : OutReason);
			return false;
		}
		OutCards.Add(MoveTemp(Card));
	}
	return true;
}

bool UCastleDirectorSubsystem::TryChooseReward(const ECastleDirectorReward Reward, FText& OutReason)
{
	if (Phase != ECastleDirectorPhase::Reward
		|| (Reward != ECastleDirectorReward::Gold && Reward != ECastleDirectorReward::Healing && Reward != ECastleDirectorReward::CopyFunctionalBuilding))
	{
		OutReason = INVTEXT("当前阶段或奖励类型无效。");
		UE_LOG(LogMoving_Castle, Error, TEXT("导演 %s 无法领取奖励：%s"), *GetPathName(), *OutReason.ToString());
		return false;
	}
	return TryCommitRewards(Reward == ECastleDirectorReward::Gold, Reward == ECastleDirectorReward::Healing,
		Reward == ECastleDirectorReward::CopyFunctionalBuilding, OutReason);
}

bool UCastleDirectorSubsystem::TryCommitRewards(const bool bGold, const bool bHealing, const bool bCopy, FText& OutReason,
	const int32 EliteClearedStage)
{
	OutReason = FText::GetEmpty();
	const auto Reject = [this, &OutReason](const FText& Reason)
	{
		OutReason = Reason;
		ShowMessage(Reason, true);
		UE_LOG(LogMoving_Castle, Error, TEXT("导演奖励失败，配置 %s：%s"), *GetPathNameSafe(Config), *Reason.ToString());
		return false;
	};
	if (!bRunning || bApplyingReward || !IsValid(Config) || !IsValid(Board) || !IsValid(Controller)
		|| !IsValid(Tower) || !Tower->IsAlive() || !UpgradeRewards.IsEmpty() || !Config->TowerLevels.IsValidIndex(Level - 1))
	{
		return Reject(INVTEXT("奖励提交缺少有效配置、棋盘、控制器或存活主塔，或上一次升级领奖尚未结束。"));
	}
	TGuardValue<bool> Guard(bApplyingReward, true);
	UCastleEconomyComponent* Economy = Controller->GetEconomy();
	if (!IsValid(Economy) || Config->RewardGold < 1)
	{
		return Reject(FText::Format(INVTEXT("金币账户 {0} 无效，或基础奖励 RewardGold（{1}）不是正数。"),
			FText::FromString(GetPathNameSafe(Economy)), Config->RewardGold));
	}
	// 先验证含徽章的实际收入，之后才准备牌面、节点和自环绕结算。
	if (bGold && !Economy->CanAddGameplayGold(Config->RewardGold, OutReason)) { return Reject(OutReason); }
	if (!Config->ValidateTowerLevels(OutReason)) { return Reject(OutReason); }
	if (bHealing && (!FMath::IsFinite(Tower->MaxHealth) || Tower->MaxHealth <= 0.0f
		|| !FMath::IsFinite(Tower->CurrentHealth) || Tower->CurrentHealth > Tower->MaxHealth || !FMath::IsFinite(Config->HealFraction)
		|| Config->HealFraction <= 0.0f || Config->HealFraction > 1.0f))
	{
		return Reject(INVTEXT("主塔生命或回血比例无效。"));
	}
	const bool bEliteClear = EliteClearedStage != INDEX_NONE;
	const int32 RewardStage = bEliteClear ? EliteClearedStage : ClearedSteps;
	TArray<FCastleBuildingDescriptor> CopyCards;
	if (bCopy)
	{
		TArray<ACastleBuildingBase*> Buildings;
		if (!CollectCopyRewardBuildings(Buildings, OutReason)) { return Reject(OutReason); }
		if (Buildings.IsEmpty())
		{
			// 普通战仍可改选另外两项。精英的零目标情况在成功提交金币、回血后单独说明。
			if (!bEliteClear)
			{
				OutReason = INVTEXT("当前没有可复制的功能建筑");
				ShowMessage(OutReason, true);
				UE_LOG(LogMoving_Castle, Warning, TEXT("导演配置 %s 第 %d 关：%s。"),
					*Config->GetPathName(), RewardStage, *OutReason.ToString());
				return false;
			}
		}
		else if (!PrepareCopyRewardCards(Buildings, RewardStage, CopyCards, OutReason)) { return Reject(OutReason); }
	}
	TArray<TObjectPtr<ACastleDirectorNodeActor>> Candidates;
	if (!PrepareNodes(RewardStage + 1, Candidates, OutReason)) { return Reject(OutReason); }
	const auto RejectWithNodes = [&](const FText& Reason)
	{
		for (ACastleDirectorNodeActor* Candidate : Candidates) { Candidate->Destroy(); }
		return Reject(Reason);
	};
	UCastleBackpackComponent* Backpack = Board->PrototypeBackpack;
	UCastleBackpackComponent::FPreparedSelfOrbitingRound OrbitingRound;
	if (bSelfOrbitingRoundPending || bEliteClear)
	{
		if (!IsValid(Backpack)) { return RejectWithNodes(INVTEXT("棋盘缺少有效背包，无法结算自环绕炮塔。")); }
		// 使用本局种子与已清场关号复现牌面；在奖励成功提交前重试不会改变本轮抽取。
		const uint32 Seed = static_cast<uint32>(ActiveRunSeed) ^ (static_cast<uint32>(RewardStage) * 0x27d4eb2du);
		FRandomStream Random(static_cast<int32>(Seed));
		if (!Backpack->TryPrepareSelfOrbitingRound(Board->BuildingDefinitions, Random, OrbitingRound, OutReason))
		{
			return RejectWithNodes(FText::Format(INVTEXT("背包 {0} 自环绕炮塔结算失败：{1}"),
				FText::FromString(Backpack->GetPathName()), OutReason));
		}
	}
	// 自环绕先结算本轮已有主栏，复制卡排在其奖励后面，并且不参与本轮自环绕抽取。
	const bool bHasOrbiting = !OrbitingRound.Rewards.IsEmpty();
	TArray<FCastleBuildingDescriptor> CardsToGrant = MoveTemp(OrbitingRound.Rewards);
	CardsToGrant.Append(CopyCards);
	if (!CopyCards.IsEmpty())
	{
		if (!IsValid(Backpack))
		{
			return RejectWithNodes(FText::Format(INVTEXT("棋盘 {0} 缺少有效背包，无法发放复制奖励。"),
				FText::FromString(Board->GetPathName())));
		}
		if (!Backpack->CanApplyItemBatch(CardsToGrant, bHasOrbiting ? &OrbitingRound.MainBarAfter : nullptr, false, OutReason))
		{
			return RejectWithNodes(OutReason);
		}
	}
	if (bEliteClear && !RecallBattleNPCs(OutReason)) { return RejectWithNodes(OutReason); }
	const bool bSurfaceWasHidden = Board->IsPlacementSurfacePresentationHidden();
	if (!Board->SetPlacementSurfacePresentationHidden(false, OutReason)) { return RejectWithNodes(OutReason); }
	const auto RejectAfterShowingSurface = [&](FText Reason)
	{
		FText RestoreReason;
		if (!Board->SetPlacementSurfacePresentationHidden(bSurfaceWasHidden, RestoreReason))
		{
			Reason = FText::Format(INVTEXT("{0} 建造面恢复失败。{1}"), Reason, RestoreReason);
		}
		return RejectWithNodes(Reason);
	};
	int32 GrantedGold = 0;
	const auto CommitGoldAndUnlock = [&]()
	{
		// 余额核对与精英标签登记之间没有对外回调，避免预检后已有收入抢占余额。
		if (bGold && !Economy->CanAddGameplayGold(Config->RewardGold, OutReason)) { return false; }
		if (bEliteClear)
		{
			const int32 EliteIndex = RewardStage / Config->EliteEveryNSteps;
			const FName UnlockTag = EliteIndex == 1 ? FName(TEXT("Unlock.MiasmaWelp")) :
				EliteIndex == 2 ? FName(TEXT("Unlock.LavaGoliath")) : NAME_None;
			if (!UnlockTag.IsNone() && !Combat->UnlockEnemyTag(UnlockTag))
			{
				OutReason = FText::Format(INVTEXT("无法解锁精英敌人标签 {0}。"), FText::FromName(UnlockTag));
				return false;
			}
		}
		return !bGold || Economy->TryAddGameplayGold(Config->RewardGold, OutReason, &GrantedGold);
	};
	if (!CopyCards.IsEmpty())
	{
		// 溢出入包入口会同步发出背包事件。奖励事务暂存监听者，避免在金币预检和入账之间运行外部逻辑。
		// 若随后拒绝提交，恢复原主栏和临时栏长度，外部从未看到暂存中的卡牌。
		TArray<FCastleBuildingDescriptor> MainBarBefore = Backpack->GetItems();
		const int32 TempCountBefore = Backpack->GetTempItemCount();
		if (bHasOrbiting) { Backpack->Items = MoveTemp(OrbitingRound.MainBarAfter); }
		bool bStagedCards;
		{
			TGuardValue<FCastleBackpackChanged> DeferBackpackChanged(Backpack->OnBackpackChanged, FCastleBackpackChanged{});
			bStagedCards = Backpack->TryAddItemsAllowOverflow(CardsToGrant, OutReason);
		}
		if (!bStagedCards || !CommitGoldAndUnlock())
		{
			Backpack->Items = MoveTemp(MainBarBefore);
			Backpack->TempItems.SetNum(TempCountBefore);
			return RejectAfterShowingSurface(OutReason);
		}
	}
	else
	{
		if (!CommitGoldAndUnlock()) { return RejectAfterShowingSurface(OutReason); }
		if (bHasOrbiting) { Backpack->ApplyValidatedItemBatch(CardsToGrant, &OrbitingRound.MainBarAfter, false); }
	}
	if (bEliteClear)
	{
		ResetBattleControls(true);
		ClearedSteps = RewardStage;
		// 先提交战斗奖励，再让清场道具监听者发放各自的收益。
		OnBattleClearedForItems.Broadcast(ECastleBattleKind::Elite, RewardStage);
	}
	bSelfOrbitingRoundPending = false;
	if (bHasOrbiting)
	{
		UE_LOG(LogMoving_Castle, Display, TEXT("背包 %s 在第 %d 关返编辑时获得 %d 张自环绕炮塔奖励。"),
			*Backpack->GetPathName(), ClearedSteps, CardsToGrant.Num() - CopyCards.Num());
	}
	if (bHealing) { Tower->ApplyHealing(Tower->MaxHealth * Config->HealFraction); }
	Nodes = MoveTemp(Candidates);
	// 三选一合模态时提示关闭，两类通关奖励只在事务成功后提示发放。
	if (Phase == ECastleDirectorPhase::Reward) { UCastleAudioSubsystem::PlaySFX(GetWorld(), ECastleSFXEvent::ClosePanel); }
	UCastleAudioSubsystem::PlaySFX(GetWorld(), ECastleSFXEvent::Reward);
	SetPhase(ECastleDirectorPhase::Editing);
	if (!CardsToGrant.IsEmpty()) { Backpack->OnBackpackChanged.Broadcast(); }
	for (ACastleDirectorNodeActor* Candidate : Nodes) { Candidate->ActivateNode(); }
	StatusMessage = INVTEXT("飞向节点进入下一关");
	if (!CopyCards.IsEmpty())
	{
		TArray<FString> CardNames;
		CardNames.Reserve(CopyCards.Num());
		for (const FCastleBuildingDescriptor& Card : CopyCards)
		{
			const FText& Name = Card.Definition->DisplayName;
			const FString Color = UEnum::GetDisplayValueAsText(Card.Color).ToString();
			CardNames.Add(FString::Printf(TEXT("%s（%s %d 号）"), *Name.ToString(), *Color, Card.Number));
			UE_LOG(LogMoving_Castle, Display, TEXT("导演第 %d 关复制奖励入包：%s（%s %d 号，资产 %s）。"),
				RewardStage, *Name.ToString(), *Color, Card.Number, *Card.Definition->GetPathName());
		}
		const FText Cards = FText::FromString(FString::Join(CardNames, TEXT("、")));
		const FText GrantedMessage = bEliteClear
			? FText::Format(INVTEXT("精英通关奖励：金币 +{0}、主塔回血，复制获得 {1}"), GrantedGold, Cards)
			: FText::Format(INVTEXT("复制获得 {0}"), Cards);
		ShowMessage(GrantedMessage, false);
	}
	else if (bEliteClear && bCopy)
	{
		const FText NoCopy = INVTEXT("场上无功能建筑可复制，仅发放金币与回血");
		ShowMessage(NoCopy, false);
		UE_LOG(LogMoving_Castle, Warning, TEXT("导演配置 %s 第 %d 关精英奖励：%s。"),
			*Config->GetPathName(), RewardStage, *NoCopy.ToString());
	}
	UE_LOG(LogMoving_Castle, Display, TEXT("第 %d 关奖励已提交：实发金币 %d，主塔 %.2f/%.2f。"),
		RewardStage, GrantedGold, Tower->CurrentHealth, Tower->MaxHealth);
	return true;
}

int32 UCastleDirectorSubsystem::GetOwnedRoomCount() const
{
	int32 Cells = INDEX_NONE;
	FText Reason;
	UCastleShopComponent::TryCountOwnedRoomCells(Board, Cells, Reason);
	return Cells;
}

int32 UCastleDirectorSubsystem::GetCurrentRoomLimit() const
{
	if (!IsValid(Config) || !Config->TowerLevels.IsValidIndex(Level - 1) || Config->TowerLevels[Level - 1].RoomLimit < 1)
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("导演配置 %s 缺少 Lv%d 的有效房间上限。"), *GetPathNameSafe(Config), Level);
		return INDEX_NONE;
	}
	return Config->TowerLevels[Level - 1].RoomLimit;
}

bool UCastleDirectorSubsystem::TryCheckTowerUpgrade(FText& OutReason)
{
	OutReason = FText::GetEmpty();
	// 只在无模态的编辑期尝试。离开这个状态后，可以在下一轮编辑期间重新尝试同一占格数。
	if (!bRunning || Phase != ECastleDirectorPhase::Editing || bApplyingReward || !UpgradeRewards.IsEmpty() || WildcardPicker
		|| (IsValid(Controller) && (Controller->IsModalInputActive() || Controller->GetBuildingDemolishMenu())))
	{
		FailedTowerUpgradeRoomCount.Reset();
		return true;
	}
	int32 OwnedRooms = INDEX_NONE;
	const bool bCountedRooms = UCastleShopComponent::TryCountOwnedRoomCells(Board, OwnedRooms, OutReason);
	// 相同占格和阶段下重用已报告的失败；房间数变化后允许下一次尝试。
	if (FailedTowerUpgradeRoomCount.IsSet() && FailedTowerUpgradeRoomCount.GetValue() == OwnedRooms)
	{
		OutReason = TowerUpgradeFailure;
		return false;
	}
	FailedTowerUpgradeRoomCount.Reset();
	const auto Reject = [this, &OutReason, OwnedRooms](const FText& Reason)
	{
		TowerUpgradeFailure = Reason;
		OutReason = Reason;
		FailedTowerUpgradeRoomCount = OwnedRooms;
		ShowMessage(Reason, true);
		UE_LOG(LogMoving_Castle, Error, TEXT("主塔升级失败，配置 %s，等级 %d，房间 %d 格：%s"),
			*GetPathNameSafe(Config), Level, OwnedRooms, *Reason.ToString());
		return false;
	};
	if (!bCountedRooms) { return Reject(OutReason); }
	const int32 RoomLimit = GetCurrentRoomLimit();
	if (RoomLimit == INDEX_NONE || Config->TowerLevels.Num() != 4)
	{
		return Reject(INVTEXT("缺少有效的四级成长表或本级房间上限。"));
	}
	if (Level == Config->TowerLevels.Num() || OwnedRooms < RoomLimit) { return true; }
	if (!Config->ValidateTowerLevels(OutReason)) { return Reject(OutReason); }
	if (!IsValid(Controller) || !IsValid(Controller->GetShop()) || !IsValid(Tower) || !Tower->IsAlive()
		|| (!bAutomation && !IsValid(TowerUpgradeWidget)))
	{
		return Reject(FText::Format(INVTEXT("控制器、商店、存活主塔或升级面板 {0} 无效。"),
			FText::FromString(GetPathNameSafe(Config->TowerUpgradeRewardWidgetClass.Get()))));
	}
	TGuardValue<bool> Guard(bApplyingReward, true);
	const int32 PreviousLevel = Level;
	int32 NewLevel = Level + 1;
	while (NewLevel < Config->TowerLevels.Num() && OwnedRooms >= Config->TowerLevels[NewLevel - 1].RoomLimit)
	{
		++NewLevel;
	}
	const FCastleTowerLevelConfig Target = Config->TowerLevels[NewLevel - 1];
	TArray<FCastleTowerUpgradeRewardEntry> PendingRows;
	TArray<TStrongObjectPtr<UCastlePendingRoomReward>> PendingRooms;
	// 跨级时逐级累积奖励，所有万能卡均使用最终等级的商品数字范围。
	for (int32 Tier = PreviousLevel + 1; Tier <= NewLevel; ++Tier)
	{
		const FCastleTowerLevelConfig& Row = Config->TowerLevels[Tier - 1];
		if (Row.PathPointReward > 0)
		{
			PendingRows.Add({ECastleTowerUpgradeReward::PathPoint, Row.PathPointReward});
			PendingRooms.Emplace(nullptr);
		}
		if (Row.NPCReward > 0)
		{
			PendingRows.Add({ECastleTowerUpgradeReward::NPC, Row.NPCReward});
			PendingRooms.Emplace(nullptr);
		}
		for (int32 Card = 0; Card < Row.CustomRoomReward; ++Card)
		{
			FCastleWildcardRoomSpec Spec;
			Spec.DefaultMaxNumber = Target.MaxShopNumber;
			UCastlePendingRoomReward* Pending = nullptr;
			if (!UCastleItemGrantLibrary::TryCreateWildcardReward(INVTEXT("完全自定义房间"), Spec,
				Board->PrototypeBackpack, Board->BuildingDefinitions, Pending, OutReason))
			{
				return Reject(OutReason);
			}
			PendingRows.Add({ECastleTowerUpgradeReward::CustomRoom, 1});
			PendingRooms.Emplace(Pending);
		}
	}
	if (!Tower->PrepareTowerBalloonTier(Target.BalloonCount, Target.BaseMaxHealth, true, OutReason)
		|| !Board->ExpandMainTowerLayers(Target.UnlockedLayers, OutReason, Target.MaxShopNumber))
	{
		Tower->DiscardPreparedBalloonTier();
		return Reject(OutReason);
	}

	// 扩层成功后只执行已验证的提交操作。生命事件的观察者能同时看到新等级、上限和待领列表。
	Level = NewLevel;
	Controller->GetShop()->CommitValidatedTowerGrowth(Target.RoomLimit, Target.MaxShopNumber);
	UpgradeRewards = MoveTemp(PendingRows);
	for (const auto& Pending : PendingRooms) { UpgradeRoomRewards.Add(Pending.Get()); }
	Tower->CommitPreparedBalloonTier(Target.BalloonCount, Target.BaseMaxHealth, true);
	if (TowerUpgradeWidget) { TowerUpgradeWidget->RefreshRewards(UpgradeRewards); }
	UpdatePresentation();
	UE_LOG(LogMoving_Castle, Display, TEXT("主塔升级：Lv%d → Lv%d，已拥有 %d 格，新房间上限 %d。"),
		PreviousLevel, Level, OwnedRooms, Target.RoomLimit);
	return true;
}

bool UCastleDirectorSubsystem::AddRunNPCCount(const int32 Delta, FText& OutReason)
{
	OutReason = FText::GetEmpty();
	if (!bRunning || Delta <= 0 || Delta > MAX_int32 - RunNPCCount)
	{
		OutReason = INVTEXT("NPC 待命池需要有效单局与正数增量，且不能溢出。");
		UE_LOG(LogMoving_Castle, Error, TEXT("导演 %s 拒绝增加 %d 名 NPC：%s"), *GetPathName(), Delta, *OutReason.ToString());
		return false;
	}
	if (Phase == ECastleDirectorPhase::Battle && !GetWorld()->GetSubsystem<UCastleTowerDispatchSubsystem>()->AddReserveNPCs(Delta))
	{
		OutReason = INVTEXT("当前出兵会话拒绝增加 NPC。");
		return false;
	}
	RunNPCCount += Delta;
	UE_LOG(LogMoving_Castle, Display, TEXT("单局待命池增加 %d 名普通 NPC，共 %d 名。"), Delta, RunNPCCount);
	return true;
}

void UCastleDirectorSubsystem::ClaimTowerUpgradeReward(const int32 Index)
{
	if (!UpgradeRewards.IsValidIndex(Index) || WildcardPicker || Phase != ECastleDirectorPhase::Editing) { return; }
	const FCastleTowerUpgradeRewardEntry Entry = UpgradeRewards[Index];
	FText Reason;
	switch (Entry.Kind)
	{
	case ECastleTowerUpgradeReward::PathPoint:
		if (!PatrolRoute || !PatrolRoute->AddMaxPlayerWaypoints(Entry.Count))
		{
			ShowMessage(INVTEXT("路径点奖励无法提交，请检查路线入口及路径点上限。"), true);
			return;
		}
		break;
	case ECastleTowerUpgradeReward::NPC:
		if (!AddRunNPCCount(Entry.Count, Reason)) { ShowMessage(Reason, true); return; }
		break;
	case ECastleTowerUpgradeReward::CustomRoom:
		ActiveUpgradeRewardIndex = Index;
		if (!OpenWildcardPicker(UpgradeRoomRewards[Index], Reason))
		{
			ActiveUpgradeRewardIndex = INDEX_NONE;
			ShowMessage(Reason, true);
		}
		return;
	}
	UpgradeRewards.RemoveAt(Index);
	UpgradeRoomRewards.RemoveAt(Index);
	if (TowerUpgradeWidget) { TowerUpgradeWidget->RefreshRewards(UpgradeRewards); }
	UpdatePresentation();
}

bool UCastleDirectorSubsystem::OpenWildcardPicker(UCastlePendingRoomReward* Reward, FText& OutReason)
{
	if (WildcardPicker || !IsValid(Reward) || !Config->WildcardRoomPickerClass)
	{
		OutReason = INVTEXT("已有万能卡弹窗，或万能卡奖励及其 WBP 无效。");
		UE_LOG(LogMoving_Castle, Error, TEXT("导演 %s 无法显示万能卡：%s"), *GetPathName(), *OutReason.ToString());
		return false;
	}
	auto* Picker = CreateWidget<UCastleWildcardRoomPickerWidget>(Controller, Config->WildcardRoomPickerClass);
	if (!Picker || !Picker->BindReward(Reward, OutReason) || !Picker->BeginBoundReward(OutReason)) { return false; }
	Picker->OnPickerClosed.AddUniqueDynamic(this, &UCastleDirectorSubsystem::HandleWildcardClosed);
	WildcardPicker = Picker;
	Picker->AddToViewport(57);
	UpdatePresentation();
	return true;
}

void UCastleDirectorSubsystem::HandleWildcardClosed(const bool bClaimed)
{
	// 用户取消只关属性弹窗。确认后才删掉升级列表里的实际条目。
	if (WildcardPicker)
	{
		WildcardPicker->OnPickerClosed.RemoveDynamic(this, &UCastleDirectorSubsystem::HandleWildcardClosed);
		WildcardPicker->RemoveFromParent();
		WildcardPicker = nullptr;
	}
	if (bClaimed && UpgradeRewards.IsValidIndex(ActiveUpgradeRewardIndex))
	{
		UpgradeRewards.RemoveAt(ActiveUpgradeRewardIndex);
		UpgradeRoomRewards.RemoveAt(ActiveUpgradeRewardIndex);
		if (TowerUpgradeWidget) { TowerUpgradeWidget->RefreshRewards(UpgradeRewards); }
	}
	ActiveUpgradeRewardIndex = INDEX_NONE;
	UpdatePresentation();
}

void UCastleDirectorSubsystem::DiscardTowerUpgradeRewards()
{
	if (WildcardPicker || UpgradeRewards.IsEmpty()) { return; }
	UCastleAudioSubsystem::PlaySFX(GetWorld(), ECastleSFXEvent::ClosePanel);
	UE_LOG(LogMoving_Castle, Display, TEXT("主塔升级面板关闭，丢弃 %d 个未领取项。"), UpgradeRewards.Num());
	UpgradeRewards.Reset();
	UpgradeRoomRewards.Reset();
	if (TowerUpgradeWidget) { TowerUpgradeWidget->RefreshRewards(UpgradeRewards); }
	UpdatePresentation();
}

void UCastleDirectorSubsystem::SetPhase(const ECastleDirectorPhase NewPhase)
{
	// 观察者只在界面和输入已与新阶段同步后收到事件，不驱动第二套流程状态。
	const bool bEnteredEditing = Phase != NewPhase && NewPhase == ECastleDirectorPhase::Editing;
	if (NewPhase == ECastleDirectorPhase::Battle && Phase != NewPhase)
	{
		// 各场战斗独立触发，上一场伤害不会进入本场的射速计算。
		bFirstTowerDamageInBattle = false;
	}
	Phase = NewPhase;
	// 正式局沿同一条曲目复用编辑与领奖，空岛和战斗各切换独立音乐。
	switch (Phase)
	{
	case ECastleDirectorPhase::Editing:
	case ECastleDirectorPhase::Reward: UCastleAudioSubsystem::SetBGM(GetWorld(), ECastleBGMTrack::Build); break;
	case ECastleDirectorPhase::Battle: UCastleAudioSubsystem::SetBGM(GetWorld(), ECastleBGMTrack::Battle); break;
	case ECastleDirectorPhase::SkyIsland: UCastleAudioSubsystem::SetBGM(GetWorld(), ECastleBGMTrack::SkyIsland); break;
	case ECastleDirectorPhase::GameOver: UCastleAudioSubsystem::SetBGM(GetWorld(), ECastleBGMTrack::None); break;
	case ECastleDirectorPhase::Inactive: break;
	}
	UpdatePresentation();
	OnDirectorPhaseChanged.Broadcast(Phase);
	if (bEnteredEditing) { OnEditingPhaseEntered.Broadcast(); }
}

void UCastleDirectorSubsystem::HandleTowerHealthChanged(float PreviousHealth, float CurrentHealth, float Damage)
{
	if (Phase == ECastleDirectorPhase::Battle && Damage > 0.0f && !bFirstTowerDamageInBattle)
	{
		bFirstTowerDamageInBattle = true;
		UE_LOG(LogMoving_Castle, Display, TEXT("本场主塔首次受伤，攻击塔和召唤物可应用已持有的首次掉血徽章。"));
	}
	if (const UCastleBadgeSubsystem* Badges = UCastleBadgeSubsystem::GetForWorld(GetWorld()))
	{
		if (UCastleMassUnitSubsystem* Mass = GetWorld()->GetSubsystem<UCastleMassUnitSubsystem>())
		{
			Mass->SetGlobalEnemyAttackSpeedMultiplier(Badges->GetEnemyAttackSpeedMultiplier(CurrentHealth / Tower->MaxHealth));
		}
	}
	if (bRunning && CurrentHealth <= 0.0f) { EnterGameOver(FText::GetEmpty()); }
}

void UCastleDirectorSubsystem::HandleBadgesChanged()
{
	const UCastleBadgeSubsystem* Badges = UCastleBadgeSubsystem::GetForWorld(GetWorld());
	if (!IsValid(Tower) || !Badges || !Tower->SetMaxHealthMultiplier(Badges->GetMainTowerHealthMultiplier()))
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("导演无法同步主塔 %s 的徽章生命倍率。"), *GetPathNameSafe(Tower));
		return;
	}
	// 低血攻速徽章可独立改变，主塔生命上限相同也必须更新敌人倍率。
	HandleTowerHealthChanged(Tower->CurrentHealth, Tower->CurrentHealth, 0.0f);
}

int32 UCastleDirectorSubsystem::GetCurrentMaxShopNumber() const
{
	return Controller->GetShop()->GetMaxOfferNumber();
}

void UCastleDirectorSubsystem::EnterGameOver(const FText& Failure)
{
	if (Phase == ECastleDirectorPhase::GameOver) { return; }
	if (MenuRecorder) { MenuRecorder->Stop(); }
	// 恢复 1x 全局时间缩放并清掉战斗暂停标志；游戏结束界面自身随后负责保持世界暂停。
	ResetBattleControls(false);
	GameOverFailure = Failure;
	if (Phase == ECastleDirectorPhase::Battle)
	{
		FText RecallReason;
		if (!RecallBattleNPCs(RecallReason))
		{
			UE_LOG(LogMoving_Castle, Error, TEXT("游戏结束时无法回收 NPC：%s"), *RecallReason.ToString());
		}
	}
	PendingNode.Reset();
	if (ActiveSkyIsland) { ActiveSkyIsland->Destroy(); ActiveSkyIsland = nullptr; }
	bDepartureRequested = false;
	Controller->GetShop()->CloseShop();
	DestroyNodes();
	SetPhase(ECastleDirectorPhase::GameOver);
	if (IsValid(Tower) && !Tower->IsAlive()) { UCastleAudioSubsystem::PlaySFX(GetWorld(), ECastleSFXEvent::Defeat); }
	if (!bAutomation && !Controller->SetPause(true))
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("导演游戏结束：SetPause(true) 失败。"));
	}
	UE_LOG(LogMoving_Castle, Display, TEXT("游戏结束，通过 %d 关。"), ClearedSteps);
}

void UCastleDirectorSubsystem::RestartCurrentMap()
{
	// 游戏结束和战斗界面右下角重试按钮共用同一重开入口。
	if (!bRunning || (Phase != ECastleDirectorPhase::GameOver && Phase != ECastleDirectorPhase::Battle)) { return; }
	FText RecallReason;
	if (Phase == ECastleDirectorPhase::Battle && !RecallBattleNPCs(RecallReason))
	{
		ShowMessage(RecallReason, true);
		return;
	}
	// PIE 世界带实例前缀，重开时使用可从磁盘加载的正式地图包名。
	const FName Map(*UWorld::RemovePIEPrefix(GetWorld()->GetOutermost()->GetName()));
	auto* Loading = UCastleLoadingScreenSubsystem::Get(GetWorld());
	if (!Loading)
	{
		const FString Error = FString::Printf(TEXT("无法重开地图 %s，缺少加载子系统。"), *Map.ToString());
		UE_LOG(LogMoving_Castle, Error, TEXT("%s"), *Error);
		ShowMessage(FText::FromString(Error), true);
		return;
	}
	FString Error;
	Loading->TravelToMap(Map, Error, FSimpleDelegate::CreateUObject(this, &ThisClass::ResetBattleControls, true),
		FCastleLoadingFailure::CreateWeakLambda(this, [this](const FString& Detail)
		{
			ShowMessage(FText::FromString(Detail), true);
		}));
	if (!Error.IsEmpty())
	{
		ShowMessage(FText::FromString(Error), true);
	}
}

void UCastleDirectorSubsystem::PrepareForReturnToMainMenu()
{
	if (!bRunning)
	{
		return;
	}
	if (MenuRecorder)
	{
		MenuRecorder->Stop();
	}
	if (Phase == ECastleDirectorPhase::Battle)
	{
		FText RecallReason;
		if (!RecallBattleNPCs(RecallReason))
		{
			UE_LOG(LogMoving_Castle, Error, TEXT("返回主菜单前回收战斗 NPC 失败：%s"), *RecallReason.ToString());
		}
	}
	// 立即解除战斗暂停并恢复 1x 全局时间缩放，避免加载过渡或目标主菜单继承旧时间状态。
	ResetBattleControls(true);
}

bool UCastleDirectorSubsystem::ToggleBattlePause()
{
	return SetBattlePaused(!bBattlePaused);
}

bool UCastleDirectorSubsystem::SetBattlePaused(const bool bInPaused)
{
	if (!bRunning || Phase != ECastleDirectorPhase::Battle || !IsValid(Controller))
	{
		return false;
	}
	if (bBattlePaused == bInPaused)
	{
		return true;
	}
	if (!bAutomation && !Controller->SetPause(bInPaused))
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("导演战斗暂停切换失败：SetPause(%s) 返回 false。"), bInPaused ? TEXT("true") : TEXT("false"));
		return false;
	}
	bBattlePaused = bInPaused;
	OnBattleControlStateChanged.Broadcast();
	UE_LOG(LogMoving_Castle, Display, TEXT("导演战斗暂停状态切换为：%s。"), bBattlePaused ? TEXT("暂停") : TEXT("继续"));
	return true;
}

bool UCastleDirectorSubsystem::ToggleBattleSpeed()
{
	return SetBattleDoubleSpeed(!bBattleDoubleSpeed);
}

bool UCastleDirectorSubsystem::SetBattleDoubleSpeed(const bool bInDoubleSpeed)
{
	if (!bRunning || Phase != ECastleDirectorPhase::Battle || !GetWorld())
	{
		return false;
	}
	if (bBattleDoubleSpeed == bInDoubleSpeed)
	{
		return true;
	}
	bBattleDoubleSpeed = bInDoubleSpeed;
	UGameplayStatics::SetGlobalTimeDilation(GetWorld(), bBattleDoubleSpeed ? 2.0f : 1.0f);
	OnBattleControlStateChanged.Broadcast();
	UE_LOG(LogMoving_Castle, Display, TEXT("导演战斗倍速切换为：%s。"), bBattleDoubleSpeed ? TEXT("2x") : TEXT("1x"));
	return true;
}

void UCastleDirectorSubsystem::ResetBattleControls(const bool bClearWorldPause)
{
	const bool bChanged = bBattlePaused || bBattleDoubleSpeed;
	if (bClearWorldPause && bBattlePaused && !bAutomation && IsValid(Controller))
	{
		Controller->SetPause(false);
	}
	if (bBattleDoubleSpeed && GetWorld())
	{
		UGameplayStatics::SetGlobalTimeDilation(GetWorld(), 1.0f);
	}
	bBattlePaused = false;
	bBattleDoubleSpeed = false;
	if (bChanged)
	{
		OnBattleControlStateChanged.Broadcast();
	}
}

void UCastleDirectorSubsystem::ShowMessage(const FText& Message, const bool bError)
{
	StatusMessage = Message;
	// 录屏无屏显日志分支：屏蔽屏幕调试消息输出，保留 StatusMessage 供正式界面读取。
	// if (!bAutomation && GEngine) { GEngine->AddOnScreenDebugMessage(2026111704, 8.0f, bError ? FColor::Red : FColor::Yellow, Message.ToString()); }
}

bool UCastleDirectorSubsystem::EnsurePresentation(FText& OutReason)
{
	if (bAutomation) { return true; }
	HUDWidget = CreateWidget<UUserWidget>(Controller, Config->HUDWidgetClass);
	RewardWidget = CreateWidget<UUserWidget>(Controller, Config->RewardWidgetClass);
	GameOverWidget = CreateWidget<UUserWidget>(Controller, Config->GameOverWidgetClass);
	TowerUpgradeWidget = CreateWidget<UCastleTowerUpgradeRewardWidget>(Controller, Config->TowerUpgradeRewardWidgetClass);
	UCastleDirectorHUDWidget* DirectorHUD = Cast<UCastleDirectorHUDWidget>(HUDWidget);
	if (!DirectorHUD || !Cast<UCastleRewardChoiceWidget>(RewardWidget) || !Cast<UCastleGameOverWidget>(GameOverWidget)
		|| !TowerUpgradeWidget || !TowerUpgradeWidget->BindDirector(*this)
		|| !DirectorHUD->HasRequiredBindings()
		|| !Cast<UCastleRewardChoiceWidget>(RewardWidget)->HasRequiredBindings()
		|| !Cast<UCastleGameOverWidget>(GameOverWidget)->HasRequiredBindings())
	{
		OutReason = FText::FromString(FString::Printf(TEXT("界面创建或绑定失败：HUD=%s，Reward=%s，GameOver=%s；请检查父类、必需控件和图标贴图。"),
			*GetPathNameSafe(Config->HUDWidgetClass.Get()), *GetPathNameSafe(Config->RewardWidgetClass.Get()), *GetPathNameSafe(Config->GameOverWidgetClass.Get())));
		return false;
	}
	// 先用已注册主塔初始化生命栏，再让 WBP 进入视口；生命不依赖首帧 Slate Tick。
	if (!DirectorHUD->BindMainTowerHealth(Tower))
	{
		OutReason = FText::FromString(FString::Printf(TEXT("HUD %s 无法绑定主塔 %s。"),
			*GetPathNameSafe(Config->HUDWidgetClass.Get()), *GetPathNameSafe(Tower)));
		return false;
	}
	HUDWidget->AddToViewport(10);
	RewardWidget->AddToViewport(50);
	GameOverWidget->AddToViewport(60);
	TowerUpgradeWidget->AddToViewport(54);
	RewardWidget->SetVisibility(ESlateVisibility::Collapsed);
	GameOverWidget->SetVisibility(ESlateVisibility::Collapsed);
	TowerUpgradeWidget->SetVisibility(ESlateVisibility::Collapsed);
	return true;
}

void UCastleDirectorSubsystem::UpdatePresentation()
{
	if (bAutomation) { return; }
	const bool bUpgradeOpen = Phase == ECastleDirectorPhase::Editing && !UpgradeRewards.IsEmpty() && !WildcardPicker;
	const bool bRewardOpen = Phase == ECastleDirectorPhase::Reward || bUpgradeOpen || WildcardPicker;
	const bool bModalPhase = bRewardOpen || Phase == ECastleDirectorPhase::GameOver;
	// 正常游玩阶段根容器采用 SelfHitTestInvisible，空白区域不阻挡准星，鼠标可见时仍可点击 HUD 按钮；模态阶段禁止穿透到底层按钮。
	if (HUDWidget) { HUDWidget->SetVisibility(bModalPhase ? ESlateVisibility::HitTestInvisible : ESlateVisibility::SelfHitTestInvisible); }
	if (RewardWidget)
	{
		const bool bShowBattleReward = Phase == ECastleDirectorPhase::Reward;
		if (bShowBattleReward) { CastChecked<UCastleRewardChoiceWidget>(RewardWidget)->RefreshRewardChoices(*this); }
		RewardWidget->SetVisibility(bShowBattleReward ? ESlateVisibility::Visible : ESlateVisibility::Collapsed);
	}
	if (GameOverWidget) { GameOverWidget->SetVisibility(Phase == ECastleDirectorPhase::GameOver ? ESlateVisibility::Visible : ESlateVisibility::Collapsed); }
	if (TowerUpgradeWidget) { TowerUpgradeWidget->SetVisibility(bUpgradeOpen ? ESlateVisibility::Visible : ESlateVisibility::Collapsed); }
	UUserWidget* Focus = RewardWidget;
	if (bUpgradeOpen) { Focus = TowerUpgradeWidget; }
	if (WildcardPicker) { Focus = WildcardPicker; }
	if (Phase == ECastleDirectorPhase::GameOver) { Focus = GameOverWidget; }
	Controller->SetDirectorModalState(bRewardOpen, Phase == ECastleDirectorPhase::GameOver, Focus);
}

FText UCastleDirectorSubsystem::GetRewardLabel(const ECastleDirectorReward Reward) const
{
	if (!IsValid(Config) || !IsValid(Tower))
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("导演奖励标签读取失败：配置 %s 或主塔组件 %s 已失效。"), *GetPathNameSafe(Config), *GetPathNameSafe(Tower));
		return FText::FromString(TEXT("奖励数据无效，详见错误日志。"));
	}
	if (Reward == ECastleDirectorReward::Gold)
	{
		return FText::Format(INVTEXT("金币 +{0}"), Config->RewardGold);
	}
	if (Reward == ECastleDirectorReward::Healing)
	{
		return FText::FromString(FString::Printf(TEXT("回血 +%.0f（%.0f/%.0f）"), Tower->MaxHealth * Config->HealFraction, Tower->CurrentHealth, Tower->MaxHealth));
	}
	if (Reward == ECastleDirectorReward::CopyFunctionalBuilding)
	{
		return FText::Format(INVTEXT("随机复制 {0} 张场上功能建筑"), GetCopyRewardCardCount());
	}
	UE_LOG(LogMoving_Castle, Error, TEXT("导演奖励标签读取失败：配置 %s 收到未知奖励类型 %d。"), *GetPathNameSafe(Config), static_cast<int32>(Reward));
	return FText::FromString(TEXT("奖励类型无效，详见错误日志。"));
}

FString UCastleDirectorSubsystem::GetHUDSummary() const
{
	if (!bRunning) { return FString(); }
	if (!IsValid(Config) || !IsValid(Controller))
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("导演 HUD 读取失败：配置 %s 或控制器 %s 已失效。"),
			*GetPathNameSafe(Config), *GetPathNameSafe(Controller));
		return TEXT("导演 HUD 数据无效，详见错误日志。");
	}
	const int32 OwnedRooms = GetOwnedRoomCount();
	const int32 RoomLimit = GetCurrentRoomLimit();
	if (OwnedRooms == INDEX_NONE || RoomLimit == INDEX_NONE) { return TEXT("导演 HUD 房间统计失败，详见错误日志。"); }
	const TCHAR* PhaseText = Phase == ECastleDirectorPhase::Editing ? TEXT("编辑中") : Phase == ECastleDirectorPhase::Battle
		? TEXT("战斗中") : Phase == ECastleDirectorPhase::Reward ? TEXT("选择奖励")
		: Phase == ECastleDirectorPhase::SkyIsland ? TEXT("空岛") : TEXT("游戏结束");
	const int32 DisplayStep = Phase == ECastleDirectorPhase::Reward ? ClearedSteps : GetNextStep();
	// 生命在独立的 WBP 行中与爱心图标对齐，不再混在摘要里。
	FString Summary = FString::Printf(TEXT("%s · 第 %d 关 %s\n主塔 Lv%d · 房间 %d/%d"),
		PhaseText, DisplayStep, GetNodeKindForStep(*Config, DisplayStep) == ECastleDirectorNodeKind::Elite ? TEXT("精英") : TEXT("普通"),
		Level, OwnedRooms, RoomLimit);
	if (Phase == ECastleDirectorPhase::Battle)
	{
		int32 Enemies = 0, PendingGroups = 0;
		if (!IsValid(Combat) || !Combat->GetBattleProgress(Enemies, PendingGroups))
		{
			UE_LOG(LogMoving_Castle, Error, TEXT("导演 HUD 读取战斗进度失败：战斗系统 %s。"), *GetPathNameSafe(Combat));
			return Summary + TEXT("\n剩余敌人数读取失败，详见日志。");
		}
		Summary += FString::Printf(TEXT("\n剩余敌人 %d · 待出场组 %d"), Enemies, PendingGroups);
	}
	return Summary;
}

void UCastleDirectorSubsystem::UnbindCombatEvents()
{
	if (IsValid(Combat))
	{
		Combat->OnBattleCleared.Remove(BattleClearedHandle);
		Combat->OnBattleFailed.Remove(BattleFailedHandle);
	}
}

void UCastleDirectorSubsystem::OnWorldEndPlay(UWorld& InWorld)
{
	if (MenuRecorder) { MenuRecorder->Stop(); }
	// 世界结束时 Mass 自己释放实体；不要在子系统析构顺序不确定时再次派发 Despawn。
	ResetBattleControls(false);
	UnbindCombatEvents();
	PendingNode.Reset();
	bRunning = false;
	Super::OnWorldEndPlay(InWorld);
}

void UCastleDirectorSubsystem::Deinitialize()
{
	// 先移除外部生命事件，再销毁当前世界的节点和界面，避免关卡重载后遗留回调。
	ResetBattleControls(false);
	if (Tower) { Tower->OnHealthChanged.RemoveDynamic(this, &UCastleDirectorSubsystem::HandleTowerHealthChanged); }
	if (UCastleBadgeSubsystem* Badges = UCastleBadgeSubsystem::GetForWorld(GetWorld()))
	{
		Badges->OnBadgesChanged.RemoveDynamic(this, &UCastleDirectorSubsystem::HandleBadgesChanged);
	}
	UnbindCombatEvents();
	if (ActiveSkyIsland) { ActiveSkyIsland->Destroy(); ActiveSkyIsland = nullptr; }
	// 场景结束时不再保留本局道具监听。
	OnRunStarted.Clear();
	OnEditingPhaseEntered.Clear();
	OnBattleClearedForItems.Clear();
	DestroyNodes();
	for (UUserWidget* Widget : {HUDWidget.Get(), RewardWidget.Get(), GameOverWidget.Get(),
		static_cast<UUserWidget*>(TowerUpgradeWidget.Get()), static_cast<UUserWidget*>(WildcardPicker.Get())})
	{
		if (Widget) { Widget->RemoveFromParent(); }
	}
	if (IsValid(Controller)) { Controller->SetDirectorModalState(false, false, nullptr); }
	bRunning = false;
	Super::Deinitialize();
}

#if WITH_DEV_AUTOMATION_TESTS
void UCastleDirectorSubsystem::ConfigureForAutomation(UCastleDirectorConfigDataAsset* InConfig, ACastleBoard* InBoard,
	ACastlePlayerController* InController, UCastleMainTowerComponent* InTower)
{
	bAutomation = true;
	bStartAttempted = true;
	Config = InConfig; Board = InBoard; Controller = InController; Tower = InTower;
	// 自动化夹具始终从配置读取种子，正式随机开关不会让单测样本漂移。
	ActiveRunSeed = Config->RunSeed;
	UE_LOG(LogMoving_Castle, Display, TEXT("导演自动化配置 %s 使用固定 ActiveRunSeed=%d。"),
		*Config->GetPathName(), ActiveRunSeed);
	bRunning = true;
	Tower->OnHealthChanged.AddUniqueDynamic(this, &UCastleDirectorSubsystem::HandleTowerHealthChanged);
	RunNPCCount = Config->InitialNPCCount;
	PatrolRoute = Cast<ACastlePatrolRoute>(UGameplayStatics::GetActorOfClass(GetWorld(), ACastlePatrolRoute::StaticClass()));
	Controller->GetShop()->TrySetRoomLimit(Config->TowerLevels[0].RoomLimit, StatusMessage);
	Controller->GetShop()->TrySetOfferNumberRange(1, Config->TowerLevels[0].MaxShopNumber, StatusMessage);
	SetPhase(ECastleDirectorPhase::Editing);
}

bool UCastleDirectorSubsystem::SetPhaseForAutomation(const ECastleDirectorPhase NewPhase)
{
	if (!bAutomation) { return false; }
	if (NewPhase == ECastleDirectorPhase::Reward) { ++ClearedSteps; }
	if (NewPhase == ECastleDirectorPhase::Battle) { Controller->GetShop()->CloseShop(); DestroyNodes(); }
	if (NewPhase == ECastleDirectorPhase::GameOver) { EnterGameOver(FText::GetEmpty()); }
	else { SetPhase(NewPhase); }
	return true;
}
#endif
