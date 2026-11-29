// Copyright Epic Games, Inc. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/GameModeBase.h"
#include "CastleGameMode.generated.h"

class UCastleRuntimeAssetsDataAsset;

/**
 * 移动城堡的自有 GameMode。
 *
 * 这里明确指定项目自己的 PlayerController、飞行 Pawn 和 HUD，并通过 RuntimeAssets
 * 将玩法世界共享的强类型资产表直接纳入地图原生引用链。
 */
UCLASS()
class MOVING_CASTLE_API ACastleGameMode : public AGameModeBase
{
	GENERATED_BODY()

public:
	/** 配置移动城堡的默认控制对象。 */
	ACastleGameMode();

	/** 返回当前 GameMode 持有的全局玩法资产配置。 */
	const UCastleRuntimeAssetsDataAsset* GetRuntimeAssets() const { return RuntimeAssets.Get(); }

	/**
	 * 从指定世界的当前 GameMode（或尚未生成 GameMode 时从 WorldSettings 默认 GameMode CDO）
	 * 解析全局运行时资产配置；缺失时明确输出错误日志并返回 nullptr，不做路径兜底。
	 */
	static const UCastleRuntimeAssetsDataAsset* ResolveRuntimeAssets(const UWorld* World, FText* OutReason = nullptr);

protected:
	/** 玩法世界全局共享资产配置；由 BP_CastleGameMode 显式绑定，随地图自动入 Cook。 */
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "移动城堡|资产")
	TObjectPtr<UCastleRuntimeAssetsDataAsset> RuntimeAssets;
};
