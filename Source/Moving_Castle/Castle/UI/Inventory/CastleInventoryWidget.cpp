// Copyright Epic Games, Inc. All Rights Reserved.

#include "Inventory/CastleInventoryWidget.h"

#include "CastlePlayerController.h"
#include "Castle/UI/Cards/CastleCardDetailWidget.h"
#include "Castle/UI/Common/CastleHUDControls.h"
#include "Components/Button.h"
#include "Components/CanvasPanelSlot.h"
#include "Components/Image.h"
#include "Components/ScrollBox.h"
#include "Components/TextBlock.h"
#include "Components/UniformGridPanel.h"
#include "Input/Events.h"
#include "Inventory/CastleInventorySlotWidget.h"
#include "Items/CastleInventorySession.h"
#include "Moving_Castle.h"

bool UCastleInventoryWidget::ValidatePresentation() const
{
	if (StorageScroll && StorageGrid && HotbarGrid && CloseButton && CursorCard && CardDetail
		&& CastleHUDControls::HasHUDKitBrush(Backdrop, TEXT("Panel_Ink"), 16, 160, 80)
		&& CastleHUDControls::HasHUDFont(StatusText) && CursorCard->ValidatePresentation() && CardDetail->ValidatePresentation()
		&& Cast<UCanvasPanelSlot>(CursorCard->Slot) && Cast<UCanvasPanelSlot>(CardDetail->Slot))
	{
		return true;
	}
	UE_LOG(LogMoving_Castle, Error, TEXT("背包 WBP %s 缺少槽位类、滚动区、操作区、详情或 HUDKit 样式。"), *GetClass()->GetPathName());
	return false;
}

bool UCastleInventoryWidget::OpenInventory(UCastleBackpackComponent* InBackpack, FText& OutReason)
{
	if (!IsValid(InBackpack) || IsInventoryOpen() || !ValidatePresentation())
	{
		OutReason = INVTEXT("无法打开背包，库存、会话或已发布的背包布局无效。");
		UE_LOG(LogMoving_Castle, Error, TEXT("背包 WBP %s：%s"), *GetClass()->GetPathName(), *OutReason.ToString());
		return false;
	}
	if (!BuildSlots(InBackpack->GetInventory()) || !UpdatePresentation(InBackpack->GetInventory(), {}))
	{
		OutReason = INVTEXT("背包槽位布局校验失败。");
		return false;
	}
	Session = NewObject<UCastleInventorySession>(this);
	if (!Session->Open(InBackpack, OutReason)) { return false; }
	Backpack = InBackpack;
	// 右键拖动留给槽位逐格分牌，存储区仍通过滚轮和滚动条浏览。
	StorageScroll->SetAllowRightClickDragScrolling(false);
	SetIsFocusable(true);
	CloseButton->OnClicked.AddUniqueDynamic(this, &UCastleInventoryWidget::ClickClose);
	Backpack->OnBackpackChanged.AddUniqueDynamic(this, &UCastleInventoryWidget::RefreshInventory);
	StatusText->SetText(FText::GetEmpty());
	CardDetail->HideDetail();
	SetVisibility(ESlateVisibility::Visible);
	return true;
}

bool UCastleInventoryWidget::CloseInventory(FText& OutReason)
{
	if (!IsInventoryOpen()) { return true; }
	// 自然关闭与外部模态都走同一归还入口。失败时保留会话和可见错误。
	if (!Session->CloseAndReturnCursor(OutReason)) { return false; }
	Backpack->OnBackpackChanged.RemoveDynamic(this, &UCastleInventoryWidget::RefreshInventory);
	Backpack = nullptr;
	Session = nullptr;
	HeldButton = EKeys::Invalid;
	ShiftClickIdentity = {};
	ShiftClickAddress = {};
	CardDetail->HideDetail();
	SetVisibility(ESlateVisibility::Collapsed);
	return true;
}

void UCastleInventoryWidget::NativeDestruct()
{
	FText Reason;
	if (!CloseInventory(Reason))
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("背包 WBP %s 销毁时无法归还光标：%s"), *GetClass()->GetPathName(), *Reason.ToString());
	}
	Super::NativeDestruct();
}

bool UCastleInventoryWidget::BuildSlots(const FCastleInventoryState& State)
{
	const auto MatchGrid = [this](UUniformGridPanel& Grid, TArray<TObjectPtr<UCastleInventorySlotWidget>>& Widgets,
		int32 ActiveSlots, bool bStorage)
	{
		// 行数收缩时先复用折叠的子槽，避免拖放或合并时反复分配 Widget。
		for (int32 Index = Widgets.Num(); Index < ActiveSlots; ++Index)
		{
			auto* Widget = CreateWidget<UCastleInventorySlotWidget>(GetOwningPlayer(), CursorCard->GetClass());
			if (!Widget || !Widget->ValidatePresentation())
			{
				UE_LOG(LogMoving_Castle, Error, TEXT("背包 %s 无法创建有效槽位 %d，存储区=%d。"), *GetClass()->GetPathName(), Index + 1, bStorage);
				return false;
			}
			Widget->SetAddress({bStorage, Index});
			Grid.AddChildToUniformGrid(Widget, Index / UCastleBackpackComponent::StorageColumns,
				Index % UCastleBackpackComponent::StorageColumns);
			Widgets.Add(Widget);
		}
		for (int32 Index = 0; Index < Widgets.Num(); ++Index)
		{
			Widgets[Index]->SetVisibility(Index < ActiveSlots ? ESlateVisibility::Visible : ESlateVisibility::Collapsed);
		}
		return true;
	};
	return MatchGrid(*HotbarGrid, HotbarWidgets, State.Hotbar.Num(), false)
		&& MatchGrid(*StorageGrid, StorageWidgets, State.Storage.Num(), true);
}

