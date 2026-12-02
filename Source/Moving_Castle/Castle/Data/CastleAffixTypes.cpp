#include "CastleAffixTypes.h"

#include "Moving_Castle.h"

ECastleAffixType CastleAffixRules::GetAffixTypeForBuilding(const ECastleBuildingType Type)
{
	// 建筑类型是词条类型的唯一来源，卡牌和场上实例共用同一映射。
	switch (Type)
	{
	case ECastleBuildingType::NormalRoom: return ECastleAffixType::None;
	case ECastleBuildingType::ArcherTower: return ECastleAffixType::ArrowCount;
	case ECastleBuildingType::CannonTower: return ECastleAffixType::CannonDamage;
	case ECastleBuildingType::Farm: return ECastleAffixType::GoldIncome;
	case ECastleBuildingType::ShieldTower: return ECastleAffixType::BlockCount;
	case ECastleBuildingType::BeeHive: return ECastleAffixType::SwarmCount;
	case ECastleBuildingType::BalloonTower: return ECastleAffixType::AirdropDamage;
	}
	UE_LOG(LogMoving_Castle, Error, TEXT("无法推导词条：建筑功能枚举 %d 无效。"), static_cast<int32>(Type));
	return ECastleAffixType::None;
}

bool CastleAffixRules::DoesBuildingHaveAffix(const ECastleBuildingType Type)
{
	return GetAffixTypeForBuilding(Type) != ECastleAffixType::None;
}

int32 CastleAffixRules::GetAffixValueForRarity(const ECastleItemRarity Rarity)
{
	const int32 Tier = static_cast<int32>(Rarity);
	return Tier >= static_cast<int32>(ECastleItemRarity::Common)
		&& Tier <= static_cast<int32>(ECastleItemRarity::Legendary) ? Tier : 0;
}

bool CastleAffixRules::TryGetRarityFrameColor(const ECastleItemRarity Rarity, FLinearColor& OutColor)
{
	// 美术色值是 sRGB，转到线性空间后供 UMG 与材质共用。
	static const FColor FrameColors[] = {
		FColor(0xE6, 0xEC, 0xF2), FColor(0x3C, 0xCB, 0x6E), FColor(0x3A, 0x8D, 0xFF),
		FColor(0xA7, 0x5B, 0xF7), FColor(0xF5, 0xB7, 0x31)
	};
	const int32 Tier = GetAffixValueForRarity(Rarity);
	if (Tier == 0) { return false; }
	OutColor = FLinearColor::FromSRGBColor(FrameColors[Tier - 1]);
	return true;
}

FCastleShopRarityWeights CastleAffixRules::GetDefaultTowerLevelRarityWeights(const int32 TowerLevel)
{
	switch (TowerLevel)
	{
	case 1: return {80, 20, 0, 0, 0};
	case 2: return {60, 25, 15, 0, 0};
	case 3: return {45, 25, 20, 10, 0};
	case 4: return {35, 23, 20, 15, 7};
	}
	UE_LOG(LogMoving_Castle, Error, TEXT("无法读取稀有度权重：主塔等级 %d 无效。"), TowerLevel);
	return {};
}

ECastleItemRarity CastleAffixRules::GetMaxRarityForTowerLevel(const int32 TowerLevel)
{
	if (TowerLevel >= 1 && TowerLevel <= 4)
	{
		return static_cast<ECastleItemRarity>(TowerLevel + static_cast<int32>(ECastleItemRarity::Common));
	}
	UE_LOG(LogMoving_Castle, Error, TEXT("无法读取最高稀有度：主塔等级 %d 无效。"), TowerLevel);
	return ECastleItemRarity::None;
}

bool CastleAffixRules::ValidateRarityWeights(const FCastleShopRarityWeights& Weights,
	const ECastleItemRarity MaxAllowedRarity, FText& OutReason)
{
	OutReason = FText::GetEmpty();
	const int32 MaxTier = GetAffixValueForRarity(MaxAllowedRarity);
	if (MaxTier == 0)
	{
		OutReason = INVTEXT("稀有度权重的解锁上限无效。");
		return false;
	}
	const TStaticArray<int32, 5> Percentages = Weights.GetPercentages();
	int64 Total = 0;
	for (int32 Index = 0; Index < 5; ++Index)
	{
		const int32 Percentage = Percentages[Index];
		if (Percentage < 0 || (Index >= MaxTier && Percentage != 0))
		{
			OutReason = FText::AsNumber(Index + 1);
			OutReason = FText::Format(INVTEXT("第 {0} 档稀有度权重为负或超出解锁上限。"), OutReason);
			return false;
		}
		Total += Percentage;
	}
	if (Total != 100)
	{
		OutReason = FText::Format(INVTEXT("稀有度权重必须合计 100，实际为 {0}。"), Total);
		return false;
	}
	return true;
}

bool CastleAffixRules::TrySampleRarityByWeights(const FCastleShopRarityWeights& Weights,
	FRandomStream& Random, ECastleItemRarity& OutRarity, FText& OutReason)
{
	OutRarity = ECastleItemRarity::None;
	if (!ValidateRarityWeights(Weights, ECastleItemRarity::Legendary, OutReason)) { return false; }

	// 从左到右扣除各档的区间长度，确保确定性抽样仅消费一次随机值。
	int32 Roll = Random.RandRange(0, 99);
	const TStaticArray<int32, 5> Percentages = Weights.GetPercentages();
	for (int32 Index = 0; Index < 5; ++Index)
	{
		Roll -= Percentages[Index];
		if (Roll < 0)
		{
			OutRarity = static_cast<ECastleItemRarity>(Index + 1);
			return true;
		}
	}
	OutReason = INVTEXT("稀有度抽样没有命中有效区间。");
	UE_LOG(LogMoving_Castle, Error, TEXT("%s"), *OutReason.ToString());
	return false;
}

bool CastlePlacementRules::MatchesColorOnlySurface(const ECastleTileColor SurfaceColor, const ECastleTileColor CardColor)
{
	return SurfaceColor == CardColor && CastleTileColors::IsPlayable(SurfaceColor);
}

bool CastlePlacementRules::MatchesBuildingAdjacency(const ECastleTileColor ColorA, const ECastleBuildingType TypeA,
	const ECastleTileColor ColorB, const ECastleBuildingType TypeB)
{
	return MatchesColorOnlySurface(ColorA, ColorB) || TypeA == TypeB;
}
