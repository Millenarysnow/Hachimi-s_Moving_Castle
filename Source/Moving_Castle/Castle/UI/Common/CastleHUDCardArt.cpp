// Copyright Epic Games, Inc. All Rights Reserved.

#include "CastleHUDCardArt.h"

#include "CastleGameplayTypes.h"
#include "CastleHUDControls.h"
#include "Components/Image.h"
#include "Components/WidgetSwitcher.h"

namespace
{
	/** 切换器的每一项必须是对应切图，不能借用另一张图填充空项。 */
	template <int32 Count>
	bool ValidateCardArt(const UWidgetSwitcher* Switcher, const TCHAR* const (&Names)[Count])
	{
		if (!IsValid(Switcher) || Switcher->GetNumWidgets() != Count)
		{
			return false;
		}
		for (int32 Index = 0; Index < Count; ++Index)
		{
			if (!CastleHUDControls::HasHUDKitBrush(Cast<UImage>(Switcher->GetWidgetAtIndex(Index)), Names[Index]))
			{
				return false;
			}
		}
		return true;
	}
}

bool CastleHUDCardArt::ValidateFrames(const UWidgetSwitcher* Frames)
{
	const TCHAR* Names[] = {TEXT("Card_Red"), TEXT("Card_Yellow"), TEXT("Card_Blue"), TEXT("Card_Green")};
	return ValidateCardArt(Frames, Names);
}

bool CastleHUDCardArt::ValidateThumbs(const UWidgetSwitcher* Thumbs)
{
	const TCHAR* Names[] = {TEXT("Thumb_Room"), TEXT("Thumb_Archer"), TEXT("Thumb_Cannon"), TEXT("Thumb_Farm"),
		TEXT("Thumb_Balloon"), TEXT("Thumb_Hive"), TEXT("Thumb_Shield")};
	return ValidateCardArt(Thumbs, Names);
}

int32 CastleHUDCardArt::GetFrameIndex(const ECastleTileColor Color)
{
	switch (Color)
	{
	case ECastleTileColor::Red: return 0;
	case ECastleTileColor::Yellow: return 1;
	case ECastleTileColor::Blue: return 2;
	case ECastleTileColor::Green: return 3;
	default: return INDEX_NONE;
	}
}

int32 CastleHUDCardArt::GetThumbIndex(const ECastleBuildingType Type)
{
	switch (Type)
	{
	case ECastleBuildingType::NormalRoom: return 0;
	case ECastleBuildingType::ArcherTower: return 1;
	case ECastleBuildingType::CannonTower: return 2;
	case ECastleBuildingType::Farm: return 3;
	case ECastleBuildingType::BalloonTower: return 4;
	case ECastleBuildingType::BeeHive: return 5;
	case ECastleBuildingType::ShieldTower: return 6;
	default: return INDEX_NONE;
	}
}
