// Copyright Epic Games, Inc. All Rights Reserved.
#pragma once

#include "Blueprint/UserWidget.h"
#include "CoreMinimal.h"
#include "Castle/Director/CastleDirectorTypes.h"
#include "CastleDirectorWidgets.generated.h"

class ACastlePatrolRoute;
class UButton;
class UCastleDirectorSubsystem;
class UCastleGuideSubsystem;
class UCastleHUDIconButtonWidget;
class UCastleClippedProgressBarWidget;
class UCastleMainTowerComponent;
class UCastleGachaComponent;
class UImage;
class UTextBlock;
class UWidgetSwitcher;

/** 主游戏 HUD 的三种工作界面，与美术三张界面草图一一对应。 */
UENUM(BlueprintType)
enum class ECastleHUDScreenMode : uint8
{
	/** 建造页面：顶部主塔血条 + 底部建造栏 + 左下通用按钮 + 右下撤回/重做/商店。 */
	Build = 0,
	/** 路径编辑界面（按 P 进入）：显示主塔血条、剩余路径点和路径编辑动作。 */
	PathEdit = 1,
	/** 战斗界面：顶部主塔血条与底部击退进度，右下显示战斗控制。 */
	Battle = 2
};

/** 屏幕空间节点标签的纯表现基类；文字和颜色来自节点 Actor 的 C++ 状态。 */
UCLASS(Abstract)
class MOVING_CASTLE_API UCastleDirectorNodeLabelWidget : public UUserWidget
{
	GENERATED_BODY()

public:
	/** 验证正式 WBP 已绑定文本控件，缺失时节点生成失败。 */
	bool HasRequiredBindings() const;
	/** 设置普通或精英节点的简体中文名称和颜色。 */
	bool SetNodeLabel(const FText& Text, const FLinearColor& Color);
	/** 读取已绑定标签的实际文字和颜色；绑定失效时记录错误并返回失败。 */
	bool TryGetNodeLabel(FText& OutText, FLinearColor& OutColor) const;

protected:
	UPROPERTY(meta = (BindWidget))
	TObjectPtr<UTextBlock> LabelText;
};

/**
 * 主游戏 HUD 的纯 C++ 逻辑父类；WBP 完全控制排版、锚点、尺寸和贴图。
 * 统一承载顶部生命和关号、底部击退进度以及三态动作栏。
 */
UCLASS(Abstract)
class MOVING_CASTLE_API UCastleDirectorHUDWidget : public UUserWidget
{
	GENERATED_BODY()

public:
	/** 实例绑定校验供导演启动使用；任一必需控件或切图缺失时报错并阻止启动。 */
	bool HasRequiredBindings() const;

	/** 挂载前订阅本局主塔、导演与路径编辑入口并立即同步一次表现。 */
	bool BindMainTowerHealth(UCastleMainTowerComponent* MainTower);
	/** 教学导演发布商店权限，正式导演的开店规则照常处理。 */
	void SetTutorialShopButtonEnabled(bool bEnabled);

	/** 以真实生命计算连续比例；非法数据保持当前绘制并返回失败。 */
	static bool ComputeHealthFraction(float CurrentHealth, float MaxHealth, float& OutFraction);

	/** 以战斗击退数与总数计算连续比例，零总数是合法空轨。 */
	static bool ComputeBattleFraction(int32 DefeatedCount, int32 TotalCount, float& OutFraction);

	/** 查询 HUD 三态及实际绘制控件，供自动化测试核对。 */
	ECastleHUDScreenMode GetCurrentScreenMode() const { return CurrentScreenMode; }
	const UCastleClippedProgressBarWidget* GetHealthBar() const;
	const UCastleClippedProgressBarWidget* GetBattleBar() const;
#if WITH_DEV_AUTOMATION_TESTS
	/** 自动化测试直接读取左下角主菜单按钮，沿正式委托路径验证返回主菜单流程。 */
	UCastleHUDIconButtonWidget* GetMainMenuButtonForAutomation() const { return MainMenuButton; }
#endif

protected:
	virtual void NativeOnInitialized() override;
	virtual void NativeTick(const FGeometry& Geometry, float DeltaTime) override;
	/** 离开视口时解除主塔、导演和路径编辑入口的全部事件订阅。 */
	virtual void NativeDestruct() override;

	/** 顶部居中常驻主塔血条。 */
	UPROPERTY(meta = (BindWidget))
	TObjectPtr<UCastleClippedProgressBarWidget> MainTowerHealthBar;

	/** 战斗界面底部居中的金色击退进度，仅战斗态显示。 */
	UPROPERTY(meta = (BindWidget))
	TObjectPtr<UCastleClippedProgressBarWidget> BattleProgressBar;

