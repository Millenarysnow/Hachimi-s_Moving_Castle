// Copyright Epic Games, Inc. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

class UWidgetSwitcher;
enum class ECastleTileColor : uint8;
enum class ECastleBuildingType : uint8;

/** 建造、备战和商品 WBP 使用相同的切图顺序，玩法枚举序号不参与排版。 */
namespace CastleHUDCardArt
{
	bool ValidateFrames(const UWidgetSwitcher* Frames);
	bool ValidateThumbs(const UWidgetSwitcher* Thumbs);
	int32 GetFrameIndex(ECastleTileColor Color);
	int32 GetThumbIndex(ECastleBuildingType Type);
}
