// Copyright Epic Games, Inc. All Rights Reserved.

#include "CastleHUD.h"

#include "Blueprint/UserWidget.h"
#include "BuildBar/CastleBuildBarWidget.h"
#include "CastlePlayerController.h"
#include "CastleGachaComponent.h"
#include "Gacha/CastleGachaWidget.h"
#include "Inventory/CastleInventoryWidget.h"
#include "Economy/CastleEconomyHUDWidget.h"
#include "Engine/Canvas.h"
#include "GameFramework/PlayerController.h"
#include "Moving_Castle.h"
#include "UObject/ConstructorHelpers.h"

namespace
{
	/** HUD 唯一使用的建造栏资产；名字和位置供出错时明确定位。 */
	constexpr TCHAR BuildBarAssetPath[] = TEXT("/Game/MovingCastle/UI/BuildBar/WBP_BuildBar");
	/** 金币与快捷键提示的正式 WBP；保留硬引用，保证与 HUD 一同烘焙。 */
	constexpr TCHAR EconomyHUDAssetPath[] = TEXT("/Game/MovingCastle/UI/Economy/WBP_EconomyHUD");
	// HUD 持有明确的 Cook 强引用，槽位和详情则由两个主 WBP 序列化。
	constexpr TCHAR GachaAssetPath[] = TEXT("/Game/MovingCastle/UI/Gacha/WBP_RoomGacha");
	constexpr TCHAR InventoryAssetPath[] = TEXT("/Game/MovingCastle/UI/Inventory/WBP_Inventory");
}

ACastleHUD::ACastleHUD()
{
	static const ConstructorHelpers::FClassFinder<UCastleBuildBarWidget> BuildBarClass(BuildBarAssetPath);
	BuildBarWidgetClass = BuildBarClass.Class;
	static const ConstructorHelpers::FClassFinder<UCastleEconomyHUDWidget> EconomyHUDClass(EconomyHUDAssetPath);
	EconomyWidgetClass = EconomyHUDClass.Class;
	static const ConstructorHelpers::FClassFinder<UCastleGachaWidget> GachaClass(GachaAssetPath);
	GachaWidgetClass = GachaClass.Class;
	static const ConstructorHelpers::FClassFinder<UCastleInventoryWidget> InventoryClass(InventoryAssetPath);
	InventoryWidgetClass = InventoryClass.Class;
}

void ACastleHUD::BeginPlay()
{
	Super::BeginPlay();

	// 使用引擎已绑定到 HUD 的控制器，而不是跨本地玩家搜索控制器。
	if (!IsValid(PlayerOwner))
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("城堡 HUD %s 无法加载建造栏 %s：PlayerOwner 为空。"),
			*GetPathName(), BuildBarAssetPath);
		return;
	}

	if (BuildBarWidgetClass == nullptr)
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("城堡 HUD 无法找到有效的建造栏 WBP：%s。"), BuildBarAssetPath);
		return;
	}
	BuildBarWidget = CreateWidget<UCastleBuildBarWidget>(PlayerOwner, BuildBarWidgetClass);
	if (BuildBarWidget == nullptr)
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("城堡 HUD 无法实例化建造栏 WBP：%s。"), BuildBarAssetPath);
		return;
	}

	// 底部居中和完整等比缩放由 WBP 设计器的 Canvas / ScaleBox 负责。
	BuildBarWidget->AddToViewport(20);

	if (!IsValid(EconomyWidgetClass.Get()))
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("城堡 HUD 无法找到有效的金币 WBP：%s。"), EconomyHUDAssetPath);
		return;
	}
	UCastleEconomyHUDWidget* NewEconomyWidget = CreateWidget<UCastleEconomyHUDWidget>(PlayerOwner, EconomyWidgetClass);
	if (!IsValid(NewEconomyWidget))
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("城堡 HUD 无法实例化金币 WBP：%s。"), EconomyHUDAssetPath);
		return;
	}
	if (!NewEconomyWidget->BindToOwningEconomy())
	{
		// 错误已由金币 WBP 记录；不能用旧的 Canvas 文字或占位余额替代。
		return;
	}

	// 在商店和导演模态之下展示；提示是只读标签，不截获准星放置的鼠标输入。
	EconomyWidget = NewEconomyWidget;
	EconomyWidget->SetVisibility(ESlateVisibility::HitTestInvisible);
	EconomyWidget->AddToViewport(20);

	auto* CastleController = Cast<ACastlePlayerController>(PlayerOwner);
	if (!CastleController || !GachaWidgetClass || !InventoryWidgetClass)
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("城堡 HUD %s 缺少控制器或正式抽卡/背包布局：%s，%s。"),
			*GetPathName(), GachaAssetPath, InventoryAssetPath);
		return;
	}
	auto* NewGacha = CreateWidget<UCastleGachaWidget>(PlayerOwner, GachaWidgetClass);
	auto* NewInventory = CreateWidget<UCastleInventoryWidget>(PlayerOwner, InventoryWidgetClass);
	if (!NewGacha || !NewInventory || !NewInventory->ValidatePresentation()
		|| !NewGacha->BindGacha(CastleController->GetGacha(), CastleController->GetEconomy()))
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("城堡 HUD %s 创建或校验抽卡/背包 WBP 失败。"), *GetPathName());
		return;
	}
	GachaWidget = NewGacha;
	InventoryWidget = NewInventory;
	InventoryWidget->SetVisibility(ESlateVisibility::Collapsed);
	InventoryWidget->AddToViewport(38);
	GachaWidget->AddToViewport(40);
	CastleController->RegisterGachaFocusWidget(*GachaWidget);
	CastleController->GetGacha()->OnGachaChanged.AddUniqueDynamic(this, &ACastleHUD::UpdateOverlayVisibility);
	UpdateOverlayVisibility();
}