bool UCastleInventoryWidget::UpdatePresentation(const FCastleInventoryState& State, const FCastleInventorySlot& CursorStack)
{
	for (const auto* Widgets : {&HotbarWidgets, &StorageWidgets})
	{
		for (UCastleInventorySlotWidget* Widget : *Widgets)
		{
			const FCastleInventorySlot* Stack = State.Find(Widget->GetAddress());
			if (Stack && !Widget->SetCard(Stack->IsEmpty() ? nullptr : &Stack->Descriptor, Stack->Count)) { return false; }
		}
	}
	if (!CursorCard->SetCard(CursorStack.IsEmpty() ? nullptr : &CursorStack.Descriptor, CursorStack.Count)) { return false; }
	CursorCard->SetVisibility(CursorStack.IsEmpty() ? ESlateVisibility::Collapsed : ESlateVisibility::HitTestInvisible);
	return true;
}

void UCastleInventoryWidget::RefreshInventory()
{
	if (!Backpack) { return; }
	const auto& State = Backpack->GetInventory();
	if (!BuildSlots(State) || !UpdatePresentation(State, Session->GetCursorStack()))
	{
		StatusText->SetText(INVTEXT("库存已更新，背包槽位显示失败"));
	}
}

UCastleInventorySlotWidget* UCastleInventoryWidget::HitSlot(const FVector2D ScreenPoint) const
{
	for (const auto* WidgetPool : {&HotbarWidgets, &StorageWidgets})
	{
		// ScrollBox 的裁剪矩形参与命中判断，滚出可视范围的卡槽不接收拖拽。
		if (WidgetPool == &StorageWidgets && !StorageScroll->GetCachedGeometry().IsUnderLocation(ScreenPoint)) { continue; }
		for (const auto& Widget : *WidgetPool)
		{
			if (Widget->IsVisible() && Widget->GetCachedGeometry().IsUnderLocation(ScreenPoint)) { return Widget; }
		}
	}
	return nullptr;
}

void UCastleInventoryWidget::PositionFloating(const FGeometry& Geometry, const FVector2D ScreenPoint)
{
	const FVector2D Position = Geometry.AbsoluteToLocal(ScreenPoint);
	CastChecked<UCanvasPanelSlot>(CursorCard->Slot)->SetPosition(Position + FVector2D(12.0, 12.0));
	// 详情靠近指针且限制在视口内，明细自身不拦截槽位。
	const FVector2D Size = Geometry.GetLocalSize();
	CastChecked<UCanvasPanelSlot>(CardDetail->Slot)->SetPosition(
		FVector2D(FMath::Clamp(Position.X + 20.0, 0.0, FMath::Max(0.0, Size.X - 360.0)),
			FMath::Clamp(Position.Y + 20.0, 0.0, FMath::Max(0.0, Size.Y - 225.0))));
}

void UCastleInventoryWidget::ShowHovered(UCastleInventorySlotWidget* Hovered)
{
	const auto* Stack = Hovered ? Backpack->GetInventory().Find(Hovered->GetAddress()) : nullptr;
	if (Stack && !Stack->IsEmpty() && Session->GetCursorStack().IsEmpty())
	{
		CardDetail->ShowCardDetail(Stack->Descriptor, Backpack->CountMatchingCards(Stack->Descriptor));
	}
	else { CardDetail->HideDetail(); }
}

void UCastleInventoryWidget::ReportInteraction(bool bSuccess, const FText& Reason)
{
	StatusText->SetText(bSuccess ? FText::GetEmpty() : Reason);
}

FReply UCastleInventoryWidget::NativeOnKeyDown(const FGeometry& Geometry, const FKeyEvent& Event)
{
	const FKey Key = Event.GetKey();
	if (Key == EKeys::Tab || Key == EKeys::Escape)
	{
		if (!Event.IsRepeat()) { ClickClose(); }
		return FReply::Handled();
	}
	if (Key == EKeys::B) { return FReply::Handled(); }
	const FKey Digits[] = {EKeys::One, EKeys::Two, EKeys::Three, EKeys::Four, EKeys::Five, EKeys::Six,
		EKeys::Seven, EKeys::Eight, EKeys::Nine, EKeys::Zero};
	for (int32 Index = 0; Index < UE_ARRAY_COUNT(Digits); ++Index)
	{
		if (Digits[Index] != Key) { continue; }
		if (auto* Widget = HitSlot(LastPointer); Widget && !Event.IsRepeat() && !Session->HasDrag())
		{
			FText Reason;
			ReportInteraction(Session->HandleHotbarSwapKey(Widget->GetAddress(), Index, Reason), Reason);
			ShowHovered(Widget);
		}
		return FReply::Handled();
	}
	return Super::NativeOnKeyDown(Geometry, Event);
}