	/** 路径编辑界面底部的剩余点数，位置与字体由 WBP 定义。 */
	UPROPERTY(meta = (BindWidget))
	TObjectPtr<UTextBlock> RemainingWaypointText;
	UPROPERTY(meta = (BindWidget)) TObjectPtr<UWidget> WaypointPanel;
	UPROPERTY(meta = (BindWidget)) TObjectPtr<UImage> WaypointBackground;
	UPROPERTY(meta = (BindWidget)) TObjectPtr<UImage> PhaseBackground;
	UPROPERTY(meta = (BindWidget)) TObjectPtr<UTextBlock> PhaseText;
	UPROPERTY(meta = (BindWidget)) TObjectPtr<UImage> UtilityTray;
	UPROPERTY(meta = (BindWidget)) TObjectPtr<UImage> ActionTray;

	/** 三界面共用的左下角按钮组：攻略（?）、设置（齿轮）、主菜单（房子）。 */
	UPROPERTY(meta = (BindWidget))
	TObjectPtr<UCastleHUDIconButtonWidget> GuideButton;
	UPROPERTY(meta = (BindWidget))
	TObjectPtr<UCastleHUDIconButtonWidget> SettingsButton;
	UPROPERTY(meta = (BindWidget))
	TObjectPtr<UCastleHUDIconButtonWidget> MainMenuButton;

	/** 右下角三态切换容器：0=建造页、1=路径编辑页、2=战斗页。 */
	UPROPERTY(meta = (BindWidget))
	TObjectPtr<UWidgetSwitcher> RightActionSwitcher;

	/** 建造页面右下角按钮：撤回（纯 UI）、重做（纯 UI 灰态）、商店（接入开关）。 */
	UPROPERTY(meta = (BindWidget))
	TObjectPtr<UCastleHUDIconButtonWidget> BuildUndoButton;
	UPROPERTY(meta = (BindWidget))
	TObjectPtr<UCastleHUDIconButtonWidget> BuildRedoButton;
	UPROPERTY(meta = (BindWidget))
	TObjectPtr<UCastleHUDIconButtonWidget> BuildShopButton;

	/** 路径编辑界面右下角按钮：撤回（接 UndoDraftPoint）、重做（纯 UI 灰态）、删除（接 ClearPatrolRoute）。 */
	UPROPERTY(meta = (BindWidget))
	TObjectPtr<UCastleHUDIconButtonWidget> PathUndoButton;
	UPROPERTY(meta = (BindWidget))
	TObjectPtr<UCastleHUDIconButtonWidget> PathRedoButton;
	UPROPERTY(meta = (BindWidget))
	TObjectPtr<UCastleHUDIconButtonWidget> PathDeleteButton;

	/** 战斗界面右下角按钮：暂停/继续、1x/2x 倍速、重试。 */
	UPROPERTY(meta = (BindWidget))
	TObjectPtr<UCastleHUDIconButtonWidget> BattlePauseButton;
	UPROPERTY(meta = (BindWidget))
	TObjectPtr<UCastleHUDIconButtonWidget> BattleSpeedButton;
	UPROPERTY(meta = (BindWidget))
	TObjectPtr<UCastleHUDIconButtonWidget> BattleRetryButton;

private:
	/** 独立战斗测试用正常的 HUD Tick 检查界面优先级。 */
	friend class FCastlePathEditWaypointHUDTest;

	/** 查找并订阅当前世界唯一的路径编辑入口。 */
	void EnsurePatrolRouteBinding();
	/** 依据导演阶段与路径编辑状态计算并同步当前界面模式。 */
	void SyncScreenMode();
	/** 进入路径页或收到草稿与上限变更时，直接向路线 Actor 读取当前点数。 */
	void SyncPathWaypointCount();
	/** 同步战斗暂停与倍速按钮的双态贴图。 */
	void SyncBattleControlButtons();
	/** 同步战斗底部的连续击退进度条。 */
	void SyncBattleProgress();
	/** 从主塔提交同一帧的比例与读数，供初始绑定和生命变化事件共用。 */
	bool SyncTowerHealth(float Current, float Maximum);
	/** 使用导演当前关号和 HUD 三态生成单行胶囊。 */
	void SyncPhaseText(const UCastleDirectorSubsystem* Director);

	UFUNCTION()
	void HandleTowerHealthChanged(float PreviousHealth, float CurrentHealth, float Damage);

	UFUNCTION()
	void HandleShopVisibilityChanged();

	void HandleDirectorPhaseChanged(ECastleDirectorPhase NewPhase);
	void HandleBattleControlStateChanged();
	void HandlePatrolEditingChanged(bool bIsEditing);
	/** 同步左下角操作手册入口（?）的激活高亮底板。 */
	void HandleGuideBookOpenStateChanged(bool bIsOpen);

