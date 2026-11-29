#if WITH_EDITOR && WITH_DEV_AUTOMATION_TESTS

#include "Blueprint/WidgetBlueprintLibrary.h"
#include "Castle/Automation/CastlePIEAutomation.h"
#include "Castle/Controllers/CastlePlayerController.h"
#include "Castle/Dialogue/CastleDialogueSubsystem.h"
#include "Castle/Director/CastleDirectorSubsystem.h"
#include "Castle/Guide/CastleGuideSubsystem.h"
#include "Castle/Loading/CastleLoadingScreenDataAsset.h"
#include "Castle/Loading/CastleLoadingScreenSubsystem.h"
#include "Castle/Loading/SCastleLoadingScreenWidget.h"
#include "Castle/MainMenu/CastleMenuController.h"
#include "Castle/Tutorial/CastleTutorialDirector.h"
#include "Castle/UI/Common/CastleHUDControls.h"
#include "Castle/UI/Director/CastleDirectorWidgets.h"
#include "Engine/GameInstance.h"
#include "Engine/GameViewportClient.h"
#include "Engine/UserInterfaceSettings.h"
#include "Framework/Application/SlateApplication.h"
#include "HAL/FileManager.h"
#include "Kismet/GameplayStatics.h"
#include "UnrealClient.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCastleLoadingAssetsTest, "MovingCastle.UI.LoadingScreen.Assets",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCastleLoadingAssetsTest::RunTest(const FString& Parameters)
{
	auto* Asset = GetDefault<UCastleLoadingScreenSettings>()->LoadingConfig.LoadSynchronous();
	if (!TestNotNull(TEXT("通过项目设置找到加载配置"), Asset))
	{
		return false;
	}
	FString Error;
	const bool bValid = Asset->Validate(Error);
	TestTrue(FString::Printf(TEXT("加载资源与规格完整 %s"), *Error), bValid);
	TestFalse(TEXT("正式加载配置包含强类型预加载蓝图类"), Asset->GameplayPreloadClasses.IsEmpty());
	for (const TSoftClassPtr<UObject>& ClassRef : Asset->GameplayPreloadClasses)
	{
		TestNotNull(FString::Printf(TEXT("预加载类 %s 可解析为有效生成类"), *ClassRef.ToString()), ClassRef.LoadSynchronous());
	}

	// 按正式旅行所用的同一校验入口构造坏资产，不改动磁盘配置。
	auto* EditorBlueprintPath = DuplicateObject(Asset, GetTransientPackage());
	EditorBlueprintPath->GameplayPreloadAssets.Add(FSoftObjectPath(TEXT("/Game/MovingCastle/UI/Director/WBP_DirectorHUD.WBP_DirectorHUD")));
	TestFalse(TEXT("拒绝在 GameplayPreloadAssets 中填入非 _C 蓝图资产"), EditorBlueprintPath->Validate(Error));
	TestTrue(TEXT("错误明确指出须改用 GameplayPreloadClasses"), Error.Contains(TEXT("GameplayPreloadClasses")));

	auto* MissingFrame = DuplicateObject(Asset, GetTransientPackage());
	MissingFrame->Frames[17] = nullptr;
	TestFalse(TEXT("缺帧配置明确拒绝"), MissingFrame->Validate(Error));
	TestTrue(TEXT("错误指明缺失的帧位置"), Error.Contains(TEXT("第 18 帧")));
	auto* Empty = NewObject<UCastleLoadingScreenDataAsset>();
	TestFalse(TEXT("空配置明确拒绝"), Empty->Validate(Error));
	TestTrue(TEXT("错误指明所需帧数"), Error.Contains(TEXT("48 帧")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCastleLoadingTimingTest, "MovingCastle.UI.LoadingScreen.Timing",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCastleLoadingTimingTest::RunTest(const FString& Parameters)
{
	// 在每一帧的时间区间中部采样，既跨越多个循环，也避免测试依赖浮点边界舍入。
	for (int32 Sample = 0; Sample < 144; ++Sample)
	{
		TestEqual(FString::Printf(TEXT("第 %d 个采样按序循环"), Sample),
			SCastleLoadingScreenWidget::FrameAt((Sample + 0.5) / 24.0, 24.0), Sample % 48);
	}
	const double Times[] = {0.02, 0.42, 0.82, 1.22};
	const int32 Counts[] = {1, 2, 3, 1};
	for (int32 Index = 0; Index < UE_ARRAY_COUNT(Counts); ++Index)
	{
		TestEqual(TEXT("省略号随时间在一、二、三点之间循环"), SCastleLoadingScreenWidget::DotsAt(Times[Index]), Counts[Index]);
	}
	// 校验 MoviePlayer DPI 缩放换算在多档常见分辨率与非 1.0 应用缩放下与 UUserInterfaceSettings 一致。
	const FIntPoint TestSizes[] = { FIntPoint(1280, 720), FIntPoint(1920, 1080), FIntPoint(2560, 1440), FIntPoint(3840, 2160) };
	const float TestAppScales[] = { 1.0f, 1.25f };
	for (const FIntPoint Size : TestSizes)
	{
		const float ExpectedGameScale = GetDefault<UUserInterfaceSettings>()->GetDPIScaleBasedOnSize(Size);
		for (const float AppScale : TestAppScales)
		{
			const float MovieScale = UCastleLoadingScreenSubsystem::ComputeMoviePlayerDPIScale(Size, AppScale);
			TestTrue(FString::Printf(TEXT("分辨率 %dx%d（AppScale=%.2f）换算后的 MoviePlayer 有效缩放与视口一致"),
				Size.X, Size.Y, AppScale),
				FMath::IsNearlyEqual(MovieScale * AppScale, ExpectedGameScale, 1e-4f));
		}
	}
	TestEqual(TEXT("非法零尺寸返回 0 拒绝静默设置"), UCastleLoadingScreenSubsystem::ComputeMoviePlayerDPIScale(FIntPoint::ZeroValue, 1.0f), 0.0f);
	return true;
}

namespace
{
	bool CheckTravel(FAutomationTestBase& Test, bool bTutorial)
	{
		using namespace CastlePIEAutomation;
		if (!StartPIE(Test, TEXT("/Game/MovingCastle/Maps/StartMenu"), FIntPoint(1280, 830)))
		{
			return false;
		}
		const FString Screenshots = FPaths::ProjectSavedDir() / TEXT("WorkerW2/Screenshots");
		IFileManager::Get().MakeDirectory(*Screenshots, true);
		FAutomationTestFramework::Get().EnqueueLatentCommand(MakeShared<FFunctionLatentCommand>(
			[&Test, bTutorial, Screenshots, Deadline = FPlatformTime::Seconds() + 90.0, bStarted = false,
				bSawTicks = false, CapturedDots = 0]() mutable
		{
			if (FPlatformTime::Seconds() > Deadline)
			{
				Test.AddError(TEXT("开始菜单异步旅行超时。"));
				return true;
			}
			UWorld* World = GEditor->PlayWorld;
			if (!World) { return false; }
			auto* Loading = UCastleLoadingScreenSubsystem::Get(World);
			if (!Test.TestNotNull(TEXT("PIE 注册共享加载子系统"), Loading)) { return true; }
			if (!bStarted)
			{
				auto* Menu = Cast<ACastleMenuController>(World->GetFirstPlayerController());
				if (!Menu || !Menu->IsMenuReady()) { return false; }
				FString Error;
				Test.AddExpectedError(TEXT("目标地图包缺失或不是长包名"), EAutomationExpectedErrorFlags::Contains, 1);
				Test.TestFalse(TEXT("缺失地图立刻拒绝"),
					Loading->TravelToMap(FName(TEXT("/Game/MovingCastle/Maps/W2_MissingMap")), Error));
				Test.TestTrue(TEXT("错误含目标包名称"), Error.Contains(TEXT("W2_MissingMap")));
				Test.TestFalse(TEXT("非法路径没有挂遮罩，之后仍可点击菜单位"), Loading->IsTravelInProgress());
				auto* Session = World->GetGameInstance()->GetSubsystem<UCastleMenuSessionSubsystem>();
				Session->bHasChosenControlModeThisSession = !bTutorial;
				Menu->Choose(bTutorial ? ECastleMenuAction::Tutorial : ECastleMenuAction::Play);
				Test.TestTrue(TEXT("触发的同一帧即存在加载层"), Loading->IsTravelInProgress());
				Test.TestTrue(TEXT("触发帧仍在开始地图"), World->GetMapName().EndsWith(TEXT("StartMenu")));
				bStarted = true;
				return false;
			}
			if (World->GetMapName().EndsWith(TEXT("StartMenu")))
			{
				const auto* Widget = Loading->GetScreenForAutomation();
				bSawTicks |= Widget && Widget->GetTickCount() > 1 && Widget->GetPaintedFrame() != 0;
				if (Widget && Widget->GetTickCount() > 1)
				{
					const UGameViewportClient* GameViewport = World->GetGameViewport();
					const FIntPoint ViewportSize = (GameViewport && GameViewport->Viewport)
						? GameViewport->Viewport->GetSizeXY()
						: FIntPoint::ZeroValue;
					const float AppScale = FSlateApplication::Get().GetApplicationScale();
					const float ExpectedEffectiveScale = UCastleLoadingScreenSubsystem::ComputeMoviePlayerDPIScale(ViewportSize, AppScale) * AppScale;
					const float ActualEffectiveScale = Widget->GetCachedGeometry().Scale;
					if (ActualEffectiveScale > 0.0f)
					{
						Test.TestTrue(FString::Printf(TEXT("MoviePlayer 换算缩放（%.4f）与游戏视口实测缩放（%.4f）一致"),
							ExpectedEffectiveScale, ActualEffectiveScale),
							FMath::IsNearlyEqual(ExpectedEffectiveScale, ActualEffectiveScale, 1e-3f));
					}
				}
				// 仅在有真实 RHI 的正式地图用例取证，避免教程用例覆盖同名图片。
				if (!bTutorial && Widget && Widget->GetTickCount() > 1 && Widget->GetDisplayedDotCount() == CapturedDots + 1
					&& CapturedDots < 2 && FApp::CanEverRender())
				{
					++CapturedDots;
					FScreenshotRequest::RequestScreenshot(Screenshots / FString::Printf(TEXT("Loading-%d.png"), CapturedDots), true, false);
				}
			}
			const TCHAR* Map = bTutorial ? TEXT("TutorialMap") : TEXT("MainMap");
			if (!World->GetMapName().EndsWith(Map) || Loading->IsTravelInProgress()) { return false; }
			Test.TestTrue(TEXT("切图前加载层持续 Tick 并推进动画帧"), bSawTicks);
			Test.TestFalse(TEXT("目标地图就绪后撤下加载层"), Loading->IsTravelInProgress());
			if (!bTutorial && FApp::CanEverRender())
			{
				Test.TestEqual(TEXT("分别请求一、二点状态的实机截图"), CapturedDots, 2);
				FScreenshotRequest::RequestScreenshot(Screenshots / TEXT("MainMap-Ready.png"), true, false);
			}
			return true;
		}));
		FAutomationTestFramework::Get().EnqueueLatentCommand(MakeShared<FFunctionLatentCommand>(StopPIE()));
		return true;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCastleLoadingMainTravelTest, "MovingCastle.UI.LoadingScreen.Travel.MainMap",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCastleLoadingMainTravelTest::RunTest(const FString& Parameters)
{
	return CheckTravel(*this, false);
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCastleLoadingTutorialTravelTest, "MovingCastle.UI.LoadingScreen.Travel.TutorialMap",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCastleLoadingTutorialTravelTest::RunTest(const FString& Parameters)
{
	return CheckTravel(*this, true);
}

namespace
{
	bool CheckReturnToMainMenuFromHUD(FAutomationTestBase& Test, bool bTutorial)
	{
		using namespace CastlePIEAutomation;
		const TCHAR* SourceMapPath = bTutorial ? TEXT("/Game/MovingCastle/Maps/TutorialMap") : TEXT("/Game/MovingCastle/Maps/MainMap");
		if (!StartPIE(Test, SourceMapPath, FIntPoint(1280, 830)))
		{
			return false;
		}
		FAutomationTestFramework::Get().EnqueueLatentCommand(MakeShared<FFunctionLatentCommand>(
			[&Test, bTutorial, Deadline = FPlatformTime::Seconds() + 90.0, bClicked = false]() mutable
		{
			if (FPlatformTime::Seconds() > Deadline)
			{
				Test.AddError(bTutorial ? TEXT("新手教程点击左下角主菜单按钮返回超时。") : TEXT("正式局点击左下角主菜单按钮返回超时。"));
				return true;
			}
			UWorld* World = GEditor->PlayWorld;
			if (!World) { return false; }
			auto* Loading = UCastleLoadingScreenSubsystem::Get(World);
			if (!Test.TestNotNull(TEXT("PIE 注册共享加载子系统"), Loading)) { return true; }

			if (!bClicked)
			{
				if (bTutorial)
				{
					auto* Tutorial = Cast<ACastleTutorialDirector>(
						UGameplayStatics::GetActorOfClass(World, ACastleTutorialDirector::StaticClass()));
					if (!Tutorial || Tutorial->GetCurrentStep() < 1) { return false; }
					// 推进 S1 初始对话与百科弹窗，使玩家回到可点击左下角 HUD 按钮的常态。
					if (auto* Dialogue = World->GetGameInstance()->GetSubsystem<UCastleDialogueSubsystem>();
						Dialogue && Dialogue->IsDialoguePlaying())
					{
						Dialogue->AdvanceDialogueForAutomation();
						return false;
					}
					if (auto* Guide = World->GetGameInstance()->GetSubsystem<UCastleGuideSubsystem>();
						Guide && Guide->HasOpenModal())
					{
						Guide->CloseCurrentModal();
						return false;
					}
				}
				else
				{
					auto* Director = World->GetSubsystem<UCastleDirectorSubsystem>();
					if (!Director || !Director->IsRunning()) { return false; }
				}

				TArray<UUserWidget*> HUDWidgets;
				UWidgetBlueprintLibrary::GetAllWidgetsOfClass(World, HUDWidgets, UCastleDirectorHUDWidget::StaticClass(), false);
				UCastleDirectorHUDWidget* HUD = HUDWidgets.IsEmpty() ? nullptr : Cast<UCastleDirectorHUDWidget>(HUDWidgets[0]);
				if (!HUD) { return false; }
				UCastleHUDIconButtonWidget* MainMenuButton = HUD->GetMainMenuButtonForAutomation();
				if (!Test.TestNotNull(TEXT("主界面 HUD 已绑定左下角主菜单按钮"), MainMenuButton)) { return true; }
				if (!Test.TestTrue(TEXT("左下角主菜单按钮已绑定点击委托"), MainMenuButton->OnButtonClicked.IsBound())) { return true; }

				MainMenuButton->OnButtonClicked.Broadcast();
				Test.TestTrue(TEXT("点击主菜单按钮当帧即启动加载界面"), Loading->IsTravelInProgress());
				bClicked = true;
				return false;
			}

			if (!World->GetMapName().EndsWith(TEXT("StartMenu")) || Loading->IsTravelInProgress())
			{
				return false;
			}
			auto* Menu = Cast<ACastleMenuController>(World->GetFirstPlayerController());
			if (!Menu || !Menu->IsMenuReady())
			{
				return false;
			}
			Test.TestFalse(TEXT("返回主菜单后世界未处于暂停态"), World->IsPaused());
			Test.TestTrue(TEXT("返回主菜单后全局时间缩放恢复为 1x"),
				FMath::IsNearlyEqual(UGameplayStatics::GetGlobalTimeDilation(World), 1.0f));
			auto* Dialogue = World->GetGameInstance()->GetSubsystem<UCastleDialogueSubsystem>();
			auto* Guide = World->GetGameInstance()->GetSubsystem<UCastleGuideSubsystem>();
			Test.TestFalse(TEXT("返回主菜单后不残留对话状态"), Dialogue && Dialogue->IsDialoguePlaying());
			Test.TestFalse(TEXT("返回主菜单后不残留百科模态"), Guide && Guide->HasOpenModal());
			return true;
		}));
		FAutomationTestFramework::Get().EnqueueLatentCommand(MakeShared<FFunctionLatentCommand>(StopPIE()));
		return true;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCastleReturnToMainMenuFromMainMapTest, "MovingCastle.UI.LoadingScreen.ReturnToMainMenu.MainMap",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCastleReturnToMainMenuFromMainMapTest::RunTest(const FString& Parameters)
{
	return CheckReturnToMainMenuFromHUD(*this, false);
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCastleReturnToMainMenuFromTutorialMapTest, "MovingCastle.UI.LoadingScreen.ReturnToMainMenu.TutorialMap",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCastleReturnToMainMenuFromTutorialMapTest::RunTest(const FString& Parameters)
{
	return CheckReturnToMainMenuFromHUD(*this, true);
}

#endif
