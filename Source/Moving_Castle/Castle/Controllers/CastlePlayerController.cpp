// Copyright Epic Games, Inc. All Rights Reserved.

#include "CastlePlayerController.h"

#include "CastleBuildingDefinition.h"

#include "CastleBoard.h"
#include "CastleBackpackComponent.h"
#include "CastleBuildingBase.h"
#include "CastleEconomyComponent.h"
#include "CastleGridCursor.h"
#include "CastleShopComponent.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "Kismet/GameplayStatics.h"
#include "Moving_Castle.h"
#include "Interaction/CastlePatrolRoute.h"
#include "CastleMainTowerComponent.h"
#include "CastleNavigationSubsystem.h"
#include "CastleTowerDispatchConfigDataAsset.h"
#include "CastleTowerDispatchSubsystem.h"
#include "CastleMassEnemySpawner.h"
#include "MassEntityConfigAsset.h"
#include "Castle/Director/CastleDirectorSubsystem.h"
#include "Castle/Director/CastleDirectorConfigDataAsset.h"
#include "Castle/Items/CastleRoomTraitComponent.h"
#include "Castle/Support/CastleSupportFlightActors.h"
#include "Castle/Support/CastleSupportTowerSubsystem.h"
#include "Castle/SkyIslands/CastleSkyIslandBase.h"
#include "Castle/SkyIslands/CastleSkyIslandTypes.h"
#include "Blueprint/GameViewportSubsystem.h"
#include "Blueprint/UserWidget.h"
#include "Castle/Items/CastleBadgeSubsystem.h"
#include "Castle/UI/Items/CastleBadgeBarWidget.h"
#include "Castle/UI/Items/CastleBadgeReplaceModalWidget.h"
#include "Castle/UI/Items/CastleTempBuildBarWidget.h"
#include "Castle/UI/Common/CastleControlSettingsWidget.h"
#include "Components/InputComponent.h"
#include "InputKeyEventArgs.h"

ACastlePlayerController::ACastlePlayerController()
{
	// 控制器负责每帧更新视线指针，但不承担角色移动 Tick。
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.TickGroup = TG_PostUpdateWork;
	Economy = CreateDefaultSubobject<UCastleEconomyComponent>(TEXT("Economy"));
	Shop = CreateDefaultSubobject<UCastleShopComponent>(TEXT("Shop"));
}

bool ACastlePlayerController::InputKey(const FInputKeyEventArgs& Params)
{
	// Slate 可以先消费模态控件内的滚轮。若事件继续传到游戏视口，仍把它归给接收瞬间的模态，
	// 避免鼠标方向键先排入 PlayerInput、同帧闭店后才执行回调，导致底层建造栏跳到相邻槽。
	if (bModalInputActive && (Params.Key == EKeys::MouseScrollUp || Params.Key == EKeys::MouseScrollDown
		|| Params.Key == EKeys::MouseWheelAxis))
	{
		return true;
	}
	return Super::InputKey(Params);
}

void ACastlePlayerController::BeginPlay()
{
	Super::BeginPlay();

	if (!IsLocalController())
	{
		return;
	}

	// 自动化从经典模式开始，避免本机保存的玩家设置改变世界交互测试的射线。
	if (!GIsAutomationTesting && !CastleControlInput::LoadMode(ControlMode)) { return; }
	// 世界交互只经语义输入派发，关闭 Actor 自身的模板点击和悬停事件。
	bEnableClickEvents = false;
	bEnableMouseOverEvents = false;
	RefreshModalInput(true);
	// 已配置关卡保留其路线 Actor；普通建造关卡自动提供一个空的玩家路径点编辑入口。
	if (!UGameplayStatics::GetActorOfClass(GetWorld(), ACastlePatrolRoute::StaticClass()))
	{
		GetWorld()->SpawnActor<ACastlePatrolRoute>();
	}

	FindActiveBoard();
	SpawnGridCursor();
	Shop->OnShopChanged.AddDynamic(this, &ACastlePlayerController::HandleShopChanged);
	FText EconomyReason;
	if (!Economy->TryAddGold(InitialGold, EconomyReason))
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("初始金币发放失败：%s"), *EconomyReason.ToString());
	}

	int32 ViewportSizeX = 0;
	int32 ViewportSizeY = 0;
	GetViewportSize(ViewportSizeX, ViewportSizeY);
	if (ControlMode == ECastleControlMode::Classic && ViewportSizeX > 0 && ViewportSizeY > 0)
	{
		// 将系统鼠标放到视口中心，保证首次获得焦点时射线方向稳定。
		SetMouseLocation(ViewportSizeX / 2, ViewportSizeY / 2);
	}
}

void ACastlePlayerController::SetControlMode(ECastleControlMode NewMode, bool bSaveConfig)
{
	if (NewMode != ECastleControlMode::Classic && NewMode != ECastleControlMode::Design)
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("控制器 %s 收到无效的操作模式 %d。"), *GetPathName(), static_cast<int32>(NewMode));
		return;
	}
	if (bSaveConfig && !GIsAutomationTesting) { CastleControlInput::SaveMode(NewMode); }
	if (ControlMode == NewMode) { return; }
	// 一次按下只能属于原操作模式。换键后需要重新按下才能发起新的派兵。
	if (bHoldingTowerDispatch) { ReleaseTowerDispatchInput(); }
	ControlMode = NewMode;
	HideDirectorEditingPresentation();
	RefreshModalInput(true);
	UE_LOG(LogMoving_Castle, Display, TEXT("玩家操作模式切换为 %s。"), *UEnum::GetValueAsString(ControlMode));
	OnControlModeChanged.Broadcast(ControlMode);
}

FKey ACastlePlayerController::GetPrimaryPlaceInteractKey() const
{
	return CastleControlInput::GetBindings(ControlMode).Get(ECastleWorldInputAction::PrimaryInteract);
}

FKey ACastlePlayerController::GetDemolishKey() const
{
	return CastleControlInput::GetBindings(ControlMode).Get(ECastleWorldInputAction::Demolish);
}

FText ACastlePlayerController::GetPrimaryPlaceInteractKeyDisplayText() const
{
	return CastleControlInput::GetKeyDisplayText(GetPrimaryPlaceInteractKey());
}

FText ACastlePlayerController::GetDemolishKeyDisplayText() const
{
	return CastleControlInput::GetKeyDisplayText(GetDemolishKey());
}

bool ACastlePlayerController::TryGetAimScreenPosition(float& OutScreenX, float& OutScreenY) const
{
	if (ControlMode == ECastleControlMode::Design)
	{
		return GetMousePosition(OutScreenX, OutScreenY);
	}
	return CastleControlInput::TryGetClassicAimScreenPosition(*this, OutScreenX, OutScreenY);
}

bool ACastlePlayerController::TryGetAimWorldRay(FVector& OutOrigin, FVector& OutDirection) const
{
	float X = 0.0f, Y = 0.0f;
	return TryGetAimScreenPosition(X, Y) && DeprojectScreenPositionToWorld(X, Y, OutOrigin, OutDirection);
}

bool ACastlePlayerController::CanRotateCameraFromMouse() const
{
	return !IsLookInputIgnored() && !BuildingDemolishMenu && !bHoldingTemporaryHUDPointer && (ControlMode == ECastleControlMode::Classic
		|| IsInputKeyDown(CastleControlInput::GetBindings(ControlMode).Get(ECastleWorldInputAction::HoldCameraLook)));
}

bool ACastlePlayerController::ShouldDrawCenterCrosshair() const
{
	FText Reason;
	return ControlMode == ECastleControlMode::Classic && !bModalInputActive && !BuildingDemolishMenu && !bHoldingTemporaryHUDPointer
		&& (IsDirectorEditingAllowed(Reason) || GetInteractiveSkyIsland());
}

