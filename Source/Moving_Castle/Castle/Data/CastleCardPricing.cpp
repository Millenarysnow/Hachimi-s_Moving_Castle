// Copyright Epic Games, Inc. All Rights Reserved.

#include "CastleCardPricing.h"

#include "CastleAffixTypes.h"

bool UCastleSimpleCardPricing::TryCalculatePrice_Implementation(const FCastleBuildingDescriptor& Descriptor, ECastleCardPriceKind Kind, int32& OutPrice, FText& OutFailureReason) const
{
	OutPrice = 0;
	OutFailureReason = FText::GetEmpty();
	// 报价前使用共享定义校验，防止无效等级或丢失资产的卡牌进入交易。
	if (!Descriptor.Validate(OutFailureReason))
	{
		return false;
	}
	if (Kind != ECastleCardPriceKind::Buy && Kind != ECastleCardPriceKind::Sell)
	{
		OutFailureReason = FText::FromString(TEXT("定价失败：未知的交易类型。"));
		return false;
	}

	// 商店出售的是卡牌，用其单格稀有度计价；普通房的词条值为零。
	const int32 AffixValue = CastleAffixRules::GetAffixValueForRarity(Descriptor.Rarity);
	const int32 BuyPrice = 5 + AffixValue * 2 + (Descriptor.Level - 1) * 10;
	OutPrice = Kind == ECastleCardPriceKind::Buy ? BuyPrice : BuyPrice / 2;
	return true;
}
