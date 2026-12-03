// Copyright Epic Games, Inc. All Rights Reserved.
#include "CastleDirectorWidgets.h"
#include "Audio/CastleAudioSubsystem.h"

#include "Castle/Combat/CastleCombatSubsystem.h"
#include "Castle/Controllers/CastlePlayerController.h"
#include "Castle/Guide/CastleGuideSubsystem.h"
#include "Castle/Director/CastleDirectorSubsystem.h"
#include "Castle/UI/Common/CastleHUDControls.h"
#include "Castle/UI/Common/CastleClippedProgressBarWidget.h"
#include "CastleMainTowerComponent.h"
#include "CastleGachaComponent.h"
#include "Components/Button.h"
#include "Components/Image.h"
#include "Components/TextBlock.h"
#include "Components/WidgetSwitcher.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "Kismet/GameplayStatics.h"
#include "Moving_Castle.h"
#include "Units/Navigation/Interaction/CastlePatrolRoute.h"

namespace
{
	/** 固定索引与奖励/结算 WBP 中的两个 Image 对应，检查层级以免按下时切到空控件。 */
	bool HasDirectorActionIconBrushes(const UWidgetSwitcher* Icons)
	{
		return IsValid(Icons) && Icons->GetNumWidgets() == 2
			&& CastleHUDControls::HasValidTextureBrush(Cast<UImage>(Icons->GetWidgetAtIndex(0)))
			&& CastleHUDControls::HasValidTextureBrush(Cast<UImage>(Icons->GetWidgetAtIndex(1)));
	}
}

bool UCastleDirectorNodeLabelWidget::HasRequiredBindings() const
{
	return IsValid(LabelText);
}

bool UCastleDirectorNodeLabelWidget::SetNodeLabel(const FText& Text, const FLinearColor& Color)
{
	if (!IsValid(LabelText))
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("节点标签WBP %s 缺少必需控件 LabelText。"), *GetClass()->GetPathName());
		return false;
	}
	LabelText->SetText(Text);
	LabelText->SetColorAndOpacity(FSlateColor(Color));
	return true;
}

bool UCastleDirectorNodeLabelWidget::TryGetNodeLabel(FText& OutText, FLinearColor& OutColor) const
{
	if (!IsValid(LabelText))
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("读取节点标签失败：WBP %s 缺少必需控件 LabelText。"), *GetClass()->GetPathName());
		return false;
	}
	OutText = LabelText->GetText();
	OutColor = LabelText->GetColorAndOpacity().GetSpecifiedColor();
	return true;
}

bool UCastleDirectorHUDWidget::ComputeHealthFraction(const float CurrentHealth, const float MaxHealth, float& OutFraction)
{
	if (!FMath::IsFinite(CurrentHealth) || !FMath::IsFinite(MaxHealth)
		|| MaxHealth <= 0.0f || CurrentHealth < 0.0f || CurrentHealth > MaxHealth)
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("主塔血条计算失败：生命参数无效（Current=%.3f, Max=%.3f）。"), CurrentHealth, MaxHealth);
		return false;
	}
	OutFraction = CurrentHealth / MaxHealth;
	return true;
}

bool UCastleDirectorHUDWidget::ComputeBattleFraction(const int32 DefeatedCount, const int32 TotalCount, float& OutFraction)
{
	if (TotalCount < 0 || DefeatedCount < 0 || DefeatedCount > TotalCount)
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("战斗击退进度计算失败：进度参数无效（Defeated=%d, Total=%d）。"), DefeatedCount, TotalCount);
		return false;
	}
	// 合法范围已严格检查，正总数的商自然位于设计规定的 0～1。
	OutFraction = TotalCount == 0 ? 0.f : static_cast<float>(DefeatedCount) / static_cast<float>(TotalCount);
	return true;
}

