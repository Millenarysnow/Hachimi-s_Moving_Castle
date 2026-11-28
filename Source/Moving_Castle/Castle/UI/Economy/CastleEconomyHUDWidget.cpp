// Copyright Epic Games, Inc. All Rights Reserved.

#include "CastleEconomyHUDWidget.h"

#include "CastleEconomyComponent.h"
#include "Castle/UI/Common/CastleHUDControls.h"
#include "CastlePlayerController.h"
#include "Components/Image.h"
#include "Components/TextBlock.h"
#include "Moving_Castle.h"

bool UCastleEconomyHUDWidget::BindToOwningEconomy()
{
	if (!CastleHUDControls::HasHUDFont(GoldText)
		|| !CastleHUDControls::HasHUDKitBrush(CoinIcon, TEXT("Coin"))
		|| !CastleHUDControls::HasHUDKitBrush(WalletPanel, TEXT("Panel_Ink"), 16, 160, 80))
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("金币 HUD %s 的字体、金币或九宫格底板无效。"), *GetClass()->GetPathName());
		return false;
	}
	// 以创建控件的玩家为唯一账户来源；测试关卡和正式关卡使用同一个 WBP。
	const ACastlePlayerController* Controller = Cast<ACastlePlayerController>(GetOwningPlayer());
	if (!IsValid(Controller) || !IsValid(Controller->GetEconomy()))
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("金币 HUD %s 的拥有者 %s 没有有效的城堡金币账户。"),
			*GetClass()->GetPathName(), *GetPathNameSafe(GetOwningPlayer()));
		return false;
	}
	UCastleEconomyComponent* Account = Controller->GetEconomy();
	Economy = Account;
	Account->OnGoldChanged.AddUniqueDynamic(this, &UCastleEconomyHUDWidget::HandleGoldChanged);
	HandleGoldChanged(Account->GetGold(), Account->GetGold());
	return true;
}

void UCastleEconomyHUDWidget::HandleGoldChanged(int32 PreviousGold, int32 CurrentGold)
{
	// 只使用提交后的余额，避免初始发放和后续收支由两个不同的公式驱动 UI。
	GoldText->SetText(FText::AsNumber(CurrentGold));
}

void UCastleEconomyHUDWidget::NativeDestruct()
{
	if (UCastleEconomyComponent* Account = Economy.Get())
	{
		Account->OnGoldChanged.RemoveDynamic(this, &UCastleEconomyHUDWidget::HandleGoldChanged);
		Economy.Reset();
	}
	Super::NativeDestruct();
}
