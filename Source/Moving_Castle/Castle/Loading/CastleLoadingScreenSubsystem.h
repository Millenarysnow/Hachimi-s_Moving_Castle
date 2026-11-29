#pragma once

#include "Containers/Ticker.h"
#include "Engine/EngineBaseTypes.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "CastleLoadingScreenSubsystem.generated.h"

class SCastleLoadingScreenWidget;
class SWidget;
class UCastleLoadingScreenDataAsset;
class UGameViewportClient;
struct FStreamableHandle;

DECLARE_DELEGATE_OneParam(FCastleLoadingFailure, const FString&);

/** 让预加载和视口遮罩跨越两个世界，同时隔离不同 GameInstance 的请求。 */
UCLASS()
class UCastleLoadingScreenSubsystem : public UGameInstanceSubsystem
{
	GENERATED_BODY()

public:
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;

	/** 仅接受当前游戏视口的一次请求。通过校验后、挂载遮罩前执行调用方的提交动作。 */
	bool TravelToMap(FName MapPackagePath, FString& OutError, FSimpleDelegate OnAccepted = {},
		FCastleLoadingFailure OnFailure = {});
	bool IsTravelInProgress() const { return Screen.IsValid(); }
	static UCastleLoadingScreenSubsystem* Get(const UWorld* World);
	/** 按 SGameLayerManager 同款 DPI 曲线折算 MoviePlayer 的 ViewportDPIScale，确保打包切图不缩放跳变。 */
	static float ComputeMoviePlayerDPIScale(FIntPoint ViewportSize, float ApplicationScale);

#if WITH_DEV_AUTOMATION_TESTS
	const SCastleLoadingScreenWidget* GetScreenForAutomation() const { return Screen.Get(); }
#endif

private:
	bool TickTravel(float DeltaTime);
	void OnMapPackageLoaded(const FName& PackageName, UPackage* Package, EAsyncLoadingResult::Type Result, uint64 Request);
	void OnWorldLoaded(UWorld* World);
	void OnWorldCleanup(UWorld* World, bool bSessionEnded, bool bCleanupResources);
	void OnTravelFailed(UWorld* World, ETravelFailure::Type Type, const FString& Detail);
	void FailTravel(const FString& Reason);
	void ClearTravel(bool bRestorePreviousFocus);

	/** 数据资产保护 48 帧、纸纹和字体，直至 MoviePlayer 已交还视口。 */
	UPROPERTY(Transient) TObjectPtr<UCastleLoadingScreenDataAsset> Config;
	/** 跨图前引擎会 GC，持有目标世界使其包继续驻留。不持有即将清理的源世界。 */
	UPROPERTY(Transient) TObjectPtr<UWorld> PreloadedWorld;
	TWeakObjectPtr<UWorld> OriginWorld;
	TWeakObjectPtr<UGameViewportClient> Viewport;
	/** 本次跨图预热合并后的完整软路径（含数据资产与蓝图 _C 类），用于加载与结果核验。 */
	TArray<FSoftObjectPath> PendingPreloadPaths;
	TSharedPtr<FStreamableHandle> PreloadHandle;
	TSharedPtr<SCastleLoadingScreenWidget> Screen;
	TWeakPtr<SWidget> PreviousFocus;
	FTSTicker::FDelegateHandle TickHandle;
	FCastleLoadingFailure Failure;
	FName PendingMap;
	uint64 RequestSerial = 0;
	uint64 DestinationFrame = 0;
	double StartedAt = 0;
	double FadeStartedAt = 0;
	bool bMapReady = false;
	bool bOpeningMap = false;
	bool bMoviePrepared = false;
};
