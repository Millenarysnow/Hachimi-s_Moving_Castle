#include "Items/CastleItemTypes.h"

#include "CastleBuildingDefinition.h"
#include "CastleAffixTypes.h"
#include "Moving_Castle.h"

#define LOCTEXT_NAMESPACE "CastleItemTypes"

TConstArrayView<ECastleBuildingType> CastleRoomCards::GetFunctionTypes()
{
	static constexpr ECastleBuildingType Types[] = {
		ECastleBuildingType::ArcherTower, ECastleBuildingType::CannonTower, ECastleBuildingType::Farm,
		ECastleBuildingType::ShieldTower, ECastleBuildingType::BeeHive, ECastleBuildingType::BalloonTower
	};
	return MakeArrayView(Types);
}

bool CastleRoomCards::FDefinitionPool::TryInitialize(
	const TConstArrayView<TObjectPtr<UCastleBuildingDefinition>> Definitions, FText& OutReason)
{
	for (UCastleBuildingDefinition* Definition : Definitions)
	{
		if (!IsValid(Definition))
		{
			OutReason = LOCTEXT("MissingDefinition", "建筑定义池含有空引用或已失效的建筑定义。");
			return false;
		}
		const ECastleBuildingType Type = Definition->BuildingType;
		if ((Type != ECastleBuildingType::NormalRoom && !GetFunctionTypes().Contains(Type)) || ByType.Contains(Type))
		{
			OutReason = FText::Format(LOCTEXT("AmbiguousDefinition", "建筑定义 {0} 的类别 {1} 非标准房间，或该类别存在多个定义。"),
				FText::FromString(Definition->GetPathName()), FText::AsNumber(static_cast<uint8>(Type)));
			return false;
		}
		if (!Definition->ValidateConfiguration(OutReason))
		{
			OutReason = FText::Format(LOCTEXT("InvalidDefinition", "建筑定义 {0} 校验失败：{1}"),
				FText::FromString(Definition->GetPathName()), OutReason);
			return false;
		}
		ByType.Add(Type, Definition);
	}
	return true;
}

UCastleBuildingDefinition* CastleRoomCards::FDefinitionPool::Find(const ECastleBuildingType Type) const
{
	return ByType.FindRef(Type);
}

bool CastleRoomCards::FDefinitionPool::TryCollect(const bool bIncludeNormalRoom,
	TArray<TObjectPtr<UCastleBuildingDefinition>>& OutDefinitions, FText& OutReason) const
{
	OutDefinitions.Reset();
	TArray<ECastleBuildingType, TInlineAllocator<7>> Types;
	if (bIncludeNormalRoom) { Types.Add(ECastleBuildingType::NormalRoom); }
	Types.Append(GetFunctionTypes());
	for (const ECastleBuildingType Type : Types)
	{
		UCastleBuildingDefinition* Definition = Find(Type);
		if (!Definition)
		{
			OutReason = FText::Format(LOCTEXT("IncompleteDrawPool", "抽取池缺少建筑类别 {0} 的定义。"),
				StaticEnum<ECastleBuildingType>()->GetDisplayNameTextByValue(static_cast<uint8>(Type)));
			return false;
		}
		OutDefinitions.Add(Definition);
	}
	return true;
}

bool CastleRoomCards::ValidateTrait(const FCastleBuildingDescriptor& Card, FText& OutReason)
{
	// 带特质的卡随回收保留原字段，因而所有存入入口及 Actor 初始化都使用相同的约束。
	switch (Card.RoomTrait)
	{
	case ECastleRoomTrait::None:
		if (Card.TraitRemainingRounds == 0) { return true; }
		break;
	case ECastleRoomTrait::Highway:
	case ECastleRoomTrait::SkyIslandPortal:
		if (Card.GetBuildingType() == ECastleBuildingType::NormalRoom && Card.Level == 1 && Card.TraitRemainingRounds == 0)
		{
			return true;
		}
		break;
	case ECastleRoomTrait::SelfOrbiting:
		if (Card.GetBuildingType() == ECastleBuildingType::CannonTower && Card.Level == 1 && Card.Rarity == ECastleItemRarity::Legendary
			&& Card.TraitRemainingRounds >= 1 && Card.TraitRemainingRounds <= 5)
		{
			return true;
		}
		break;
	default:
		break;
	}
	OutReason = FText::Format(LOCTEXT("InvalidRoomTrait", "建筑定义 {0} 的牌面不支持特质 {1} 或剩余轮数 {2}。"),
		FText::FromString(GetPathNameSafe(Card.Definition.Get())), FText::AsNumber(static_cast<uint8>(Card.RoomTrait)),
		FText::AsNumber(Card.TraitRemainingRounds));
	return false;
}

bool CastleRoomCards::HaveSameIdentity(const FCastleBuildingDescriptor& A, const FCastleBuildingDescriptor& B)
{
	return A.Definition == B.Definition && A.Color == B.Color && A.Rarity == B.Rarity && A.Level == B.Level
		&& A.RoomTrait == B.RoomTrait && A.TraitRemainingRounds == B.TraitRemainingRounds;
}

