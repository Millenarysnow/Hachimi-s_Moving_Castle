// Copyright Epic Games, Inc. All Rights Reserved.

#include "Gacha/CastleGachaWidget.h"

#include "CastleBackpackComponent.h"
#include "CastleBoard.h"
#include "CastleBuildingDefinition.h"
#include "CastleEconomyComponent.h"
#include "CastleGachaComponent.h"
#include "CastlePlayerController.h"
#include "Castle/UI/Cards/CastleCardDetailWidget.h"
#include "Castle/UI/Cards/CastleShopCardWidget.h"
#include "Castle/UI/Common/CastleHUDControls.h"
#include "Components/Button.h"
#include "Components/Image.h"
#include "Components/SizeBox.h"
#include "Components/TextBlock.h"
#include "Components/UniformGridPanel.h"
#include "Moving_Castle.h"

bool UCastleGachaWidget::ValidatePresentation() const
{
	const bool bBound = SingleButton && TenButton && CloseButton && BottomCloseButton && FoilButton && PeekButton
		&& DrawControls && ResultsGrid && SingleResult && CardDetail && CardDetail->ValidatePresentation()
		&& CastleHUDControls::HasHUDKitBrush(HeaderBg, TEXT("Panel_Ink"), 16, 160, 80)
		&& CastleHUDControls::HasHUDKitBrush(ControlsBg, TEXT("Panel_Tray"), 16, 160, 80)
		&& CastleHUDControls::HasHUDKitBrush(PeekIcon, TEXT("Icon_peek"));
	if (bBound)
	{
		for (const UTextBlock* Label : {GoldText.Get(), FreeText.Get(), SingleLabel.Get(), TenLabel.Get(),
			FoilLabel.Get(), ProbabilityText.Get(), StatusText.Get()})
		{
			if (!CastleHUDControls::HasHUDFont(Label))
			{
				UE_LOG(LogMoving_Castle, Error, TEXT("抽卡 WBP %s 的标签 %s 或字体无效。"), *GetClass()->GetPathName(), *GetNameSafe(Label));
				return false;
			}
		}
		return true;
	}
	UE_LOG(LogMoving_Castle, Error, TEXT("抽卡 WBP %s 缺少结果区、操作区、按钮、详情或 HUDKit 切图。"), *GetClass()->GetPathName());
	return false;
}

bool UCastleGachaWidget::BindGacha(UCastleGachaComponent* InGacha, UCastleEconomyComponent* InEconomy)
{
	if (!IsValid(InGacha) || !IsValid(InEconomy) || !ValidatePresentation())
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("抽卡 WBP %s 缺少有效的抽卡组件、账户或布局。"), *GetClass()->GetPathName());
		return false;
	}
	Gacha = InGacha;
	Economy = InEconomy;
	SetIsFocusable(true);
	SingleButton->OnClicked.AddUniqueDynamic(this, &UCastleGachaWidget::DrawSingle);
	TenButton->OnClicked.AddUniqueDynamic(this, &UCastleGachaWidget::DrawTen);
	CloseButton->OnClicked.AddUniqueDynamic(this, &UCastleGachaWidget::Close);
	BottomCloseButton->OnClicked.AddUniqueDynamic(this, &UCastleGachaWidget::Close);
	FoilButton->OnClicked.AddUniqueDynamic(this, &UCastleGachaWidget::ToggleFoil);
	PeekButton->OnPressed.AddUniqueDynamic(this, &UCastleGachaWidget::PeekPressed);
	PeekButton->OnReleased.AddUniqueDynamic(this, &UCastleGachaWidget::PeekReleased);
	Gacha->OnGachaChanged.AddUniqueDynamic(this, &UCastleGachaWidget::Refresh);
	Economy->OnGoldChanged.AddUniqueDynamic(this, &UCastleGachaWidget::OnGoldChanged);
	Refresh();
	return true;
}

void UCastleGachaWidget::NativeDestruct()
{
	CancelInspection();
	if (Gacha) { Gacha->OnGachaChanged.RemoveDynamic(this, &UCastleGachaWidget::Refresh); }
	if (Economy) { Economy->OnGoldChanged.RemoveDynamic(this, &UCastleGachaWidget::OnGoldChanged); }
	Super::NativeDestruct();
}

