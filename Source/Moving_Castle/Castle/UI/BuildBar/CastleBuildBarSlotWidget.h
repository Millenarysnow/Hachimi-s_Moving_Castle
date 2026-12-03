// Copyright Epic Games, Inc. All Rights Reserved.

#pragma once

#include "Blueprint/UserWidget.h"
#include "CoreMinimal.h"
#include "Input/Reply.h"
#include "CastleBuildBarSlotWidget.generated.h"

class UImage;
class UTextBlock;
class UWidgetSwitcher;
struct FPointerEvent;
struct FCastleBuildingDescriptor;

/** 建造栏卡槽点击时携带自身索引通知父建造栏。 */
DECLARE_MULTICAST_DELEGATE_OneParam(FCastleBuildBarSlotClicked, int32);

/** 建造栏单个槽位。WBP 保存切图、状态层位置和样式，C++ 只填入真实卡牌并切换状态。 */
UCLASS(Abstract)
class MOVING_CASTLE_API UCastleBuildBarSlotWidget : public UUserWidget
{
	GENERATED_BODY()

public:
	/** 检查 WBP 绑定与切图资源；失效返回失败，不创建替代控件或图片。 */
	bool ValidatePresentation() const;

	/** 有牌时更新玩法色卡框、缩略图、词条值和等级，无牌时显示空槽。 */
	bool SetCard(const FCastleBuildingDescriptor* Card, int32 Count = 1);

	/** 选中状态由控制器提供，仅切换独立高亮框。 */
	void SetSelected(bool bSelected);

	/** 由父建造栏写入实际背包索引，避免槽位自行保存第二份选牌状态。 */
	void SetSlotIndex(int32 InSlotIndex) { SlotIndex = InSlotIndex; }

	/** 点击通知由父建造栏转交给控制器的唯一选牌状态。 */
	FCastleBuildBarSlotClicked OnSlotClicked;

	/** 左键在卡槽区域按下时消费 Slate 输入，阻止同一点击继续触发世界交互。 */
	virtual FReply NativeOnMouseButtonDown(const FGeometry& InGeometry, const FPointerEvent& InMouseEvent) override;

private:
	/** 所有固定贴图由 WBP 保存并随包烘焙，词条层与快捷键层独立。 */
	UPROPERTY(meta = (BindWidget)) TObjectPtr<UWidgetSwitcher> CardFrames;
	UPROPERTY(meta = (BindWidget)) TObjectPtr<UWidgetSwitcher> CardThumbs;
	UPROPERTY(meta = (BindWidget)) TObjectPtr<UImage> EmptyFrame;
	UPROPERTY(meta = (BindWidget)) TObjectPtr<UImage> SelectedFrame;
	UPROPERTY(meta = (BindWidget))
	TObjectPtr<UTextBlock> CardStats;
	/** 独立角标保留词条、等级和数字键的原位置。 */
	UPROPERTY(meta = (BindWidget)) TObjectPtr<UTextBlock> StackCountText;

	/** 空槽也接收点击以阻止同一次输入进入世界放置。 */
	bool bHasCard = false;

	/** 父建造栏分配的稳定槽位索引，未绑定时保留 INDEX_NONE。 */
	int32 SlotIndex = INDEX_NONE;
};