void UCastleDirectorHUDWidget::NativeOnInitialized()
{
	Super::NativeOnInitialized();
	if (!HasRequiredBindings())
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("主界面 HUD WBP %s 缺少必需控件或切图，请检查 WBP 绑定与贴图配置。"),
			*GetClass()->GetPathName());
		return;
	}

	// 按每个按钮对应的展示模式初始化切图状态，缺失状态会在校验中直接报错。
	GuideButton->ConfigurePresentationMode(ECastleHUDButtonPresentationMode::Standard);
	SettingsButton->ConfigurePresentationMode(ECastleHUDButtonPresentationMode::Standard);
	MainMenuButton->ConfigurePresentationMode(ECastleHUDButtonPresentationMode::Standard);

	BuildUndoButton->ConfigurePresentationMode(ECastleHUDButtonPresentationMode::Standard);
	BuildRedoButton->ConfigurePresentationMode(ECastleHUDButtonPresentationMode::WithDisabledState);
	BuildShopButton->ConfigurePresentationMode(ECastleHUDButtonPresentationMode::Standard);
	BuildShopButton->SetActionTooltip(INVTEXT("房间抽卡（B）"));

	PathUndoButton->ConfigurePresentationMode(ECastleHUDButtonPresentationMode::Standard);
	PathRedoButton->ConfigurePresentationMode(ECastleHUDButtonPresentationMode::WithDisabledState);
	PathDeleteButton->ConfigurePresentationMode(ECastleHUDButtonPresentationMode::Standard);

	BattlePauseButton->ConfigurePresentationMode(ECastleHUDButtonPresentationMode::TwoStateToggle);
	BattleSpeedButton->ConfigurePresentationMode(ECastleHUDButtonPresentationMode::TwoStateToggle);
	BattleRetryButton->ConfigurePresentationMode(ECastleHUDButtonPresentationMode::Standard);

	// 建造重做与路径重做当前无后端重做栈，默认显示“没有可复原步骤”的灰态切图。
	BuildRedoButton->SetActionEnabled(false);
	PathRedoButton->SetActionEnabled(false);

	if (!bButtonsBound)
	{
		GuideButton->OnButtonClicked.AddUniqueDynamic(this, &UCastleDirectorHUDWidget::HandleGuideClicked);
		SettingsButton->OnButtonClicked.AddUniqueDynamic(this, &UCastleDirectorHUDWidget::HandleSettingsClicked);
		MainMenuButton->OnButtonClicked.AddUniqueDynamic(this, &UCastleDirectorHUDWidget::HandleMainMenuClicked);
		BuildUndoButton->OnButtonClicked.AddUniqueDynamic(this, &UCastleDirectorHUDWidget::HandleBuildUndoClicked);
		BuildRedoButton->OnButtonClicked.AddUniqueDynamic(this, &UCastleDirectorHUDWidget::HandleBuildRedoClicked);
		BuildShopButton->OnButtonClicked.AddUniqueDynamic(this, &UCastleDirectorHUDWidget::HandleBuildShopClicked);
		PathUndoButton->OnButtonClicked.AddUniqueDynamic(this, &UCastleDirectorHUDWidget::HandlePathUndoClicked);
		PathRedoButton->OnButtonClicked.AddUniqueDynamic(this, &UCastleDirectorHUDWidget::HandlePathRedoClicked);
		PathDeleteButton->OnButtonClicked.AddUniqueDynamic(this, &UCastleDirectorHUDWidget::HandlePathDeleteClicked);
		BattlePauseButton->OnButtonClicked.AddUniqueDynamic(this, &UCastleDirectorHUDWidget::HandleBattlePauseClicked);
		BattleSpeedButton->OnButtonClicked.AddUniqueDynamic(this, &UCastleDirectorHUDWidget::HandleBattleSpeedClicked);
		BattleRetryButton->OnButtonClicked.AddUniqueDynamic(this, &UCastleDirectorHUDWidget::HandleBattleRetryClicked);
		bButtonsBound = true;
	}

	// 初始化时战斗进度条先置空并隐藏，等待进入战斗后显示。
	BattleProgressBar->SetProgress(0.f, 0, 0);
	BattleProgressBar->SetVisibility(ESlateVisibility::Collapsed);
	// 路点文案在进入路径页并读取到实际数据后才显示。
	WaypointPanel->SetVisibility(ESlateVisibility::Collapsed);
	RemainingWaypointText->SetVisibility(ESlateVisibility::Collapsed);
	RightActionSwitcher->SetActiveWidgetIndex(static_cast<int32>(ECastleHUDScreenMode::Build));
}

const UCastleClippedProgressBarWidget* UCastleDirectorHUDWidget::GetHealthBar() const
{
	return MainTowerHealthBar;
}

const UCastleClippedProgressBarWidget* UCastleDirectorHUDWidget::GetBattleBar() const
{
	return BattleProgressBar;
}

