// Copyright Epic Games, Inc. All Rights Reserved.

#include "CastleShopBenchSlotWidget.h"
#include "CastleAffixTypes.h"

#include "Blueprint/WidgetBlueprintLibrary.h"
#include "Castle/UI/Common/CastleHUDCardArt.h"
#include "Castle/UI/Common/CastleHUDControls.h"
#include "Castle/UI/Shop/CastleShopSellDragDropOperation.h"
#include "CastleBuildingDefinition.h"
#include "CastleBuildingPreviewWidget.h"
#include "Components/Image.h"
#include "Components/TextBlock.h"
#include "Components/WidgetSwitcher.h"
#include "InputCoreTypes.h"
#include "Moving_Castle.h"

void UCastleShopBenchSlotWidget::NativeOnInitialized()
{
	Super::NativeOnInitialized();
	SetIsFocusable(false);
}

bool UCastleShopBenchSlotWidget::ValidatePresentation() const
{
	if (!CastleHUDCardArt::ValidateFrames(CardFrames) || !CastleHUDCardArt::ValidateThumbs(CardThumbs)
		|| !CastleHUDControls::HasHUDKitBrush(SlotEmptyBg, TEXT("Card_Empty")))
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("商店备战席槽位 WBP %s 缺少有效卡框或建筑缩略图。"),
			*GetClass()->GetPathName());
		return false;
	}
	if (!CastleHUDControls::HasHUDFont(HotkeyText)
		|| !CastleHUDControls::HasHUDFont(CardBadgeText) || !CastleHUDControls::HasHUDFont(SellPriceText))
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("商店备战席槽位 WBP %s 缺少必需控件绑定。"), *GetClass()->GetPathName());
		return false;
	}
	return true;
}

bool UCastleShopBenchSlotWidget::ConfigureBenchSlot(const int32 InSlotIndex, const FCastleBuildingDescriptor* Card,
	const bool bCanQuoteSell, const int32 InSellPrice, const FText& QuoteFailureReason)
{
	if (!ValidatePresentation())
	{
		return false;
	}

	SlotIndex = InSlotIndex;
	const int32 KeyDigit = (InSlotIndex == 9) ? 0 : (InSlotIndex + 1);
	HotkeyText->SetText(FText::AsNumber(KeyDigit));

	if (Card == nullptr)
	{
		// 空槽只绘制占位框，不参与卡牌悬停或出售交互。
		SetVisibility(ESlateVisibility::SelfHitTestInvisible);
		bHasCard = false;
		bCanSell = false;
		QuotedSellPrice = 0;
		CachedDescriptor = FCastleBuildingDescriptor();
		CardFrames->SetVisibility(ESlateVisibility::Collapsed);
		SlotEmptyBg->SetVisibility(ESlateVisibility::HitTestInvisible);
		CardThumbs->SetVisibility(ESlateVisibility::Collapsed);
		CardBadgeText->SetVisibility(ESlateVisibility::Collapsed);
		SellPriceText->SetVisibility(ESlateVisibility::Collapsed);
		SetToolTipText(FText::GetEmpty());
		return true;
	}

	FText Reason;
	if (!Card->Validate(Reason))
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("商店备战席 %s 的槽位 %d 卡牌无效：%s。"),
			*GetClass()->GetPathName(), InSlotIndex, *Reason.ToString());
		return false;
	}
	const int32 Frame = CastleHUDCardArt::GetFrameIndex(Card->Color);
	const int32 Thumb = CastleHUDCardArt::GetThumbIndex(Card->GetBuildingType());
	if (Frame == INDEX_NONE || Thumb == INDEX_NONE)
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("商店备战席 %s 的槽位 %d 缺少建筑 %s 的颜色或缩略图映射。"),
			*GetClass()->GetPathName(), InSlotIndex, *GetPathNameSafe(Card->Definition.Get()));
		return false;
	}
	CardFrames->SetActiveWidgetIndex(Frame);
	CardThumbs->SetActiveWidgetIndex(Thumb);

	bHasCard = true;
	bCanSell = bCanQuoteSell;
	QuotedSellPrice = bCanQuoteSell ? InSellPrice : 0;
	CachedDescriptor = *Card;

	// 备战席蓝图里的槽位默认自身不参与命中。填入卡牌后由槽位本身接收鼠标按下和拖拽检测。
	SetVisibility(ESlateVisibility::Visible);
	CardFrames->SetVisibility(ESlateVisibility::HitTestInvisible);
	SlotEmptyBg->SetVisibility(ESlateVisibility::Collapsed);
	CardThumbs->SetVisibility(ESlateVisibility::HitTestInvisible);
	// 标签色表示稀有度，玩法色卡框仍独立由旧切图提供。
	FLinearColor RarityColor = FLinearColor::White;
	const bool bHasAffix = CastleAffixRules::DoesBuildingHaveAffix(Card->GetBuildingType());
	if (bHasAffix && !CastleAffixRules::TryGetRarityFrameColor(Card->Rarity, RarityColor))
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("卡牌 %s 的稀有度配色无效。"), *GetPathNameSafe(Card->Definition.Get()));
		return false;
	}
	CardBadgeText->SetColorAndOpacity(FSlateColor(RarityColor));
	CardBadgeText->SetText(bHasAffix
		? FText::Format(INVTEXT("{0} · Lv{1}"), CastleAffixRules::GetAffixValueForRarity(Card->Rarity), Card->Level)
		: FText::Format(INVTEXT("Lv{0}"), Card->Level));
	CardBadgeText->SetVisibility(ESlateVisibility::HitTestInvisible);

	if (bCanQuoteSell)
	{
		SellPriceText->SetText(FText::Format(NSLOCTEXT("CastleShopBench", "SellPrice", "+{0}"),
			FText::AsNumber(InSellPrice)));
		SellPriceText->SetColorAndOpacity(FSlateColor(FLinearColor(0.98f, 0.85f, 0.44f, 1.0f)));
		SetToolTipText(FText::GetEmpty());
	}
	else
	{
		SellPriceText->SetText(NSLOCTEXT("CastleShopBench", "QuoteFailed", "不可售"));
		SellPriceText->SetColorAndOpacity(FSlateColor(FLinearColor(0.95f, 0.38f, 0.34f, 1.0f)));
		SetToolTipText(QuoteFailureReason);
	}
	SellPriceText->SetVisibility(ESlateVisibility::HitTestInvisible);
	return true;
}

