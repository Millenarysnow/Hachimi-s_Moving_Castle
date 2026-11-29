#pragma once

#include "CoreMinimal.h"
#include "Engine/DataAsset.h"
#include "Engine/DeveloperSettings.h"
#include "CastleLoadingScreenDataAsset.generated.h"

class UFont;
class UTexture2D;

/** 跨图加载所用的画面、时序，以及目标地图在包依赖之外需要预热的资源。 */
UCLASS()
class UCastleLoadingScreenDataAsset : public UDataAsset
{
	GENERATED_BODY()

public:
	static constexpr int32 FrameCount = 48;

	/** 顺序固定为 0001 至 0048。硬引用使纹理和字体在 Slate 加载线程绘制时保持驻留。 */
	UPROPERTY(EditAnywhere, Category="加载界面") TArray<TObjectPtr<UTexture2D>> Frames;
	UPROPERTY(EditAnywhere, Category="加载界面") TObjectPtr<UTexture2D> Paper;
	UPROPERTY(EditAnywhere, Category="加载界面") TObjectPtr<UFont> Font;
	UPROPERTY(EditAnywhere, Category="加载界面") float FramesPerSecond = 24.0f;
	UPROPERTY(EditAnywhere, Category="加载界面") float MinimumDisplaySeconds = 0.8f;

	/** 地图包本身加载其硬依赖，此处记录地图启动时会按对象路径取用的非蓝图数据资产。 */
	UPROPERTY(EditAnywhere, Category="后台预加载") TArray<FSoftObjectPath> GameplayPreloadAssets;
	/** 地图启动时按生成类（_C）取用的蓝图类；强类型软类引用保证编辑器与打包后指向同一 UClass。 */
	UPROPERTY(EditAnywhere, Category="后台预加载") TArray<TSoftClassPtr<UObject>> GameplayPreloadClasses;

	/** 将对象资产与蓝图生成类合并为统一的异步加载路径清单（不修改原配置数组）。 */
	void CollectGameplayPreloadPaths(TArray<FSoftObjectPath>& OutPaths) const;

	/** 返回可直接用于日志与界面提示的错误，调用处负责结束本次请求。 */
	bool Validate(FString& OutError) const;
};

/** 允许从任意首发地图创建 GameInstance 时定位同一份加载资源。 */
UCLASS(Config=Game, DefaultConfig)
class UCastleLoadingScreenSettings : public UDeveloperSettings
{
	GENERATED_BODY()

public:
	UPROPERTY(Config, EditAnywhere, Category="加载界面") TSoftObjectPtr<UCastleLoadingScreenDataAsset> LoadingConfig;
};
