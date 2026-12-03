// Copyright Epic Games, Inc. All Rights Reserved.

#include "CastleBuildBarWidget.h"

#include "Blueprint/WidgetTree.h"
#include "Castle/Combat/CastleCombatSubsystem.h"
#include "Castle/Dialogue/CastleDialogueSubsystem.h"
#include "Castle/Director/CastleDirectorSubsystem.h"
#include "Castle/UI/Common/CastleHUDControls.h"
#include "CastleBackpackComponent.h"
#include "CastleBoard.h"
#include "CastleBuildBarSlotWidget.h"
#include "CastleBuildingDefinition.h"
#include "CastlePlayerController.h"
#include "CastleGachaComponent.h"
#include "Components/Image.h"
#include "Components/TextBlock.h"
#include "Engine/GameInstance.h"
#include "Kismet/GameplayStatics.h"
#include "Moving_Castle.h"
#include "Units/Navigation/Interaction/CastlePatrolRoute.h"

namespace
{
	/** 角标数字不属于卡牌属性；定义、等级、颜色、稀有度或特质变化会使相应槽位换牌。 */
	bool IsSameCard(const FCastleBuildingDescriptor& Left, const FCastleBuildingDescriptor& Right)
	{
		return Left.Definition == Right.Definition && Left.Level == Right.Level
			&& Left.Color == Right.Color && Left.Rarity == Right.Rarity;
	}
}

void UCastleBuildBarWidget::NativeConstruct()
{
	Super::NativeConstruct();
	bReady = false;

	// 直接读取与原背包 UI 相同的棋盘，不维护第二份库存或选择状态。
	Controller = Cast<ACastlePlayerController>(GetOwningPlayer());
	const ACastleBoard* Board = Cast<ACastleBoard>(UGameplayStatics::GetActorOfClass(this, ACastleBoard::StaticClass()));
	if (!Controller.IsValid() || !IsValid(Board) || !IsValid(Board->PrototypeBackpack))
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("建造栏 WBP %s 初始化失败：缺少城堡控制器或棋盘背包（棋盘 %s）。"),
			*GetClass()->GetPathName(), *GetNameSafe(Board));
		SetVisibility(ESlateVisibility::Collapsed);
		return;
	}
	Backpack = Board->PrototypeBackpack;
	DisplayedCapacity = INDEX_NONE;
	bReady = ValidatePresentation() && SyncBackpack();
	if (bReady)
	{
		// 卡槽只报告索引，选牌提交仍由控制器校验背包和模态状态。
		const auto Slots = GetSlots();
		for (int32 Index = 0; Index < Slots.Num(); ++Index)
		{
			Slots[Index]->SetSlotIndex(Index);
			Slots[Index]->OnSlotClicked.AddUObject(this, &UCastleBuildBarWidget::HandleBuildBarSlotClicked);
		}
	}
	EnsureModeBindings();
	RefreshScreenVisibility();
}

void UCastleBuildBarWidget::NativeTick(const FGeometry& MyGeometry, float InDeltaTime)
{
	Super::NativeTick(MyGeometry, InDeltaTime);
	if (!bReady)
	{
		return;
	}
	EnsureModeBindings();
	RefreshScreenVisibility();
	if (!SyncBackpack())
	{
		bReady = false;
		SetVisibility(ESlateVisibility::Collapsed);
	}
}

void UCastleBuildBarWidget::NativeDestruct()
{
	for (UCastleBuildBarSlotWidget* BuildBarSlot : GetSlots())
	{
		if (IsValid(BuildBarSlot)) { BuildBarSlot->OnSlotClicked.RemoveAll(this); }
	}
	if (UCastleDirectorSubsystem* Director = BoundDirector.Get())
	{
		Director->OnDirectorPhaseChanged.Remove(DirectorPhaseHandle);
		BoundDirector.Reset();
	}
	if (ACastlePatrolRoute* Route = BoundPatrolRoute.Get())
	{
		Route->OnEditingStateChanged.Remove(PatrolEditingHandle);
		BoundPatrolRoute.Reset();
	}
	if (UCastleGachaComponent* Shop = BoundShop.Get())
	{
		Shop->OnGachaChanged.RemoveDynamic(this, &UCastleBuildBarWidget::HandleShopChanged);
		BoundShop.Reset();
	}
	if (UCastleDialogueSubsystem* Dialogue = BoundDialogue.Get())
	{
		Dialogue->OnDialogueActivityChanged.Remove(DialogueActivityHandle);
		BoundDialogue.Reset();
	}
	Super::NativeDestruct();
}

