#pragma once

#include "CoreMinimal.h"
#include "Blueprint/UserWidget.h"
#include "Castle/Guide/CastleGuideDataAsset.h"
#include "Castle/Input/CastleControlMode.h"
#include "Containers/StaticArray.h"
#include "CastleGuideWidgets.generated.h"

class ACastlePlayerController;
class UBorder;
class UButton;
class UCastleGuideSubsystem;
class UImage;
class UTextBlock;
class UWidgetSwitcher;

/** 首次机制说明弹窗，关闭后由子系统解锁并收录该词条。 */
UCLASS(Abstract)
class MOVING_CASTLE_API UCastleGuidePopupWidget : public UUserWidget
{
	GENERATED_BODY()

public:
	bool HasRequiredBindings() const;
	bool Configure(UCastleGuideSubsystem* InSubsystem, const FCastleGuideEntry& Entry);
	void RefreshDescription();

protected:
	virtual void NativeOnInitialized() override;
	UPROPERTY(meta = (BindWidget)) TObjectPtr<UImage> Illustration;
	UPROPERTY(meta = (BindWidget)) TObjectPtr<UTextBlock> EntryTitle;
	UPROPERTY(meta = (BindWidget)) TObjectPtr<UTextBlock> EntryDescription;
	UPROPERTY(meta = (BindWidget)) TObjectPtr<UButton> CloseButton;

private:
	UFUNCTION() void HandleCloseClicked();
	UPROPERTY(Transient) TObjectPtr<UCastleGuideSubsystem> GuideSubsystem;
	FName EntryId;
	FText DescriptionTemplate;
};

/** 左下角问号打开的五页操作手册；WBP 持有静态排版与切图，C++ 负责页签切换、模式高亮与关闭输入。 */
UCLASS(Abstract)
class MOVING_CASTLE_API UCastleGuideBookWidget : public UUserWidget
{
	GENERATED_BODY()

public:
	/** 固定五页章节：基础操作、建造与巡逻、战斗、房间商店、空岛与教学。 */
	static constexpr int32 FixedPageCount = 5;

	/** 校验全部页签、样式模板、五页内容切换器、关闭入口与背景贴图绑定。 */
	bool HasRequiredBindings() const;

	/** 绑定百科子系统与当前控制器，重置到基础操作页并同步当前操作模式提示。 */
	bool Configure(UCastleGuideSubsystem* InSubsystem, ACastlePlayerController* InController);

	/** 切换到指定章节页（0～4）；越界或未绑定时记录错误并返回 false。 */
	UFUNCTION(BlueprintCallable, Category = "MovingCastle|Guide")
	bool SelectPage(int32 PageIndex, bool bPlaySound = false);

	/** 随玩家切换经典/设计模式实时刷新基础操作页的列头当前态标注。 */
	void RefreshControlModeDisplay(ECastleControlMode Mode);

	/** 返回当前激活章节页索引，供自动化测试核对。 */
	int32 GetActivePageIndex() const { return ActivePageIndex; }

	/** 返回页面切换器当前承载的章节数。 */
	int32 GetPageCount() const;

protected:
	virtual void NativeOnInitialized() override;
	virtual FReply NativeOnKeyDown(const FGeometry& InGeometry, const FKeyEvent& InKeyEvent) override;
	virtual FReply NativeOnMouseButtonDown(const FGeometry& InGeometry, const FPointerEvent& InMouseEvent) override;

	/** 全屏深色半透明遮罩图，覆盖视口并弱化底层场景。 */
	UPROPERTY(meta = (BindWidget)) TObjectPtr<UImage> ScrimBackdrop;
	/** 位于主面板下方的全屏透明点击关闭层，点击手册外区域可收起手册。 */
	UPROPERTY(meta = (BindWidget)) TObjectPtr<UButton> BackdropCloseButton;
	/** 主手册外框容器，用于几何校验并阻止面板内部点击透传到底层关闭按钮。 */
	UPROPERTY(meta = (BindWidget)) TObjectPtr<UBorder> HandbookPanel;

	/** 左侧五个章节页签按钮。 */
	UPROPERTY(meta = (BindWidget)) TObjectPtr<UButton> TabBasicsButton;
	UPROPERTY(meta = (BindWidget)) TObjectPtr<UButton> TabBuildButton;
	UPROPERTY(meta = (BindWidget)) TObjectPtr<UButton> TabBattleButton;
	UPROPERTY(meta = (BindWidget)) TObjectPtr<UButton> TabShopButton;
	UPROPERTY(meta = (BindWidget)) TObjectPtr<UButton> TabIslandsButton;

	/** 左侧五个章节页签文字，用于选中态与常态字色切换。 */
	UPROPERTY(meta = (BindWidget)) TObjectPtr<UTextBlock> TabBasicsLabel;
	UPROPERTY(meta = (BindWidget)) TObjectPtr<UTextBlock> TabBuildLabel;
	UPROPERTY(meta = (BindWidget)) TObjectPtr<UTextBlock> TabBattleLabel;
	UPROPERTY(meta = (BindWidget)) TObjectPtr<UTextBlock> TabShopLabel;
	UPROPERTY(meta = (BindWidget)) TObjectPtr<UTextBlock> TabIslandsLabel;

	/** 折叠隐藏的页签常态与选中态按钮样式模板，确保 WBP 强引用全部页签切图。 */
	UPROPERTY(meta = (BindWidget)) TObjectPtr<UButton> TabNormalStyleTemplate;
	UPROPERTY(meta = (BindWidget)) TObjectPtr<UButton> TabSelectedStyleTemplate;

	/** 右侧羊皮纸区五页章节切换器。 */
	UPROPERTY(meta = (BindWidget)) TObjectPtr<UWidgetSwitcher> PageSwitcher;

	/** 基础操作对照表两列的副标题，用于标注玩家当前所处的经典/设计模式。 */
	UPROPERTY(meta = (BindWidget)) TObjectPtr<UTextBlock> ClassicModeSubtitle;
	UPROPERTY(meta = (BindWidget)) TObjectPtr<UTextBlock> DesignModeSubtitle;

	/** 右上角关闭按钮。 */
	UPROPERTY(meta = (BindWidget)) TObjectPtr<UButton> CloseButton;

private:
	UFUNCTION() void HandleBasicsTabClicked();
	UFUNCTION() void HandleBuildTabClicked();
	UFUNCTION() void HandleBattleTabClicked();
	UFUNCTION() void HandleShopTabClicked();
	UFUNCTION() void HandleIslandsTabClicked();
	UFUNCTION() void HandleCloseClicked();

	/** 返回五个页签按钮数组（顺序与页面索引一致）。 */
	TStaticArray<UButton*, FixedPageCount> GetTabButtons() const;
	/** 返回五个页签标签数组（顺序与页面索引一致）。 */
	TStaticArray<UTextBlock*, FixedPageCount> GetTabLabels() const;
	/** 同步左侧五个页签的底板样式与字色。 */
	void ApplyTabVisualStates();

	UPROPERTY(Transient) TObjectPtr<UCastleGuideSubsystem> GuideSubsystem;
	int32 ActivePageIndex = 0;
};