bool UCastleDirectorHUDWidget::BindMainTowerHealth(UCastleMainTowerComponent* MainTower)
{
	if (!IsValid(MainTower) || !HasRequiredBindings())
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("主界面 HUD %s 无法绑定主塔：主塔组件 %s 或必需控件/切图无效。"),
			*GetClass()->GetPathName(), *GetPathNameSafe(MainTower));
		return false;
	}
	if (!SyncTowerHealth(MainTower->CurrentHealth, MainTower->MaxHealth))
	{
		return false;
	}
	if (UCastleMainTowerComponent* PreviousSource = HealthSource.Get())
	{
		PreviousSource->OnHealthChanged.RemoveDynamic(this, &UCastleDirectorHUDWidget::HandleTowerHealthChanged);
	}
	HealthSource = MainTower;
	MainTower->OnHealthChanged.AddUniqueDynamic(this, &UCastleDirectorHUDWidget::HandleTowerHealthChanged);

	if (UWorld* World = GetWorld())
	{
		if (UCastleDirectorSubsystem* Director = World->GetSubsystem<UCastleDirectorSubsystem>())
		{
			if (BoundDirector.IsValid())
			{
				BoundDirector->OnDirectorPhaseChanged.Remove(DirectorPhaseHandle);
				BoundDirector->OnBattleControlStateChanged.Remove(BattleControlHandle);
			}
			BoundDirector = Director;
			DirectorPhaseHandle = Director->OnDirectorPhaseChanged.AddUObject(this, &UCastleDirectorHUDWidget::HandleDirectorPhaseChanged);
			BattleControlHandle = Director->OnBattleControlStateChanged.AddUObject(this, &UCastleDirectorHUDWidget::HandleBattleControlStateChanged);
		}
	}

	EnsurePatrolRouteBinding();
	if (UWorld* World = GetWorld(); World && World->GetGameInstance())
	{
		if (UCastleGuideSubsystem* Guide = World->GetGameInstance()->GetSubsystem<UCastleGuideSubsystem>())
		{
			if (BoundGuide.IsValid())
			{
				BoundGuide->OnGuideBookOpenStateChanged.Remove(GuideBookStateHandle);
			}
			BoundGuide = Guide;
			GuideBookStateHandle = Guide->OnGuideBookOpenStateChanged.AddUObject(
				this, &UCastleDirectorHUDWidget::HandleGuideBookOpenStateChanged);
			GuideButton->SetActiveHighlight(Guide->IsGuideBookOpen());
		}
	}
	if (ACastlePlayerController* CastleController = Cast<ACastlePlayerController>(GetOwningPlayer()))
	{
		if (IsValid(CastleController->GetGacha()))
		{
			BoundShop = CastleController->GetGacha();
			BoundShop->OnGachaChanged.AddUniqueDynamic(this, &UCastleDirectorHUDWidget::HandleShopVisibilityChanged);
		}
	}
	SyncScreenMode();
	SyncBattleControlButtons();
	HandleShopVisibilityChanged();
	return true;
}

void UCastleDirectorHUDWidget::HandleShopVisibilityChanged()
{
	if (!BoundShop.IsValid())
	{
		return;
	}
	if (BoundShop->IsGachaOpen())
	{
		// 透景房间商店打开时临时收起底层主界面 HUD，避免顶部血条和四角按钮透出重影。
		SetVisibility(ESlateVisibility::Collapsed);
		return;
	}
	const UCastleDirectorSubsystem* Director = BoundDirector.Get();
	const bool bModalPhase = IsValid(Director)
		&& (Director->GetPhase() == ECastleDirectorPhase::Reward || Director->GetPhase() == ECastleDirectorPhase::GameOver);
	SetVisibility(bModalPhase ? ESlateVisibility::HitTestInvisible : ESlateVisibility::SelfHitTestInvisible);
}

void UCastleDirectorHUDWidget::EnsurePatrolRouteBinding()
{
	if (BoundPatrolRoute.IsValid() || !GetWorld())
	{
		return;
	}
	if (ACastlePatrolRoute* Route = Cast<ACastlePatrolRoute>(UGameplayStatics::GetActorOfClass(GetWorld(), ACastlePatrolRoute::StaticClass())))
	{
		BoundPatrolRoute = Route;
		PatrolEditingHandle = Route->OnEditingStateChanged.AddUObject(this, &UCastleDirectorHUDWidget::HandlePatrolEditingChanged);
		WaypointDraftHandle = Route->OnWaypointDraftChanged.AddUObject(this, &UCastleDirectorHUDWidget::SyncPathWaypointCount);
		// 原路线销毁后若在同一帧绑定了已编辑的新路线，界面模式可能保持不变。
		SyncPathWaypointCount();
	}
}

void UCastleDirectorHUDWidget::SyncScreenMode()
{
	if (!IsValid(RightActionSwitcher) || !IsValid(BattleProgressBar) || !IsValid(PhaseText) || !IsValid(WaypointPanel))
	{
		return;
	}
	ECastleHUDScreenMode TargetMode = ECastleHUDScreenMode::Build;
	const UCastleDirectorSubsystem* Director = BoundDirector.IsValid()
		? BoundDirector.Get()
		: (GetWorld() ? GetWorld()->GetSubsystem<UCastleDirectorSubsystem>() : nullptr);
	const UCastleCombatSubsystem* Combat = GetWorld() ? GetWorld()->GetSubsystem<UCastleCombatSubsystem>() : nullptr;
	if ((IsValid(Director) && Director->IsRunning() && Director->GetPhase() == ECastleDirectorPhase::Battle)
		|| ((!IsValid(Director) || !Director->IsRunning()) && IsValid(Combat) && Combat->IsBattleActive()))
	{
		TargetMode = ECastleHUDScreenMode::Battle;
	}
	else if (BoundPatrolRoute.IsValid() && BoundPatrolRoute->IsEditing())
	{
		TargetMode = ECastleHUDScreenMode::PathEdit;
	}

	const bool bModeChanged = CurrentScreenMode != TargetMode;
	CurrentScreenMode = TargetMode;
	SyncPhaseText(Director);
	RightActionSwitcher->SetActiveWidgetIndex(static_cast<int32>(CurrentScreenMode));
	if (bModeChanged)
	{
		// 模式切换立即显示或折叠，草稿变化由委托更新文案，无需逐帧格式化。
		SyncPathWaypointCount();
	}

	const bool bShowBattleBar = (CurrentScreenMode == ECastleHUDScreenMode::Battle);
	BattleProgressBar->SetVisibility(bShowBattleBar ? ESlateVisibility::HitTestInvisible : ESlateVisibility::Collapsed);
	if (bShowBattleBar)
	{
		SyncBattleProgress();
	}
}