bool FCastleWildcardRoomSpec::TryResolveOptions(
	const TConstArrayView<TObjectPtr<UCastleBuildingDefinition>> DefinitionPool, FCastleWildcardRoomOptions& OutOptions,
	FText& OutFailureReason) const
{
	OutOptions = {};
	OutFailureReason = FText::GetEmpty();
	auto Fail = [&OutFailureReason](const FText& Reason)
	{
		OutFailureReason = Reason;
		UE_LOG(LogMoving_Castle, Error, TEXT("万能卡选项配置无效：%s"), *Reason.ToString());
		return false;
	};
	const int32 MaxTier = CastleAffixRules::GetAffixValueForRarity(MaxRarity);
	if (MaxTier == 0)
	{
		return Fail(LOCTEXT("WildcardMaxRarity", "万能卡稀有度上限必须为普通至传说。"));
	}
	if (DefinitionPool.IsEmpty())
	{
		return Fail(LOCTEXT("WildcardEmptyPool", "没有为万能卡传入建筑定义池。"));
	}

	FCastleWildcardRoomOptions Candidate;
	const TConstArrayView<TObjectPtr<UCastleBuildingDefinition>> Definitions = AllowedDefinitions.IsEmpty()
		? DefinitionPool : MakeArrayView(AllowedDefinitions);
	for (UCastleBuildingDefinition* Definition : Definitions)
	{
		if (!IsValid(Definition) || !DefinitionPool.Contains(Definition) || Candidate.Definitions.Contains(Definition))
		{
			return Fail(FText::Format(LOCTEXT("WildcardInvalidDefinition", "定义 {0} 无效、不在本次定义池中或重复配置。"),
				FText::FromString(GetPathNameSafe(Definition))));
		}
		FText Reason;
		if (!Definition->ValidateConfiguration(Reason))
		{
			return Fail(FText::Format(LOCTEXT("WildcardInvalidDefinitionConfig", "定义 {0} 校验失败：{1}"),
				FText::FromString(Definition->GetPathName()), Reason));
		}
		Candidate.Definitions.Add(Definition);
	}

	// 默认选项顺序来自共享玩法色集合，显式配置的顺序由房间组资产决定。
	const TConstArrayView<ECastleTileColor> LegalColors = CastleTileColors::GetPlayable();
	const TConstArrayView<ECastleTileColor> Colors = AllowedColors.IsEmpty() ? LegalColors : MakeArrayView(AllowedColors);
	for (const ECastleTileColor Color : Colors)
	{
		if (!LegalColors.Contains(Color) || Candidate.Colors.Contains(Color))
		{
			return Fail(FText::Format(LOCTEXT("WildcardInvalidColor", "色值 {0} 非正式颜色或重复配置。"),
				FText::AsNumber(static_cast<int32>(Color))));
		}
		Candidate.Colors.Add(Color);
	}

	// 仅含普通房的奖励没有稀有度选项。非法显式候选仍报错拒绝。
	const bool bCanChooseFunction = Candidate.Definitions.ContainsByPredicate([](const UCastleBuildingDefinition* Definition)
	{
		return Definition->BuildingType != ECastleBuildingType::NormalRoom;
	});
	if (!bCanChooseFunction && !AllowedRarities.IsEmpty())
	{
		return Fail(LOCTEXT("WildcardNormalRoomRarity", "普通房专用万能卡不得配置稀有度候选。"));
	}
	if (bCanChooseFunction && AllowedRarities.IsEmpty())
	{
		for (int32 Tier = 1; Tier <= MaxTier; ++Tier)
		{
			Candidate.Rarities.Add(static_cast<ECastleItemRarity>(Tier));
		}
	}
	else
	{
		for (const ECastleItemRarity Rarity : AllowedRarities)
		{
			const int32 Tier = CastleAffixRules::GetAffixValueForRarity(Rarity);
			if (Tier == 0 || Tier > MaxTier || Candidate.Rarities.Contains(Rarity))
			{
				return Fail(FText::Format(LOCTEXT("WildcardInvalidRarity", "稀有度 {0} 无效、超出上限或重复配置。"),
					FText::AsNumber(static_cast<int32>(Rarity))));
			}
			Candidate.Rarities.Add(Rarity);
		}
	}

	OutOptions = MoveTemp(Candidate);
	return true;
}

bool FCastleWildcardRoomOptions::TryMakeDescriptor(UCastleBuildingDefinition* Definition, const ECastleTileColor Color,
	const ECastleItemRarity Rarity, FCastleBuildingDescriptor& OutDescriptor, FText& OutFailureReason) const
{
	OutDescriptor = {};
	const bool bValidRarity = IsValid(Definition) && (Definition->BuildingType == ECastleBuildingType::NormalRoom
		? Rarity == ECastleItemRarity::None : Rarities.Contains(Rarity));
	if (!IsValid(Definition) || !Definitions.Contains(Definition) || !Colors.Contains(Color) || !bValidRarity)
	{
		OutFailureReason = LOCTEXT("WildcardInvalidSelection", "请先选定本张万能卡允许的建筑、颜色和稀有度。");
		UE_LOG(LogMoving_Castle, Warning, TEXT("万能卡确认失败：定义=%s，色值=%d，稀有度=%d。%s"),
			*GetPathNameSafe(Definition), static_cast<int32>(Color), static_cast<int32>(Rarity), *OutFailureReason.ToString());
		return false;
	}
	if (!Definition->CreateDescriptor(1, Color, Rarity, OutDescriptor, OutFailureReason))
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("万能卡无法生成建筑定义 %s 的一级描述符：%s"),
			*Definition->GetPathName(), *OutFailureReason.ToString());
		return false;
	}
	return true;
}

#undef LOCTEXT_NAMESPACE
