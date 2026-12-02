// Copyright Epic Games, Inc. All Rights Reserved.

#include "CastleBuildBarSlotWidget.h"
#include "CastleAffixTypes.h"
#include "CastleBuildingDefinition.h"

#include "Castle/UI/Common/CastleHUDCardArt.h"
#include "Castle/UI/Common/CastleHUDControls.h"
#include "CastleGameplayTypes.h"
#include "Components/Image.h"
#include "Components/TextBlock.h"
#include "Components/WidgetSwitcher.h"
#include "Input/Events.h"
#include "Moving_Castle.h"

bool UCastleBuildBarSlotWidget::ValidatePresentation() const
{
	if (!CastleHUDCardArt::ValidateFrames(CardFrames) || !CastleHUDCardArt::ValidateThumbs(CardThumbs)
		|| !CastleHUDControls::HasHUDKitBrush(EmptyFrame, TEXT("Card_Empty"))
		|| !CastleHUDControls::HasHUDKitBrush(SelectedFrame, TEXT("Card_Selected"))
		|| !CastleHUDControls::HasHUDFont(CardStats))
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("建造槽位 WBP %s 的卡框、Thumb 切图或标签字体无效。"), *GetClass()->GetPathName());
		return false;
	}
	return true;
}

bool UCastleBuildBarSlotWidget::SetCard(const FCastleBuildingDescriptor* Card)
{
	if (!ValidatePresentation())
	{
		return false;
	}
	if (Card)
	{
		FText Reason;
		if (!Card->Validate(Reason))
		{
			UE_LOG(LogMoving_Castle, Error, TEXT("建造槽位 WBP %s 无法显示卡牌：%s。"),
				*GetClass()->GetPathName(), *Reason.ToString());
			return false;
		}
		const int32 Frame = CastleHUDCardArt::GetFrameIndex(Card->Color);
		const int32 Thumb = CastleHUDCardArt::GetThumbIndex(Card->GetBuildingType());
		if (Frame == INDEX_NONE || Thumb == INDEX_NONE)
		{
			UE_LOG(LogMoving_Castle, Error, TEXT("建造槽位 WBP %s 缺少建筑类型 %d、颜色 %d 的切图映射。"),
				*GetClass()->GetPathName(), static_cast<int32>(Card->GetBuildingType()), static_cast<int32>(Card->Color));
			return false;
		}
		// 选框、卡牌标签、房间图与卡框分别绘制，选中不会覆盖玩法色。
		CardFrames->SetActiveWidgetIndex(Frame);
		CardThumbs->SetActiveWidgetIndex(Thumb);
		// 标签色表示稀有度，玩法色卡框仍独立由旧切图提供。
	FLinearColor RarityColor = FLinearColor::White;
	const bool bHasAffix = CastleAffixRules::DoesBuildingHaveAffix(Card->GetBuildingType());
	if (bHasAffix && !CastleAffixRules::TryGetRarityFrameColor(Card->Rarity, RarityColor))
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("卡牌 %s 的稀有度配色无效。"), *GetPathNameSafe(Card->Definition.Get()));
		return false;
	}
	CardStats->SetColorAndOpacity(FSlateColor(RarityColor));
	CardStats->SetText(bHasAffix
		? FText::Format(INVTEXT("{0} · Lv{1}"), CastleAffixRules::GetAffixValueForRarity(Card->Rarity), Card->Level)
		: FText::Format(INVTEXT("Lv{0}"), Card->Level));

	}

	bHasCard = Card != nullptr;
	const ESlateVisibility FilledVisibility = bHasCard ? ESlateVisibility::HitTestInvisible : ESlateVisibility::Collapsed;
	CardFrames->SetVisibility(FilledVisibility);
	CardThumbs->SetVisibility(FilledVisibility);
	CardStats->SetVisibility(FilledVisibility);
	EmptyFrame->SetVisibility(bHasCard ? ESlateVisibility::Collapsed : ESlateVisibility::HitTestInvisible);
	return true;
}

void UCastleBuildBarSlotWidget::SetSelected(bool bSelected)
{
	// 即使库存变化早于按键更新，也不显示不存在的牌的选框。
	SelectedFrame->SetVisibility(bHasCard && bSelected ? ESlateVisibility::HitTestInvisible : ESlateVisibility::Collapsed);
}

FReply UCastleBuildBarSlotWidget::NativeOnMouseButtonDown(const FGeometry& InGeometry, const FPointerEvent& InMouseEvent)
{
	if (InMouseEvent.GetEffectingButton() != EKeys::LeftMouseButton)
	{
		return Super::NativeOnMouseButtonDown(InGeometry, InMouseEvent);
	}
	// 空槽消费左键，阻止 HUD 区域中的点击继续触发世界交互。
	if (bHasCard)
	{
		if (SlotIndex == INDEX_NONE)
		{
			UE_LOG(LogMoving_Castle, Error, TEXT("建造槽位 WBP %s 收到卡牌点击，但父建造栏尚未分配槽位索引。"), *GetClass()->GetPathName());
			return FReply::Handled();
		}
		OnSlotClicked.Broadcast(SlotIndex);
	}
	return FReply::Handled();
}
