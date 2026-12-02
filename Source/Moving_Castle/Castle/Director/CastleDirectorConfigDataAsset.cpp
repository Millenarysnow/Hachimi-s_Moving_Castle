// Copyright Epic Games, Inc. All Rights Reserved.

#include "CastleDirectorConfigDataAsset.h"

#include "MassEntityConfigAsset.h"
#include "NiagaraSystem.h"
#include "Blueprint/UserWidget.h"
#include "Castle/UI/Director/CastleDirectorWidgets.h"
#include "Castle/UI/Director/CastleTowerUpgradeRewardWidget.h"
#include "Castle/UI/Items/CastleWildcardRoomPickerWidget.h"
#include "Castle/Combat/CastleCombatConfigDataAsset.h"
#include "Moving_Castle.h"
#include "CastleTowerDispatchConfigDataAsset.h"
#include "Castle/SkyIslands/CastleSkyIslandWeightsDataAsset.h"

UCastleDirectorConfigDataAsset::UCastleDirectorConfigDataAsset()
{
	// 等级表与策划给定的稀有度上限、开放层、容量、气球和赠送项一一对应。
	TowerLevels = {
		{1, CastleAffixRules::GetMaxRarityForTowerLevel(1), CastleAffixRules::GetDefaultTowerLevelRarityWeights(1), 3, 30, 5, 1000.0f, 0, 0, 0},
		{2, CastleAffixRules::GetMaxRarityForTowerLevel(2), CastleAffixRules::GetDefaultTowerLevelRarityWeights(2), 5, 80, 10, 2000.0f, 1, 2, 2},
		{3, CastleAffixRules::GetMaxRarityForTowerLevel(3), CastleAffixRules::GetDefaultTowerLevelRarityWeights(3), 7, 150, 20, 4000.0f, 1, 5, 3},
		{4, CastleAffixRules::GetMaxRarityForTowerLevel(4), CastleAffixRules::GetDefaultTowerLevelRarityWeights(4), 9, 500, 40, 8000.0f, 1, 10, 5}
	};
}

bool UCastleDirectorConfigDataAsset::ValidateTowerLevels(FText& OutFailureReason) const
{
	OutFailureReason = FText::GetEmpty();
	const auto Reject = [&](int32 Level)
	{
		OutFailureReason = FText::FromString(FString::Printf(TEXT("配置 %s 的成长表必须含连续四级且数值有效递增，失败行 %d。"),
			*GetPathName(), Level));
		UE_LOG(LogMoving_Castle, Error, TEXT("%s"), *OutFailureReason.ToString());
		return false;
	};
	if (TowerLevels.Num() != 4 || InitialNPCCount < 1 || InitialPathPointLimit < 1 || InitialPathPointLimit > 99)
	{
		return Reject(0);
	}
	for (int32 Index = 0; Index < TowerLevels.Num(); ++Index)
	{
		const FCastleTowerLevelConfig& Row = TowerLevels[Index];
		if (Row.Level != Index + 1 || Row.UnlockedLayers < 1
			|| Row.UnlockedLayers > 9 || Row.RoomLimit < 1 || Row.BalloonCount < 1 || Row.BalloonCount > 100
			|| !FMath::IsFinite(Row.BaseMaxHealth) || Row.BaseMaxHealth <= 0.0f
			|| Row.PathPointReward < 0 || Row.CustomRoomReward < 0 || Row.NPCReward < 0)
		{
			return Reject(Index + 1);
		}
		FText WeightReason;
		if (!CastleAffixRules::ValidateRarityWeights(Row.RarityWeights, Row.MaxShopRarity, WeightReason))
		{
			OutFailureReason = FText::Format(INVTEXT("成长配置 {0} 的 Lv{1} 稀有度权重无效：{2}"),
				FText::FromString(GetPathName()), FText::AsNumber(Row.Level), WeightReason);
			UE_LOG(LogMoving_Castle, Error, TEXT("%s"), *OutFailureReason.ToString());
			return false;
		}
		if (Index == 0) { continue; }
		const FCastleTowerLevelConfig& Previous = TowerLevels[Index - 1];
		if (Row.MaxShopRarity <= Previous.MaxShopRarity || Row.UnlockedLayers <= Previous.UnlockedLayers
			|| Row.RoomLimit <= Previous.RoomLimit || Row.BalloonCount <= Previous.BalloonCount
			|| Row.BaseMaxHealth <= Previous.BaseMaxHealth)
		{
			return Reject(Index + 1);
		}
	}
	return true;
}

