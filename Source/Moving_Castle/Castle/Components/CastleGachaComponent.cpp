// Copyright Epic Games, Inc. All Rights Reserved.

#include "CastleGachaComponent.h"

#include "CastleBackpackComponent.h"
#include "CastleBoard.h"
#include "CastleBuildingDefinition.h"
#include "CastleEconomyComponent.h"
#include "Items/CastleBadgeRuntimeSubsystem.h"
#include "Items/CastleBadgeSubsystem.h"
#include "Items/CastleItemTypes.h"
#include "Moving_Castle.h"
#include "Engine/World.h"

UCastleGachaComponent::UCastleGachaComponent()
{
	PrimaryComponentTick.bCanEverTick = false;
	// 配置序列化与随机取样的遍历顺序分离，避免 TMap 顺序影响同种子复现。
	FunctionWeights = {{ECastleBuildingType::NormalRoom, 40}, {ECastleBuildingType::ArcherTower, 14},
		{ECastleBuildingType::CannonTower, 14}, {ECastleBuildingType::Farm, 12}, {ECastleBuildingType::ShieldTower, 10},
		{ECastleBuildingType::BeeHive, 5}, {ECastleBuildingType::BalloonTower, 5}};
	RarityWeights = CastleAffixRules::GetDefaultTowerLevelRarityWeights(1);
}

bool UCastleGachaComponent::Reject(const FText& Reason, FText& OutReason) const
{
	OutReason = Reason;
	UE_LOG(LogMoving_Castle, Error, TEXT("抽卡组件 %s（棋盘 %s）：%s"),
		*GetPathName(), *GetPathNameSafe(Board), *OutReason.ToString());
	return false;
}

bool UCastleGachaComponent::TryPreparePool(const ACastleBoard& InBoard, TArray<FWeightedDefinition>& OutPool, FText& OutReason) const
{
	if (SingleDrawBaseCost < 1 || TenDrawBaseCost < 1)
	{
		return Reject(INVTEXT("单抽与十连的基础金币价必须为正。"), OutReason);
	}
	CastleRoomCards::FDefinitionPool Definitions;
	TArray<TObjectPtr<UCastleBuildingDefinition>> Ordered;
	FText Reason;
	if (!Definitions.TryInitialize(InBoard.BuildingDefinitions, Reason) || !Definitions.TryCollect(true, Ordered, Reason))
	{
		return Reject(Reason, OutReason);
	}
	if (FunctionWeights.Num() != Ordered.Num())
	{
		return Reject(INVTEXT("功能抽卡权重必须对应全部七类房间。"), OutReason);
	}
	int64 FunctionTotal = 0;
	for (UCastleBuildingDefinition* Definition : Ordered)
	{
		const int32* Weight = FunctionWeights.Find(Definition->BuildingType);
		if (!Weight || *Weight < 0)
		{
			return Reject(FText::Format(INVTEXT("抽卡权重缺失或为负，建筑定义 {0}。"),
				FText::FromString(Definition->GetPathName())), OutReason);
		}
		OutPool.Add({Definition, *Weight});
		if (Definition->BuildingType != ECastleBuildingType::NormalRoom) { FunctionTotal += *Weight; }
	}
	if (FunctionTotal == 0)
	{
		return Reject(INVTEXT("功能房抽卡总权重必须为正，才能执行十连保底。"), OutReason);
	}
	return true;
}

