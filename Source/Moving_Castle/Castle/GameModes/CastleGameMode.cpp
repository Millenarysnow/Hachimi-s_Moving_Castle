// Copyright Epic Games, Inc. All Rights Reserved.

#include "CastleGameMode.h"

#include "Castle/GameModes/CastleRuntimeAssetsDataAsset.h"
#include "CastleFlightPawn.h"
#include "CastleHUD.h"
#include "CastlePlayerController.h"
#include "Engine/World.h"
#include "GameFramework/WorldSettings.h"
#include "Moving_Castle.h"

ACastleGameMode::ACastleGameMode()
{
	// 运行时完全使用项目自己的控制器、飞行 Pawn 和 HUD。
	PlayerControllerClass = ACastlePlayerController::StaticClass();
	DefaultPawnClass = ACastleFlightPawn::StaticClass();
	HUDClass = ACastleHUD::StaticClass();
}

const UCastleRuntimeAssetsDataAsset* ACastleGameMode::ResolveRuntimeAssets(const UWorld* World, FText* OutReason)
{
	const auto Fail = [OutReason](const FString& Message) -> const UCastleRuntimeAssetsDataAsset*
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("%s"), *Message);
		if (OutReason) { *OutReason = FText::FromString(Message); }
		return nullptr;
	};
	if (!IsValid(World))
	{
		return Fail(TEXT("无法解析全局运行时资产配置：World 无效。"));
	}

	const ACastleGameMode* GameMode = Cast<ACastleGameMode>(World->GetAuthGameMode());
	if (!GameMode)
	{
		// WorldSubsystem::Initialize 早于 AuthGameMode 创建，但加载地图时 WorldSettings.DefaultGameMode 已就位。
		const AWorldSettings* Settings = World->GetWorldSettings();
		const TSubclassOf<AGameModeBase> DefaultModeClass = Settings ? Settings->DefaultGameMode : nullptr;
		if (DefaultModeClass && DefaultModeClass->IsChildOf(ACastleGameMode::StaticClass()))
		{
			GameMode = Cast<ACastleGameMode>(DefaultModeClass->GetDefaultObject());
		}
	}
	if (!GameMode)
	{
		const AGameModeBase* AuthMode = World->GetAuthGameMode();
		const AWorldSettings* Settings = World->GetWorldSettings();
		const UClass* ModeClass = AuthMode ? AuthMode->GetClass()
			: (Settings ? Settings->DefaultGameMode.Get() : nullptr);
		return Fail(FString::Printf(
			TEXT("世界 %s 未使用 ACastleGameMode 子类（当前 GameMode=%s），无法解析全局运行时资产配置。"),
			*World->GetPathName(), *GetPathNameSafe(ModeClass)));
	}
	if (!IsValid(GameMode->RuntimeAssets))
	{
		return Fail(FString::Printf(
			TEXT("世界 %s 的 GameMode %s 未配置有效的 RuntimeAssets 资产。"),
			*World->GetPathName(), *GameMode->GetClass()->GetPathName()));
	}
	return GameMode->RuntimeAssets.Get();
}
