// Copyright Epic Games, Inc. All Rights Reserved.

#pragma once

#include "UObject/Interface.h"
#include "CastleCardInspectionHost.generated.h"

class UCastleShopCardWidget;

UINTERFACE(MinimalAPI, meta = (CannotImplementInterfaceInBlueprint))
class UCastleCardInspectionHost : public UInterface
{
	GENERATED_BODY()
};

/** 一个展示面同时只允许一张卡独占拖拽检查，独立牌面可不绑定宿主。 */
class MOVING_CASTLE_API ICastleCardInspectionHost
{
	GENERATED_BODY()

public:
	virtual void ActivateCardInspection(UCastleShopCardWidget& Card) = 0;
	virtual void ReleaseCardInspection(const UCastleShopCardWidget& Card) = 0;
};