void UCastleDirectorHUDWidget::SyncPhaseText(const UCastleDirectorSubsystem* Director)
{
	// 教学即使正在独立战斗，也只显示固定的两个字。
	FText Text = NSLOCTEXT("CastleDirectorHUD", "TutorialPhase", "教学");
	if (IsValid(Director) && Director->IsRunning())
	{
		FText Phase;
		switch (CurrentScreenMode)
		{
		case ECastleHUDScreenMode::Build: Phase = NSLOCTEXT("CastleDirectorHUD", "BuildPhase", "建造"); break;
		case ECastleHUDScreenMode::PathEdit: Phase = NSLOCTEXT("CastleDirectorHUD", "PathPhase", "路径编辑"); break;
		case ECastleHUDScreenMode::Battle: Phase = NSLOCTEXT("CastleDirectorHUD", "BattlePhase", "战斗"); break;
		}
		Text = FText::Format(NSLOCTEXT("CastleDirectorHUD", "FormalPhase", "第 {0} 关 · {1}"),
			FText::FromString(FString::Printf(TEXT("%02d"), Director->GetNextStep())), Phase);
	}
	if (!PhaseText->GetText().EqualTo(Text))
	{
		PhaseText->SetText(Text);
	}
}

void UCastleDirectorHUDWidget::SyncPathWaypointCount()
{
	if (!IsValid(RemainingWaypointText) || !IsValid(WaypointPanel))
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("主界面 HUD %s 缺少 RemainingWaypointText，无法同步路径点。"), *GetClass()->GetPathName());
		return;
	}
	if (CurrentScreenMode != ECastleHUDScreenMode::PathEdit)
	{
		WaypointPanel->SetVisibility(ESlateVisibility::Collapsed);
		RemainingWaypointText->SetVisibility(ESlateVisibility::Collapsed);
		return;
	}

	const ACastlePatrolRoute* Route = BoundPatrolRoute.Get();
	if (!IsValid(Route))
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("主界面 HUD %s 的路径编辑入口失效，无法读取剩余路径点。"), *GetClass()->GetPathName());
		WaypointPanel->SetVisibility(ESlateVisibility::Collapsed);
		RemainingWaypointText->SetVisibility(ESlateVisibility::Collapsed);
		return;
	}
	// 直接使用草稿的已用量与上限差值，保留预设路线超限时的真实计数。
	RemainingWaypointText->SetText(FText::Format(NSLOCTEXT("CastleDirectorHUD", "RemainingWaypoints", "剩余路径点：{0} / {1}"),
		FText::AsNumber(Route->GetRemainingWaypointCount()), FText::AsNumber(Route->GetMaxPlayerWaypoints())));
	WaypointPanel->SetVisibility(ESlateVisibility::HitTestInvisible);
	RemainingWaypointText->SetVisibility(ESlateVisibility::HitTestInvisible);
}

void UCastleDirectorHUDWidget::SyncBattleControlButtons()
{
	const UCastleDirectorSubsystem* Director = BoundDirector.IsValid()
		? BoundDirector.Get()
		: (GetWorld() ? GetWorld()->GetSubsystem<UCastleDirectorSubsystem>() : nullptr);
	const bool bPaused = IsValid(Director) && Director->IsBattlePaused();
	const bool bDoubleSpeed = IsValid(Director) && Director->IsBattleDoubleSpeed();
	if (IsValid(BattlePauseButton))
	{
		BattlePauseButton->SetAlternateState(bPaused);
	}
	if (IsValid(BattleSpeedButton))
	{
		BattleSpeedButton->SetAlternateState(bDoubleSpeed);
	}
}

