// Copyright Epic Games, Inc. All Rights Reserved.

#pragma once

#include "Blueprint/UserWidget.h"
#include "CastleBackpackComponent.h"
#include "CastleInventoryWidget.generated.h"

class UButton;
class UCastleCardDetailWidget;
class UCastleInventorySession;
class UCastleInventorySlotWidget;
class UImage;
class UScrollBox;
class UTextBlock;
class UUniformGridPanel;

/** 背包窗口只负责 Slate 命中、滚动与显示，卡牌事务均交给会话。 */
UCLASS(Abstract)
class MOVING_CASTLE_API UCastleInventoryWidget : public UUserWidget
{
	GENERATED_BODY()

public:
	bool ValidatePresentation() const;
	bool OpenInventory(UCastleBackpackComponent* InBackpack, FText& OutReason);
	bool CloseInventory(FText& OutReason);
	bool IsInventoryOpen() const { return Backpack != nullptr; }

protected:
	virtual void NativeDestruct() override;
	virtual FReply NativeOnKeyDown(const FGeometry& Geometry, const FKeyEvent& Event) override;
	virtual FReply NativeOnMouseButtonDown(const FGeometry& Geometry, const FPointerEvent& Event) override;
	virtual FReply NativeOnMouseButtonDoubleClick(const FGeometry& Geometry, const FPointerEvent& Event) override;
	virtual FReply NativeOnMouseButtonUp(const FGeometry& Geometry, const FPointerEvent& Event) override;
	virtual FReply NativeOnMouseMove(const FGeometry& Geometry, const FPointerEvent& Event) override;
	virtual void NativeOnMouseCaptureLost(const FCaptureLostEvent& Event) override;
	virtual void NativeOnMouseLeave(const FPointerEvent& Event) override;

private:
	UFUNCTION() void RefreshInventory();
	UFUNCTION() void ClickClose();
	bool BuildSlots(const FCastleInventoryState& State);
	bool UpdatePresentation(const FCastleInventoryState& State, const FCastleInventorySlot& Cursor);
	UCastleInventorySlotWidget* HitSlot(FVector2D ScreenPoint) const;
	void PositionFloating(const FGeometry& Geometry, FVector2D ScreenPoint);
	void ShowHovered(UCastleInventorySlotWidget* Hovered);
	void ReportInteraction(bool bSuccess, const FText& Reason);

	UPROPERTY(meta = (BindWidget)) TObjectPtr<UImage> Backdrop;
	UPROPERTY(meta = (BindWidget)) TObjectPtr<UScrollBox> StorageScroll;
	UPROPERTY(meta = (BindWidget)) TObjectPtr<UUniformGridPanel> StorageGrid;
	UPROPERTY(meta = (BindWidget)) TObjectPtr<UUniformGridPanel> HotbarGrid;
	UPROPERTY(meta = (BindWidget)) TObjectPtr<UButton> CloseButton;
	UPROPERTY(meta = (BindWidget)) TObjectPtr<UTextBlock> StatusText;
	UPROPERTY(meta = (BindWidget)) TObjectPtr<UCastleInventorySlotWidget> CursorCard;
	UPROPERTY(meta = (BindWidget)) TObjectPtr<UCastleCardDetailWidget> CardDetail;

	/** 生成类由发布脚本写入 WBP 默认值，Cook 可随该窗口触达槽位包。 */
	UPROPERTY(EditDefaultsOnly, Category = "背包") TSubclassOf<UCastleInventorySlotWidget> InventorySlotClass;
	UPROPERTY(Transient) TObjectPtr<UCastleBackpackComponent> Backpack;
	UPROPERTY(Transient) TObjectPtr<UCastleInventorySession> Session;
	UPROPERTY(Transient) TArray<TObjectPtr<UCastleInventorySlotWidget>> HotbarWidgets;
	UPROPERTY(Transient) TArray<TObjectPtr<UCastleInventorySlotWidget>> StorageWidgets;
	UPROPERTY(Transient) FCastleBuildingDescriptor ShiftClickIdentity;
	FCastleInventorySlotRef ShiftClickAddress;
	FKey HeldButton;
	FVector2D LastPointer = FVector2D::ZeroVector;
};
