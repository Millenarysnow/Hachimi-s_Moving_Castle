#if WITH_EDITOR && WITH_DEV_AUTOMATION_TESTS

#include "Castle/Automation/CastlePIEAutomation.h"
#include "Castle/Input/CastleControlMode.h"
#include "Castle/Loading/CastleLoadingScreenSubsystem.h"
#include "Castle/Loading/SCastleLoadingScreenWidget.h"
#include "Castle/MainMenu/CastleMenuController.h"
#include "Castle/MainMenu/CastleMenuStage.h"
#include "CastlePlayerController.h"
#include "Engine/Texture2D.h"
#include "EngineUtils.h"
#include "Framework/Application/SlateApplication.h"
#include "HAL/FileManager.h"
#include "Misc/ConfigCacheIni.h"
#include "UnrealClient.h"
#include "Widgets/SWidget.h"
#include "Widgets/SWindow.h"

namespace
{
	void PressSlateKey(const FKey& Key)
	{
		// 通过 Slate 的焦点路径发送一次完整按键，覆盖实际预览与按钮分发。
		const FKeyEvent Event(Key, FModifierKeysState(), 0, false, 0, 0);
		FSlateApplication::Get().ProcessKeyDownEvent(Event);
		FSlateApplication::Get().ProcessKeyUpEvent(Event);
	}

	void MoveToSlateWidget(const SWidget& Widget)
	{
		// 采用已绘制的几何中心，不依赖桌面窗口位置或视口缩放。
		auto& Slate = FSlateApplication::Get();
		const FVector2D Position = Widget.GetCachedGeometry().GetAbsolutePositionAtCoordinates(FVector2D(0.5));
		Slate.ProcessMouseMoveEvent(FPointerEvent(FSlateApplication::CursorPointerIndex, Position, Slate.GetCursorPos(), TSet<FKey>{},
			EKeys::Invalid, 0.0f, FModifierKeysState()));
	}