FReply UCastleGachaWidget::NativeOnKeyDown(const FGeometry& Geometry, const FKeyEvent& Event)
{
	if (Event.GetKey() == EKeys::B || Event.GetKey() == EKeys::Escape)
	{
		if (!Event.IsRepeat()) { Close(); }
		return FReply::Handled();
	}
	if (Event.GetKey() == EKeys::Tab) { return FReply::Handled(); }
	return Super::NativeOnKeyDown(Geometry, Event);
}

void UCastleGachaWidget::Refresh()
{
	const bool bOpen = Gacha->IsGachaOpen();
	SetVisibility(bOpen ? ESlateVisibility::Visible : ESlateVisibility::Collapsed);
	CancelInspection();
	CardDetail->HideDetail();
	Hovered.Reset();
	ResultsGrid->ClearChildren();
	SingleResult->ClearChildren();
	ResultCards.Reset();
	PeekReleased();
	if (!bOpen) { return; }

	RefreshPrices();
	StatusText->SetText(INVTEXT("选择单抽或十连"));
	ShowResults();
}

void UCastleGachaWidget::RefreshPrices()
{
	const int32 Gold = Economy->GetGold();
	const int32 SingleCost = Gacha->GetSingleDrawCost();
	const int32 TenCost = Gacha->GetTenDrawCost();
	const int64 Free = Gacha->GetTotalFreeSingleDraws();
	GoldText->SetText(FText::Format(INVTEXT("{0} 金币"), FText::AsNumber(Gold)));
	FreeText->SetText(FText::Format(INVTEXT("免费单抽 {0} 次"), FText::AsNumber(Free)));
	SingleButton->SetIsEnabled(Gold >= SingleCost);
	TenButton->SetIsEnabled(Gold >= TenCost);
	SingleLabel->SetText(Free > 0 ? FText::Format(INVTEXT("单抽 ×1 · 免费（剩 {0}）"), Free)
		: FText::Format(Gold >= SingleCost ? INVTEXT("单抽 ×1（{0} 金）") : INVTEXT("单抽 ×1（{0} 金） · 金币不足"), SingleCost));
	TenLabel->SetText(FText::Format(Gold >= TenCost ? INVTEXT("十连 ×10（{0} 金）") : INVTEXT("十连 ×10（{0} 金） · 金币不足"), TenCost));
	const auto& W = Gacha->GetRarityWeights();
	const int64 Total = static_cast<int64>(W.Common) + W.Uncommon + W.Rare + W.Epic + W.Legendary;
	if (Total <= 0)
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("抽卡 WBP %s 的稀有度权重总值无效。"), *GetClass()->GetPathName());
		return;
	}
	const auto Percent = [Total](const int32 Weight) { return FText::AsPercent(static_cast<double>(Weight) / Total); };
	ProbabilityText->SetText(FText::Format(INVTEXT("功能房稀有度  普通 {0} · 优秀 {1} · 稀有 {2} · 史诗 {3} · 传说 {4}"),
		Percent(W.Common), Percent(W.Uncommon), Percent(W.Rare), Percent(W.Epic), Percent(W.Legendary)));
	FoilLabel->SetText(bFoil ? INVTEXT("箔光：开") : INVTEXT("箔光：关"));
}

