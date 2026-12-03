// Copyright Epic Games, Inc. All Rights Reserved.

#pragma once

#include "Blueprint/UserWidget.h"
#include "Castle/UI/Cards/CastleCardInspectionHost.h"
#include "CastleGachaWidget.generated.h"

class ACastleBoard;
class UButton;
class UCastleBackpackComponent;
class UCastleCardDetailWidget;
class UCastleEconomyComponent;
class UCastleGachaComponent;
class UImage;
class UTextBlock;
class UUniformGridPanel;
class USizeBox;

/** 正式抽卡视口只管理显示、输入和 3D 赏牌，交易由单局组件提交。 */
UCLASS(Abstract)
class MOVING_CASTLE_API UCastleGachaWidget : public UUserWidget, public ICastleCardInspectionHost
{
	GENERATED_BODY()

public:
	bool BindGacha(UCastleGachaComponent* InGacha, UCastleEconomyComponent* InEconomy);
	bool ValidatePresentation() const;

	/** 同一时刻只有一张结果卡可以持续占用交互摄影。 */
	virtual void ActivateCardInspection(UCastleShopCardWidget& Card) override;
	virtual void ReleaseCardInspection(const UCastleShopCardWidget& Card) override;

protected:
	virtual void NativeDestruct() override;
	virtual FReply NativeOnKeyDown(const FGeometry& Geometry, const FKeyEvent& Event) override;

private:
	UFUNCTION() void Refresh();
	UFUNCTION() void OnGoldChanged(int32 Previous, int32 Current);
	UFUNCTION() void DrawSingle();
	UFUNCTION() void DrawTen();
	UFUNCTION() void Close();
	UFUNCTION() void ToggleFoil();
	UFUNCTION() void PeekPressed();
	UFUNCTION() void PeekReleased();

	void Draw(bool bTen);
	void CancelInspection();
	void HandleHover(UCastleShopCardWidget& Card, bool bHovered);
	bool ShowResults();
	void RefreshPrices();

	UPROPERTY(meta = (BindWidget)) TObjectPtr<UImage> HeaderBg;
	UPROPERTY(meta = (BindWidget)) TObjectPtr<UImage> ControlsBg;
	UPROPERTY(meta = (BindWidget)) TObjectPtr<UImage> PeekIcon;
	UPROPERTY(meta = (BindWidget)) TObjectPtr<UButton> SingleButton;
	UPROPERTY(meta = (BindWidget)) TObjectPtr<UButton> TenButton;
	UPROPERTY(meta = (BindWidget)) TObjectPtr<UButton> CloseButton;
	UPROPERTY(meta = (BindWidget)) TObjectPtr<UButton> BottomCloseButton;
	UPROPERTY(meta = (BindWidget)) TObjectPtr<UButton> FoilButton;
	UPROPERTY(meta = (BindWidget)) TObjectPtr<UButton> PeekButton;
	UPROPERTY(meta = (BindWidget)) TObjectPtr<UTextBlock> GoldText;
	UPROPERTY(meta = (BindWidget)) TObjectPtr<UTextBlock> FreeText;
	UPROPERTY(meta = (BindWidget)) TObjectPtr<UTextBlock> SingleLabel;
	UPROPERTY(meta = (BindWidget)) TObjectPtr<UTextBlock> TenLabel;
	UPROPERTY(meta = (BindWidget)) TObjectPtr<UTextBlock> FoilLabel;
	UPROPERTY(meta = (BindWidget)) TObjectPtr<UTextBlock> ProbabilityText;
	UPROPERTY(meta = (BindWidget)) TObjectPtr<UTextBlock> StatusText;
	UPROPERTY(meta = (BindWidget)) TObjectPtr<UWidget> DrawControls;
	UPROPERTY(meta = (BindWidget)) TObjectPtr<UUniformGridPanel> ResultsGrid;
	UPROPERTY(meta = (BindWidget)) TObjectPtr<USizeBox> SingleResult;
	UPROPERTY(meta = (BindWidget)) TObjectPtr<UCastleCardDetailWidget> CardDetail;

	UPROPERTY(Transient) TObjectPtr<UCastleGachaComponent> Gacha;
	UPROPERTY(Transient) TObjectPtr<UCastleEconomyComponent> Economy;
	UPROPERTY(Transient) TArray<TObjectPtr<UCastleShopCardWidget>> ResultCards;
	TWeakObjectPtr<UCastleShopCardWidget> Inspection;
	TWeakObjectPtr<UCastleShopCardWidget> Hovered;
	bool bFoil = true;
};