void UCastleBuildBarWidget::EnsureModeBindings()
{
	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}
	if (!BoundDirector.IsValid())
	{
		if (UCastleDirectorSubsystem* Director = World->GetSubsystem<UCastleDirectorSubsystem>())
		{
			BoundDirector = Director;
			DirectorPhaseHandle = Director->OnDirectorPhaseChanged.AddUObject(this, &UCastleBuildBarWidget::HandleDirectorPhaseChanged);
		}
	}
	if (!BoundPatrolRoute.IsValid())
	{
		if (ACastlePatrolRoute* Route = Cast<ACastlePatrolRoute>(UGameplayStatics::GetActorOfClass(World, ACastlePatrolRoute::StaticClass())))
		{
			BoundPatrolRoute = Route;
			PatrolEditingHandle = Route->OnEditingStateChanged.AddUObject(this, &UCastleBuildBarWidget::HandlePatrolEditingChanged);
		}
	}
	if (!BoundShop.IsValid() && Controller.IsValid() && IsValid(Controller->GetGacha()))
	{
		BoundShop = Controller->GetGacha();
		BoundShop->OnGachaChanged.AddUniqueDynamic(this, &UCastleBuildBarWidget::HandleShopChanged);
	}
	if (!BoundDialogue.IsValid())
	{
		// 折叠的 UMG 控件可能停止 Tick，显隐由对话开始、结束和取消事件直接驱动。
		if (UGameInstance* GameInstance = World->GetGameInstance())
		{
			if (auto* Dialogue = GameInstance->GetSubsystem<UCastleDialogueSubsystem>())
			{
				BoundDialogue = Dialogue;
				DialogueActivityHandle = Dialogue->OnDialogueActivityChanged.AddUObject(
					this, &UCastleBuildBarWidget::RefreshScreenVisibility);
			}
		}
	}
}

bool UCastleBuildBarWidget::ShouldDisplayInCurrentScreen() const
{
	// 对话与建造栏共用视口底部。对话结束时仍检查商店、路径和战斗状态。
	if (BoundDialogue.IsValid() && BoundDialogue->IsDialoguePlaying())
	{
		return false;
	}
	// 透景房间商店打开时自带 10 格备战席，此时隐藏建造栏避免底部重影。
	if ((BoundShop.IsValid() && BoundShop->IsGachaOpen()) || (Controller.IsValid() && Controller->IsInventoryOpen()))
	{
		return false;
	}
	// 路径编辑界面底部居中留空；建造栏只在主塔建造页和空岛游览期间展示。
	if (BoundPatrolRoute.IsValid() && BoundPatrolRoute->IsEditing())
	{
		return false;
	}
	const UCastleDirectorSubsystem* Director = BoundDirector.IsValid()
		? BoundDirector.Get()
		: (GetWorld() ? GetWorld()->GetSubsystem<UCastleDirectorSubsystem>() : nullptr);
	if (IsValid(Director) && Director->IsRunning())
	{
		const ECastleDirectorPhase Phase = Director->GetPhase();
		return Phase == ECastleDirectorPhase::Editing || Phase == ECastleDirectorPhase::SkyIsland;
	}
	const UCastleCombatSubsystem* Combat = GetWorld() ? GetWorld()->GetSubsystem<UCastleCombatSubsystem>() : nullptr;
	return !(IsValid(Combat) && Combat->IsBattleActive());
}

void UCastleBuildBarWidget::RefreshScreenVisibility()
{
	// 根容器保留自身鼠标命中穿透，让内层卡槽可以接收点击选择。
	SetVisibility((bReady && ShouldDisplayInCurrentScreen()) ? ESlateVisibility::SelfHitTestInvisible : ESlateVisibility::Collapsed);
}

void UCastleBuildBarWidget::HandleDirectorPhaseChanged(const ECastleDirectorPhase NewPhase)
{
	RefreshScreenVisibility();
}

void UCastleBuildBarWidget::HandlePatrolEditingChanged(const bool bIsEditing)
{
	RefreshScreenVisibility();
}

void UCastleBuildBarWidget::HandleBuildBarSlotClicked(const int32 SlotIndex)
{
	if (!Controller.IsValid())
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("建造栏 WBP %s 点击卡槽 %d 失败：玩家控制器已失效。"),
			*GetClass()->GetPathName(), SlotIndex + 1);
		return;
	}
	Controller->SelectBackpackSlotFromBuildBar(SlotIndex);
}

void UCastleBuildBarWidget::HandleShopChanged()
{
	RefreshScreenVisibility();
}

TStaticArray<UCastleBuildBarSlotWidget*, 10> UCastleBuildBarWidget::GetSlots() const
{
	return {Slot01, Slot02, Slot03, Slot04, Slot05, Slot06, Slot07, Slot08, Slot09, Slot10};
}