bool UCastleDirectorConfigDataAsset::ValidateConfig(FText& OutFailureReason) const
{
	OutFailureReason = FText::GetEmpty();
	const FString AssetName = GetPathName();
	const auto Reject = [this, &OutFailureReason, &AssetName](const TCHAR* Field, const FString& Value)
	{
		OutFailureReason = FText::FromString(FString::Printf(TEXT("配置资产 %s 字段 %s 值 %s 无效。"), *AssetName, Field, *Value));
		UE_LOG(LogMoving_Castle, Error, TEXT("%s"), *OutFailureReason.ToString());
		return false;
	};
	if (NodeCountMin < 2 || NodeCountMin > NodeCountMax || NodeCountMax > 3)
	{
		return Reject(TEXT("NodeCountMin/NodeCountMax"), FString::Printf(TEXT("%d/%d"), NodeCountMin, NodeCountMax));
	}
	if (EliteEveryNSteps < 2) { return Reject(TEXT("EliteEveryNSteps"), FString::FromInt(EliteEveryNSteps)); }
	const int64 NormalAndRewardWeight = static_cast<int64>(NormalNodeWeight) + RewardNodeWeight;
	const int64 TotalNodeWeight = NormalAndRewardWeight + RestNodeWeight;
	if (NormalNodeWeight < 0 || RewardNodeWeight < 0 || RestNodeWeight < 0 || TotalNodeWeight <= 0)
	{
		return Reject(TEXT("NodeWeights"), FString::Printf(TEXT("%d/%d/%d"), NormalNodeWeight, RewardNodeWeight, RestNodeWeight));
	}
	// 三节点有两个抽样位。首个抽样位抽到休息岛后，第二个必须仍有普通战斗或奖励空岛可抽。
	if (NodeCountMax >= 3 && NormalAndRewardWeight <= 0)
	{
		return Reject(TEXT("NodeWeights/NodeCountMax"), FString::Printf(
			TEXT("普通=%d 奖励=%d 休息=%d 最大节点数=%d（普通与奖励权重之和须大于零）"),
			NormalNodeWeight, RewardNodeWeight, RestNodeWeight, NodeCountMax));
	}
	if (!FMath::IsFinite(SkyIslandSpawnDistance) || SkyIslandSpawnDistance < 3000.0f || !FMath::IsFinite(SkyIslandHeightOffset))
	{
		return Reject(TEXT("SkyIslandSpawnDistance/SkyIslandHeightOffset"),
			FString::Printf(TEXT("%g/%g"), SkyIslandSpawnDistance, SkyIslandHeightOffset));
	}
	// 两个空岛入口都使用显式配置，缺少资产或权重无效时拒绝开局。
	if (!IsValid(SkyIslandWeights)) { return Reject(TEXT("SkyIslandWeights"), TEXT("None")); }
	if (!SkyIslandWeights->ValidateConfiguration(OutFailureReason)) { return false; }
	if (!SkyIslandInteractKey.IsValid()) { return Reject(TEXT("SkyIslandInteractKey"), SkyIslandInteractKey.ToString()); }
	if (!FMath::IsFinite(NodeRingRadius) || NodeRingRadius <= 0.0f) { return Reject(TEXT("NodeRingRadius"), FString::SanitizeFloat(NodeRingRadius)); }
	if (!FMath::IsFinite(NodeHeightOffset)) { return Reject(TEXT("NodeHeightOffset"), FString::SanitizeFloat(NodeHeightOffset)); }
	if (!FMath::IsFinite(NodeArcDegrees) || NodeArcDegrees <= 0.0f || NodeArcDegrees > 180.0f)
	{
		return Reject(TEXT("NodeArcDegrees"), FString::SanitizeFloat(NodeArcDegrees));
	}
	if (!FMath::IsFinite(NodeTriggerRadius) || NodeTriggerRadius <= 0.0f) { return Reject(TEXT("NodeTriggerRadius"), FString::SanitizeFloat(NodeTriggerRadius)); }
	if (!IsValid(NodePortalSystem)) { return Reject(TEXT("NodePortalSystem"), TEXT("None")); }
	if (!FMath::IsFinite(NodePortalScale) || NodePortalScale <= 0.0f)
	{
		return Reject(TEXT("NodePortalScale"), FString::SanitizeFloat(NodePortalScale));
	}
	// Niagara 参数缺失时拒绝开局，避免出现显示尺寸或颜色却无法按配置应用的门户。
	const auto& PortalParameters = NodePortalSystem->GetExposedParameters();
	if (PortalParameters.IndexOf(FNiagaraVariableBase(FNiagaraTypeDefinition::GetFloatDef(), TEXT("User.Size"))) == INDEX_NONE
		|| PortalParameters.IndexOf(FNiagaraVariableBase(FNiagaraTypeDefinition::GetColorDef(), TEXT("User.Color"))) == INDEX_NONE)
	{
		return Reject(TEXT("NodePortalSystem"), NodePortalSystem->GetPathName() + TEXT("（缺少浮点 User.Size 或颜色 User.Color）"));
	}
	if (!IsValid(NPCConfiguration)) { return Reject(TEXT("NPCConfiguration"), TEXT("None")); }
	if (!IsValid(DispatchConfig)) { return Reject(TEXT("DispatchConfig"), TEXT("None")); }
	if (!DispatchConfig->ValidateConfiguration(OutFailureReason)) { return false; }
	if (RewardGold < 1) { return Reject(TEXT("RewardGold"), FString::FromInt(RewardGold)); }
	if (!ValidateTowerLevels(OutFailureReason)) { return false; }
	if (!FMath::IsFinite(HealFraction) || HealFraction <= 0.0f || HealFraction > 1.0f)
	{
		return Reject(TEXT("HealFraction"), FString::SanitizeFloat(HealFraction));
	}
	if (!HUDWidgetClass) { return Reject(TEXT("HUDWidgetClass"), TEXT("None")); }
	if (!RewardWidgetClass) { return Reject(TEXT("RewardWidgetClass"), TEXT("None")); }
	if (!GameOverWidgetClass) { return Reject(TEXT("GameOverWidgetClass"), TEXT("None")); }
	if (!NodeLabelWidgetClass) { return Reject(TEXT("NodeLabelWidgetClass"), TEXT("None")); }
	if (!TowerUpgradeRewardWidgetClass) { return Reject(TEXT("TowerUpgradeRewardWidgetClass"), TEXT("None")); }
	if (!WildcardRoomPickerClass) { return Reject(TEXT("WildcardRoomPickerClass"), TEXT("None")); }
	if (!IsValid(CombatConfig)) { return Reject(TEXT("CombatConfig"), TEXT("None")); }
	return true;
}
