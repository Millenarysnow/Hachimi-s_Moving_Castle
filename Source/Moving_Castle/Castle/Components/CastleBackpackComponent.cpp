// Copyright Epic Games, Inc. All Rights Reserved.

#include "CastleBackpackComponent.h"

#include "CastleBuildingDefinition.h"
#include "Items/CastleItemTypes.h"
#include "Moving_Castle.h"

namespace
{
	int64 CountCards(TConstArrayView<FCastleInventorySlot> Slots)
	{
		int64 Count = 0;
		for (const FCastleInventorySlot& Slot : Slots) { Count += Slot.Count; }
		return Count;
	}
}

const FCastleInventorySlot* FCastleInventoryState::Find(const FCastleInventorySlotRef Slot) const
{
	const TArray<FCastleInventorySlot>& Slots = Slot.bStorage ? Storage : Hotbar;
	return Slots.IsValidIndex(Slot.Index) ? &Slots[Slot.Index] : nullptr;
}

FCastleInventorySlot* FCastleInventoryState::Find(const FCastleInventorySlotRef Slot)
{
	TArray<FCastleInventorySlot>& Slots = Slot.bStorage ? Storage : Hotbar;
	return Slots.IsValidIndex(Slot.Index) ? &Slots[Slot.Index] : nullptr;
}

UCastleBackpackComponent::UCastleBackpackComponent()
{
	// 固定快捷栏在组件构造后立即可用，存储区始终提供至少四个完整空行。
	PrimaryComponentTick.bCanEverTick = false;
	Inventory.Hotbar.SetNum(HotbarSize);
	Inventory.Storage.SetNum(StorageColumns * MinStorageRows);
}

int64 UCastleBackpackComponent::GetItemCount() const
{
	return CountCards(Inventory.Hotbar) + GetStorageItemCount();
}

int64 UCastleBackpackComponent::GetStorageItemCount() const
{
	return CountCards(Inventory.Storage);
}

int64 UCastleBackpackComponent::CountMatchingCards(const FCastleBuildingDescriptor& Descriptor) const
{
	int64 Count = 0;
	for (const auto* Slots : {&Inventory.Hotbar, &Inventory.Storage})
	{
		for (const FCastleInventorySlot& Slot : *Slots)
		{
			if (!Slot.IsEmpty() && CastleRoomCards::HaveSameIdentity(Slot.Descriptor, Descriptor))
			{
				Count += Slot.Count;
			}
		}
	}
	return Count;
}

bool UCastleBackpackComponent::TryGetSlot(const FCastleInventorySlotRef& Ref, FCastleInventorySlot& OutSlot) const
{
	OutSlot = {};
	const FCastleInventorySlot* Slot = Inventory.Find(Ref);
	if (!Slot) { return false; }
	OutSlot = *Slot;
	return true;
}

bool UCastleBackpackComponent::TryGetHotbarSlot(const int32 HotbarIndex, FCastleInventorySlot& OutSlot) const
{
	return TryGetSlot({false, HotbarIndex}, OutSlot);
}

bool UCastleBackpackComponent::TryGetFirstHotbarCard(int32& OutHotbarIndex, FCastleBuildingDescriptor& OutDescriptor) const
{
	OutDescriptor = {};
	OutHotbarIndex = FindFirstHotbarSlot();
	return TryGetItemAt(OutHotbarIndex, OutDescriptor);
}

int32 UCastleBackpackComponent::CountOccupiedSlots() const
{
	int32 Count = 0;
	for (const auto* Slots : {&Inventory.Hotbar, &Inventory.Storage})
	{
		for (const FCastleInventorySlot& Slot : *Slots) { Count += Slot.IsEmpty() ? 0 : 1; }
	}
	return Count;
}

int32 UCastleBackpackComponent::FindFirstHotbarSlot() const
{
	return Inventory.Hotbar.IndexOfByPredicate([](const FCastleInventorySlot& Slot) { return !Slot.IsEmpty(); });
}