FReply UCastleInventoryWidget::NativeOnMouseButtonDown(const FGeometry& Geometry, const FPointerEvent& Event)
{
	const FKey Button = Event.GetEffectingButton();
	if (Button != EKeys::LeftMouseButton && Button != EKeys::RightMouseButton) { return FReply::Handled(); }
	LastPointer = Event.GetScreenSpacePosition();
	PositionFloating(Geometry, LastPointer);
	auto* Widget = HitSlot(LastPointer);
	if (!Widget || HeldButton.IsValid()) { return FReply::Handled(); }

	const FCastleInventorySlotRef Address = Widget->GetAddress();
	FText Reason;
	if (Button == EKeys::LeftMouseButton && Event.IsShiftDown())
	{
		const auto* Stack = Backpack->GetInventory().Find(Address);
		ShiftClickIdentity = Stack ? Stack->Descriptor : FCastleBuildingDescriptor{};
		ShiftClickAddress = Address;
		ReportInteraction(Session->HandleShiftLeftClick(Address, Reason), Reason);
		ShowHovered(Widget);
		return FReply::Handled();
	}
	ShiftClickIdentity = {};
	const bool bStarted = Session->BeginDragDistribute(Button == EKeys::RightMouseButton, Address, Reason);
	ReportInteraction(bStarted, Reason);
	if (!bStarted) { return FReply::Handled(); }
	HeldButton = Button;
	return FReply::Handled().CaptureMouse(TakeWidget());
}

FReply UCastleInventoryWidget::NativeOnMouseButtonDoubleClick(const FGeometry& Geometry, const FPointerEvent& Event)
{
	if (Event.GetEffectingButton() != EKeys::LeftMouseButton) { return NativeOnMouseButtonDown(Geometry, Event); }
	auto* Widget = HitSlot(Event.GetScreenSpacePosition());
	const FCastleInventorySlotRef Address = Widget ? Widget->GetAddress() : ShiftClickAddress;
	FText Reason;
	if (Event.IsShiftDown() && (Widget || ShiftClickIdentity.Definition))
	{
		const auto* Original = Address == ShiftClickAddress && ShiftClickIdentity.Definition ? &ShiftClickIdentity : nullptr;
		ReportInteraction(Session->HandleDoubleClick(Address, true, Reason, Original), Reason);
	}
	else if (Widget)
	{
		ReportInteraction(Session->HandleDoubleClick(Address, false, Reason), Reason);
	}
	ShowHovered(Widget);
	return FReply::Handled();
}

FReply UCastleInventoryWidget::NativeOnMouseButtonUp(const FGeometry& Geometry, const FPointerEvent& Event)
{
	if (HeldButton.IsValid() && Event.GetEffectingButton() == HeldButton)
	{
		FText Reason;
		HeldButton = EKeys::Invalid;
		ReportInteraction(Session->CommitDragDistribute(Reason), Reason);
		RefreshInventory();
		ShowHovered(HitSlot(Event.GetScreenSpacePosition()));
		return FReply::Handled().ReleaseMouseCapture();
	}
	return FReply::Handled();
}

FReply UCastleInventoryWidget::NativeOnMouseMove(const FGeometry& Geometry, const FPointerEvent& Event)
{
	if (!Session) { return FReply::Unhandled(); }
	LastPointer = Event.GetScreenSpacePosition();
	PositionFloating(Geometry, LastPointer);
	auto* Widget = HitSlot(LastPointer);
	if (Session->HasDrag() && Widget)
	{
		Session->AddDragDistributeSlot(Widget->GetAddress());
		FCastleInventoryState Preview;
		FCastleInventorySlot PreviewCursor;
		FText Reason;
		if (Session->PreviewDrag(Preview, PreviewCursor, Reason)) { UpdatePresentation(Preview, PreviewCursor); }
		else { ReportInteraction(false, Reason); }
	}
	ShowHovered(Widget);
	return FReply::Handled();
}

void UCastleInventoryWidget::NativeOnMouseCaptureLost(const FCaptureLostEvent& Event)
{
	if (Session && Session->HasDrag())
	{
		Session->CancelDragDistribute();
		HeldButton = EKeys::Invalid;
		RefreshInventory();
	}
	Super::NativeOnMouseCaptureLost(Event);
}

void UCastleInventoryWidget::NativeOnMouseLeave(const FPointerEvent& Event)
{
	CardDetail->HideDetail();
	Super::NativeOnMouseLeave(Event);
}

void UCastleInventoryWidget::ClickClose()
{
	if (auto* Player = GetOwningPlayer<ACastlePlayerController>()) { Player->CloseInventory(); }
}