void ACastlePlayerController::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);

	if (IsLocalController())
	{
		// 失焦会清空 PlayerInput 的按键状态，未送达的 Alt 松键也必须归还经典指针。
		if (bHoldingTemporaryHUDPointer && !IsInputKeyDown(EKeys::LeftAlt)) { EndTemporaryHUDPointer(); }
		UpdateTowerDispatchInput();
		UpdateHoverHighlight();
		FText EditReason;
		if (const auto* Route = Cast<ACastlePatrolRoute>(UGameplayStatics::GetActorOfClass(
			GetWorld(), ACastlePatrolRoute::StaticClass())); Route && Route->IsEditing())
		{
			// 路径编辑占用世界瞄准射线，立即清掉上一帧的建造落点和全息块。
			CurrentGridCursorTarget = FCastleGridCursorTarget();
			if (GridCursor) { GridCursor->HideCursor(); }
		}
		else if (BuildingDemolishMenu)
		{
			if (!CanUseBuildingDemolishMenu(EditReason)) { CloseBuildingDemolishMenu(); }
		}
		else if (ACastleSkyIslandBase* Island = GetInteractiveSkyIsland(); Island && !bHoldingTemporaryHUDPointer)
		{
			UpdateGridCursor(Island);
		}
		else if (!bModalInputActive && !bHoldingTemporaryHUDPointer && IsCastleEditingAllowed(EditReason))
		{
			UpdateGridCursor();
		}
		else
		{
			CurrentGridCursorTarget = FCastleGridCursorTarget();
			if (GridCursor) { GridCursor->HideCursor(); }
		}
		// 出售和放置会使数组槽位前移，空包无选中，有牌时把索引保持在有效范围。
		if (ActiveBoard != nullptr && ActiveBoard->PrototypeBackpack != nullptr)
		{
			const int32 Count = ActiveBoard->PrototypeBackpack->GetItemCount();
			SelectedBackpackIndex = Count == 0 ? INDEX_NONE : FMath::Clamp(SelectedBackpackIndex, 0, Count - 1);
		}
	}
}

void ACastlePlayerController::SetupInputComponent()
{
	Super::SetupInputComponent();

	if (InputComponent == nullptr)
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("CastlePlayerController 输入初始化失败：InputComponent 为空。"));
		return;
	}

	// 选择卡牌和放置属于棋盘交互，但输入入口统一放在自有控制器中，
	// 这样中心指针、鼠标捕获和后续 UI 不会被棋盘 Actor 分散管理。
	InputComponent->BindKey(EKeys::One, IE_Pressed, this, &ACastlePlayerController::SelectPrototypeSlot1);
	InputComponent->BindKey(EKeys::Two, IE_Pressed, this, &ACastlePlayerController::SelectPrototypeSlot2);
	InputComponent->BindKey(EKeys::Three, IE_Pressed, this, &ACastlePlayerController::SelectPrototypeSlot3);
	InputComponent->BindKey(EKeys::Four, IE_Pressed, this, &ACastlePlayerController::SelectPrototypeSlot4);
	InputComponent->BindKey(EKeys::Five, IE_Pressed, this, &ACastlePlayerController::SelectBackpackSlot5);
	InputComponent->BindKey(EKeys::Six, IE_Pressed, this, &ACastlePlayerController::SelectBackpackSlot6);
	InputComponent->BindKey(EKeys::Seven, IE_Pressed, this, &ACastlePlayerController::SelectBackpackSlot7);
	InputComponent->BindKey(EKeys::Eight, IE_Pressed, this, &ACastlePlayerController::SelectBackpackSlot8);
	InputComponent->BindKey(EKeys::Nine, IE_Pressed, this, &ACastlePlayerController::SelectBackpackSlot9);
	InputComponent->BindKey(EKeys::Zero, IE_Pressed, this, &ACastlePlayerController::SelectBackpackSlot10);
	// 视口每次滚动会同时产生方向键和轴事件；只绑定方向键，避免一次滚动被处理两次。
	InputComponent->BindKey(EKeys::MouseScrollUp, IE_Pressed, this, &ACastlePlayerController::SelectPreviousBackpackSlot);
	InputComponent->BindKey(EKeys::MouseScrollDown, IE_Pressed, this, &ACastlePlayerController::SelectNextBackpackSlot);
	InputComponent->BindKey(EKeys::B, IE_Pressed, this, &ACastlePlayerController::ToggleShop);
	InputComponent->BindKey(EKeys::O, IE_Pressed, this, &ACastlePlayerController::ToggleControlSettings).bExecuteWhenPaused = true;
	InputComponent->BindKey(EKeys::Escape, IE_Pressed, this, &ACastlePlayerController::HandleClosePopup).bExecuteWhenPaused = true;
	InputComponent->BindKey(EKeys::LeftAlt, IE_Pressed, this, &ACastlePlayerController::BeginTemporaryHUDPointer).bExecuteWhenPaused = true;
	InputComponent->BindKey(EKeys::LeftAlt, IE_Released, this, &ACastlePlayerController::EndTemporaryHUDPointer).bExecuteWhenPaused = true;
	for (const FKey& Key : CastleControlInput::GetPointerKeys())
	{
		InputComponent->BindKey(Key, IE_Pressed, this, &ACastlePlayerController::HandleWorldPointerPressed);
		InputComponent->BindKey(Key, IE_Released, this, &ACastlePlayerController::HandleWorldPointerReleased).bConsumeInput = false;
	}
	// 战斗控制快捷键允许在暂停期间继续响应，确保按 T 暂停后可再次按 T 恢复或按 F/R 操作。
	InputComponent->BindKey(EKeys::T, IE_Pressed, this, &ACastlePlayerController::ToggleBattlePauseShortcut).bExecuteWhenPaused = true;
	InputComponent->BindKey(EKeys::F, IE_Pressed, this, &ACastlePlayerController::ToggleBattleSpeedShortcut).bExecuteWhenPaused = true;
	InputComponent->BindKey(EKeys::R, IE_Pressed, this, &ACastlePlayerController::RetryBattleShortcut).bExecuteWhenPaused = true;
}

void ACastlePlayerController::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	CloseDialogueAndGuideForWorldEnd();
	RemoveBuildingDemolishWidget();
	RemoveControlSettingsWidget();
	if (UCastleBadgeSubsystem* Badges = UCastleBadgeSubsystem::GetForWorld(GetWorld()))
	{
		Badges->OnBadgesChanged.RemoveDynamic(this, &ACastlePlayerController::HandleItemBadgeChanged);
	}
	for (UUserWidget* Widget : DirectorItemWidgets) { Widget->RemoveFromParent(); }
	DirectorItemWidgets.Reset();
	BadgeReplaceWidget = nullptr;
	for (ACastleMassEnemySpawner* Spawner : EnemyPreviewSpawners)
	{
		if (IsValid(Spawner)) { Spawner->Destroy(); }
	}
	EnemyPreviewSpawners.Reset();
	Shop->OnShopChanged.RemoveDynamic(this, &ACastlePlayerController::HandleShopChanged);
	if (GridCursor != nullptr)
	{
		GridCursor->Destroy();
		GridCursor = nullptr;
	}

	Super::EndPlay(EndPlayReason);
}

void ACastlePlayerController::FindActiveBoard()
{
	if (GetWorld() == nullptr)
	{
		return;
	}

	ActiveBoard = Cast<ACastleBoard>(UGameplayStatics::GetActorOfClass(GetWorld(), ACastleBoard::StaticClass()));
	if (ActiveBoard == nullptr && !bLoggedMissingBoard)
	{
		bLoggedMissingBoard = true;
		UE_LOG(LogMoving_Castle, Error, TEXT("中心网格指针初始化失败：当前世界没有 ACastleBoard。"));
	}
}

