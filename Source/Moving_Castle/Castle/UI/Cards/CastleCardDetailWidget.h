// Copyright Epic Games, Inc. All Rights Reserved.

#pragma once

#include "Blueprint/UserWidget.h"
#include "CastleGameplayTypes.h"
#include "CoreMinimal.h"
#include "CastleCardDetailWidget.generated.h"

class UImage;
class UTextBlock;

/**
 * 悬停卡牌时，暖纸浮卡展示建筑机制、特质与同款持有张数。
 * 抽卡结果与背包槽位共用同一个只读展示控件。
 */
UCLASS(Abstract)
class MOVING_CASTLE_API UCastleCardDetailWidget : public UUserWidget
{
	GENERATED_BODY()

public:
	/** 校验必需 BindWidget 与背景贴图资源；缺失时输出 Error 并返回失败。 */
	bool ValidatePresentation() const;

	/** 展示指定卡牌的建筑名称、玩法色号、机制说明与持有数；非法描述直接报错隐藏。 */
	bool ShowCardDetail(const FCastleBuildingDescriptor& Descriptor, int64 MatchingInBackpackCount);

	/** 清除悬停并隐藏详情浮卡。 */
	void HideDetail();

protected:
	/** 浮卡外框使用 Panel_Paper 九宫格。 */
	UPROPERTY(meta = (BindWidget))
	TObjectPtr<UImage> PanelBg;

	/** 顶部强调条显示这张牌的红、黄、蓝或绿玩法色。 */
	UPROPERTY(meta = (BindWidget))
	TObjectPtr<UImage> ColorAccent;

	/** 建筑中文名称（如箭塔、炮塔、蜂巢塔等）。 */
	UPROPERTY(meta = (BindWidget))
	TObjectPtr<UTextBlock> BuildingNameText;

	/** 卡牌身份行：玩法色、稀有度、词条与等级。 */
	UPROPERTY(meta = (BindWidget))
	TObjectPtr<UTextBlock> CardIdentityText;

	/** 该建筑的核心触发机制与分级成长摘要。 */
	UPROPERTY(meta = (BindWidget))
	TObjectPtr<UTextBlock> MechanismText;

	/** 只读构筑提示：显示当前背包中与当前牌面完全同款的张数。 */
	UPROPERTY(meta = (BindWidget))
	TObjectPtr<UTextBlock> SynergyHintText;
};