void UCastleShopBenchSlotWidget::NativeOnMouseEnter(const FGeometry& InGeometry, const FPointerEvent& InMouseEvent)
{
	Super::NativeOnMouseEnter(InGeometry, InMouseEvent);
	if (bHasCard && SlotIndex != INDEX_NONE)
	{
		OnBenchHovered.Broadcast(SlotIndex, true);
	}
}

void UCastleShopBenchSlotWidget::NativeOnMouseLeave(const FPointerEvent& InMouseEvent)
{
	Super::NativeOnMouseLeave(InMouseEvent);
	if (SlotIndex != INDEX_NONE)
	{
		OnBenchHovered.Broadcast(SlotIndex, false);
	}
}

FReply UCastleShopBenchSlotWidget::NativeOnMouseButtonDown(const FGeometry& InGeometry, const FPointerEvent& InMouseEvent)
{
	if (!bHasCard || SlotIndex == INDEX_NONE)
	{
		return Super::NativeOnMouseButtonDown(InGeometry, InMouseEvent);
	}
	// 右键快速出售当前备战席卡牌。
	if (InMouseEvent.GetEffectingButton() == EKeys::RightMouseButton)
	{
		OnBenchSellRequested.Broadcast(SlotIndex);
		return FReply::Handled();
	}
	// 左键按下开启拖拽检测，拖出后唤起底部货币战争风格出售回收遮罩。
	if (InMouseEvent.GetEffectingButton() == EKeys::LeftMouseButton && bCanSell)
	{
		return UWidgetBlueprintLibrary::DetectDragIfPressed(InMouseEvent, this, EKeys::LeftMouseButton).NativeReply;
	}
	return Super::NativeOnMouseButtonDown(InGeometry, InMouseEvent);
}

void UCastleShopBenchSlotWidget::NativeOnDragDetected(const FGeometry& InGeometry, const FPointerEvent& InMouseEvent,
	UDragDropOperation*& OutOperation)
{
	Super::NativeOnDragDetected(InGeometry, InMouseEvent, OutOperation);
	if (!bHasCard || !bCanSell || SlotIndex == INDEX_NONE)
	{
		return;
	}

	UCastleShopSellDragDropOperation* DragOp = NewObject<UCastleShopSellDragDropOperation>(this);
	if (!IsValid(DragOp))
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("备战席槽位 %d 创建拖拽出售操作失败。"), SlotIndex);
		return;
	}
	DragOp->BackpackSlotIndex = SlotIndex;
	DragOp->Descriptor = CachedDescriptor;
	DragOp->QuotedSellPrice = QuotedSellPrice;
	DragOp->Pivot = EDragPivot::CenterCenter;

	// 保留原随鼠标移动的出售拖影，备战席本身显示静态缩略图。
	UCastleBuildingPreviewWidget* DragVisual = CreateWidget<UCastleBuildingPreviewWidget>(GetOwningPlayer());
	if (IsValid(DragVisual))
	{
		DragVisual->SetBuildingDescriptor(CachedDescriptor);
		DragVisual->SetRenderScale(FVector2D(1.15f, 1.15f));
		DragOp->DefaultDragVisual = DragVisual;
	}

	OutOperation = DragOp;
	OnBenchDragStarted.Broadcast(SlotIndex, CachedDescriptor, QuotedSellPrice);
}

void UCastleShopBenchSlotWidget::NativeOnDragCancelled(const FDragDropEvent& InDragDropEvent,
	UDragDropOperation* InOperation)
{
	Super::NativeOnDragCancelled(InDragDropEvent, InOperation);
	OnBenchDragEnded.Broadcast();
}