void ACastlePlayerController::SpawnGridCursor()
{
	if (GetWorld() == nullptr || GridCursor != nullptr)
	{
		return;
	}

	FActorSpawnParameters SpawnParameters;
	SpawnParameters.Owner = this;
	SpawnParameters.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	GridCursor = GetWorld()->SpawnActor<ACastleGridCursor>(ACastleGridCursor::StaticClass(), FTransform::Identity, SpawnParameters);
	if (GridCursor == nullptr)
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("中心网格指针初始化失败：无法生成 ACastleGridCursor。"));
	}
}

void ACastlePlayerController::UpdateGridCursor(ACastleSkyIslandBase* Island)
{
	if (!Island && ActiveBoard == nullptr)
	{
		FindActiveBoard();
	}
	if (GridCursor == nullptr)
	{
		SpawnGridCursor();
	}
	if ((!Island && ActiveBoard == nullptr) || GridCursor == nullptr)
	{
		CurrentGridCursorTarget = FCastleGridCursorTarget();
		return;
	}

	FVector RayOrigin = FVector::ZeroVector;
	FVector RayDirection = FVector::ForwardVector;
	if (!TryGetAimWorldRay(RayOrigin, RayDirection))
	{
		CurrentGridCursorTarget = FCastleGridCursorTarget();
		GridCursor->HideCursor();
		return;
	}

	FCastleGridCursorTarget NewTarget;
	const FVector RayEnd = RayOrigin + RayDirection * GridCursorTraceDistance;
	if (Island)
	{
		if (Island->TryResolveIslandGridCursorTarget(RayOrigin, RayEnd, NewTarget))
		{
			CurrentGridCursorTarget = NewTarget;
			GridCursor->ApplyTarget(NewTarget, Island->CanPlaceCardAtIslandCursor(NewTarget, SelectedBackpackIndex));
		}
		else
		{
			// 空岛上的交易机台和离开门没有放置网格。无网格目标时只收起放置指示，保留当前交互描边。
			CurrentGridCursorTarget = FCastleGridCursorTarget();
			GridCursor->HideCursor();
		}
		return;
	}
	if (ActiveBoard->TryResolveGridCursorTarget(RayOrigin, RayEnd, NewTarget))
	{
		CurrentGridCursorTarget = NewTarget;
		// 高亮颜色和点击建造共用棋盘校验，背包选择或命中方向变化后会在本帧重新计算。
		FCastleBuildingDescriptor Descriptor;
		FText FailureReason;
		const bool bCanPlace = ActiveBoard->PrototypeBackpack != nullptr
			&& ActiveBoard->PrototypeBackpack->TryGetItemAt(SelectedBackpackIndex, Descriptor)
			&& ActiveBoard->CanPlaceBuildingAtCursor(CurrentGridCursorTarget, Descriptor, FailureReason);
		GridCursor->ApplyTarget(CurrentGridCursorTarget, bCanPlace);
	}
	else
	{
		CurrentGridCursorTarget = FCastleGridCursorTarget();
		GridCursor->HideCursor();
	}
}

void ACastlePlayerController::SelectPrototypeSlot1()
{
	SelectBackpackSlot(0);
}

void ACastlePlayerController::SelectPrototypeSlot2()
{
	SelectBackpackSlot(1);
}

void ACastlePlayerController::SelectPrototypeSlot3()
{
	SelectBackpackSlot(2);
}

void ACastlePlayerController::SelectPrototypeSlot4()
{
	SelectBackpackSlot(3);
}

// 每个按键都转到同一个实际槽位选择入口，避免购买新牌后仍只查找四种样例牌。
void ACastlePlayerController::SelectBackpackSlot5() { SelectBackpackSlot(4); }
void ACastlePlayerController::SelectBackpackSlot6() { SelectBackpackSlot(5); }
void ACastlePlayerController::SelectBackpackSlot7() { SelectBackpackSlot(6); }
void ACastlePlayerController::SelectBackpackSlot8() { SelectBackpackSlot(7); }
void ACastlePlayerController::SelectBackpackSlot9() { SelectBackpackSlot(8); }
void ACastlePlayerController::SelectBackpackSlot10() { SelectBackpackSlot(9); }

void ACastlePlayerController::SelectPreviousBackpackSlot()
{
	StepBackpackSelection(false);
}

void ACastlePlayerController::SelectNextBackpackSlot()
{
	StepBackpackSelection(true);
}

void ACastlePlayerController::StepBackpackSelection(bool bNext)
{
	// 模态界面当下拥有滚轮；即使界面没有消费该事件，也不能切换它背后的建造卡。
	if (bModalInputActive)
	{
		return;
	}
	if (!IsValid(ActiveBoard) || !IsValid(ActiveBoard->PrototypeBackpack))
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("控制器 %s 滚轮选牌失败：棋盘 %s 或其 PrototypeBackpack 无效。"),
			*GetPathName(), *GetPathNameSafe(ActiveBoard.Get()));
		return;
	}

	// 卡牌在背包内连续存放；尾部半透明键位不属于卡牌序列，无需扫描或过滤。
	const int32 Count = ActiveBoard->PrototypeBackpack->GetItemCount();
	if (Count == 0)
	{
		ShowGameplayMessage(TEXT("背包为空，没有可切换的建筑卡牌。"), false);
		return;
	}
	if (SelectedBackpackIndex < 0 || SelectedBackpackIndex >= Count)
	{
		// 同一输入帧内可能已消耗尾部卡牌。下方 Tick 仍负责同步库存，不在这里猜测新的起点。
		ShowGameplayMessage(TEXT("建造栏正在同步已变化的背包，请再滚动一次。"), false);
		return;
	}

	// 首尾没有可选的相邻卡牌。越过实际持有范围的方向不提交选择，保留当前高亮且不跳到另一端。
	const int32 TargetIndex = SelectedBackpackIndex + (bNext ? 1 : -1);
	if (TargetIndex >= 0 && TargetIndex < Count)
	{
		SelectBackpackSlot(TargetIndex);
	}
}

void ACastlePlayerController::SelectBackpackSlot(int32 SlotIndex)
{
	if (bModalInputActive || Shop->IsShopOpen())
	{
		return;
	}
	FCastleBuildingDescriptor Descriptor;
	if (ActiveBoard == nullptr || ActiveBoard->PrototypeBackpack == nullptr
		|| !ActiveBoard->PrototypeBackpack->TryGetItemAt(SlotIndex, Descriptor))
	{
		ShowGameplayMessage(TEXT("该背包槽位为空，请选择有卡牌的槽位。"), false);
		return;
	}
	SelectedBackpackIndex = SlotIndex;
	ShowGameplayMessage(FString::Printf(TEXT("已选中背包第 %d 格：%s，数字 %d。"), SlotIndex + 1,
		*Descriptor.Definition->DisplayName.ToString(), Descriptor.Number), true);
}

void ACastlePlayerController::SelectBackpackSlotFromBuildBar(const int32 SlotIndex)
{
	SelectBackpackSlot(SlotIndex);
}

bool ACastlePlayerController::TryPopBalloonFromRay(const FVector& Start, const FVector& End, bool& bOutConsumed)
{
	bOutConsumed = false;
	FHitResult Hit;
	FCollisionQueryParams Params(SCENE_QUERY_STAT(CastleBalloonClick), false, GetPawn());
	if (!GetWorld()->LineTraceSingleByChannel(Hit, Start, End, ECC_Visibility, Params)) { return false; }
	const ACastleSupplyBalloon* Balloon = Cast<ACastleSupplyBalloon>(Hit.GetActor());
	if (!Balloon) { return false; }
	bOutConsumed = true;
	// 即使非法落点导致投放失败，这次主交互也只属于气球。
	return GetWorld()->GetSubsystem<UCastleSupportTowerSubsystem>()->PopBalloon(Balloon->GetTargetId());
}