bool UCastleGachaComponent::InitializeGacha(UCastleEconomyComponent* InEconomy, ACastleBoard* InBoard, FText& OutReason)
{
	OutReason = FText::GetEmpty();
	if (!IsInGameThread() || IsInitialized() || !IsValid(InEconomy) || !IsValid(InBoard) || !IsValid(InBoard->PrototypeBackpack))
	{
		return Reject(INVTEXT("初始化需要游戏线程、有效金币账户、棋盘和背包，且每局只初始化一次。"), OutReason);
	}
	TArray<FWeightedDefinition> Pool;
	if (!TryPreparePool(*InBoard, Pool, OutReason)) { return false; }
	UWorld* World = GetWorld();
	UCastleBadgeSubsystem* RunBadges = UCastleBadgeSubsystem::GetForWorld(World);
	UCastleBadgeRuntimeSubsystem* RunRuntime = World ? World->GetSubsystem<UCastleBadgeRuntimeSubsystem>() : nullptr;
	// 编辑器的独立数据测试不拥有 GameInstance；一旦拥有游戏实例，完整徽章依赖是正式局契约。
	if (World && World->GetGameInstance() && (!RunBadges || !RunRuntime))
	{
		return Reject(INVTEXT("当前 GameInstance 或世界缺少抽卡徽章子系统。"), OutReason);
	}
	Board = InBoard;
	Economy = InEconomy;
	Backpack = InBoard->PrototypeBackpack;
	BadgeRuntime = RunRuntime;
	Badges = RunBadges;
	RandomStream.Initialize(RandomSeed);
	return true;
}

bool UCastleGachaComponent::TryOpenGacha(FText& OutReason)
{
	OutReason = FText::GetEmpty();
	if (!IsInGameThread() || !IsInitialized() || bDrawing)
	{
		return Reject(INVTEXT("抽卡尚未初始化、不在游戏线程或正在提交抽卡。"), OutReason);
	}
	if (!bOpen)
	{
		LastDrawResults.Reset();
		bOpen = true;
		OnGachaChanged.Broadcast();
	}
	return true;
}

void UCastleGachaComponent::CloseGacha()
{
	if (bOpen)
	{
		bOpen = false;
		LastDrawResults.Reset();
		OnGachaChanged.Broadcast();
	}
}

bool UCastleGachaComponent::TrySetRarityWeights(const FCastleShopRarityWeights& Weights, FText& OutReason)
{
	FText Reason;
	if (!CastleAffixRules::ValidateRarityWeights(Weights, ECastleItemRarity::Legendary, Reason))
	{
		return Reject(Reason, OutReason);
	}
	RarityWeights = Weights;
	return true;
}

bool UCastleGachaComponent::GrantBonusFreeSingleDraws(const int32 Count, FText& OutReason)
{
	OutReason = FText::GetEmpty();
	if (!IsInGameThread() || !IsInitialized() || bDrawing || Count < 1 || Count > MAX_int32 - BonusFreeSingleDraws)
	{
		return Reject(INVTEXT("叠加免费单抽需要已初始化、非结算中的抽卡组件与有效正数增量。"), OutReason);
	}
	BonusFreeSingleDraws += Count;
	UE_LOG(LogMoving_Castle, Display, TEXT("抽卡组件 %s 获得 %d 次额外免费单抽，现有 %d 次。"),
		*GetPathName(), Count, BonusFreeSingleDraws);
	OnGachaChanged.Broadcast();
	return true;
}

int32 UCastleGachaComponent::GetBadgeFreeSingleDraws() const
{
	return BadgeRuntime ? BadgeRuntime->GetRemainingFreeGachaDraws() : 0;
}

int32 UCastleGachaComponent::GetSingleDrawCost() const
{
	if (GetTotalFreeSingleDraws() > 0) { return 0; }
	return Badges && SingleDrawBaseCost > 0 ? Badges->GetDiscountedGachaPrice(SingleDrawBaseCost) : SingleDrawBaseCost;
}

int32 UCastleGachaComponent::GetTenDrawCost() const
{
	return Badges && TenDrawBaseCost > 0 ? Badges->GetDiscountedGachaPrice(TenDrawBaseCost) : TenDrawBaseCost;
}