	bool ClickSlateWidget(const TSharedRef<SWidget>& Widget)
	{
		auto& Slate = FSlateApplication::Get();
		const TSharedPtr<SWindow> Window = Slate.FindWidgetWindow(Widget);
		const FVector2D Position = Widget->GetCachedGeometry().GetAbsolutePositionAtCoordinates(FVector2D(0.5));
		if (!Window || !Window->GetNativeWindow() || Widget->GetCachedGeometry().GetLocalSize().IsNearlyZero())
		{
			return false;
		}
		// Slate 的鼠标抬起逻辑检查悬停状态。先分发移动事件，复现真实鼠标从外部进入热区。
		MoveToSlateWidget(*Widget);
		if (!Widget->IsHovered())
		{
			return false;
		}
		// 在同一位置按下并抬起左键，让真实点击热区与指针捕获处理这次点击。
		const bool bDown = Slate.ProcessMouseButtonDownEvent(Window->GetNativeWindow(),
			FPointerEvent(FSlateApplication::CursorPointerIndex, Position, Position, TSet<FKey>{EKeys::LeftMouseButton},
				EKeys::LeftMouseButton, 0.0f, FModifierKeysState()));
		const bool bUp = Slate.ProcessMouseButtonUpEvent(FPointerEvent(FSlateApplication::CursorPointerIndex, Position, Position, TSet<FKey>{},
			EKeys::LeftMouseButton, 0.0f, FModifierKeysState()));
		return bDown && bUp;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCastleStartMenuSessionTest, "MovingCastle.UI.StartMenu.Session",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCastleStartMenuSessionTest::RunTest(const FString& Parameters)
{
	using namespace CastlePIEAutomation;
	constexpr const TCHAR* StartMap = TEXT("/Game/MovingCastle/Maps/StartMenu");
	constexpr const TCHAR* Section = TEXT("MovingCastle.ControlSettings");
	constexpr const TCHAR* Key = TEXT("ControlMode");
	FString PriorMode;
	const bool bHadMode = GConfig->GetString(Section, Key, PriorMode, GGameUserSettingsIni);
	if (!StartPIE(*this, StartMap, FIntPoint(1280, 830))) { return false; }
	const FString Screenshots = FPaths::ProjectSavedDir() / TEXT("WorkerW2/Screenshots");
	IFileManager::Get().MakeDirectory(*Screenshots, true);
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, Screenshots, Phase = 0, CaptureFrames = 0, CapturedDots = 0,
		Deadline = FPlatformTime::Seconds() + 90.0]() mutable
	{
		if (FPlatformTime::Seconds() > Deadline)
		{
			AddError(FString::Printf(TEXT("开始菜单换图在阶段 %d 超时。"), Phase));
			return true;
		}
		UWorld* World = GEditor->PlayWorld;
		if (!World) { return false; }
		APlayerController* Player = World->GetFirstPlayerController();
		auto* Session = World->GetGameInstance()->GetSubsystem<UCastleMenuSessionSubsystem>();
		if (!TestNotNull(TEXT("PIE 已注册菜单会话子系统"), Session)) { return true; }
		auto* Loading = UCastleLoadingScreenSubsystem::Get(World);
		if (!TestNotNull(TEXT("PIE 已注册后台加载子系统"), Loading)) { return true; }
		if (Phase == 6)
		{
			// 取证来自真实卡片点击后的同一次旅行，并在不同点列状态请求视口截图。
			const auto* Screen = Loading->GetScreenForAutomation();
			if (FApp::CanEverRender() && Screen && Screen->GetTickCount() > 1
				&& CapturedDots < 2 && Screen->GetDisplayedDotCount() == CapturedDots + 1)
			{
				++CapturedDots;
				FScreenshotRequest::RequestScreenshot(Screenshots / FString::Printf(TEXT("ControlMode-Loading-%d.png"), CapturedDots),
					true, false);
			}
			auto* MainPlayer = Cast<ACastlePlayerController>(Player);
			if (!MainPlayer || !World->GetMapName().EndsWith(TEXT("MainMap")) || Loading->IsTravelInProgress()) { return false; }
			if (FApp::CanEverRender())
			{
				TestEqual(TEXT("单击卡片后截取两个不同的加载点列"), CapturedDots, 2);
			}
			FString StoredMode;
			const bool bLoadedMode = GConfig->GetString(Section, Key, StoredMode, GGameUserSettingsIni);
			TestTrue(TEXT("确认模式后立即进入主地图"), World->GetMapName().EndsWith(TEXT("MainMap")));
			TestTrue(TEXT("确认的设计模式已写入既有设置入口"), bLoadedMode && StoredMode == TEXT("Design"));
			FString Error;
			const bool bAccepted = Loading->TravelToMap(FName(StartMap), Error);
			if (!TestTrue(FString::Printf(TEXT("主地图可异步回到开始菜单 %s"), *Error), bAccepted)) { return true; }
			++Phase;
			return false;
		}
		auto* Menu = Cast<ACastleMenuController>(Player);
		if (!Menu || !Menu->IsMenuReady()) { return false; }
		if (Phase == 0)
		{
			TActorIterator<ACastleMenuStage> Stage(World);
			if (!TestTrue(TEXT("开始地图的舞台已绑定 14 张切图"), Stage && Stage->MenuTextures.Num() == 14)) { return true; }
			for (const UTexture2D* Texture : Stage->MenuTextures)
			{
				TestTrue(TEXT("每张贴图引用均指向 HachimisKit"), IsValid(Texture)
					&& Texture->GetPathName().StartsWith(TEXT("/Game/MovingCastle/UI/MainMenu/HachimisKit/")));
			}
			FString TextureError;
			const bool bValidKit = Stage->ValidateControlModeTextures(TextureError);
			if (!TestTrue(FString::Printf(TEXT("模式套件 5 张切图的路径、尺寸与导入规格完整 %s"), *TextureError),
				bValidKit)) { return true; }
			// 在运行时暂存并恢复一个引用，核对校验能准确指出缺失切图。
			UTexture2D* Preview = Stage->ControlModeTextures[4];
			Stage->ControlModeTextures[4] = nullptr;
			TestFalse(TEXT("缺失设计模式示意图时拒绝创建弹窗"), Stage->ValidateControlModeTextures(TextureError));
			TestTrue(TEXT("错误包含缺失贴图的资产名"), TextureError.Contains(TEXT("T_ModePreview_Design")));
			Stage->ControlModeTextures[4] = Preview;
			TestFalse(TEXT("首次选择标记初始为假"), Session->bHasChosenControlModeThisSession);
			if (++CaptureFrames < 8) { return false; }
			// 比较 Slate 实际布局值，避免仅验证资源引用而漏掉热区被放大或偏移的情况。
			const TSharedPtr<SWidget> PlayButton = Menu->GetPlayButtonForAutomation();
			if (!TestTrue(TEXT("开始游戏按钮已构建"), PlayButton.IsValid())) { return true; }
			const FVector2D ButtonSize = PlayButton->GetCachedGeometry().GetLocalSize();
			TestTrue(TEXT("开始游戏热区使用设计尺寸"), ButtonSize.Equals(FVector2D(333, 60)));
			TestTrue(TEXT("默认键盘焦点位于开始游戏"), PlayButton->HasKeyboardFocus());
			FScreenshotRequest::RequestScreenshot(Screenshots / TEXT("StartMenu.png"), true, false);
			CaptureFrames = 0;
			++Phase;
			return false;
		}
		if (Phase == 1)
		{
			// 从菜单请求一个不存在的地图，下一次点击验证错误后仍能操作。
			AddExpectedError(TEXT("目标地图包缺失或不是长包名"), EAutomationExpectedErrorFlags::Contains, 1);
			Menu->TravelTo(FName(TEXT("/Game/MovingCastle/Maps/W2_SessionMissingMap")));
			TestFalse(TEXT("地图路径非法时菜单不会锁定"), Menu->bLeaving || Loading->IsTravelInProgress());
			if (!TestTrue(TEXT("点击真实的开始游戏热区"), ClickSlateWidget(Menu->GetPlayButtonForAutomation().ToSharedRef()))) { return true; }
			if (!TestTrue(TEXT("首次点击开始只打开模式选择层"), Menu->bModeSelectionOpen && !Menu->bLeaving)) { return true; }
			CaptureFrames = 0;
			++Phase;
			return false;
		}
		if (Phase == 2)
		{
			if (++CaptureFrames < 3) { return false; }
			const auto Classic = Menu->GetModeButtonForAutomation(ECastleControlMode::Classic);
			const auto Design = Menu->GetModeButtonForAutomation(ECastleControlMode::Design);
			TestTrue(TEXT("打开时焦点在经典模式"), Classic->HasKeyboardFocus());
			PressSlateKey(EKeys::Right);
			TestTrue(TEXT("右箭头切换到设计模式"), Design->HasKeyboardFocus());
			PressSlateKey(EKeys::Left);
			TestTrue(TEXT("左箭头切回经典模式"), Classic->HasKeyboardFocus());
			PressSlateKey(EKeys::Escape);
			TestFalse(TEXT("Esc 关闭模态且保留首次选择状态"), Menu->bModeSelectionOpen || Session->bHasChosenControlModeThisSession);
			TestTrue(TEXT("Esc 归还开始游戏焦点"), Menu->GetPlayButtonForAutomation()->HasKeyboardFocus());
			PressSlateKey(EKeys::Enter);
			if (!TestTrue(TEXT("开始游戏可用 Enter 重新打开选择"), Menu->bModeSelectionOpen)) { return true; }
			++Phase;
			return false;
		}
		if (Phase == 3)
		{
			if (!TestTrue(TEXT("点击弹窗底部返回热区"), ClickSlateWidget(Menu->GetModeReturnForAutomation().ToSharedRef()))) { return true; }
			TestFalse(TEXT("返回后关闭弹窗且保留首次选择状态"), Menu->bModeSelectionOpen || Session->bHasChosenControlModeThisSession);
			TestTrue(TEXT("返回归还开始游戏焦点"), Menu->GetPlayButtonForAutomation()->HasKeyboardFocus());
			PressSlateKey(EKeys::Enter);
			if (!TestTrue(TEXT("返回后仍可重新选择模式"), Menu->bModeSelectionOpen)) { return true; }
			CaptureFrames = 0;
			++Phase;
			return false;
		}
		if (Phase == 4)
		{
			if (++CaptureFrames < 3) { return false; }
			// 在真实视口绘制出设计卡片的鼠标悬停态后截图。
			const auto Design = Menu->GetModeButtonForAutomation(ECastleControlMode::Design);
			MoveToSlateWidget(*Design);
			TestTrue(TEXT("悬停把高亮焦点移到设计模式"), Design->HasKeyboardFocus());
			FScreenshotRequest::RequestScreenshot(Screenshots / TEXT("StartMenu-ControlMode.png"), true, false);
			++Phase;
			return false;
		}
		if (Phase == 5)
		{
			if (!TestTrue(TEXT("单次点击设计卡片真实热区"),
				ClickSlateWidget(Menu->GetModeButtonForAutomation(ECastleControlMode::Design).ToSharedRef()))) { return true; }
			TestTrue(TEXT("单击即保存模式并请求进入正式地图"), Session->bHasChosenControlModeThisSession && Menu->bLeaving);
			TestFalse(TEXT("确认后收起模式面板"), Menu->bModeSelectionOpen);
			TestTrue(TEXT("确认后同一帧挂载加载层"), Loading->IsTravelInProgress());
			++Phase;
			return false;
		}
		// 经过实际 MainMap → StartMenu 旅行，验证新控制器仍读取同一个会话的标记。
		if (Loading->IsTravelInProgress()) { return false; }
		Menu->Choose(ECastleMenuAction::Play);
		TestTrue(TEXT("同一次运行返回后直接再次进入正式地图"), Menu->bLeaving);
		TestFalse(TEXT("第二次开始不挂载模式面板"), Menu->bModeSelectionOpen);
		return true;
	}));
	FAutomationTestFramework::Get().EnqueueLatentCommand(MakeShared<FFunctionLatentCommand>(StopPIE()));
	// 测试通过实际保存入口验证整条路径。恢复运行前的用户设置键值，避免测试更改工作区预设。
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([PriorMode, bHadMode, Section, Key]()
	{
		if (bHadMode) { GConfig->SetString(Section, Key, *PriorMode, GGameUserSettingsIni); }
		else { GConfig->RemoveKey(Section, Key, GGameUserSettingsIni); }
		GConfig->Flush(false, GGameUserSettingsIni);
		return true;
	}));
	return true;
}

#endif