void ACastlePlayerController::HandleWorldPointerPressed(FKey Key)
{
	if (ControlSettings)
	{
		// 面板与齿轮优先处理自己的点击。到达世界的点击属于设置面板外部。
		ToggleControlSettings();
		return;
	}
	if (bModalInputActive || bHoldingTemporaryHUDPointer) { return; }
	if (BuildingDemolishMenu)
	{
		// 面板内的点击由 UMG 消费。透到世界的点击只改选或关闭，不能触发放置。
		float X, Y;
		if (GetMousePosition(X, Y)) { HandleDemolishOutsideClick(Key, FVector2D(X, Y)); }
		return;
	}
	if (Key == GetPrimaryPlaceInteractKey()) { PlacePrototypeBuildingAtCursor(); }
	else if (Key == GetDemolishKey())
	{
		float X, Y;
		if (TryGetAimScreenPosition(X, Y))
		{
			const FVector2D ScreenPosition(X, Y);
			FIntVector TargetCell;
			if (auto* Building = FindDemolishTargetAt(ScreenPosition, TargetCell))
			{
				// 已命中场上建筑时，仅尝试打开它的菜单。挂载失败不改为撤回微缩建筑。
				OpenBuildingDemolishMenu(*Building, TargetCell, ScreenPosition);
				return;
			}
		}
		RetractIslandPlacement();
	}
}

void ACastlePlayerController::HandleWorldPointerReleased(FKey Key)
{
	if (bHoldingTowerDispatch && Key == GetPrimaryPlaceInteractKey()) { ReleaseTowerDispatchInput(); }
}

void ACastlePlayerController::PlacePrototypeBuildingAtCursor()
{
	// 模态界面占用指针，世界主交互在输入栈和直接调用两种入口都受同一门控。
	if (bModalInputActive || BuildingDemolishMenu || bHoldingTemporaryHUDPointer)
	{
		return;
	}
	if (auto* Route = Cast<ACastlePatrolRoute>(UGameplayStatics::GetActorOfClass(GetWorld(), ACastlePatrolRoute::StaticClass()));
		Route && Route->IsEditing())
	{
		Route->AddPointAtAim();
		return;
	}
	// 气球点击属于战斗操作，在构筑门控前消费。
	FVector Origin, End;
	const bool bHasRay = TryGetDispatchAim(Origin, End);
	if (ACastleSkyIslandBase* Island = GetInteractiveSkyIsland())
	{
		if (bHasRay)
		{
			// 点击重新解析射线，避免放置或撤回后还使用上一帧的命中面。
			FCastleGridCursorTarget Target;
			if (Island->TryResolveIslandGridCursorTarget(Origin, End, Target))
			{
				FText Reason;
				if (!Island->TryPlaceBackpackAtIslandCursor(Target, SelectedBackpackIndex, Reason))
				{
					ShowDirectorMessage(Reason);
				}
				return;
			}

			// 设计模式在正式或验收空岛上把主点击交给岛内物件。未命中交互物件时仍在此返回，
			// 避免空地点按继续落入主棋盘构筑门控并弹出无关提示。
			if (ControlMode == ECastleControlMode::Design)
			{
				FText Reason;
				auto* Director = GetWorld()->GetSubsystem<UCastleDirectorSubsystem>();
				if (Director && Director->GetPhase() == ECastleDirectorPhase::SkyIsland)
				{
					// 正式空岛由导演校验活动岛和物件业务，只抑制点中空地时的瞄准提示。
					if (!Director->TryInteractWithSkyIsland(Origin, End, Reason, /*bShowMissPrompt=*/false) && !Reason.IsEmpty())
					{
						ShowDirectorMessage(Reason);
					}
				}
				else
				{
					// 验收空岛由控制器登记。只把点击交给当前验收岛的命中物件，由物件校验并执行。
					FHitResult Hit;
					FCollisionQueryParams Params(SCENE_QUERY_STAT(CastleDesignSkyIslandInteract), false, GetPawn());
					if (GetWorld()->LineTraceSingleByChannel(Hit, Origin, End, ECC_Visibility, Params) && Hit.GetActor() == Island)
					{
						ICastleSkyIslandInteractable* IslandInteractable = Cast<ICastleSkyIslandInteractable>(Hit.GetComponent());
						if (!IslandInteractable) { IslandInteractable = Cast<ICastleSkyIslandInteractable>(Hit.GetActor()); }
						if (IslandInteractable)
						{
							const FCastleSkyIslandInteractContext Context{Island, this, Hit};
							const bool bInteracted = IslandInteractable->CanInteract(Context, Reason)
								&& IslandInteractable->ExecuteInteract(Context, Reason);
							if (!bInteracted && !Reason.IsEmpty()) { ShowDirectorMessage(Reason); }
						}
					}
				}
				return;
			}
		}
		else if (ControlMode == ECastleControlMode::Design)
		{
			// 空岛上的设计模式主点击必须取得射线后才能判断是否命中物件或地块。
			UE_LOG(LogMoving_Castle, Error, TEXT("控制器 %s 无法为设计模式空岛主点击取得世界射线。"), *GetPathName());
			return;
		}
	}
	if (bHasRay)
	{
		bool bConsumed;
		const bool bPopped = TryPopBalloonFromRay(Origin, End, bConsumed);
		if (bConsumed)
		{
			if (!bPopped) { ShowDirectorMessage(FText::FromString(TEXT("气球无法完成空投，请检查 Output Log。"))); }
			return;
		}
	}
	FText EditReason;
	const bool bCanEdit = IsCastleEditingAllowed(EditReason);
	auto* Dispatch = GetWorld()->GetSubsystem<UCastleTowerDispatchSubsystem>();
	if (Dispatch && Dispatch->IsSessionActive() && bHasRay && IsMainTowerHit(Origin, End))
	{
		FText Reason;
		bHoldingTowerDispatch = Dispatch->BeginManualDispatch(Reason);
		if (!bHoldingTowerDispatch) { ShowDirectorMessage(Reason); }
		return;
	}
	if (!bCanEdit) { ShowDirectorMessage(EditReason); return; }
	if (ControlMode == ECastleControlMode::Design && bHasRay)
	{
		// 编辑阶段的设计模式主点击先精确检测门体组件；命中即消费点击，屋顶、墙面和地面仍可放房。
		FText PortalReason;
		bool bHitPortal = false;
		const bool bEnteredPortal = TryInteractWithRoomPortalFromRay(Origin, End, PortalReason, &bHitPortal);
		if (bHitPortal)
		{
			if (!bEnteredPortal && !PortalReason.IsEmpty()) { ShowDirectorMessage(PortalReason); }
			return;
		}
	}
	if (ActiveBoard == nullptr)
	{
		FindActiveBoard();
	}
	if (ActiveBoard == nullptr)
	{
		return;
	}

	// 点击时重新解析命中，避免设计模式使用上一帧光标的建筑格。
	FCastleGridCursorTarget Target;
	if (bHasRay) { ActiveBoard->TryResolveGridCursorTarget(Origin, End, Target); }
	FText FailureReason;
	ActiveBoard->PlaceBackpackBuildingAtCursor(Target, SelectedBackpackIndex, FailureReason);
}

bool ACastlePlayerController::TryGetDispatchAim(FVector& OutStart, FVector& OutEnd) const
{
	FVector Direction;
	if (!TryGetAimWorldRay(OutStart, Direction))
	{
		return false;
	}
	OutEnd = OutStart + Direction * GridCursorTraceDistance;
	return true;
}

bool ACastlePlayerController::IsMainTowerHit(const FVector& Start, const FVector& End) const
{
	const auto* Towers = GetWorld()->GetSubsystem<UCastleMainTowerSubsystem>();
	const auto* Tower = Towers ? Towers->GetRegisteredMainTower() : nullptr;
	FHitResult Hit;
	FCollisionQueryParams Params(SCENE_QUERY_STAT(CastleTowerDispatchClick), false, GetPawn());
	return Tower && GetWorld()->LineTraceSingleByChannel(Hit, Start, End, ECC_Visibility, Params) && Hit.GetActor() == Tower->GetOwner();
}