bool UCastleBackpackComponent::TryGetItemAt(const int32 Index, FCastleBuildingDescriptor& OutDescriptor) const
{
	const FCastleInventorySlot* Slot = Inventory.Find({false, Index});
	if (!Slot || Slot->IsEmpty()) { return false; }
	OutDescriptor = Slot->Descriptor;
	return true;
}

TArray<FCastleBuildingDescriptor> UCastleBackpackComponent::GetItems() const
{
	TArray<FCastleBuildingDescriptor> Result;
	Result.Reserve(HotbarSize);
	for (const FCastleInventorySlot& Slot : Inventory.Hotbar) { Result.Add(Slot.Descriptor); }
	return Result;
}

bool UCastleBackpackComponent::RejectInventory(const FText& Reason, FText& OutReason,
	const UCastleBuildingDefinition* Definition) const
{
	OutReason = Reason;
	UE_LOG(LogMoving_Castle, Error, TEXT("背包 %s 的建筑资产 %s 操作失败：%s"),
		*GetPathName(), *GetPathNameSafe(Definition), *OutReason.ToString());
	return false;
}

bool UCastleBackpackComponent::ValidateDescriptorForStorage(const FCastleBuildingDescriptor& Descriptor,
	FText& OutReason) const
{
	if (Descriptor.Level != 1)
	{
		return RejectInventory(INVTEXT("建筑栏仅允许一级单格建筑卡。"), OutReason, Descriptor.Definition.Get());
	}
	if (!Descriptor.Validate(OutReason) || !CastleRoomCards::ValidateTrait(Descriptor, OutReason))
	{
		const FText Reason = OutReason;
		return RejectInventory(Reason, OutReason, Descriptor.Definition.Get());
	}
	return true;
}

bool UCastleBackpackComponent::TryMergeStack(FCastleInventorySlot& Destination, const FCastleInventorySlot& Stack,
	FText& OutReason) const
{
	// 在整型相加前比较剩余容量。溢出时保留目标栈和来源栈，禁止把余量分散到下一槽。
	if (Stack.Count <= 0 || Destination.Count < 0 || Stack.Count > MAX_int32 - Destination.Count)
	{
		return RejectInventory(INVTEXT("堆叠张数无效或超过整数上限。"), OutReason, Stack.Descriptor.Definition.Get());
	}
	if (Destination.IsEmpty()) { Destination = Stack; }
	else { Destination.Count += Stack.Count; }
	return true;
}

bool UCastleBackpackComponent::TryNormalizeStorage(FCastleInventoryState& Candidate, FText& OutReason) const
{
	const int32 Last = Candidate.Storage.FindLastByPredicate([](const FCastleInventorySlot& Slot) { return !Slot.IsEmpty(); });
	const int64 Rows = Last == INDEX_NONE ? MinStorageRows : FMath::Max(MinStorageRows, Last / StorageColumns + 2);
	const int64 Slots = Rows * StorageColumns;
	if (Slots > MAX_int32 - HotbarSize)
	{
		return RejectInventory(INVTEXT("存储区索引超过整数上限。"), OutReason);
	}
	// 候选状态尾端只删空槽，可保留从首行到最高非空行之间的所有空洞。
	Candidate.Storage.SetNum(static_cast<int32>(Slots), EAllowShrinking::No);
	return true;
}

