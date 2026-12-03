// Copyright Epic Games, Inc. All Rights Reserved.

#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR

#include "Castle/Automation/CastlePIEAutomation.h"
#include "Castle/UI/Cards/CastleCardDetailWidget.h"
#include "Castle/UI/Cards/CastleCardPortraitSubsystem.h"
#include "Castle/UI/Cards/CastleShopCardWidget.h"
#include "Castle/UI/CastleHUD.h"
#include "Castle/UI/Gacha/CastleGachaWidget.h"
#include "Castle/UI/Inventory/CastleInventoryWidget.h"
#include "CastleBackpackComponent.h"
#include "CastleBoard.h"
#include "CastleEconomyComponent.h"
#include "CastleGachaComponent.h"
#include "CastlePlayerController.h"
#include "Components/Button.h"
#include "Components/Image.h"
#include "Components/SizeBox.h"
#include "Components/UniformGridPanel.h"
#include "Engine/GameViewportClient.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Framework/Application/SlateApplication.h"
#include "GameFramework/PlayerController.h"
#include "Input/Events.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Misc/App.h"
#include "Misc/AutomationTest.h"
#include "Tests/AutomationCommon.h"
#include "TextureResource.h"
#include "Widgets/SWindow.h"

namespace
{
	// 通过 PIE 窗口的命中路径输入，覆盖真正的事件冒泡和捕获，不占用系统鼠标。
	constexpr uint32 TestPointerIndex = 100;

	FWidgetPath HitAt(const UWorld& World, const FVector2D Position)
	{
		const auto* Viewport = World.GetGameViewport();
		const TSharedPtr<SWindow> Window = Viewport ? Viewport->GetWindow() : nullptr;
		return Window ? FSlateApplication::Get().LocateWindowUnderMouse(Position, {Window.ToSharedRef()}, false, 0) : FWidgetPath();
	}

	FPointerEvent MakePointer(const FVector2D Position, const FVector2D Previous, const FKey& Held,
		const FKey& Effecting = EKeys::Invalid)
	{
		const TSet<FKey> Pressed = Held.IsValid() ? TSet<FKey>{Held} : TSet<FKey>{};
		return FPointerEvent(0u, TestPointerIndex, Position, Previous, Pressed, Effecting, 0.0f, FModifierKeysState());
	}

	bool PressPointer(const UWorld& World, const FVector2D Position, const FKey& Button)
	{
		auto& Slate = FSlateApplication::Get();
		const bool bAllowInactive = Slate.GetHandleDeviceInputWhenApplicationNotActive();
		Slate.SetHandleDeviceInputWhenApplicationNotActive(true);
		const bool bHandled = Slate.RoutePointerDownEvent(HitAt(World, Position), MakePointer(Position, Position, Button, Button)).IsEventHandled();
		Slate.SetHandleDeviceInputWhenApplicationNotActive(bAllowInactive);
		return bHandled;
	}

	FVector2D ScreenPoint(const UWidget& Widget, const FVector2D Fraction)
	{
		const FGeometry& Geometry = Widget.GetCachedGeometry();
		return Geometry.LocalToAbsolute(Geometry.GetLocalSize() * Fraction);
	}

	UMaterialInstanceDynamic* FindFace(UCastleShopCardWidget& Card)
	{
		const auto* Image = Cast<UImage>(Card.GetWidgetFromName(TEXT("CardFace")));
		return Image ? Cast<UMaterialInstanceDynamic>(Image->GetBrush().GetResourceObject()) : nullptr;
	}

	UTextureRenderTarget2D* FindPortrait(UMaterialInstanceDynamic& Face)
	{
		UTexture* Texture = nullptr;
		Face.GetTextureParameterValue(FMaterialParameterInfo(TEXT("Portrait")), Texture);
		return Cast<UTextureRenderTarget2D>(Texture);
	}