void ACastlePlayerController::ReleaseTowerDispatchInput()
{
	bHoldingTowerDispatch = false;
	if (auto* Dispatch = GetWorld()->GetSubsystem<UCastleTowerDispatchSubsystem>()) { Dispatch->StopManualDispatch(); }
}

void ACastlePlayerController::UpdateTowerDispatchInput()
{
	auto* Dispatch = GetWorld()->GetSubsystem<UCastleTowerDispatchSubsystem>();
	const auto* Config = Dispatch ? Dispatch->GetConfiguration() : nullptr;
	// 棋盘与控制器的 BeginPlay 可按任一顺序进入；仅在配置已登记后绑定一次实际按键。
	if (Config && InputComponent && !BoundTowerDispatchKey.IsValid())
	{
		BoundTowerDispatchKey = Config->ToggleAutoDispatchKey;
		InputComponent->BindKey(BoundTowerDispatchKey, IE_Pressed, this, &ACastlePlayerController::ToggleTowerAutoDispatchShortcut);
	}
	if (!bHoldingTowerDispatch) { return; }
	FVector Start, End;
	if (!Dispatch || !Dispatch->IsSessionActive() || !IsInputKeyDown(GetPrimaryPlaceInteractKey())
		|| bModalInputActive || bHoldingTemporaryHUDPointer
		|| !TryGetDispatchAim(Start, End) || !IsMainTowerHit(Start, End))
	{
		ReleaseTowerDispatchInput();
	}
}

void ACastlePlayerController::ToggleTowerAutoDispatchShortcut()
{
	if (bModalInputActive) { return; }
	auto* Dispatch = GetWorld()->GetSubsystem<UCastleTowerDispatchSubsystem>();
	if (Dispatch && Dispatch->IsSessionActive()) { Dispatch->ToggleAutoDispatch(); }
}

void ACastlePlayerController::SetTutorialShopAccess(const bool bAllowed)
{
	TutorialShopAccess = bAllowed;
	// 商店已打开时同步禁用点击与键盘交互，剧情结束的模态焦点照常由控制器恢复。
	if (UUserWidget* Widget = ShopFocusWidget.Get(); Widget && Widget->GetIsEnabled() != bAllowed)
	{
		Widget->SetIsEnabled(bAllowed);
		if (bAllowed) { RefreshModalInput(true); }
	}
}

void ACastlePlayerController::ToggleShop()
{
	// 更高层的剧情和百科面板拥有输入，B 不会关闭它们下方的教学商店。
	if (!PresentationModals.IsEmpty()) { return; }
	if (Shop->IsShopOpen())
	{
		Shop->CloseShop();
		return;
	}
	FText AccessReason;
	if (TutorialShopAccess.IsSet() && !TutorialShopAccess.GetValue())
	{
		ShowDirectorMessage(INVTEXT("当前教学步骤尚未开放商店。"));
		return;
	}
	if (const UCastleDirectorSubsystem* Director = GetWorld()->GetSubsystem<UCastleDirectorSubsystem>();
		Director && !Director->IsShopAccessAllowed(AccessReason)) { ShowDirectorMessage(AccessReason); return; }
	if (ActiveBoard == nullptr)
	{
		FindActiveBoard();
	}
	FText Reason;
	if ((!Shop->IsInitialized() && !Shop->InitializeShop(Economy, ActiveBoard, Reason)) || !Shop->TryOpenShop(Reason))
	{
		ShowGameplayMessage(Reason.ToString(), false);
	}
}

void ACastlePlayerController::ToggleBattlePauseShortcut()
{
	if (bModalInputActive)
	{
		return;
	}
	if (UCastleDirectorSubsystem* Director = GetWorld() ? GetWorld()->GetSubsystem<UCastleDirectorSubsystem>() : nullptr)
	{
		if (Director->IsRunning() && Director->GetPhase() == ECastleDirectorPhase::Battle)
		{
			Director->ToggleBattlePause();
		}
	}
}

void ACastlePlayerController::ToggleBattleSpeedShortcut()
{
	if (bModalInputActive)
	{
		return;
	}
	if (UCastleDirectorSubsystem* Director = GetWorld() ? GetWorld()->GetSubsystem<UCastleDirectorSubsystem>() : nullptr)
	{
		if (Director->IsRunning() && Director->GetPhase() == ECastleDirectorPhase::Battle)
		{
			Director->ToggleBattleSpeed();
		}
	}
}

void ACastlePlayerController::RetryBattleShortcut()
{
	if (bModalInputActive)
	{
		return;
	}
	if (UCastleDirectorSubsystem* Director = GetWorld() ? GetWorld()->GetSubsystem<UCastleDirectorSubsystem>() : nullptr)
	{
		if (Director->IsRunning() && Director->GetPhase() == ECastleDirectorPhase::Battle)
		{
			Director->RestartCurrentMap();
		}
	}
}

void ACastlePlayerController::HandleShopChanged()
{
	RefreshModalInput();
}

bool ACastlePlayerController::IsDirectorEditingAllowed(FText& OutReason) const
{
	const UCastleDirectorSubsystem* Director = GetWorld() ? GetWorld()->GetSubsystem<UCastleDirectorSubsystem>() : nullptr;
	OutReason = FText::GetEmpty();
	return !Director || Director->IsEditingAllowed(OutReason);
}

bool ACastlePlayerController::IsCastleEditingAllowed(FText& OutReason) const
{
	FCastleBadgeDefinition PendingBadge;
	const auto* Badges = UCastleBadgeSubsystem::GetForWorld(GetWorld());
	if (BadgeReplaceWidget && Badges && Badges->TryGetPendingBadge(PendingBadge))
	{
		OutReason = INVTEXT("选择徽章替换槽位时无法编辑。");
		return false;
	}
	const auto* Dispatch = GetWorld() ? GetWorld()->GetSubsystem<UCastleTowerDispatchSubsystem>() : nullptr;
	if (Dispatch && Dispatch->IsSessionActive())
	{
		OutReason = FText::FromString(TEXT("主塔出兵会话期间无法构筑或编辑路径点。"));
		return false;
	}
	return IsDirectorEditingAllowed(OutReason);
}

void ACastlePlayerController::ShowDirectorMessage(const FText& Message) const
{
	ShowGameplayMessage(Message.ToString(), false);
}

void ACastlePlayerController::CastleDamageMainTower(const float Damage)
{
	UCastleMainTowerSubsystem* Towers = GetWorld()->GetSubsystem<UCastleMainTowerSubsystem>();
	if (!Towers || !Towers->ApplyMainTowerDamage(Damage))
	{
		ShowGameplayMessage(TEXT("无法对主塔结算伤害，请检查主塔状态与日志。"), false);
	}
}

void ACastlePlayerController::CastleUpgradeMainTower(const int32 Tier)
{
	if (!IsValid(ActiveBoard)) { FindActiveBoard(); }
	UCastleMainTowerSubsystem* Towers = GetWorld()->GetSubsystem<UCastleMainTowerSubsystem>();
	UCastleMainTowerComponent* Health = Towers ? Towers->GetRegisteredMainTower() : nullptr;
	if (!IsValid(ActiveBoard) || !IsValid(Health) || Tier < 2 || Tier > 4
		|| !ActiveBoard->TowerBalloonLimitsByTier.IsValidIndex(Tier - 1))
	{
		ShowGameplayMessage(TEXT("主塔升级验收需要已生成主塔，且等级必须为 2～4。"), false);
		return;
	}
	const int32 Count = ActiveBoard->TowerBalloonLimitsByTier[Tier - 1];
	const float BaseHealth = ActiveBoard->TowerHealthPerBalloon * Count;
	FText Reason;
	// 两部分都通过前置准备，才会向战斗与 HUD 发布升级后的生命数据。
	if (!Health->PrepareTowerBalloonTier(Count, BaseHealth, true, Reason)
		|| !ActiveBoard->ExpandMainTowerLayers(Tier * 2 + 1, Reason))
	{
		ShowDirectorMessage(Reason);
		return;
	}
	if (!Health->SetTowerBalloonTier(Count, BaseHealth, true, Reason))
	{
		ShowDirectorMessage(Reason);
		return;
	}
	ShowGameplayMessage(FString::Printf(TEXT("主塔升级到 Lv%d，开放 %d 层，补满 %d 个气球。"),
		Tier, ActiveBoard->GetUnlockedLayerCount(), Count), true);
}

