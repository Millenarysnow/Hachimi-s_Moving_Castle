#include "CastleLoadingScreenSubsystem.h"

#include "CastleLoadingScreenDataAsset.h"
#include "SCastleLoadingScreenWidget.h"
#include "Engine/AssetManager.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/GameViewportClient.h"
#include "Engine/StreamableManager.h"
#include "Engine/UserInterfaceSettings.h"
#include "Engine/World.h"
#include "Framework/Application/SlateApplication.h"
#include "Kismet/GameplayStatics.h"
#include "Misc/PackageName.h"
#include "MoviePlayer.h"
#include "Moving_Castle.h"
#include "UnrealClient.h"
#include "UObject/UObjectGlobals.h"

UCastleLoadingScreenSubsystem* UCastleLoadingScreenSubsystem::Get(const UWorld* World)
{
	UGameInstance* Instance = World ? World->GetGameInstance() : nullptr;
	return Instance ? Instance->GetSubsystem<UCastleLoadingScreenSubsystem>() : nullptr;
}

float UCastleLoadingScreenSubsystem::ComputeMoviePlayerDPIScale(const FIntPoint ViewportSize, const float ApplicationScale)
{
	if (ViewportSize.X <= 0 || ViewportSize.Y <= 0 || !FMath::IsFinite(ApplicationScale) || ApplicationScale <= 0.0f)
	{
		return 0.0f;
	}
	// SGameLayerManager 使游戏视口控件的最终像素缩放严格等于 UUserInterfaceSettings::GetDPIScaleBasedOnSize；
	// MoviePlayer 调用 SetViewportDPIScale 后会关闭平台 DPI 乘数并应用 ApplicationScale * ViewportDPIScale，
	// 因此除以 ApplicationScale 即可在任意分辨率、Windows DPI 与窗口模式下保持两阶段像素尺寸完全一致。
	const float GameUIScale = GetDefault<UUserInterfaceSettings>()->GetDPIScaleBasedOnSize(ViewportSize);
	return (FMath::IsFinite(GameUIScale) && GameUIScale > 0.0f) ? (GameUIScale / ApplicationScale) : 0.0f;
}

void UCastleLoadingScreenSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	// 游戏实例启动时载入画面资源，点击跨图按钮时只校验已有引用。
	Config = GetDefault<UCastleLoadingScreenSettings>()->LoadingConfig.LoadSynchronous();
	FCoreUObjectDelegates::PostLoadMapWithWorld.AddUObject(this, &ThisClass::OnWorldLoaded);
	FWorldDelegates::OnWorldCleanup.AddUObject(this, &ThisClass::OnWorldCleanup);
	GEngine->OnTravelFailure().AddUObject(this, &ThisClass::OnTravelFailed);
	TickHandle = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateUObject(this, &ThisClass::TickTravel));
}

void UCastleLoadingScreenSubsystem::Deinitialize()
{
	FTSTicker::GetCoreTicker().RemoveTicker(TickHandle);
	FCoreUObjectDelegates::PostLoadMapWithWorld.RemoveAll(this);
	FWorldDelegates::OnWorldCleanup.RemoveAll(this);
	GEngine->OnTravelFailure().RemoveAll(this);
	ClearTravel(false);
	Config = nullptr;
	Super::Deinitialize();
}