	bool ReadPortrait(UTextureRenderTarget2D& Texture, TArray<FFloat16Color>& Pixels)
	{
		return Texture.GameThread_GetRenderTargetResource()->ReadFloat16Pixels(Pixels)
			&& Pixels.Num() == Texture.SizeX * Texture.SizeY && Pixels.Num() > 0;
	}
}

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
	const double StartTime = FPlatformTime::Seconds();
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, StartTime, Phase = 0, StillPixels = TArray<FFloat16Color>()]() mutable
	{
		UWorld* World = GEditor->PlayWorld;
		auto* Player = World ? Cast<ACastlePlayerController>(World->GetFirstPlayerController()) : nullptr;
		auto* HUD = Player ? Player->GetHUD<ACastleHUD>() : nullptr;
		auto* Widget = HUD ? HUD->GetGachaWidget() : nullptr;
		if (!TestNotNull(TEXT("正式抽卡 WBP"), Widget) || !TestTrue(TEXT("完整样式与绑定"), Widget->ValidatePresentation())) { return true; }
		auto* Single = Cast<USizeBox>(Widget->GetWidgetFromName(TEXT("SingleResult")));
		auto* Grid = Cast<UUniformGridPanel>(Widget->GetWidgetFromName(TEXT("ResultsGrid")));
		auto* Foil = Cast<UButton>(Widget->GetWidgetFromName(TEXT("FoilButton")));
		auto* SingleButton = Cast<UButton>(Widget->GetWidgetFromName(TEXT("SingleButton")));
		auto* TenButton = Cast<UButton>(Widget->GetWidgetFromName(TEXT("TenButton")));
		auto* PeekButton = Cast<UButton>(Widget->GetWidgetFromName(TEXT("PeekButton")));
		auto* Detail = Cast<UCastleCardDetailWidget>(Widget->GetWidgetFromName(TEXT("CardDetail")));
		if (!Single || !Grid || !Foil || !SingleButton || !TenButton || !PeekButton || !Detail)
		{
			AddError(TEXT("缺少抽卡结果容器、详情或操作按钮。"));
			return true;
		}
		if (FPlatformTime::Seconds() - StartTime > 45.0)
		{
			AddError(FString::Printf(TEXT("赏牌阶段 %d 等待正式卡面成像超时。"), Phase));
			return true;
		}
		FText Reason;
		if (Phase == 0)
		{
			Player->OpenGacha();
			TestEqual(TEXT("初始余额为 100 金"), Player->GetEconomy()->GetGold(), 100);
			SingleButton->OnClicked.Broadcast();
			TestEqual(TEXT("单抽扣 10 金"), Player->GetEconomy()->GetGold(), 90);
			TestFalse(TEXT("低于 100 金时十连置灰"), TenButton->GetIsEnabled());
			TestEqual(TEXT("单抽只显示一张"), Grid->GetChildrenCount(), 0);
			++Phase;
			return !TestNotNull(TEXT("单抽在独立中央槽创建 3D 卡"), Cast<UCastleShopCardWidget>(Single->GetContent()));
		}
		if (Phase == 1 || Phase == 2)
		{
			auto* Card = Cast<UCastleShopCardWidget>(Single->GetContent());
			if (!TestNotNull(TEXT("单抽卡保持在中央槽"), Card)) { return true; }
			auto* Face = FindFace(*Card);
			auto* Target = Face ? FindPortrait(*Face) : nullptr;
			if (!Target || Card->GetCachedGeometry().GetLocalSize().IsNearlyZero()) { return false; }
			auto& Slate = FSlateApplication::Get();
			const FVector2D Start = ScreenPoint(*Card, FVector2D(0.5, 0.5));
			const FVector2D End = ScreenPoint(*Card, FVector2D(0.9, 0.52));
			const FMaterialParameterInfo CardState(TEXT("CardState"));
			if (Phase == 1)
			{
				if (!TestTrue(TEXT("读取正面建筑透明纹理"), ReadPortrait(*Target, StillPixels))) { return true; }
				TestTrue(TEXT("正面建筑含透明角落和带颜色的实景"), StillPixels[0].A.GetFloat() > 0.95f
					&& StillPixels.ContainsByPredicate([](const FFloat16Color& Pixel)
					{
						return Pixel.A.GetFloat() < 0.05f && FMath::Max3(Pixel.R.GetFloat(), Pixel.G.GetFloat(), Pixel.B.GetFloat()) > 0.025f;
					}));
				FLinearColor Before, After;
				const bool bHadFoilState = Face->GetVectorParameterValue(CardState, Before);
				Foil->OnClicked.Broadcast();
				TestTrue(TEXT("箔光按钮切换同一卡面材质状态"), bHadFoilState
					&& Face->GetVectorParameterValue(CardState, After) && Before.B != After.B && FindPortrait(*Face) == Target);
				Slate.RoutePointerMoveEvent(HitAt(*World, Start), MakePointer(Start, Start, EKeys::Invalid), false);
				TestTrue(TEXT("悬停显示详情浮卡"), Detail->IsVisible());
				if (!TestTrue(TEXT("中央卡通过 Slate 抓住鼠标"), PressPointer(*World, Start, EKeys::LeftMouseButton)
					&& Card->HasMouseCaptureByUser(0, TestPointerIndex))) { return true; }
				Slate.RoutePointerMoveEvent(HitAt(*World, End), MakePointer(End, Start, EKeys::LeftMouseButton), false);
				const auto* Retainer = Cast<URetainerBox>(Card->GetWidgetFromName(TEXT("CardProjection")));
				auto* Projection = Retainer ? Retainer->GetEffectMaterial() : nullptr;
				FLinearColor Axis;
				TestTrue(TEXT("拖动同时倾斜卡窗与整张卡的透视"), Face->GetVectorParameterValue(CardState, After)
					&& FMath::Abs(After.R) > 0.25f && Projection
					&& Projection->GetVectorParameterValue(FMaterialParameterInfo(TEXT("ProjectionX")), Axis) && !FMath::IsNearlyZero(Axis.B));
				++Phase;
				return false;
			}
			auto* Studio = World->GetSubsystem<UCastleCardPortraitSubsystem>();
			auto* Dynamic = Studio ? Studio->GetDynamicTexture(Card) : nullptr;
			if (!Dynamic || Dynamic != Target) { return false; }
			TArray<FFloat16Color> Tilted;
			if (!TestTrue(TEXT("读取倾斜后真实建筑成像"), ReadPortrait(*Dynamic, Tilted) && Tilted.Num() == StillPixels.Num()))
			{
				return true;
			}
			int32 MovedPixels = 0;
			for (int32 Index = 0; Index < Tilted.Num(); ++Index)
			{
				if (FMath::Abs(Tilted[Index].A.GetFloat() - StillPixels[Index].A.GetFloat()) > 0.45f) { ++MovedPixels; }
			}
			TestTrue(TEXT("相机转动改变实际渲染的建筑轮廓"), MovedPixels > Tilted.Num() / 250);
			Slate.RoutePointerUpEvent(HitAt(*World, End), MakePointer(End, End, EKeys::Invalid, EKeys::LeftMouseButton));
			TestFalse(TEXT("松手释放卡面鼠标捕获"), Card->HasMouseCaptureByUser(0, TestPointerIndex));
			PeekButton->OnPressed.Broadcast();
			TestFalse(TEXT("按住透视让出结果区"), Single->IsVisible());
			PeekButton->OnReleased.Broadcast();
			TestTrue(TEXT("松开透视恢复结果区"), Single->IsVisible());
			if (!TestTrue(TEXT("补充十连金币"), Player->GetEconomy()->TryAddGold(100, Reason))) { return true; }
			TenButton->OnClicked.Broadcast();
			TestEqual(TEXT("十连扣 100 金"), Player->GetEconomy()->GetGold(), 90);
			TestNull(TEXT("十连时单抽槽位清空"), Single->GetContent());
			++Phase;
			return !TestEqual(TEXT("十连生成十张独立 3D 卡"), Grid->GetChildrenCount(), 10);
		}
		for (UWidget* Result : Grid->GetAllChildren())
		{
			auto* Card = Cast<UCastleShopCardWidget>(Result);
			if (!TestNotNull(TEXT("结果网格含正式 3D 卡"), Card)) { return true; }
			auto* Face = FindFace(*Card);
			if (!Face || !FindPortrait(*Face)) { return false; }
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
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, bOpened = false]() mutable
	{
		UWorld* World = GEditor->PlayWorld;
		auto* Player = World ? Cast<ACastlePlayerController>(World->GetFirstPlayerController()) : nullptr;
		auto* HUD = Player ? Player->GetHUD<ACastleHUD>() : nullptr;
		auto* Widget = HUD ? HUD->GetInventoryWidget() : nullptr;
		if (!TestNotNull(TEXT("正式库存 WBP"), Widget) || !TestTrue(TEXT("完整背包布局"), Widget->ValidatePresentation())) { return true; }
		auto* Board = Player->GetActiveBoard();
		auto* Pack = Board ? Board->PrototypeBackpack.Get() : nullptr;
		if (!TestNotNull(TEXT("正式棋盘提供背包组件"), Pack)) { return true; }
		const auto* Hotbar = Cast<UUniformGridPanel>(Widget->GetWidgetFromName(TEXT("HotbarGrid")));
		const auto* Storage = Cast<UUniformGridPanel>(Widget->GetWidgetFromName(TEXT("StorageGrid")));
		if (!TestNotNull(TEXT("快捷栏网格"), Hotbar) || !TestNotNull(TEXT("存储网格"), Storage)) { return true; }
		if (!bOpened)
		{
			// 在滚动区布置四张同款，验证右键拆半与按住划过两格后单张写入。
			FCastleInventorySlot First;
			FText Reason;
			if (!TestTrue(TEXT("准备存储区测试栈"), Pack->TryGetHotbarSlot(0, First)
				&& Pack->TrySetSlot({true, 0}, {First.Descriptor, 4}, Reason))) { return true; }
			Player->ToggleInventory();
			bOpened = true;
			return !TestTrue(TEXT("背包取得唯一模态输入"), Player->IsInventoryOpen() && Player->IsModalInputActive());
		}
		TestEqual(TEXT("底部十个快捷槽"), Hotbar->GetChildrenCount(), 10);
		if (!TestEqual(TEXT("最小存储区四行"), Storage->GetChildrenCount(), 40)) { return true; }
		const FVector2D Source = ScreenPoint(*Storage->GetChildAt(0), FVector2D(0.5, 0.5));
		const FVector2D FirstTarget = ScreenPoint(*Storage->GetChildAt(1), FVector2D(0.5, 0.5));
		const FVector2D SecondTarget = ScreenPoint(*Storage->GetChildAt(2), FVector2D(0.5, 0.5));
		auto& Slate = FSlateApplication::Get();
		const FKey Right = EKeys::RightMouseButton;
		TestTrue(TEXT("滚动区内的右键交给背包槽位"), PressPointer(*World, Source, Right)
			&& Widget->HasMouseCaptureByUser(0, TestPointerIndex));
		Slate.RoutePointerUpEvent(HitAt(*World, Source), MakePointer(Source, Source, EKeys::Invalid, Right));
		TestEqual(TEXT("右键拆半后原栈剩两张"), Pack->GetStorageSlots()[0].Count, 2);
		TestTrue(TEXT("在空槽开始右键拖涂"), PressPointer(*World, FirstTarget, Right)
			&& Widget->HasMouseCaptureByUser(0, TestPointerIndex));
		Slate.RoutePointerMoveEvent(HitAt(*World, SecondTarget), MakePointer(SecondTarget, FirstTarget, Right), false);
		Slate.RoutePointerUpEvent(HitAt(*World, SecondTarget), MakePointer(SecondTarget, SecondTarget, EKeys::Invalid, Right));
		TestEqual(TEXT("首次按下的槽收到一张"), Pack->GetStorageSlots()[1].Count, 1);
		TestEqual(TEXT("拖经的槽收到一张"), Pack->GetStorageSlots()[2].Count, 1);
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