void ACastlePlayerController::CastleAddPatrolWaypoints(const int32 Delta)
{
	ACastlePatrolRoute* Route = Cast<ACastlePatrolRoute>(UGameplayStatics::GetActorOfClass(GetWorld(), ACastlePatrolRoute::StaticClass()));
	if (!IsValid(Route) || !Route->AddMaxPlayerWaypoints(Delta))
	{
		ShowGameplayMessage(TEXT("无法调整草稿路点限额，请检查路线入口和数值。"), false);
		return;
	}
	ShowGameplayMessage(FString::Printf(TEXT("当前路径点上限为 %d。"), Route->GetMaxPlayerWaypoints()), true);
}

void ACastlePlayerController::CastleStartTowerDispatch()
{
	auto* Dispatch = GetWorld()->GetSubsystem<UCastleTowerDispatchSubsystem>();
	const auto* Config = Dispatch ? Dispatch->GetConfiguration() : nullptr;
	if (!Config)
	{
		ShowGameplayMessage(TEXT("当前棋盘未配置主塔出兵 Data Asset。"), false);
		return;
	}
	FText Reason;
	if (!IsDirectorEditingAllowed(Reason)) { ShowDirectorMessage(Reason); return; }
	const auto* Navigation = GetWorld()->GetSubsystem<UCastleNavigationSubsystem>();
	if (!Navigation || Navigation->GetRequestedWaypoints().IsEmpty())
	{
		ShowGameplayMessage(TEXT("请先按 P 放置路径点，再按 Enter 提交后开始出兵。"), false);
		return;
	}
	if (!Dispatch->StartBattleDispatchSession(Config->NPCConfiguration, Config->InitialNPCCount, Reason))
	{
		ShowDirectorMessage(Reason);
		return;
	}
	ShowGameplayMessage(FString::Printf(TEXT("主塔出兵会话开始，待命 %d 名，自动出兵按键 %s。"),
		Config->InitialNPCCount, *Config->ToggleAutoDispatchKey.GetDisplayName().ToString()), true);
}

void ACastlePlayerController::CastleEndTowerDispatch()
{
	auto* Dispatch = GetWorld()->GetSubsystem<UCastleTowerDispatchSubsystem>();
	FText Reason;
	if (!Dispatch || !Dispatch->EndBattleDispatchSession(Reason)) { ShowDirectorMessage(Reason); }
}

void ACastlePlayerController::SetDirectorModalState(const bool bRewardOpen, const bool bGameOverOpen, UUserWidget* FocusWidget)
{
	// 所有模态入口共享同一商店事件处理器，重复接线不会叠加监听者。
	Shop->OnShopChanged.AddUniqueDynamic(this, &ACastlePlayerController::HandleShopChanged);
	bRewardInputActive = bRewardOpen;
	bGameOverInputActive = bGameOverOpen;
	DirectorFocusWidget = FocusWidget;
	// 界面种类接力时即使总输入锁不变，也需要刷新最终焦点和输入模式。
	RefreshModalInput(true);
}

void ACastlePlayerController::SetPresentationModalState(const bool bOpen, UUserWidget* FocusWidget)
{
	if (!IsValid(FocusWidget))
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("控制器 %s 收到无效的模态控件。"), *GetPathName());
		return;
	}
	// 按实例归还焦点，对话关闭后可继续操作它下方的教程奖励面板。
	if (bOpen) { PresentationModals.AddUnique(FocusWidget); }
	else { PresentationModals.RemoveSingle(FocusWidget); }
	RefreshModalInput(true);
}

void ACastlePlayerController::HideDirectorEditingPresentation()
{
	ClearHoverHighlight();
	CloseBuildingDemolishMenu();
	CurrentGridCursorTarget = FCastleGridCursorTarget();
	if (IsValid(GridCursor)) { GridCursor->HideCursor(); }
}

void ACastlePlayerController::RegisterActiveSkyIsland(ACastleSkyIslandBase* Island)
{
	ActiveSkyIsland = Island;
	HideDirectorEditingPresentation();
}

void ACastlePlayerController::UnregisterActiveSkyIsland(const ACastleSkyIslandBase* Island)
{
	if (ActiveSkyIsland.GetEvenIfUnreachable() == Island)
	{
		ActiveSkyIsland.Reset();
		HideDirectorEditingPresentation();
	}
}

ACastleSkyIslandBase* ACastlePlayerController::GetInteractiveSkyIsland() const
{
	const auto* Director = GetWorld()->GetSubsystem<UCastleDirectorSubsystem>();
	// 验收命令在编辑阶段登记空岛。正式访问及独立验收世界使用同一套输入路由，
	// 初始化成功才登记，离岛时注销，普通编辑期间没有空岛引用可供转发。
	const bool bPhaseAllowsIsland = !Director || Director->GetPhase() == ECastleDirectorPhase::SkyIsland
		|| Director->GetPhase() == ECastleDirectorPhase::Editing;
	return bPhaseAllowsIsland && !bModalInputActive && !Shop->IsShopOpen() ? ActiveSkyIsland.Get() : nullptr;
}

void ACastlePlayerController::RetractIslandPlacement()
{
	if (ACastleSkyIslandBase* Island = GetInteractiveSkyIsland())
	{
		FText Reason;
		if (!Island->TryRetractLastIslandPlacement(Reason) && !Reason.IsEmpty()) { ShowDirectorMessage(Reason); }
	}
}