void UCastleDirectorHUDWidget::SyncBattleProgress()
{
	if (!IsValid(BattleProgressBar) || CurrentScreenMode != ECastleHUDScreenMode::Battle)
	{
		return;
	}
	const UCastleCombatSubsystem* Combat = GetWorld() ? GetWorld()->GetSubsystem<UCastleCombatSubsystem>() : nullptr;
	if (!IsValid(Combat) || !Combat->IsBattleActive())
	{
		return;
	}
	int32 DefeatedCount = 0;
	int32 TotalCount = 0;
	if (!Combat->GetBattleDefeatedProgress(DefeatedCount, TotalCount))
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("主界面 HUD %s 读取战斗击杀进度失败。"), *GetClass()->GetPathName());
		return;
	}
	float Fraction = 0.f;
	if (!ComputeBattleFraction(DefeatedCount, TotalCount, Fraction))
	{
		return;
	}
	BattleProgressBar->SetProgress(Fraction, DefeatedCount, TotalCount);
}

void UCastleDirectorHUDWidget::NativeTick(const FGeometry& Geometry, const float DeltaTime)
{
	Super::NativeTick(Geometry, DeltaTime);
	EnsurePatrolRouteBinding();
	SyncScreenMode();
	if (CurrentScreenMode == ECastleHUDScreenMode::Battle)
	{
		SyncBattleControlButtons();
	}
}

void UCastleDirectorHUDWidget::HandleTowerHealthChanged(float PreviousHealth, float CurrentHealth, float Damage)
{
	const UCastleMainTowerComponent* MainTower = HealthSource.Get();
	if (!IsValid(MainTower) || !IsValid(MainTowerHealthBar))
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("主界面 HUD %s 无法更新主塔血条：主塔组件 %s 或 MainTowerHealthBar 已失效。"),
			*GetClass()->GetPathName(), *GetPathNameSafe(MainTower));
		SetVisibility(ESlateVisibility::Collapsed);
		return;
	}
	SyncTowerHealth(CurrentHealth, MainTower->MaxHealth);
}

bool UCastleDirectorHUDWidget::SyncTowerHealth(const float Current, const float Maximum)
{
	float Fraction = 0.f;
	if (!ComputeHealthFraction(Current, Maximum, Fraction))
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("主界面 HUD %s 拒绝非法主塔生命。"), *GetClass()->GetPathName());
		return false;
	}
	// 读数使用四舍五入后的整数，裁切仍使用真实比例，教学锁血 50/1000 保持正好 5%。
	return MainTowerHealthBar->SetProgress(Fraction, FMath::RoundToInt64(Current), FMath::RoundToInt64(Maximum));
}

void UCastleDirectorHUDWidget::HandleDirectorPhaseChanged(const ECastleDirectorPhase NewPhase)
{
	SyncScreenMode();
	SyncBattleControlButtons();
}

void UCastleDirectorHUDWidget::HandleBattleControlStateChanged()
{
	SyncBattleControlButtons();
}

void UCastleDirectorHUDWidget::HandlePatrolEditingChanged(const bool bIsEditing)
{
	SyncScreenMode();
}

void UCastleDirectorHUDWidget::HandleGuideBookOpenStateChanged(const bool bIsOpen)
{
	if (IsValid(GuideButton))
	{
		GuideButton->SetActiveHighlight(bIsOpen);
	}
}

void UCastleDirectorHUDWidget::HandleGuideClicked()
{
	UCastleGuideSubsystem* Guide = GetWorld() && GetWorld()->GetGameInstance()
		? GetWorld()->GetGameInstance()->GetSubsystem<UCastleGuideSubsystem>() : nullptr;
	ACastlePlayerController* Controller = Cast<ACastlePlayerController>(GetOwningPlayer());
	FText Failure;
	if (!Guide || !Guide->ShowGuideBook(Controller, Failure))
	{
		if (Failure.IsEmpty()) { Failure = INVTEXT("主界面 HUD 无法取得图文百科子系统或玩家控制器。"); }
		UE_LOG(LogMoving_Castle, Error, TEXT("主界面 HUD %s 打开图文百科失败：%s"), *GetClass()->GetPathName(), *Failure.ToString());
	}
}

void UCastleDirectorHUDWidget::HandleSettingsClicked()
{
	// 设置按钮和世界快捷键都交给控制器仲裁输入状态。
	if (auto* Controller = GetOwningPlayer<ACastlePlayerController>()) { Controller->ToggleControlSettings(); }
}

void UCastleDirectorHUDWidget::HandleMainMenuClicked()
{
	ACastlePlayerController* Controller = GetOwningPlayer<ACastlePlayerController>();
	if (!IsValid(Controller))
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("主界面 HUD %s 返回主菜单失败：缺少有效的 ACastlePlayerController。"),
			*GetClass()->GetPathName());
		return;
	}
	FText Failure;
	Controller->RequestReturnToMainMenu(Failure);
}

void UCastleDirectorHUDWidget::HandleBuildUndoClicked()
{
	UE_LOG(LogMoving_Castle, Display, TEXT("主界面 HUD：点击建造撤回按钮（后端逻辑暂未实现）。"));
}

