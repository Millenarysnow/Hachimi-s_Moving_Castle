#pragma once

#include "CoreMinimal.h"
#include "Containers/StaticArray.h"
#include "CastleGameplayTypes.h"
#include "CastleAffixTypes.generated.h"

/** 六类功能塔各有一个固定词条，普通房间为 None。 */
UENUM(BlueprintType)
enum class ECastleAffixType : uint8
{
	None UMETA(DisplayName = "无"),
	ArrowCount UMETA(DisplayName = "箭矢数"),
	CannonDamage UMETA(DisplayName = "炮击伤害"),
	GoldIncome UMETA(DisplayName = "金币产出"),
	BlockCount UMETA(DisplayName = "抵挡次数"),
	SwarmCount UMETA(DisplayName = "蜂群数量"),
	AirdropDamage UMETA(DisplayName = "空投伤害")
};

/** 五档整数百分比，原商店空岛资产继续使用同一反射类型和字段。 */
USTRUCT(BlueprintType)
struct MOVING_CASTLE_API FCastleShopRarityWeights
{
	GENERATED_BODY()

	/** 校验与抽样均按普通到传说的固定顺序读取这五项。 */
	UPROPERTY(EditAnywhere, Category = "商品稀有度") int32 Common = 0;
	UPROPERTY(EditAnywhere, Category = "商品稀有度") int32 Uncommon = 0;
	UPROPERTY(EditAnywhere, Category = "商品稀有度") int32 Rare = 0;
	UPROPERTY(EditAnywhere, Category = "商品稀有度") int32 Epic = 0;
	UPROPERTY(EditAnywhere, Category = "商品稀有度") int32 Legendary = 0;

	TStaticArray<int32, 5> GetPercentages() const { return {Common, Uncommon, Rare, Epic, Legendary}; }
};

namespace CastleAffixRules
{
	/** 按建筑功能获得固定词条类型。 */
	MOVING_CASTLE_API ECastleAffixType GetAffixTypeForBuilding(ECastleBuildingType Type);
	MOVING_CASTLE_API bool DoesBuildingHaveAffix(ECastleBuildingType Type);

	/** 用一个格子的稀有度换算其基础词条值，None 或非法枚举返回 0。 */
	MOVING_CASTLE_API int32 GetAffixValueForRarity(ECastleItemRarity Rarity);
	MOVING_CASTLE_API bool TryGetRarityFrameColor(ECastleItemRarity Rarity, FLinearColor& OutColor);

	/** 主塔四档出牌配置。调用者应在使用前校验等级与配置。 */
	MOVING_CASTLE_API FCastleShopRarityWeights GetDefaultTowerLevelRarityWeights(int32 TowerLevel);
	MOVING_CASTLE_API ECastleItemRarity GetMaxRarityForTowerLevel(int32 TowerLevel);

	/** 校验总权重及解锁上限，非法权重不会推进随机流。 */
	MOVING_CASTLE_API bool ValidateRarityWeights(const FCastleShopRarityWeights& Weights,
		ECastleItemRarity MaxAllowedRarity, FText& OutReason);
	MOVING_CASTLE_API bool TrySampleRarityByWeights(const FCastleShopRarityWeights& Weights,
		FRandomStream& Random, ECastleItemRarity& OutRarity, FText& OutReason);
}

namespace CastlePlacementRules
{
	/** 地面、塔侧和微缩底板只有玩法色。 */
	MOVING_CASTLE_API bool MatchesColorOnlySurface(ECastleTileColor SurfaceColor, ECastleTileColor CardColor);

	/** 建筑之间优先判同色，再判同功能。PCG 调用方据颜色决定能否融合。 */
	MOVING_CASTLE_API bool MatchesBuildingAdjacency(ECastleTileColor ColorA, ECastleBuildingType TypeA,
		ECastleTileColor ColorB, ECastleBuildingType TypeB);
}