bool ACastlePlayerController::MountDirectorItemHUD(UCastleBackpackComponent* Backpack, const bool bIncludeBadges, FText& OutReason)
{
	OutReason = FText::GetEmpty();
	const auto FailMount = [this, &OutReason](const FText& Reason)
	{
		OutReason = Reason;
		UE_LOG(LogMoving_Castle, Error, TEXT("控制器 %s 挂载导演 HUD 失败：%s"), *GetPathName(), *OutReason.ToString());
		return false;
	};
	auto* Viewport = UGameViewportSubsystem::Get();
	if (!Viewport || !IsValid(Backpack))
	{
		return FailMount(INVTEXT("视口子系统或棋盘背包不可用。"));
	}
	UClass* TempClass = TempBuildBarWidgetClass.Get();
	if (!IsValid(TempClass) || TempClass->HasAnyClassFlags(CLASS_Abstract))
	{
		return FailMount(FText::FromString(FString::Printf(
			TEXT("控制器 %s 未配置有效的临时建筑栏类 TempBuildBarWidgetClass。"), *GetClass()->GetPathName())));
	}
	auto* Temp = CreateWidget<UCastleTempBuildBarWidget>(this, TempClass);
	if (!Temp || !Temp->BindBackpack(Backpack))
	{
		return FailMount(INVTEXT("WBP_TempBuildBar 无法加载或绑定背包。"));
	}

	UCastleBadgeSubsystem* Badges = nullptr;
	UCastleBadgeBarWidget* Bar = nullptr;
	UCastleBadgeReplaceModalWidget* Modal = nullptr;
	if (bIncludeBadges)
	{
		// 只有正式导演需要徽章资产与订阅，教程只展示临时建筑卡。
		UClass* BadgeClass = BadgeBarWidgetClass.Get();
		UClass* ReplaceClass = BadgeReplaceModalWidgetClass.Get();
		if (!IsValid(BadgeClass) || BadgeClass->HasAnyClassFlags(CLASS_Abstract)
			|| !IsValid(ReplaceClass) || ReplaceClass->HasAnyClassFlags(CLASS_Abstract))
		{
			return FailMount(FText::FromString(FString::Printf(
				TEXT("控制器 %s 未配置有效的 BadgeBarWidgetClass 或 BadgeReplaceModalWidgetClass。"), *GetClass()->GetPathName())));
		}
		Badges = UCastleBadgeSubsystem::GetForWorld(GetWorld());
		Bar = CreateWidget<UCastleBadgeBarWidget>(this, BadgeClass);
		Modal = CreateWidget<UCastleBadgeReplaceModalWidget>(this, ReplaceClass);
		if (!Badges || !Bar || !Modal || !Bar->BindBadges(Badges) || !Modal->BindBadges(Badges))
		{
			return FailMount(INVTEXT("WBP_BadgeBar、WBP_BadgeReplaceModal 或徽章源无效，无法绑定徽章 HUD。"));
		}
	}
	// 一次写入每个控件的槽位，保留 WBP 自身尺寸与 DPI 缩放。
	const auto Mount = [Viewport](UUserWidget* Widget, FAnchors Anchors, FVector2D Alignment, FMargin Offsets, int32 ZOrder)
	{
		FGameViewportWidgetSlot Slot;
		Slot.Anchors = Anchors;
		Slot.Alignment = Alignment;
		Slot.Offsets = Offsets;
		Slot.ZOrder = ZOrder;
		Viewport->SetWidgetSlot(Widget, Slot);
		return Viewport->AddWidget(Widget, Slot);
	};
	if (!Mount(Temp, FAnchors(0.0f, 0.58f), FVector2D::ZeroVector, FMargin(24.0f, 0.0f, 0.0f, 0.0f), 20)
		|| (bIncludeBadges && (!Mount(Bar, FAnchors(0.0f, 0.12f), FVector2D::ZeroVector, FMargin(24.0f, 0.0f, 0.0f, 0.0f), 20)
			|| !Mount(Modal, FAnchors(0.5f, 0.5f), FVector2D(0.5, 0.5), FMargin(0.0f), 55))))
	{
		for (UUserWidget* Widget : {static_cast<UUserWidget*>(Temp), static_cast<UUserWidget*>(Bar), static_cast<UUserWidget*>(Modal)})
		{
			if (Widget) { Widget->RemoveFromParent(); }
		}
		return FailMount(INVTEXT("WBP_TempBuildBar 或所选徽章控件无法加入玩家视口。"));
	}
	DirectorItemWidgets = {Temp};
	BadgeReplaceWidget = Modal;
	if (bIncludeBadges)
	{
		DirectorItemWidgets.Add(Bar);
		DirectorItemWidgets.Add(Modal);
		Badges->OnBadgesChanged.AddUniqueDynamic(this, &ACastlePlayerController::HandleItemBadgeChanged);
	}
	// 无待替换项时沿用 BeginPlay 已设置的游戏输入，避免再次捕获鼠标打断当前输入帧。
	RefreshModalInput();
	return true;
}

void ACastlePlayerController::HandleItemBadgeChanged()
{
	RefreshModalInput(true);
}

bool ACastlePlayerController::BindSkyIslandInput(const FKey& Key, FText& OutReason)
{
	if (!InputComponent || !Key.IsValid())
	{
		OutReason = INVTEXT("无法绑定空岛交互键，输入组件或按键配置无效。");
		UE_LOG(LogMoving_Castle, Error, TEXT("控制器 %s：%s"), *GetPathName(), *OutReason.ToString());
		return false;
	}
	// 非消费绑定使配置交互键继续下传给 Pawn；设计模式回调会退出，因此 E 仍可稳定用于上升。
	InputComponent->BindKey(Key, IE_Pressed, this, &ACastlePlayerController::InteractWithSkyIsland).bConsumeInput = false;
	// 默认 E 与离岛物件共用绑定，避免一次按键刚进岛又触发岛上物件。配置其他岛内交互键时，房间门仍用 E。
	if (Key != EKeys::E)
	{
		InputComponent->BindKey(EKeys::E, IE_Pressed, this, &ACastlePlayerController::InteractWithRoomPortal).bConsumeInput = false;
	}
	return true;
}

void ACastlePlayerController::InteractWithSkyIsland()
{
	// 设计模式的 E 专用于飞行上升，岛内交互统一由鼠标左键的主交互路由处理。
	if (ControlMode == ECastleControlMode::Design) { return; }
	auto* Director = GetWorld()->GetSubsystem<UCastleDirectorSubsystem>();
	if (!Director || bModalInputActive) { return; }
	const auto* Config = Director->GetConfig();
	if (Director->GetPhase() == ECastleDirectorPhase::Editing && Config && Config->SkyIslandInteractKey == EKeys::E)
	{
		// 验收岛在编辑阶段用自己的输入层处理同一个 E。该层已改为透传，仍保留原来的独占交互范围。
		if (!ActiveSkyIsland.IsValid()) { InteractWithRoomPortal(); }
		return;
	}
	if (Director->GetPhase() != ECastleDirectorPhase::SkyIsland) { return; }
	FVector Start, End;
	if (!TryGetDispatchAim(Start, End)) { return; }
	FText Reason;
	if (!Director->TryInteractWithSkyIsland(Start, End, Reason))
	{
		ShowDirectorMessage(Reason);
	}
}

void ACastlePlayerController::InteractWithRoomPortal()
{
	// 设计模式的 E 专用于飞行上升，房间门只由主交互点击路由访问。
	if (ControlMode == ECastleControlMode::Design) { return; }
	FVector Start, End;
	if (!TryGetDispatchAim(Start, End)) { return; }
	FText Reason;
	if (!TryInteractWithRoomPortalFromRay(Start, End, Reason) && !Reason.IsEmpty()) { ShowDirectorMessage(Reason); }
}

bool ACastlePlayerController::TryInteractWithRoomPortalFromRay(
	const FVector& Start, const FVector& End, FText& OutReason, bool* bOutHitPortal)
{
	OutReason = FText::GetEmpty();
	if (bOutHitPortal) { *bOutHitPortal = false; }
	auto* Director = GetWorld()->GetSubsystem<UCastleDirectorSubsystem>();
	if (!Director || Director->GetPhase() != ECastleDirectorPhase::Editing || bModalInputActive || bHoldingTemporaryHUDPointer) { return false; }
	FHitResult Hit;
	FCollisionQueryParams Params(SCENE_QUERY_STAT(CastleRoomPortalInteract), false, GetPawn());
	if (!GetWorld()->LineTraceSingleByChannel(Hit, Start, End, ECC_Visibility, Params)) { return false; }
	// 只有门体自身是目标。命中屋顶、墙面或被遮挡时不能通过房间 Actor 间接传送。
	auto* Portal = Cast<UCastleRoomTraitComponent>(Hit.GetComponent());
	if (Portal && bOutHitPortal) { *bOutHitPortal = true; }
	return Portal && Portal->TryInteractWithPortal(OutReason);
}

void ACastlePlayerController::CastleTestSkyIsland()
{
#if !UE_BUILD_SHIPPING
	auto* Director = GetWorld()->GetSubsystem<UCastleDirectorSubsystem>();
	FText Reason;
	if (!Director || !Director->TryEnterSkyIslandFixture(Reason)) { ShowDirectorMessage(Reason); }
#endif
}