void UCastleDirectorHUDWidget::HandleBuildRedoClicked()
{
	UE_LOG(LogMoving_Castle, Display, TEXT("主界面 HUD：点击建造重做按钮（后端逻辑暂未实现）。"));
}

void UCastleDirectorHUDWidget::HandleBuildShopClicked()
{
	if (ACastlePlayerController* Controller = Cast<ACastlePlayerController>(GetOwningPlayer()))
	{
		Controller->ToggleGacha();
	}
}

void UCastleDirectorHUDWidget::SetTutorialShopButtonEnabled(const bool bEnabled)
{
	BuildShopButton->SetActionEnabled(bEnabled);
}

void UCastleDirectorHUDWidget::HandlePathUndoClicked()
{
	EnsurePatrolRouteBinding();
	if (BoundPatrolRoute.IsValid())
	{
		BoundPatrolRoute->UndoDraftPoint();
	}
}

void UCastleDirectorHUDWidget::HandlePathRedoClicked()
{
	UE_LOG(LogMoving_Castle, Display, TEXT("主界面 HUD：点击路径重做按钮（后端逻辑暂未实现）。"));
}

void UCastleDirectorHUDWidget::HandlePathDeleteClicked()
{
	EnsurePatrolRouteBinding();
	if (BoundPatrolRoute.IsValid())
	{
		BoundPatrolRoute->ClearPatrolRoute();
	}
}

void UCastleDirectorHUDWidget::HandleBattlePauseClicked()
{
	if (UCastleDirectorSubsystem* Director = GetWorld() ? GetWorld()->GetSubsystem<UCastleDirectorSubsystem>() : nullptr)
	{
		Director->ToggleBattlePause();
	}
}

void UCastleDirectorHUDWidget::HandleBattleSpeedClicked()
{
	if (UCastleDirectorSubsystem* Director = GetWorld() ? GetWorld()->GetSubsystem<UCastleDirectorSubsystem>() : nullptr)
	{
		Director->ToggleBattleSpeed();
	}
}

void UCastleDirectorHUDWidget::HandleBattleRetryClicked()
{
	if (UCastleDirectorSubsystem* Director = GetWorld() ? GetWorld()->GetSubsystem<UCastleDirectorSubsystem>() : nullptr)
	{
		Director->RestartCurrentMap();
	}
}

void UCastleDirectorHUDWidget::NativeDestruct()
{
	if (UCastleMainTowerComponent* MainTower = HealthSource.Get())
	{
		MainTower->OnHealthChanged.RemoveDynamic(this, &UCastleDirectorHUDWidget::HandleTowerHealthChanged);
		HealthSource.Reset();
	}
	if (UCastleDirectorSubsystem* Director = BoundDirector.Get())
	{
		Director->OnDirectorPhaseChanged.Remove(DirectorPhaseHandle);
		Director->OnBattleControlStateChanged.Remove(BattleControlHandle);
		BoundDirector.Reset();
	}
	if (ACastlePatrolRoute* Route = BoundPatrolRoute.Get())
	{
		Route->OnEditingStateChanged.Remove(PatrolEditingHandle);
		Route->OnWaypointDraftChanged.Remove(WaypointDraftHandle);
		BoundPatrolRoute.Reset();
	}
	if (UCastleGachaComponent* Shop = BoundShop.Get())
	{
		Shop->OnGachaChanged.RemoveDynamic(this, &UCastleDirectorHUDWidget::HandleShopVisibilityChanged);
		BoundShop.Reset();
	}
	if (UCastleGuideSubsystem* Guide = BoundGuide.Get())
	{
		Guide->OnGuideBookOpenStateChanged.Remove(GuideBookStateHandle);
		GuideBookStateHandle.Reset();
		BoundGuide.Reset();
	}
	Super::NativeDestruct();
}