bool UCastleBuildBarWidget::ValidatePresentation() const
{
	if (!IsValid(WidgetTree) || !CastleHUDControls::HasHUDFont(BuildBarStatus)
		|| !CastleHUDControls::HasHUDKitBrush(DeckPanel, TEXT("Panel_Tray"), 16, 160, 80))
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("建造栏 WBP %s 的九宫格托盘、控件树或状态字体无效。"), *GetClass()->GetPathName());
		return false;
	}
	const auto Slots = GetSlots();
	for (int32 Index = 0; Index < Slots.Num(); ++Index)
	{
		if (!IsValid(Slots[Index]) || !Slots[Index]->ValidatePresentation())
		{
			UE_LOG(LogMoving_Castle, Error, TEXT("建造栏 WBP %s 的 Slot%02d 缺失或配置无效。"), *GetClass()->GetPathName(), Index + 1);
			return false;
		}

		// 徽章是快捷键提示，与词条值独立；与子槽位一样在 WBP 中按固定键位命名。
		const FName BadgeName(*FString::Printf(TEXT("HotkeyBadge%02d"), Index + 1));
		const UTextBlock* Badge = WidgetTree->FindWidget<UTextBlock>(BadgeName);
		if (!CastleHUDControls::HasHUDFont(Badge) || Badge->GetText().ToString() != FString::FromInt((Index + 1) % 10))
		{
			UE_LOG(LogMoving_Castle, Error, TEXT("建造栏 WBP %s 缺少有效键位角标 %s。"),
				*GetClass()->GetPathName(), *BadgeName.ToString());
			return false;
		}
	}
	return true;
}

bool UCastleBuildBarWidget::SyncBackpack()
{
	if (!Backpack.IsValid() || !Controller.IsValid())
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("建造栏 WBP %s 同步失败：棋盘背包或玩家控制器已失效。"), *GetClass()->GetPathName());
		return false;
	}

	const auto Slots = GetSlots();
	constexpr int32 Capacity = UCastleBackpackComponent::HotbarSize;
	const auto& Cards = Backpack->GetInventory().Hotbar;
	const int32 Selection = Controller->GetSelectedHotbarIndex();
	if (Slots.Num() != Capacity || Cards.Num() != Capacity)
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("建造栏 WBP %s 无法显示背包 %s：卡牌 %d、容量 %d、WBP 键位 %d。"),
			*GetClass()->GetPathName(), *Backpack->GetPathName(), Cards.Num(), Capacity, Slots.Num());
		return false;
	}

	const bool bFirstSync = DisplayedCapacity == INDEX_NONE;
	bool bPresentationChanged = bFirstSync || Capacity != DisplayedCapacity || Selection != DisplayedSelection;
	for (int32 Index = 0; Index < Slots.Num(); ++Index)
	{
		const FCastleBuildingDescriptor* Card = Cards[Index].IsEmpty() ? nullptr : &Cards[Index].Descriptor;
		const bool bHadCard = DisplayedCards.IsValidIndex(Index) && DisplayedCards[Index].Definition != nullptr;
		const bool bCardChanged = bFirstSync || (Card != nullptr) != bHadCard
			|| (Card != nullptr && bHadCard && (!IsSameCard(*Card, DisplayedCards[Index]) || DisplayedCounts[Index] != Cards[Index].Count));
		if (bCardChanged && !Slots[Index]->SetCard(Card, Cards[Index].Count))
		{
			UE_LOG(LogMoving_Castle, Error, TEXT("建造栏 WBP %s 同步 Slot%02d 失败。"), *GetClass()->GetPathName(), Index + 1);
			return false;
		}
		if (bCardChanged || Selection != DisplayedSelection)
		{
			Slots[Index]->SetSelected(Selection == Index);
		}
		bPresentationChanged |= bCardChanged;
	}

	if (bPresentationChanged)
	{
		// 空槽选中时保留高亮，状态栏显示已占用快捷栏槽位数。
		const int32 StackCount = Cards.FilterByPredicate([](const FCastleInventorySlot& CardStack) { return !CardStack.IsEmpty(); }).Num();
		BuildBarStatus->SetText(Cards.IsValidIndex(Selection) && !Cards[Selection].IsEmpty()
			? FText::Format(NSLOCTEXT("CastleBuildBar", "SelectedStatus", "建造  {0}/{1}   ·   {2}"),
				StackCount, Capacity, Cards[Selection].Descriptor.Definition->DisplayName)
			: FText::Format(NSLOCTEXT("CastleBuildBar", "EmptyStatus", "建造  {0}/{1}"), StackCount, Capacity));
		DisplayedCards = Backpack->GetItems();
		DisplayedCounts.Reset(Capacity);
		for (const FCastleInventorySlot& CardStack : Cards) { DisplayedCounts.Add(CardStack.Count); }
		DisplayedCapacity = Capacity;
		DisplayedSelection = Selection;
	}
	return true;
}