bool UCastleGachaComponent::TryGenerate(const TConstArrayView<FWeightedDefinition> Pool, FRandomStream& CandidateStream,
	const ECastleGachaDrawSource Source, const FCastleBuildingDescriptor* Matching,
	TArray<FCastleGachaDrawEntry>& Results, FText& OutReason) const
{
	const UCastleBuildingDefinition* Definition = Matching ? Matching->Definition.Get() : nullptr;
	ECastleTileColor Color = Matching ? Matching->Color : ECastleTileColor::Gray;
	if (!Matching)
	{
		// 标准顺序先抽功能，再抽四种玩法色。保底只从功能房权重取样。
		const bool bFunctionsOnly = Source == ECastleGachaDrawSource::Guarantee;
		const auto Eligible = [bFunctionsOnly](const FWeightedDefinition& Entry)
		{
			return !bFunctionsOnly || Entry.Definition->BuildingType != ECastleBuildingType::NormalRoom;
		};
		int64 Total = 0;
		for (const FWeightedDefinition& Entry : Pool) { if (Eligible(Entry)) { Total += Entry.Weight; } }
		// 用两个独立取样位段构成 53 位小数，避免高权重总量让单个权重落在浮点分辨率以下。
		const uint64 Upper = CandidateStream.GetUnsignedInt();
		const uint64 Lower = CandidateStream.GetUnsignedInt() >> 11;
		const double Fraction = static_cast<double>((Upper << 21) | Lower) / 9007199254740992.0;
		double Choice = Fraction * static_cast<double>(Total);
		for (const FWeightedDefinition& Entry : Pool)
		{
			if (!Eligible(Entry)) { continue; }
			if (Choice < Entry.Weight)
			{
				Definition = Entry.Definition;
				break;
			}
			Choice -= Entry.Weight;
		}
		const auto Colors = CastleTileColors::GetPlayable();
		Color = Colors[CandidateStream.RandRange(0, Colors.Num() - 1)];
	}
	if (!IsValid(Definition))
	{
		return Reject(INVTEXT("功能抽取未得到有效建筑定义。"), OutReason);
	}
	ECastleItemRarity Rarity = ECastleItemRarity::None;
	if (Definition->BuildingType != ECastleBuildingType::NormalRoom
		&& !CastleAffixRules::TrySampleRarityByWeights(RarityWeights, CandidateStream, Rarity, OutReason))
	{
		return false;
	}
	FCastleGachaDrawEntry Entry;
	Entry.Source = Source;
	if (!Definition->CreateDescriptor(1, Color, Rarity, Entry.Descriptor, OutReason)) { return false; }
	Results.Add(MoveTemp(Entry));
	return true;
}

bool UCastleGachaComponent::TryDrawSingle(TArray<FCastleGachaDrawEntry>& OutResults, FText& OutReason)
{
	return TryDraw(1, OutResults, OutReason);
}

bool UCastleGachaComponent::TryDrawTen(TArray<FCastleGachaDrawEntry>& OutResults, FText& OutReason)
{
	return TryDraw(10, OutResults, OutReason);
}

