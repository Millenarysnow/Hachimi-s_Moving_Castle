// Copyright Epic Games, Inc. All Rights Reserved.

#pragma once

#include "Blueprint/UserWidget.h"
#include "CastleClippedProgressBarWidget.generated.h"

class UImage;
class UProgressBar;
class UTextBlock;

/** 生命与击退共用的表现控件。WBP 给定轨道与填充的完整尺寸，Slate 从左侧裁切。 */
UCLASS(Abstract)
class MOVING_CASTLE_API UCastleClippedProgressBarWidget : public UUserWidget
{
	GENERATED_BODY()

public:
	/** 检查对应套件的九宫格、字体、填充裁切方式和怪物徽托资源。 */
	bool ValidatePresentation(bool bMonster) const;

	/** 数字与比例一次提交。非法输入保持原读数并返回失败。 */
	bool SetProgress(float Fraction, int64 Current, int64 Total);
	float GetDisplayedFraction() const;
	FText GetDisplayedReadout() const;

private:
	/** 健康和怪物套件都把轨道与内轨填充分为两张独立贴图。 */
	UPROPERTY(meta = (BindWidget)) TObjectPtr<UImage> Panel;
	UPROPERTY(meta = (BindWidget)) TObjectPtr<UImage> Track;
	UPROPERTY(meta = (BindWidget)) TObjectPtr<UProgressBar> Fill;
	UPROPERTY(meta = (BindWidget)) TObjectPtr<UTextBlock> Label;
	UPROPERTY(meta = (BindWidget)) TObjectPtr<UTextBlock> Readout;

	/** 仅怪物条配置徽托与骷髅，挂载校验会明确要求两项均存在。 */
	UPROPERTY(meta = (BindWidgetOptional)) TObjectPtr<UImage> IconPlate;
	UPROPERTY(meta = (BindWidgetOptional)) TObjectPtr<UImage> Skull;
};