	UFUNCTION()
	void HandleGuideClicked();
	UFUNCTION()
	void HandleSettingsClicked();
	UFUNCTION()
	void HandleMainMenuClicked();
	UFUNCTION()
	void HandleBuildUndoClicked();
	UFUNCTION()
	void HandleBuildRedoClicked();
	UFUNCTION()
	void HandleBuildShopClicked();
	UFUNCTION()
	void HandlePathUndoClicked();
	UFUNCTION()
	void HandlePathRedoClicked();
	UFUNCTION()
	void HandlePathDeleteClicked();
	UFUNCTION()
	void HandleBattlePauseClicked();
	UFUNCTION()
	void HandleBattleSpeedClicked();
	UFUNCTION()
	void HandleBattleRetryClicked();

	/** HUD 只监听主塔、导演与路径入口，不保存第二份游戏状态。 */
	TWeakObjectPtr<UCastleMainTowerComponent> HealthSource;
	TWeakObjectPtr<UCastleDirectorSubsystem> BoundDirector;
	TWeakObjectPtr<ACastlePatrolRoute> BoundPatrolRoute;
	TWeakObjectPtr<UCastleGachaComponent> BoundShop;
	TWeakObjectPtr<UCastleGuideSubsystem> BoundGuide;
	FDelegateHandle DirectorPhaseHandle;
	FDelegateHandle BattleControlHandle;
	FDelegateHandle PatrolEditingHandle;
	FDelegateHandle WaypointDraftHandle;
	FDelegateHandle GuideBookStateHandle;
	ECastleHUDScreenMode CurrentScreenMode = ECastleHUDScreenMode::Build;
	bool bButtonsBound = false;
};

/** 奖励面板只提交三种固定意图，所有成长和交易由导演原子执行。 */
UCLASS(Abstract)
class MOVING_CASTLE_API UCastleRewardChoiceWidget : public UUserWidget
{
	GENERATED_BODY()
public:
	/** 实例绑定校验供导演启动使用；缺控件不继续运行。 */
	bool HasRequiredBindings() const;
	/** 面板打开前同步一次，首次绘制和后续 Tick 共用真实的奖励状态。 */
	void RefreshRewardChoices(const UCastleDirectorSubsystem& Director);
protected:
	virtual void NativeOnInitialized() override;
	virtual void NativeTick(const FGeometry& Geometry, float DeltaTime) override;
	/** 首项领取玩法金币，绑定名称与奖励 WBP 的按钮一致。 */
	UPROPERTY(meta = (BindWidget)) TObjectPtr<UButton> GoldButton;
	UPROPERTY(meta = (BindWidget)) TObjectPtr<UButton> HealingButton;
	UPROPERTY(meta = (BindWidget)) TObjectPtr<UButton> CopyButton;
	UPROPERTY(meta = (BindWidget)) TObjectPtr<UTextBlock> GoldLabel;
	UPROPERTY(meta = (BindWidget)) TObjectPtr<UTextBlock> HealingLabel;
	UPROPERTY(meta = (BindWidget)) TObjectPtr<UTextBlock> CopyLabel;
	UPROPERTY(meta = (BindWidget)) TObjectPtr<UTextBlock> FailureText;
	/** WBP 定义两张切图及其尺寸；顺序为普通、按下，整行仍是一个按钮。 */
	UPROPERTY(meta = (BindWidget)) TObjectPtr<UWidgetSwitcher> CopyIconStates;
	UPROPERTY(meta = (BindWidget)) TObjectPtr<UImage> HealingIcon;
	UFUNCTION() void ShowCopyPressedIcon();
	UFUNCTION() void ShowCopyNormalIcon();
	UFUNCTION() void ChooseGold();
	UFUNCTION() void ChooseHealing();
	UFUNCTION() void ChooseCopy();
};

/** 暂停时仍由 Slate 处理重新开始按钮；蓝图只保存外观和布局。 */
UCLASS(Abstract)
class MOVING_CASTLE_API UCastleGameOverWidget : public UUserWidget
{
	GENERATED_BODY()
public:
	/** 实例绑定校验供导演启动使用；缺控件不继续运行。 */
	bool HasRequiredBindings() const;
protected:
	virtual void NativeOnInitialized() override;
	virtual void NativeTick(const FGeometry& Geometry, float DeltaTime) override;
	UPROPERTY(meta = (BindWidget)) TObjectPtr<UTextBlock> SummaryText;
	UPROPERTY(meta = (BindWidget)) TObjectPtr<UTextBlock> FailureText;
	UPROPERTY(meta = (BindWidget)) TObjectPtr<UButton> RestartButton;
	/** 结束界面在暂停时也通过 Slate 按下/释放事件切换重试切图，不依赖游戏 Tick。 */
	UPROPERTY(meta = (BindWidget)) TObjectPtr<UWidgetSwitcher> RestartIconStates;
	UPROPERTY(meta = (BindWidget)) TObjectPtr<UImage> SkullIcon;
	UFUNCTION() void ShowRestartPressedIcon();
	UFUNCTION() void ShowRestartNormalIcon();
	UFUNCTION() void Restart();
};