bool UCastleBackpackComponent::TryAddStack(FCastleInventoryState& Candidate, const FCastleInventorySlot& Stack,
	FCastleInventorySlotRef& OutSlot, FText& OutReason) const
{
	OutSlot = {};
	if (!ValidateDescriptorForStorage(Stack.Descriptor, OutReason)) { return false; }
	const auto Matches = [&Stack](const FCastleInventorySlot& Other)
	{
		return !Other.IsEmpty() && CastleRoomCards::HaveSameIdentity(Other.Descriptor, Stack.Descriptor);
	};
	// 按身份查找优先于填空。储物区始终留有空行，故候选状态必有一个可寻址的空位。
	const int32 HotbarMatch = Candidate.Hotbar.IndexOfByPredicate(Matches);
	const int32 StorageMatch = Candidate.Storage.IndexOfByPredicate(Matches);
	if (HotbarMatch != INDEX_NONE) { OutSlot = {false, HotbarMatch}; }
	else if (StorageMatch != INDEX_NONE) { OutSlot = {true, StorageMatch}; }
	else
	{
		const int32 EmptyHotbar = Candidate.Hotbar.IndexOfByPredicate([](const FCastleInventorySlot& Slot) { return Slot.IsEmpty(); });
		OutSlot = EmptyHotbar != INDEX_NONE ? FCastleInventorySlotRef{false, EmptyHotbar}
			: FCastleInventorySlotRef{true, Candidate.Storage.IndexOfByPredicate([](const FCastleInventorySlot& Slot) { return Slot.IsEmpty(); })};
	}
	FCastleInventorySlot* Destination = Candidate.Find(OutSlot);
	if (!Destination)
	{
		return RejectInventory(INVTEXT("存储区没有可寻址的空槽。"), OutReason, Stack.Descriptor.Definition.Get());
	}
	return TryMergeStack(*Destination, Stack, OutReason)
		&& (!OutSlot.bStorage || TryNormalizeStorage(Candidate, OutReason));
}

bool UCastleBackpackComponent::TryAddBatch(FCastleInventoryState& Candidate,
	const TConstArrayView<FCastleBuildingDescriptor> Descriptors, FText& OutReason) const
{
	OutReason = FText::GetEmpty();
	if (!IsInGameThread())
	{
		return RejectInventory(INVTEXT("发放卡牌必须在游戏线程执行。"), OutReason);
	}
	for (const FCastleBuildingDescriptor& Descriptor : Descriptors)
	{
		FCastleInventorySlotRef Slot;
		if (!TryAddStack(Candidate, {Descriptor, 1}, Slot, OutReason)) { return false; }
	}
	return true;
}

bool UCastleBackpackComponent::TryAddCards(const TConstArrayView<FCastleBuildingDescriptor> Descriptors, FText& OutReason)
{
	FCastleInventoryState Candidate = Inventory;
	if (!TryAddBatch(Candidate, Descriptors, OutReason)) { return false; }
	if (!Descriptors.IsEmpty())
	{
		Inventory = MoveTemp(Candidate);
		OnBackpackChanged.Broadcast();
	}
	return true;
}

bool UCastleBackpackComponent::TryAddCard(const FCastleBuildingDescriptor& Descriptor, const int32 Count, FText& OutReason)
{
	OutReason = FText::GetEmpty();
	if (!IsInGameThread()) { return RejectInventory(INVTEXT("发放卡牌必须在游戏线程执行。"), OutReason, Descriptor.Definition.Get()); }
	FCastleInventoryState Candidate = Inventory;
	FCastleInventorySlotRef Destination;
	if (!TryAddStack(Candidate, {Descriptor, Count}, Destination, OutReason)) { return false; }
	Inventory = MoveTemp(Candidate);
	NotifyBackpackChanged();
	return true;
}

bool UCastleBackpackComponent::TrySetSlot(const FCastleInventorySlotRef& Ref, const FCastleInventorySlot& NewSlot, FText& OutReason)
{
	const TPair<FCastleInventorySlotRef, FCastleInventorySlot> Edit(Ref, NewSlot);
	return TryApplySlotEdits(MakeArrayView(&Edit, 1), OutReason);
}

bool UCastleBackpackComponent::TryApplySlotEdits(
	const TConstArrayView<TPair<FCastleInventorySlotRef, FCastleInventorySlot>> Edits, FText& OutReason)
{
	OutReason = FText::GetEmpty();
	if (!IsInGameThread()) { return RejectInventory(INVTEXT("编辑背包必须在游戏线程执行。"), OutReason); }
	if (Edits.IsEmpty()) { return true; }
	FCastleInventoryState Candidate = Inventory;
	for (const auto& Edit : Edits)
	{
		FCastleInventorySlot* Slot = Candidate.Find(Edit.Key);
		if (!Slot || Edit.Value.Count < 0 || (Edit.Value.IsEmpty() && Edit.Value.Descriptor.Definition))
		{
			return RejectInventory(INVTEXT("编辑的背包槽位无效或栈数量与牌面不符。"), OutReason, Edit.Value.Descriptor.Definition.Get());
		}
		if (!Edit.Value.IsEmpty() && !ValidateDescriptorForStorage(Edit.Value.Descriptor, OutReason)) { return false; }
		*Slot = Edit.Value;
	}
	if (!TryNormalizeStorage(Candidate, OutReason)) { return false; }
	Inventory = MoveTemp(Candidate);
	NotifyBackpackChanged();
	return true;
}