bool UCastleGachaComponent::TryDraw(const int32 Count, TArray<FCastleGachaDrawEntry>& OutResults, FText& OutReason)
{
	OutResults.Reset();
	OutReason = FText::GetEmpty();
	if (!IsInGameThread() || !bOpen || bDrawing || !IsValid(Board) || !IsValid(Backpack) || !IsValid(Economy))
	{
		return Reject(INVTEXT("抽卡未打开、依赖失效、不在游戏线程或有另一笔交易正在提交。"), OutReason);
	}
	TGuardValue<bool> Drawing(bDrawing, true);
	TArray<FWeightedDefinition> Pool;
	if (!TryPreparePool(*Board, Pool, OutReason)) { return false; }
	const bool bUseBadgeFreeDraw = Count == 1 && GetBadgeFreeSingleDraws() > 0;
	const bool bUseBonusFreeDraw = Count == 1 && !bUseBadgeFreeDraw && BonusFreeSingleDraws > 0;
	const int32 Price = Count == 1 ? GetSingleDrawCost() : GetTenDrawCost();
	if (!Economy->CanSpendGold(Price, OutReason))
	{
		UE_LOG(LogMoving_Castle, Warning, TEXT("抽卡组件 %s 拒绝扣费：%s"), *GetPathName(), *OutReason.ToString());
		return false;
	}

	FRandomStream CandidateStream = RandomStream;
	TArray<FCastleGachaDrawEntry> Entries;
	for (int32 Index = 0; Index < Count; ++Index)
	{
		if (!TryGenerate(Pool, CandidateStream, ECastleGachaDrawSource::Primary, nullptr, Entries, OutReason)) { return false; }
	}
	if (Count == 10 && !Entries.ContainsByPredicate([](const FCastleGachaDrawEntry& Entry)
		{ return Entry.Descriptor.GetBuildingType() != ECastleBuildingType::NormalRoom; }))
	{
		Entries.Pop(EAllowShrinking::No);
		if (!TryGenerate(Pool, CandidateStream, ECastleGachaDrawSource::Guarantee, nullptr, Entries, OutReason)) { return false; }
	}
	const bool bCycle = BadgeRuntime && BadgeRuntime->IsGachaCycleDue(Count);
	const int64 Rebate = bCycle && Badges ? Badges->GetGachaRebateCards() : 0;
	for (int64 Index = 0; Index < Rebate; ++Index)
	{
		if (!TryGenerate(Pool, CandidateStream, ECastleGachaDrawSource::Rebate, nullptr, Entries, OutReason)) { return false; }
	}
	const bool bSameSlot = bCycle && Badges && Badges->HasBadge(ECastleBadgeType::LoopPurchase);
	bool bSameSlotWithoutHotbar = false;
	if (bSameSlot)
	{
		FCastleBuildingDescriptor First;
		int32 FirstIndex = INDEX_NONE;
		bSameSlotWithoutHotbar = !Backpack->TryGetFirstHotbarCard(FirstIndex, First);
		if (!TryGenerate(Pool, CandidateStream, ECastleGachaDrawSource::SameSlotBadge,
			bSameSlotWithoutHotbar ? nullptr : &First, Entries, OutReason)) { return false; }
	}

	// 先在副本预检所有栈；账户回调只写已校验数据，余额监听者看到的是本次完整结果。
	FCastleInventoryState InventoryAfter = Backpack->GetInventory();
	for (const FCastleGachaDrawEntry& Entry : Entries)
	{
		FCastleInventorySlotRef Destination;
		if (!Backpack->TryAddStack(InventoryAfter, {Entry.Descriptor, 1}, Destination, OutReason)) { return false; }
	}
	if (!Economy->TrySpendShopGold(Price, [&]()
	{
		Backpack->Inventory = MoveTemp(InventoryAfter);
		if (bUseBonusFreeDraw) { --BonusFreeSingleDraws; }
		if (BadgeRuntime) { BadgeRuntime->RecordGachaDraws(Count, bUseBadgeFreeDraw); }
		RandomStream = CandidateStream;
		LastDrawResults = MoveTemp(Entries);
		OutResults = LastDrawResults;
		return true;
	}, OutReason)) { return false; }

	if (bSameSlotWithoutHotbar)
	{
		UE_LOG(LogMoving_Castle, Warning, TEXT("抽卡组件 %s 同格采购签检测到空快捷栏，本次奖励按普通抽卡随机发一张。"), *GetPathName());
	}
	if (Rebate > 0 || bSameSlot)
	{
		UE_LOG(LogMoving_Castle, Display, TEXT("抽卡徽章发放返利 %lld 张、同格采购签 %d 张。"), Rebate, bSameSlot ? 1 : 0);
	}
	Backpack->NotifyBackpackChanged();
	OnGachaChanged.Broadcast();
	return true;
}