void ACastlePlayerController::RefreshModalInput(const bool bForceRefresh)
{
	FCastleBadgeDefinition PendingBadge;
	const auto* Badges = UCastleBadgeSubsystem::GetForWorld(GetWorld());
	// 使用库存真相源，避免依赖多个动态委托监听者的刷新顺序。
	const bool bBadgeReplaceOpen = BadgeReplaceWidget && Badges && Badges->TryGetPendingBadge(PendingBadge);
	const bool bHigherModalOpen = Shop->IsShopOpen() || bRewardInputActive || bGameOverInputActive
		|| bBadgeReplaceOpen || !PresentationModals.IsEmpty();
	if (bHigherModalOpen) { RemoveControlSettingsWidget(); }
	const bool bNewOpen = bHigherModalOpen || ControlSettings != nullptr;
	if (bNewOpen) { RemoveBuildingDemolishWidget(); }
	if (bNewOpen || BuildingDemolishMenu || bHoldingTemporaryHUDPointer) { ClearHoverHighlight(); }
	// 普通商店的购买/刷新通知不改变开关，沿用旧行为，不重设模式或抢回焦点。
	if (bNewOpen == bModalInputActive && !bForceRefresh) { return; }
	if (bNewOpen != bModalInputActive)
	{
		bModalInputActive = bNewOpen;
		// 只由本方法持有一份忽略计数；奖励和商店交接绝不各自重复增减。
		SetIgnoreMoveInput(bNewOpen);
		SetIgnoreLookInput(bNewOpen);
	}
	bShowMouseCursor = bNewOpen || BuildingDemolishMenu || bHoldingTemporaryHUDPointer || ControlMode == ECastleControlMode::Design;
	// 游戏结束会在本帧暂停世界，必须立即清理目标，不能等下一帧控制器 Tick。
	FText EditReason;
	if (bNewOpen || BuildingDemolishMenu || bHoldingTemporaryHUDPointer || !IsCastleEditingAllowed(EditReason))
	{
		CurrentGridCursorTarget = FCastleGridCursorTarget();
		if (GridCursor) { GridCursor->HideCursor(); }
	}
	if (bGameOverInputActive)
	{
		FInputModeUIOnly Mode;
		if (DirectorFocusWidget) { Mode.SetWidgetToFocus(DirectorFocusWidget->TakeWidget()); }
		SetInputMode(Mode);
	}
	else if (bShowMouseCursor)
	{
		FInputModeGameAndUI Mode;
		Mode.SetHideCursorDuringCapture(false);
		Mode.SetLockMouseToViewportBehavior(EMouseLockMode::DoNotLock);
		if (bBadgeReplaceOpen) { Mode.SetWidgetToFocus(BadgeReplaceWidget->TakeWidget()); }
		else if (bRewardInputActive && DirectorFocusWidget) { Mode.SetWidgetToFocus(DirectorFocusWidget->TakeWidget()); }
		else if (!PresentationModals.IsEmpty()) { Mode.SetWidgetToFocus(PresentationModals.Last()->TakeWidget()); }
		else if (Shop->IsShopOpen() && ShopFocusWidget.IsValid()) { Mode.SetWidgetToFocus(ShopFocusWidget->TakeWidget()); }
		SetInputMode(Mode);
	}
	else
	{
		FInputModeGameOnly Mode;
		Mode.SetConsumeCaptureMouseDown(true);
		SetInputMode(Mode);
	}
}

void ACastlePlayerController::RegisterShopFocusWidget(UUserWidget& Widget)
{
	ShopFocusWidget = &Widget;
}

void ACastlePlayerController::UnregisterShopFocusWidget(const UUserWidget& Widget)
{
	if (ShopFocusWidget.Get() == &Widget) { ShopFocusWidget.Reset(); }
}

void ACastlePlayerController::ShowGameplayMessage(const FString& Message, bool bSuccess) const
{
	UE_LOG(LogMoving_Castle, Log, TEXT("城堡操作：%s"), *Message);
	// 录屏无屏显日志分支：屏蔽屏幕调试消息输出，仅保留日志记录。
	// if (GEngine != nullptr)
	// {
	// 	GEngine->AddOnScreenDebugMessage(20261108, 5.0f, bSuccess ? FColor::Cyan : FColor::Yellow, Message);
	// }
}

void ACastlePlayerController::CastleAddGold(int32 Amount)
{
	FText Reason;
	const bool bSuccess = Economy->TryAddGold(Amount, Reason);
	ShowGameplayMessage(bSuccess ? FString::Printf(TEXT("已增加 %d 金币，余额 %d。"), Amount, Economy->GetGold()) : Reason.ToString(), bSuccess);
}

void ACastlePlayerController::CastleSpendGold(int32 Amount)
{
	FText Reason;
	const bool bSuccess = Economy->TrySpendGold(Amount, Reason);
	ShowGameplayMessage(bSuccess ? FString::Printf(TEXT("已扣除 %d 金币，余额 %d。"), Amount, Economy->GetGold()) : Reason.ToString(), bSuccess);
}

void ACastlePlayerController::CastleSpawnEnemy(const FString& EnemyType, int32 WaveCount)
{
	const auto Reject = [this](const FString& Message)
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("CastleSpawnEnemy：%s"), *Message);
		ShowGameplayMessage(Message, false);
	};
	// 名称就是资产契约中的四个公开兵种，不按未知输入猜测配置。
	if (EnemyType != TEXT("LavaGoliath") && EnemyType != TEXT("LavaPup")
		&& EnemyType != TEXT("MiasmaWelp") && EnemyType != TEXT("ShadowSwarm"))
	{
		Reject(TEXT("未知类型。用法：CastleSpawnEnemy LavaGoliath|LavaPup|MiasmaWelp|ShadowSwarm [正整数波数]"));
		return;
	}
	if (WaveCount <= 0 || (EnemyType == TEXT("ShadowSwarm") && WaveCount > MAX_int32 / 8))
	{
		Reject(TEXT("波数必须是正整数，且总实体数量不得溢出。"));
		return;
	}
	FVector Target;
	UCastleMainTowerSubsystem* Main = GetWorld()->GetSubsystem<UCastleMainTowerSubsystem>();
	if (!Main || !Main->GetMainTowerTargetLocation(Target))
	{
		Reject(TEXT("当前世界没有存活主塔，无法在外圈圆环生成敌人。"));
		return;
	}
	const FString AssetPath = TEXT("/Game/MovingCastle/Mass/DA_MassEnemy_") + EnemyType;
	UMassEntityConfigAsset* Configuration = LoadObject<UMassEntityConfigAsset>(nullptr, *AssetPath);
	if (!Configuration)
	{
		Reject(FString::Printf(TEXT("敌人资产 %s 缺失或加载失败。"), *AssetPath));
		return;
	}
	// 延迟生成 Actor，先设置禁用 BeginPlay 自动生成，再完成生命周期，避免误刷默认测试兵。
	ACastleMassEnemySpawner* Spawner = GetWorld()->SpawnActorDeferred<ACastleMassEnemySpawner>(
		ACastleMassEnemySpawner::StaticClass(), FTransform::Identity, this, nullptr, ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
	if (!Spawner)
	{
		Reject(TEXT("无法创建敌人批量生成器。"));
		return;
	}
	Spawner->bSpawnOnBeginPlay = false;
	Spawner->Configuration = Configuration;
	Spawner->Count = WaveCount;
	Spawner->InnerRadius = 1800.0f;
	Spawner->OuterRadius = 2300.0f;
	Spawner->RandomSeed = FMath::Rand();
	if (EnemyType == TEXT("ShadowSwarm"))
	{
		Spawner->MinClusterCount = 6;
		Spawner->MaxClusterCount = 8;
		Spawner->ClusterSpreadRadius = 120.0f;
	}
	Spawner->FinishSpawning(FTransform::Identity);
	if (!Spawner->SpawnUnits())
	{
		Reject(FString::Printf(TEXT("%s 批量生成失败，详见日志。"), *AssetPath));
		Spawner->Destroy();
		return;
	}
	EnemyPreviewSpawners.Add(Spawner);
	ShowGameplayMessage(FString::Printf(TEXT("已生成 %s：%d 波，%d 只，主塔外圈 1800~2300 cm。"),
		*EnemyType, WaveCount, Spawner->SpawnedUnits.Num()), true);
}