bool UCastleLoadingScreenSubsystem::TravelToMap(FName MapPackagePath, FString& OutError,
	FSimpleDelegate OnAccepted, FCastleLoadingFailure OnFailure)
{
	// 指南规定重复请求保持当前旅行，已有加载层继续屏蔽输入。
	OutError.Reset();
	if (IsTravelInProgress())
	{
		return false;
	}

	const FString Map = MapPackagePath.ToString();
	UWorld* World = GetWorld();
	UGameViewportClient* GameViewport = GetGameInstance()->GetGameViewportClient();
	if (!FPackageName::IsValidLongPackageName(Map) || !FPackageName::DoesPackageExist(Map))
	{
		OutError = FString::Printf(TEXT("无法进入地图 %s，目标地图包缺失或不是长包名。"), *Map);
	}
	else if (!IsValid(Config))
	{
		OutError = FString::Printf(TEXT("无法进入地图 %s，加载配置 %s 缺失。"),
			*Map, *GetDefault<UCastleLoadingScreenSettings>()->LoadingConfig.ToString());
	}
	else if (!World || !GameViewport || !FSlateApplication::IsInitialized())
	{
		OutError = FString::Printf(TEXT("无法进入地图 %s，当前游戏实例缺少世界或 Slate 游戏视口。"), *Map);
	}
	else
	{
		Config->Validate(OutError);
	}
	if (!OutError.IsEmpty())
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("%s"), *OutError);
		return false;
	}

	OriginWorld = World;
	Viewport = GameViewport;
	PendingMap = MapPackagePath;
	Failure = MoveTemp(OnFailure);
	OnAccepted.ExecuteIfBound();

	StartedAt = FPlatformTime::Seconds();
	Screen = SNew(SCastleLoadingScreenWidget).Config(Config).StartedAt(StartedAt);
	GameViewport->AddViewportWidgetContent(Screen.ToSharedRef(), MAX_int32);
	FSlateApplication& Slate = FSlateApplication::Get();
	PreviousFocus = Slate.GetKeyboardFocusedWidget();
	Slate.ReleaseAllPointerCapture();
	Slate.SetKeyboardFocus(Screen);

	// 包加载和显式资源预热都入异步队列。下一帧只看进度，点击帧不进入 LoadMap。
	const uint64 Request = ++RequestSerial;
	LoadPackageAsync(Map, FLoadPackageAsyncDelegate::CreateUObject(this, &ThisClass::OnMapPackageLoaded, Request));
	if (MapPackagePath == FName(TEXT("/Game/MovingCastle/Maps/MainMap"))
		|| MapPackagePath == FName(TEXT("/Game/MovingCastle/Maps/TutorialMap")))
	{
		Config->CollectGameplayPreloadPaths(PendingPreloadPaths);
		PreloadHandle = UAssetManager::GetStreamableManager().RequestAsyncLoad(PendingPreloadPaths);
		if (!PreloadHandle.IsValid())
		{
			FailTravel(TEXT("无法启动地图的显式资源预加载。"));
		}
	}
	return true;
}

void UCastleLoadingScreenSubsystem::OnMapPackageLoaded(const FName& PackageName, UPackage* Package,
	EAsyncLoadingResult::Type Result, uint64 Request)
{
	// 引擎没有按请求取消 LoadPackageAsync 的接口。使用序号使已作废回调失效，
	// 避免停止 PIE 时取消编辑器其他任务正在使用的共享包请求。
	if (Request != RequestSerial || !Screen)
	{
		return;
	}
	UWorld* LoadedWorld = Result == EAsyncLoadingResult::Succeeded && Package ? UWorld::FindWorldInPackage(Package) : nullptr;
	if (!LoadedWorld)
	{
		FailTravel(FString::Printf(TEXT("预加载包 %s 失败，回调未提供有效的目标世界。"), *PackageName.ToString()));
		return;
	}
	if (LoadedWorld != OriginWorld.Get())
	{
		PreloadedWorld = LoadedWorld;
	}
	bMapReady = true;
}

bool UCastleLoadingScreenSubsystem::TickTravel(float DeltaTime)
{
	if (!Screen)
	{
		return true;
	}
	const double Now = FPlatformTime::Seconds();
	if (DestinationFrame != 0 && GFrameCounter > DestinationFrame)
	{
		// 保留一帧完整的新世界画面后开始淡出，PIE 和独立运行走相同的视口收尾。
		if (FadeStartedAt == 0.0)
		{
			FadeStartedAt = Now;
		}
		const float Remaining = 1.0f - static_cast<float>((Now - FadeStartedAt) / 0.16);
		if (Remaining <= 0.0f)
		{
			ClearTravel(false);
		}
		else
		{
			Screen->SetRenderOpacity(Remaining);
		}
		return true;
	}
	if (bOpeningMap)
	{
		return true;
	}

	const float PackageProgress = bMapReady ? 1.0f : FMath::Max(0.0f, GetAsyncLoadPercentage(PendingMap)) * 0.01f;
	Screen->SetProgress(PreloadHandle ? (PackageProgress + PreloadHandle->GetLoadProgress()) * 0.5f : PackageProgress);
	if (!bMapReady || (PreloadHandle && !PreloadHandle->HasLoadCompleted()) || Now - StartedAt < Config->MinimumDisplaySeconds)
	{
		return true;
	}
	if (PreloadHandle)
	{
		for (const FSoftObjectPath& Asset : PendingPreloadPaths)
		{
			if (!IsValid(Asset.ResolveObject()))
			{
				FailTravel(FString::Printf(TEXT("预加载资源 %s 失败。"), *Asset.ToString()));
				return true;
			}
		}
	}

	bOpeningMap = true;
	if (IsMoviePlayerEnabled())
	{
		const UGameViewportClient* GameViewport = Viewport.Get();
		const FIntPoint ViewportSize = (GameViewport && GameViewport->Viewport)
			? GameViewport->Viewport->GetSizeXY()
			: FIntPoint::ZeroValue;
		const float AppScale = FSlateApplication::IsInitialized()
			? FSlateApplication::Get().GetApplicationScale()
			: 0.0f;
		const float MovieDPIScale = ComputeMoviePlayerDPIScale(ViewportSize, AppScale);
		if (MovieDPIScale > 0.0f)
		{
			GetMoviePlayer()->SetViewportDPIScale(MovieDPIScale);
		}
		else
		{
			UE_LOG(LogMoving_Castle, Error,
				TEXT("跨图加载 %s 切入 MoviePlayer 前无法计算有效视口 DPI 缩放（ViewportSize=%dx%d，AppScale=%.3f）。"),
				*PendingMap.ToString(), ViewportSize.X, ViewportSize.Y, AppScale);
		}
		FLoadingScreenAttributes Attributes;
		Attributes.bAutoCompleteWhenLoadingCompletes = true;
		Attributes.bMoviesAreSkippable = false;
		// 共享动画时钟而不共享 Slate 树，防止两个渲染阶段写入同一个控件状态。
		Attributes.WidgetLoadingScreen = SNew(SCastleLoadingScreenWidget).Config(Config).StartedAt(StartedAt).Progress(1.0f);
		GetMoviePlayer()->SetupLoadingScreen(Attributes);
		bMoviePrepared = true;
	}
	UGameplayStatics::OpenLevel(OriginWorld.Get(), PendingMap);
	return true;
}

