// Copyright Epic Games, Inc. All Rights Reserved.

#pragma once

#include "CastleBackpackComponent.h"
#include "Castle/UI/BuildBar/CastleBuildBarSlotWidget.h"
#include "CastleInventorySlotWidget.generated.h"

/** 背包槽位沿用快捷栏的切图与角标。鼠标事件由父界面的光标会话统一分派。 */
UCLASS(Abstract)
class MOVING_CASTLE_API UCastleInventorySlotWidget : public UCastleBuildBarSlotWidget
{
	GENERATED_BODY()

public:
	void SetAddress(FCastleInventorySlotRef InAddress) { Address = InAddress; }
	FCastleInventorySlotRef GetAddress() const { return Address; }

	virtual FReply NativeOnMouseButtonDown(const FGeometry& Geometry, const FPointerEvent& Event) override
	{
		return FReply::Unhandled();
	}

private:
	FCastleInventorySlotRef Address;
};
