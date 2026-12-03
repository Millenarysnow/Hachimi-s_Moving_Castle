// Copyright Epic Games, Inc. All Rights Reserved.

#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR

#include "Castle/Automation/CastlePIEAutomation.h"
#include "Castle/UI/Cards/CastleCardPortraitSubsystem.h"
#include "Castle/UI/Cards/CastleShopCardWidget.h"
#include "Castle/UI/CastleHUD.h"
#include "Castle/UI/Gacha/CastleGachaWidget.h"
#include "Castle/UI/Inventory/CastleInventoryWidget.h"
#include "CastleEconomyComponent.h"
#include "CastleGachaComponent.h"
#include "CastlePlayerController.h"
#include "Components/Button.h"
#include "Components/SizeBox.h"
#include "Components/UniformGridPanel.h"
#include "GameFramework/PlayerController.h"
#include "Misc/App.h"
#include "Misc/AutomationTest.h"
#include "Tests/AutomationCommon.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCastleGachaCardPresentationTest, "MovingCastle.Gacha.CardPresentation",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FCastleGachaCardPresentationTest::RunTest(const FString&)
{
	if (!TestTrue(TEXT("赏牌测试需真实 RHI"), FApp::CanEverRender())
		|| !CastlePIEAutomation::StartPIE(*this, TEXT("/Game/MovingCastle/Maps/MainMap"), FIntPoint(1920, 1080)))
	{
		return false;
	}
	ADD_LATENT_AUTOMATION_COMMAND(FEngineWaitLatentCommand(1.0f));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this]()
	{
		UWorld* World = GEditor->PlayWorld;
		auto* Player = World ? Cast<ACastlePlayerController>(World->GetFirstPlayerController()) : nullptr;
		auto* HUD = Player ? Player->GetHUD<ACastleHUD>() : nullptr;
		auto* Widget = HUD ? HUD->GetGachaWidget() : nullptr;
		if (!TestNotNull(TEXT("正式抽卡 WBP"), Widget) || !TestTrue(TEXT("完整样式与绑定"), Widget->ValidatePresentation())) { return true; }
		auto* Single = Cast<USizeBox>(Widget->GetWidgetFromName(TEXT("SingleResult")));
		auto* Grid = Cast<UUniformGridPanel>(Widget->GetWidgetFromName(TEXT("ResultsGrid")));
		auto* Foil = Cast<UButton>(Widget->GetWidgetFromName(TEXT("FoilButton")));
		if (!Single || !Grid || !Foil) { AddError(TEXT("缺少抽卡结果容器或箔光按钮。")); return true; }
		Player->OpenGacha();
		FText Reason;
		TArray<FCastleGachaDrawEntry> Entries;
		if (!TestTrue(TEXT("单抽成功"), Player->GetGacha()->TryDrawSingle(Entries, Reason))) { return true; }
		auto* Card = Cast<UCastleShopCardWidget>(Single->GetContent());
		if (!TestNotNull(TEXT("单抽在独立中央槽创建 3D 卡"), Card)) { return true; }
		TestEqual(TEXT("单抽只显示一张"), Grid->GetChildrenCount(), 0);
		Foil->OnClicked.Broadcast();
		if (!Player->GetEconomy()->TryAddGold(100, Reason)
			|| !TestTrue(TEXT("十连成功"), Player->GetGacha()->TryDrawTen(Entries, Reason))) { return true; }
		TestNull(TEXT("十连时单抽槽位清空"), Single->GetContent());
		TestEqual(TEXT("十连生成十张独立 3D 卡"), Grid->GetChildrenCount(), 10);
		for (int32 Index = 0; Index < Grid->GetChildrenCount(); ++Index)
		{
			TestNotNull(TEXT("结果网格含正式 3D 卡"), Cast<UCastleShopCardWidget>(Grid->GetChildAt(Index)));
		}
		Player->GetGacha()->CloseGacha();
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand(CastlePIEAutomation::StopPIE()));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCastleInventoryUIAndHotbarTest, "MovingCastle.Inventory.UIAndHotbar",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCastleInventoryUIAndHotbarTest::RunTest(const FString&)
{
	if (!CastlePIEAutomation::StartPIE(*this, TEXT("/Game/MovingCastle/Maps/MainMap"))) { return false; }
	ADD_LATENT_AUTOMATION_COMMAND(FEngineWaitLatentCommand(1.0f));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this]()
	{
		UWorld* World = GEditor->PlayWorld;
		auto* Player = World ? Cast<ACastlePlayerController>(World->GetFirstPlayerController()) : nullptr;
		auto* HUD = Player ? Player->GetHUD<ACastleHUD>() : nullptr;
		auto* Widget = HUD ? HUD->GetInventoryWidget() : nullptr;
		if (!TestNotNull(TEXT("正式库存 WBP"), Widget) || !TestTrue(TEXT("完整背包布局"), Widget->ValidatePresentation())) { return true; }
		Player->ToggleInventory();
		if (!TestTrue(TEXT("背包取得唯一模态输入"), Player->IsInventoryOpen() && Player->IsModalInputActive())) { return true; }
		const auto* Hotbar = Cast<UUniformGridPanel>(Widget->GetWidgetFromName(TEXT("HotbarGrid")));
		const auto* Storage = Cast<UUniformGridPanel>(Widget->GetWidgetFromName(TEXT("StorageGrid")));
		if (!TestNotNull(TEXT("快捷栏网格"), Hotbar) || !TestNotNull(TEXT("存储网格"), Storage)) { return true; }
		TestEqual(TEXT("底部十个快捷槽"), Hotbar->GetChildrenCount(), 10);
		TestEqual(TEXT("最小存储区四行"), Storage->GetChildrenCount(), 40);
		Player->ToggleGacha();
		TestFalse(TEXT("当前背包锁阻止抽卡叠层"), Player->GetGacha()->IsGachaOpen());
		Player->ToggleInventory();
		TestFalse(TEXT("关闭恢复游戏输入"), Player->IsModalInputActive());
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand(CastlePIEAutomation::StopPIE()));
	return true;
}

#endif