void UCastleLoadingScreenSubsystem::OnWorldLoaded(UWorld* World)
{
	if (bOpeningMap && World && World->GetGameInstance() == GetGameInstance()
		&& UWorld::RemovePIEPrefix(World->GetOutermost()->GetName()) == PendingMap.ToString())
	{
		DestinationFrame = GFrameCounter + 1;
	}
}

void UCastleLoadingScreenSubsystem::OnWorldCleanup(UWorld* World, bool bSessionEnded, bool bCleanupResources)
{
	if (World == OriginWorld.Get() && !bOpeningMap)
	{
		ClearTravel(false);
	}
}

void UCastleLoadingScreenSubsystem::OnTravelFailed(UWorld* World, ETravelFailure::Type Type, const FString& Detail)
{
	if (bOpeningMap && World && (World == OriginWorld.Get() || World->GetGameInstance() == GetGameInstance()))
	{
		FailTravel(FString::Printf(TEXT("引擎切图失败（%s）：%s"), ETravelFailure::ToString(Type), *Detail));
	}
}

void UCastleLoadingScreenSubsystem::FailTravel(const FString& Reason)
{
	const FString Error = FString::Printf(TEXT("无法进入地图 %s：%s"), *PendingMap.ToString(), *Reason);
	UE_LOG(LogMoving_Castle, Error, TEXT("%s"), *Error);
	const FCastleLoadingFailure Notify = MoveTemp(Failure);
	ClearTravel(true);
	Notify.ExecuteIfBound(Error);
}

void UCastleLoadingScreenSubsystem::ClearTravel(bool bRestorePreviousFocus)
{
	++RequestSerial;
	if (bMoviePrepared)
	{
		// LoadMap 的 PostLoadMap 通常已停止线程；失败路径须在释放资源前停止播放。
		IGameMoviePlayer* Movie = GetMoviePlayer();
		if (Movie->IsMovieCurrentlyPlaying())
		{
			Movie->StopMovie();
			Movie->WaitForMovieToFinish();
		}
		Movie->SetupLoadingScreen(FLoadingScreenAttributes());
		bMoviePrepared = false;
	}
	if (PreloadHandle)
	{
		PreloadHandle->CancelHandle();
		PreloadHandle.Reset();
	}
	PendingPreloadPaths.Reset();
	if (Screen)
	{
		const bool bHadFocus = FSlateApplication::IsInitialized() && Screen->HasKeyboardFocus();
		if (UGameViewportClient* GameViewport = Viewport.Get())
		{
			GameViewport->RemoveViewportWidgetContent(Screen.ToSharedRef());
		}
		if (bHadFocus)
		{
			FSlateApplication& Slate = FSlateApplication::Get();
			if (bRestorePreviousFocus && PreviousFocus.IsValid())
			{
				Slate.SetKeyboardFocus(PreviousFocus.Pin());
			}
			else
			{
				Slate.SetAllUserFocusToGameViewport();
			}
		}
		Screen.Reset();
	}
	PreviousFocus.Reset();
	Viewport.Reset();
	OriginWorld.Reset();
	PreloadedWorld = nullptr;
	Failure.Unbind();
	PendingMap = NAME_None;
	bMapReady = false;
	bOpeningMap = false;
	DestinationFrame = 0;
	FadeStartedAt = 0.0;
}