bool UCastleDirectorHUDWidget::HasRequiredBindings() const
{
	if (!IsValid(MainTowerHealthBar) || !MainTowerHealthBar->ValidatePresentation(false))
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("主界面 HUD %s 缺少有效的顶部主塔血条 MainTowerHealthBar。"), *GetClass()->GetPathName());
		return false;
	}
	if (!IsValid(BattleProgressBar) || !BattleProgressBar->ValidatePresentation(true))
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("主界面 HUD %s 缺少有效的底部击退进度条 BattleProgressBar。"), *GetClass()->GetPathName());
		return false;
	}
	if (!IsValid(WaypointPanel) || !CastleHUDControls::HasHUDFont(RemainingWaypointText)
		|| !CastleHUDControls::HasHUDFont(PhaseText)
		|| !CastleHUDControls::HasHUDKitBrush(WaypointBackground, TEXT("Panel_Ink"), 16, 160, 80)
		|| !CastleHUDControls::HasHUDKitBrush(PhaseBackground, TEXT("Panel_Ink"), 16, 160, 80)
		|| !CastleHUDControls::HasHUDKitBrush(UtilityTray, TEXT("Panel_Tray"), 16, 160, 80)
		|| !CastleHUDControls::HasHUDKitBrush(ActionTray, TEXT("Panel_Tray"), 16, 160, 80))
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("主界面 HUD %s 的阶段胶囊、路径提示或动作托盘配置无效。"), *GetClass()->GetPathName());
		return false;
	}
	if (!IsValid(RightActionSwitcher) || RightActionSwitcher->GetNumWidgets() != 3)
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("主界面 HUD %s 的 RightActionSwitcher 缺失或子页数不为 3（实际 %d）。"),
			*GetClass()->GetPathName(), IsValid(RightActionSwitcher) ? RightActionSwitcher->GetNumWidgets() : 0);
		return false;
	}

	const struct
	{
		const TCHAR* Name;
		const UCastleHUDIconButtonWidget* Button;
		ECastleHUDButtonPresentationMode Mode;
	} RequiredButtons[] = {
		{TEXT("GuideButton"), GuideButton, ECastleHUDButtonPresentationMode::Standard},
		{TEXT("SettingsButton"), SettingsButton, ECastleHUDButtonPresentationMode::Standard},
		{TEXT("MainMenuButton"), MainMenuButton, ECastleHUDButtonPresentationMode::Standard},
		{TEXT("BuildUndoButton"), BuildUndoButton, ECastleHUDButtonPresentationMode::Standard},
		{TEXT("BuildRedoButton"), BuildRedoButton, ECastleHUDButtonPresentationMode::WithDisabledState},
		{TEXT("BuildShopButton"), BuildShopButton, ECastleHUDButtonPresentationMode::Standard},
		{TEXT("PathUndoButton"), PathUndoButton, ECastleHUDButtonPresentationMode::Standard},
		{TEXT("PathRedoButton"), PathRedoButton, ECastleHUDButtonPresentationMode::WithDisabledState},
		{TEXT("PathDeleteButton"), PathDeleteButton, ECastleHUDButtonPresentationMode::Standard},
		{TEXT("BattlePauseButton"), BattlePauseButton, ECastleHUDButtonPresentationMode::TwoStateToggle},
		{TEXT("BattleSpeedButton"), BattleSpeedButton, ECastleHUDButtonPresentationMode::TwoStateToggle},
		{TEXT("BattleRetryButton"), BattleRetryButton, ECastleHUDButtonPresentationMode::Standard}
	};
	for (const auto& Entry : RequiredButtons)
	{
		if (!IsValid(Entry.Button) || !Entry.Button->ValidatePresentation(Entry.Mode))
		{
			UE_LOG(LogMoving_Castle, Error, TEXT("主界面 HUD %s 的按钮 %s 缺失或切图配置无效。"),
				*GetClass()->GetPathName(), Entry.Name);
			return false;
		}
	}
	return true;
}

void UCastleRewardChoiceWidget::NativeOnInitialized()
{
	Super::NativeOnInitialized();
	SetIsFocusable(true);
	// BindWidget 缺失属于资产错误，不能创建临时按钮冒充配置成功。
	if (!HasRequiredBindings())
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("奖励 WBP %s 的必需控件、回血图标或复制奖励普通/按下笔刷无效，请检查资源与显示尺寸。"), *GetClass()->GetPathName());
		return;
	}
	GoldButton->OnClicked.AddDynamic(this, &UCastleRewardChoiceWidget::ChooseGold);
	HealingButton->OnClicked.AddDynamic(this, &UCastleRewardChoiceWidget::ChooseHealing);
	CopyButton->OnClicked.AddDynamic(this, &UCastleRewardChoiceWidget::ChooseCopy);
	// 图标只是按钮内容，按下/释放只切换图像；点击仍走原有奖励事务。
	CopyButton->OnPressed.AddDynamic(this, &UCastleRewardChoiceWidget::ShowCopyPressedIcon);
	CopyButton->OnReleased.AddDynamic(this, &UCastleRewardChoiceWidget::ShowCopyNormalIcon);
}

void UCastleRewardChoiceWidget::ShowCopyPressedIcon()
{
	CopyIconStates->SetActiveWidgetIndex(1);
}

void UCastleRewardChoiceWidget::ShowCopyNormalIcon()
{
	CopyIconStates->SetActiveWidgetIndex(0);
}

void UCastleRewardChoiceWidget::NativeTick(const FGeometry& Geometry, const float DeltaTime)
{
	Super::NativeTick(Geometry, DeltaTime);
	if (const auto* Director = GetWorld()->GetSubsystem<UCastleDirectorSubsystem>())
	{
		RefreshRewardChoices(*Director);
	}
}