void UCastleBackpackComponent::EnsureStorageRows(const int32 MinRows)
{
	const int64 Slots = static_cast<int64>(MinRows) * StorageColumns;
	FText Reason;
	if (!IsInGameThread() || MinRows < 0 || Slots > MAX_int32 - HotbarSize)
	{
		RejectInventory(INVTEXT("预留存储区行数无效，或调用不在游戏线程。"), Reason);
		return;
	}
	Inventory.Storage.Reserve(static_cast<int32>(Slots));
}

void UCastleBackpackComponent::NormalizeStorageRows()
{
	FText Reason;
	if (!IsInGameThread())
	{
		RejectInventory(INVTEXT("整理存储区行数必须在游戏线程执行。"), Reason);
		return;
	}
	const int32 Before = Inventory.Storage.Num();
	if (TryNormalizeStorage(Inventory, Reason) && Inventory.Storage.Num() != Before) { NotifyBackpackChanged(); }
}

bool UCastleBackpackComponent::TryAddItem(const FCastleBuildingDescriptor& Descriptor, FCastleInventorySlotRef& OutSlot,
	FText& OutReason, const bool bNotify)
{
	OutSlot = {};
	OutReason = FText::GetEmpty();
	if (!IsInGameThread())
	{
		return RejectInventory(INVTEXT("发放卡牌必须在游戏线程执行。"), OutReason, Descriptor.Definition.Get());
	}
	FCastleInventoryState Candidate = Inventory;
	FCastleInventorySlotRef CandidateSlot;
	if (!TryAddStack(Candidate, {Descriptor, 1}, CandidateSlot, OutReason)) { return false; }
	Inventory = MoveTemp(Candidate);
	OutSlot = CandidateSlot;
	if (bNotify) { OnBackpackChanged.Broadcast(); }
	return true;
}

bool UCastleBackpackComponent::TryAddItem(const FCastleBuildingDescriptor& Descriptor, int32& OutIndex, FText& OutReason)
{
	OutIndex = INDEX_NONE;
	FCastleInventorySlotRef Slot;
	if (!TryAddItem(Descriptor, Slot, OutReason)) { return false; }
	OutIndex = Slot.bStorage ? HotbarSize + Slot.Index : Slot.Index;
	return true;
}

bool UCastleBackpackComponent::TryAddBuilding(UCastleBuildingDefinition* Definition, const int32 Level,
	const ECastleTileColor Color, const ECastleItemRarity Rarity, int32& OutIndex, FText& OutReason)
{
	OutIndex = INDEX_NONE;
	if (!IsValid(Definition) || Level != 1)
	{
		return RejectInventory(INVTEXT("发放建筑卡需要有效定义，建筑栏仅允许一级单格建筑卡。"), OutReason, Definition);
	}
	FCastleBuildingDescriptor Descriptor;
	return Definition->CreateDescriptor(Level, Color, Rarity, Descriptor, OutReason)
		&& TryAddItem(Descriptor, OutIndex, OutReason);
}

bool UCastleBackpackComponent::TryTakeOneFromHotbarSilent(const int32 Index, FCastleBuildingDescriptor& OutDescriptor, FText& OutReason)
{
	OutDescriptor = {};
	OutReason = FText::GetEmpty();
	if (!IsInGameThread()) { return RejectInventory(INVTEXT("取牌必须在游戏线程执行。"), OutReason); }
	FCastleInventorySlot* Slot = Inventory.Find({false, Index});
	if (!Slot) { return RejectInventory(INVTEXT("快捷栏索引无效。"), OutReason); }
	if (Slot->IsEmpty())
	{
		OutReason = INVTEXT("当前快捷栏槽位为空");
		UE_LOG(LogMoving_Castle, Display, TEXT("背包 %s 快捷栏第 %d 格为空。"), *GetPathName(), Index + 1);
		return false;
	}
	OutDescriptor = Slot->Descriptor;
	if (--Slot->Count == 0) { *Slot = {}; }
	return true;
}