void ACastleHUD::UpdateOverlayVisibility()
{
	const auto* Controller = Cast<ACastlePlayerController>(PlayerOwner);
	const bool bGachaOpen = Controller && Controller->GetGacha()->IsGachaOpen();
	if (IsValid(EconomyWidget))
	{
		EconomyWidget->SetVisibility(bGachaOpen ? ESlateVisibility::Collapsed : ESlateVisibility::HitTestInvisible);
	}
	// 建造栏还需维护导演阶段和空岛是否允许建造，所以通过它自己的刷新契约决定显示。
	if (IsValid(BuildBarWidget)) { BuildBarWidget->RefreshForOverlay(); }
}

void ACastleHUD::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	if (auto* Controller = Cast<ACastlePlayerController>(PlayerOwner))
	{
		if (GachaWidget) { Controller->UnregisterGachaFocusWidget(*GachaWidget); }
		Controller->GetGacha()->OnGachaChanged.RemoveDynamic(this, &ACastleHUD::UpdateOverlayVisibility);
	}
	for (UUserWidget* Widget : {static_cast<UUserWidget*>(GachaWidget.Get()), static_cast<UUserWidget*>(InventoryWidget.Get()),
		static_cast<UUserWidget*>(BuildBarWidget.Get()), static_cast<UUserWidget*>(EconomyWidget.Get())})
	{
		if (Widget) { Widget->RemoveFromParent(); }
	}
	Super::EndPlay(EndPlayReason);
}

void ACastleHUD::DrawHUD()
{
	Super::DrawHUD();

	if (Canvas == nullptr)
	{
		return;
	}
	const ACastlePlayerController* Controller = Cast<ACastlePlayerController>(PlayerOwner);
	if (Controller == nullptr || !Controller->ShouldDrawCenterCrosshair())
	{
		// 控制器统一裁定模式与模态状态。设计模式由系统指针表达瞄准位置。
		return;
	}

	const float CenterX = Canvas->SizeX * 0.5f;
	const float CenterY = Canvas->SizeY * 0.5f;
	const float Inner = CrosshairGap;
	const float Outer = CrosshairGap + CrosshairLength;

	// 四段线比单个十字更容易在浅色地面和深色建筑上保持清晰。
	Canvas->K2_DrawLine(FVector2D(CenterX - Outer, CenterY), FVector2D(CenterX - Inner, CenterY), CrosshairThickness, CrosshairColor);
	Canvas->K2_DrawLine(FVector2D(CenterX + Inner, CenterY), FVector2D(CenterX + Outer, CenterY), CrosshairThickness, CrosshairColor);
	Canvas->K2_DrawLine(FVector2D(CenterX, CenterY - Outer), FVector2D(CenterX, CenterY - Inner), CrosshairThickness, CrosshairColor);
	Canvas->K2_DrawLine(FVector2D(CenterX, CenterY + Inner), FVector2D(CenterX, CenterY + Outer), CrosshairThickness, CrosshairColor);
}