void UCastleRewardChoiceWidget::RefreshRewardChoices(const UCastleDirectorSubsystem& Director)
{
	// 原生初始化已用 HasRequiredBindings 报告缺绑定，单独预览或测试构造时也不读空控件。
	if (!GoldLabel || !HealingLabel || !CopyLabel || !CopyButton || !FailureText) { return; }
	// 面板展示基础奖励，实际含徽章到账由导演提交后记录。
	GoldLabel->SetText(Director.GetRewardLabel(ECastleDirectorReward::Gold));
	HealingLabel->SetText(Director.GetRewardLabel(ECastleDirectorReward::Healing));
	CopyLabel->SetText(Director.GetRewardLabel(ECastleDirectorReward::CopyFunctionalBuilding));
	// 第三项不可用时在面板上给出原因，其他奖励仍可正常选择。
	FText CopyUnavailableReason;
	const bool bCopyAvailable = Director.CanChooseCopyFunctionalBuildingReward(CopyUnavailableReason);
	CopyButton->SetIsEnabled(bCopyAvailable);
	FailureText->SetText(bCopyAvailable ? Director.GetStatusMessage() : CopyUnavailableReason);
}

void UCastleRewardChoiceWidget::ChooseGold()
{
	UCastleAudioSubsystem::PlaySFX(GetWorld(), ECastleSFXEvent::Button);
	FText Reason;
	GetWorld()->GetSubsystem<UCastleDirectorSubsystem>()->TryChooseReward(ECastleDirectorReward::Gold, Reason);
}
void UCastleRewardChoiceWidget::ChooseHealing()
{
	UCastleAudioSubsystem::PlaySFX(GetWorld(), ECastleSFXEvent::Button);
	FText Reason;
	GetWorld()->GetSubsystem<UCastleDirectorSubsystem>()->TryChooseReward(ECastleDirectorReward::Healing, Reason);
}
void UCastleRewardChoiceWidget::ChooseCopy()
{
	UCastleAudioSubsystem::PlaySFX(GetWorld(), ECastleSFXEvent::Button);
	FText Reason;
	GetWorld()->GetSubsystem<UCastleDirectorSubsystem>()->TryChooseReward(ECastleDirectorReward::CopyFunctionalBuilding, Reason);
}

void UCastleGameOverWidget::NativeOnInitialized()
{
	Super::NativeOnInitialized();
	SetIsFocusable(true);
	if (!HasRequiredBindings())
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("游戏结束 WBP %s 的必需控件、骷髅图标或重试普通/按下笔刷无效，请检查资源与显示尺寸。"), *GetClass()->GetPathName());
		return;
	}
	RestartButton->OnClicked.AddDynamic(this, &UCastleGameOverWidget::Restart);
	// 世界已暂停时，Slate 仍能即时更新按压反馈；不改变重试实际触发时机。
	RestartButton->OnPressed.AddDynamic(this, &UCastleGameOverWidget::ShowRestartPressedIcon);
	RestartButton->OnReleased.AddDynamic(this, &UCastleGameOverWidget::ShowRestartNormalIcon);
}

void UCastleGameOverWidget::ShowRestartPressedIcon()
{
	RestartIconStates->SetActiveWidgetIndex(1);
}

void UCastleGameOverWidget::ShowRestartNormalIcon()
{
	RestartIconStates->SetActiveWidgetIndex(0);
}

void UCastleGameOverWidget::NativeTick(const FGeometry& Geometry, const float DeltaTime)
{
	Super::NativeTick(Geometry, DeltaTime);
	UCastleDirectorSubsystem* Director = GetWorld()->GetSubsystem<UCastleDirectorSubsystem>();
	if (Director && SummaryText && FailureText)
	{
		SummaryText->SetText(FText::FromString(FString::Printf(TEXT("游戏结束 · 通过 %d 关"), Director->GetClearedSteps())));
		FailureText->SetText(Director->GetGameOverFailure());
	}
}

void UCastleGameOverWidget::Restart()
{
	UCastleAudioSubsystem::PlaySFX(GetWorld(), ECastleSFXEvent::Button);
	GetWorld()->GetSubsystem<UCastleDirectorSubsystem>()->RestartCurrentMap();
}

bool UCastleRewardChoiceWidget::HasRequiredBindings() const
{
	return GoldButton && HealingButton && CopyButton && GoldLabel && HealingLabel && CopyLabel && FailureText
		&& CastleHUDControls::HasValidTextureBrush(HealingIcon) && HasDirectorActionIconBrushes(CopyIconStates);
}

bool UCastleGameOverWidget::HasRequiredBindings() const
{
	return SummaryText && FailureText && RestartButton
		&& CastleHUDControls::HasValidTextureBrush(SkullIcon) && HasDirectorActionIconBrushes(RestartIconStates);
}