bool UCastleBackpackComponent::TryRestoreOneToHotbarSilent(const int32 Index, const FCastleBuildingDescriptor& Descriptor, FText& OutReason)
{
	OutReason = FText::GetEmpty();
	if (!IsInGameThread()) { return RejectInventory(INVTEXT("恢复卡牌必须在游戏线程执行。"), OutReason, Descriptor.Definition.Get()); }
	FCastleInventorySlot* Slot = Inventory.Find({false, Index});
	if (!Slot || (!Slot->IsEmpty() && !CastleRoomCards::HaveSameIdentity(Slot->Descriptor, Descriptor)))
	{
		return RejectInventory(INVTEXT("原快捷栏槽位无效或已变更。"), OutReason, Descriptor.Definition.Get());
	}
	return ValidateDescriptorForStorage(Descriptor, OutReason) && TryMergeStack(*Slot, {Descriptor, 1}, OutReason);
}

bool UCastleBackpackComponent::TryConsumeOneFromHotbar(const int32 Index, FCastleBuildingDescriptor& OutDescriptor, FText& OutReason)
{
	if (!TryTakeOneFromHotbarSilent(Index, OutDescriptor, OutReason)) { return false; }
	OnBackpackChanged.Broadcast();
	return true;
}

bool UCastleBackpackComponent::TryPrepareSelfOrbitingRound(
	const TConstArrayView<TObjectPtr<UCastleBuildingDefinition>> DefinitionPool, FRandomStream& Random,
	FPreparedSelfOrbitingRound& OutRound, FText& OutReason) const
{
	OutRound = {};
	OutReason = FText::GetEmpty();
	if (!IsInGameThread()) { return RejectInventory(INVTEXT("结算自环绕炮塔必须在游戏线程执行。"), OutReason); }

	FCastleInventoryState Candidate = Inventory;
	int64 Rewards = 0;
	for (auto* Slots : {&Candidate.Hotbar, &Candidate.Storage})
	{
		for (FCastleInventorySlot& Slot : *Slots)
		{
			if (Slot.IsEmpty() || Slot.Descriptor.RoomTrait != ECastleRoomTrait::SelfOrbiting) { continue; }
			if (!ValidateDescriptorForStorage(Slot.Descriptor, OutReason)) { return false; }
			Rewards += Slot.Count;
			// 只更新本轮开始时已有的卡，发放的牌在后续循环中统一入包。
			if (--Slot.Descriptor.TraitRemainingRounds == 0) { Slot.Descriptor.RoomTrait = ECastleRoomTrait::None; }
		}
	}
	if (Rewards == 0) { return true; }

	CastleRoomCards::FDefinitionPool Pool;
	TArray<TObjectPtr<UCastleBuildingDefinition>> Functions;
	if (!Pool.TryInitialize(DefinitionPool, OutReason) || !Pool.TryCollect(false, Functions, OutReason)) { return false; }

	FRandomStream CandidateRandom = Random;
	const auto Colors = CastleTileColors::GetPlayable();
	for (int64 Index = 0; Index < Rewards; ++Index)
	{
		const UCastleBuildingDefinition* Function = Functions[CandidateRandom.RandRange(0, Functions.Num() - 1)];
		const ECastleTileColor Color = Colors[CandidateRandom.RandRange(0, Colors.Num() - 1)];
		FCastleBuildingDescriptor Reward;
		FCastleInventorySlotRef Slot;
		if (!Function->CreateDescriptor(1, Color, ECastleItemRarity::Legendary, Reward, OutReason)
			|| !TryAddStack(Candidate, {Reward, 1}, Slot, OutReason)) { return false; }
	}
	OutRound.After = MoveTemp(Candidate);
	OutRound.GrantedCount = Rewards;
	Random = CandidateRandom;
	return true;
}