bool UCastleGachaWidget::ShowResults()
{
	const auto& Entries = Gacha->GetLastDrawResults();
	if (Entries.IsEmpty()) { return true; }
	const auto* Player = GetOwningPlayer<ACastlePlayerController>();
	const ACastleBoard* Board = Player ? Player->GetActiveBoard() : nullptr;
	if (!Board)
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("抽卡 WBP %s 无法取得主棋盘拍摄结果牌。"), *GetClass()->GetPathName());
		return false;
	}
	int32 BaseCount = 0;
	TArray<FString> Gifts;
	for (const auto& Entry : Entries)
	{
		if (Entry.Source == ECastleGachaDrawSource::Primary || Entry.Source == ECastleGachaDrawSource::Guarantee) { ++BaseCount; }
		else
		{
			const TCHAR* Name = Entry.Source == ECastleGachaDrawSource::Rebate ? TEXT("抽卡返利") : TEXT("同格采购签");
			Gifts.Add(FString::Printf(TEXT("%s · %s（%s）"), Name, *Entry.Descriptor.Definition->DisplayName.ToString(),
				*UEnum::GetDisplayValueAsText(Entry.Descriptor.Color).ToString()));
		}
	}
	for (int32 Index = 0; Index < BaseCount; ++Index)
	{
		auto* Card = CreateWidget<UCastleShopCardWidget>(GetOwningPlayer(), UCastleShopCardWidget::StaticClass());
		if (!Card || !Card->Configure(*this, Entries[Index].Descriptor, Board))
		{
			UE_LOG(LogMoving_Castle, Error, TEXT("抽卡 WBP %s 无法显示结果第 %d 张。"), *GetClass()->GetPathName(), Index + 1);
			return false;
		}
		Card->OnCardHovered.AddUObject(this, &UCastleGachaWidget::HandleHover);
		Card->SetFoilPreview(bFoil);
		if (BaseCount == 1) { SingleResult->AddChild(Card); }
		else { ResultsGrid->AddChildToUniformGrid(Card, Index / 5, Index % 5); }
		ResultCards.Add(Card);
	}
	StatusText->SetText(Gifts.IsEmpty() ? FText::Format(INVTEXT("已获得 {0} 张房间卡"), BaseCount)
		: FText::FromString(FString::Join(Gifts, TEXT("、"))));
	return true;
}

void UCastleGachaWidget::OnGoldChanged(int32 Previous, int32 Current)
{
	if (Gacha->IsGachaOpen()) { RefreshPrices(); }
}

void UCastleGachaWidget::Draw(bool bTen)
{
	FText Reason;
	TArray<FCastleGachaDrawEntry> Entries;
	if (!(bTen ? Gacha->TryDrawTen(Entries, Reason) : Gacha->TryDrawSingle(Entries, Reason)))
	{
		StatusText->SetText(Reason);
	}
}

void UCastleGachaWidget::DrawSingle() { Draw(false); }
void UCastleGachaWidget::DrawTen() { Draw(true); }
void UCastleGachaWidget::Close() { Gacha->CloseGacha(); }

void UCastleGachaWidget::ToggleFoil()
{
	bFoil = !bFoil;
	FoilLabel->SetText(bFoil ? INVTEXT("箔光：开") : INVTEXT("箔光：关"));
	for (UCastleShopCardWidget* Card : ResultCards) { Card->SetFoilPreview(bFoil); }
}

void UCastleGachaWidget::PeekPressed()
{
	CancelInspection();
	CardDetail->HideDetail();
	// 顶部按钮保持可见并持有释放事件，结果和操作台让出透景。
	SingleResult->SetVisibility(ESlateVisibility::Hidden);
	ResultsGrid->SetVisibility(ESlateVisibility::Hidden);
	DrawControls->SetVisibility(ESlateVisibility::Hidden);
}

void UCastleGachaWidget::PeekReleased()
{
	SingleResult->SetVisibility(ESlateVisibility::SelfHitTestInvisible);
	ResultsGrid->SetVisibility(ESlateVisibility::SelfHitTestInvisible);
	DrawControls->SetVisibility(ESlateVisibility::SelfHitTestInvisible);
}

void UCastleGachaWidget::ActivateCardInspection(UCastleShopCardWidget& Card)
{
	if (Inspection.Get() != &Card)
	{
		CancelInspection();
		Inspection = &Card;
	}
}

void UCastleGachaWidget::ReleaseCardInspection(const UCastleShopCardWidget& Card)
{
	if (Inspection.Get() == &Card) { Inspection.Reset(); }
}

void UCastleGachaWidget::CancelInspection()
{
	if (auto* Card = Inspection.Get()) { Card->CancelInspection(); }
	Inspection.Reset();
}

void UCastleGachaWidget::HandleHover(UCastleShopCardWidget& Card, const bool bHovered)
{
	const auto* Player = GetOwningPlayer<ACastlePlayerController>();
	const auto* Board = Player ? Player->GetActiveBoard() : nullptr;
	if (bHovered && Board && Board->PrototypeBackpack)
	{
		Hovered = &Card;
		const auto& Descriptor = Card.GetDescriptor();
		CardDetail->ShowCardDetail(Descriptor, Board->PrototypeBackpack->CountMatchingCards(Descriptor));
	}
	else if (Hovered.Get() == &Card)
	{
		Hovered.Reset();
		CardDetail->HideDetail();
	}
}
