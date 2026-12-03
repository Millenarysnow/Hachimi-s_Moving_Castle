// Copyright Epic Games, Inc. All Rights Reserved.

#include "Items/CastleInventorySession.h"

#include "Items/CastleItemTypes.h"
#include "Moving_Castle.h"

namespace
{
	bool Matches(const FCastleInventorySlot& Slot, const FCastleBuildingDescriptor& Card)
	{
		return !Slot.IsEmpty() && CastleRoomCards::HaveSameIdentity(Slot.Descriptor, Card);
	}

	void RemoveCount(FCastleInventorySlot& Slot, const int32 Count)
	{
		Slot.Count -= Count;
		if (Slot.Count == 0) { Slot = {}; }
	}
}

bool UCastleInventorySession::Open(UCastleBackpackComponent* InBackpack, FText& OutReason)
{
	OutReason = FText::GetEmpty();
	if (!IsInGameThread() || !IsValid(InBackpack) || Backpack || bPublishing)
	{
		OutReason = INVTEXT("背包交互需要有效库存和未打开的会话，且必须在游戏线程执行。");
		UE_LOG(LogMoving_Castle, Error, TEXT("会话 %s 无法打开背包 %s：%s"),
			*GetPathName(), *GetPathNameSafe(InBackpack), *OutReason.ToString());
		return false;
	}
	Backpack = InBackpack;
	return true;
}

bool UCastleInventorySession::CheckReady(FText& OutReason) const
{
	OutReason = FText::GetEmpty();
	if (IsInGameThread() && IsValid(Backpack) && !bPublishing) { return true; }
	OutReason = INVTEXT("背包会话未打开、不在游戏线程或正在提交变动。");
	UE_LOG(LogMoving_Castle, Error, TEXT("会话 %s 的背包 %s 操作失败：%s"),
		*GetPathName(), *GetPathNameSafe(Backpack), *OutReason.ToString());
	return false;
}

const FCastleInventoryState* UCastleInventorySession::GetInventory() const
{
	return IsValid(Backpack) ? &Backpack->GetInventory() : nullptr;
}

bool UCastleInventorySession::FindSlot(const FCastleInventoryState& State, const FCastleInventorySlotRef Ref,
	FText& OutReason) const
{
	if (State.Find(Ref)) { return true; }
	return Backpack->RejectInventory(FText::Format(INVTEXT("目标槽位 {0} 已失效。"), Ref.Index + 1), OutReason);
}

bool UCastleInventorySession::Publish(FCastleInventoryState&& Candidate, const FCastleInventorySlot& NewCursor,
	const FCastleInventorySlotRef NewOrigin, FText& OutReason)
{
	if (!Backpack->TryNormalizeStorage(Candidate, OutReason)) { return false; }
	TGuardValue<bool> Publishing(bPublishing, true);
	Backpack->Inventory = MoveTemp(Candidate);
	Cursor = NewCursor;
	Origin = NewCursor.IsEmpty() ? FCastleInventorySlotRef{} : NewOrigin;
	Backpack->OnBackpackChanged.Broadcast();
	return true;
}

bool UCastleInventorySession::CloseAndReturnCursor(FText& OutReason)
{
	if (!CheckReady(OutReason)) { return false; }
	CancelDragDistribute();
	if (!Cursor.IsEmpty())
	{
		FCastleInventoryState Candidate = Backpack->Inventory;
		FCastleInventorySlot* Source = Candidate.Find(Origin);
		const bool bReturnToSource = Source && (Source->IsEmpty() || Matches(*Source, Cursor.Descriptor));
		const int32 ReturnedCount = Cursor.Count;
		FCastleInventorySlotRef Destination;
		if (!(bReturnToSource ? Backpack->TryMergeStack(*Source, Cursor, OutReason)
			: Backpack->TryAddStack(Candidate, Cursor, Destination, OutReason))
			|| !Publish(MoveTemp(Candidate), {}, {}, OutReason))
		{
			return false;
		}
		UE_LOG(LogMoving_Castle, Display, TEXT("关闭背包 %s 时归还了光标上的 %d 张牌。"),
			*Backpack->GetPathName(), ReturnedCount);
	}
	Backpack = nullptr;
	return true;
}

bool UCastleInventorySession::Click(const FCastleInventorySlotRef Ref, const bool bRight, FText& OutReason)
{
	if (!CheckReady(OutReason) || !FindSlot(Backpack->Inventory, Ref, OutReason)) { return false; }
	FCastleInventoryState Candidate = Backpack->Inventory;
	FCastleInventorySlot& Slot = *Candidate.Find(Ref);
	FCastleInventorySlot NewCursor = Cursor;
	FCastleInventorySlotRef NewOrigin = Origin;

	if (Cursor.IsEmpty())
	{
		if (Slot.IsEmpty()) { return true; }
		NewCursor = Slot;
		// 避免 MAX_int32 + 1；奇数张的余量由光标拿走。
		if (bRight) { NewCursor.Count = Slot.Count / 2 + Slot.Count % 2; }
		RemoveCount(Slot, NewCursor.Count);
		NewOrigin = Ref;
	}
	else if (Slot.IsEmpty() || Matches(Slot, Cursor.Descriptor))
	{
		FCastleInventorySlot Transfer = Cursor;
		if (bRight) { Transfer.Count = 1; }
		if (!Backpack->TryMergeStack(Slot, Transfer, OutReason)) { return false; }
		RemoveCount(NewCursor, Transfer.Count);
	}
	else
	{
		Swap(Slot, NewCursor);
		NewOrigin = Ref;
	}
	return Publish(MoveTemp(Candidate), NewCursor, NewOrigin, OutReason);
}

bool UCastleInventorySession::Collect(const FCastleInventorySlotRef Ref, FText& OutReason)
{
	if (!CheckReady(OutReason) || !FindSlot(Backpack->Inventory, Ref, OutReason)) { return false; }
	FCastleInventoryState Candidate = Backpack->Inventory;
	FCastleInventorySlot NewCursor = Cursor;
	FCastleInventorySlotRef NewOrigin = Origin;
	if (NewCursor.IsEmpty())
	{
		NewCursor = *Candidate.Find(Ref);
		if (NewCursor.IsEmpty()) { return true; }
		*Candidate.Find(Ref) = {};
		NewOrigin = Ref;
	}
	for (auto* Slots : {&Candidate.Hotbar, &Candidate.Storage})
	{
		for (FCastleInventorySlot& Slot : *Slots)
		{
			if (!Matches(Slot, NewCursor.Descriptor)) { continue; }
			if (!Backpack->TryMergeStack(NewCursor, Slot, OutReason)) { return false; }
			Slot = {};
		}
	}
	return Publish(MoveTemp(Candidate), NewCursor, NewOrigin, OutReason);
}

bool UCastleInventorySession::QuickMove(const FCastleInventorySlotRef Ref, const bool bAllMatching, FText& OutReason,
	const FCastleBuildingDescriptor* FirstClickIdentity)
{
	if (!CheckReady(OutReason)) { return false; }
	FCastleInventoryState Candidate = Backpack->Inventory;
	FCastleInventorySlot* Clicked = Candidate.Find(Ref);
	// 双击的第一下可能已经移空最后一行，整个来源区仍按首击牌面的身份查找。
	if (!Clicked && (!bAllMatching || !FirstClickIdentity)) { return FindSlot(Candidate, Ref, OutReason); }
	const FCastleBuildingDescriptor* Identity = bAllMatching && FirstClickIdentity ? FirstClickIdentity
		: Clicked && !Clicked->IsEmpty() ? &Clicked->Descriptor : nullptr;
	if (!Identity) { return true; }
	const FCastleBuildingDescriptor Card = *Identity;
	TArray<FCastleInventorySlot>& Source = Ref.bStorage ? Candidate.Storage : Candidate.Hotbar;
	TArray<FCastleInventorySlot>& Destination = Ref.bStorage ? Candidate.Hotbar : Candidate.Storage;
	const auto IsMatch = [&Card](const FCastleInventorySlot& Slot) { return Matches(Slot, Card); };
	int32 TargetIndex = Destination.IndexOfByPredicate(IsMatch);
	if (TargetIndex == INDEX_NONE)
	{
		TargetIndex = Destination.IndexOfByPredicate([](const FCastleInventorySlot& Slot) { return Slot.IsEmpty(); });
	}
	if (TargetIndex == INDEX_NONE)
	{
		OutReason = INVTEXT("快捷栏已满");
		UE_LOG(LogMoving_Castle, Display, TEXT("背包 %s 快捷栏已满，原槽未变化。"), *Backpack->GetPathName());
		return false;
	}
	FCastleInventorySlot& Target = Destination[TargetIndex];
	bool bMoved = false;
	for (int32 Index = 0; Index < Source.Num(); ++Index)
	{
		FCastleInventorySlot& Slot = Source[Index];
		if ((!bAllMatching && Ref.Index != Index) || !IsMatch(Slot)) { continue; }
		if (!Backpack->TryMergeStack(Target, Slot, OutReason)) { return false; }
		Slot = {};
		bMoved = true;
	}
	return !bMoved || Publish(MoveTemp(Candidate), Cursor, Origin, OutReason);
}

bool UCastleInventorySession::HandleHotbarSwapKey(const FCastleInventorySlotRef Ref, const int32 HotbarIndex, FText& OutReason)
{
	const FCastleInventorySlotRef Target{false, HotbarIndex};
	if (!CheckReady(OutReason) || !FindSlot(Backpack->Inventory, Ref, OutReason)
		|| !FindSlot(Backpack->Inventory, Target, OutReason)) { return false; }
	if (!Cursor.IsEmpty() || Ref == Target) { return true; }
	FCastleInventoryState Candidate = Backpack->Inventory;
	Swap(*Candidate.Find(Ref), *Candidate.Find(Target));
	return Publish(MoveTemp(Candidate), {}, {}, OutReason);
}

bool UCastleInventorySession::BeginDragDistribute(const bool bRight, const FCastleInventorySlotRef Ref, FText& OutReason)
{
	if (!CheckReady(OutReason) || !FindSlot(Backpack->Inventory, Ref, OutReason)) { return false; }
	DragSlots.Reset();
	// 首槽也记录异款，以便只在实际划过两个兼容槽后采用分配规则。
	DragSlots.Add(Ref);
	bRightDrag = bRight;
	return true;
}

void UCastleInventorySession::AddDragDistributeSlot(const FCastleInventorySlotRef Ref)
{
	FText Reason;
	if (!HasDrag() || Cursor.IsEmpty() || !CheckReady(Reason)) { return; }
	const FCastleInventorySlot* Slot = Backpack->Inventory.Find(Ref);
	if (Slot && (Slot->IsEmpty() || Matches(*Slot, Cursor.Descriptor)))
	{
		DragSlots.AddUnique(Ref);
	}
}

bool UCastleInventorySession::PreviewDrag(FCastleInventoryState& OutInventory, FCastleInventorySlot& OutCursor,
	FText& OutReason) const
{
	if (!CheckReady(OutReason)) { return false; }
	OutInventory = Backpack->Inventory;
	OutCursor = Cursor;
	if (Cursor.IsEmpty()) { return true; }
	TArray<FCastleInventorySlotRef> Targets;
	for (const FCastleInventorySlotRef Ref : DragSlots)
	{
		if (!FindSlot(OutInventory, Ref, OutReason)) { return false; }
		const FCastleInventorySlot& Slot = *OutInventory.Find(Ref);
		if (Slot.IsEmpty() || Matches(Slot, Cursor.Descriptor)) { Targets.Add(Ref); }
	}
	if (Targets.Num() < 2) { return true; }

	// 有余数时保留在光标。少于槽数时按划过顺序一格一张。
	const int32 Share = bRightDrag ? 1 : FMath::Max(1, Cursor.Count / Targets.Num());
	for (int32 Index = 0; Index < Targets.Num() && OutCursor.Count >= Share; ++Index)
	{
		FCastleInventorySlot& Target = *OutInventory.Find(Targets[Index]);
		if (!Backpack->TryMergeStack(Target, {Cursor.Descriptor, Share}, OutReason)) { return false; }
		RemoveCount(OutCursor, Share);
	}
	return true;
}

bool UCastleInventorySession::CommitDragDistribute(FText& OutReason)
{
	if (!CheckReady(OutReason)) { return false; }
	if (!HasDrag()) { return true; }
	const FCastleInventorySlotRef Start = DragSlots[0];
	const bool bRight = bRightDrag;
	FCastleInventoryState Candidate;
	FCastleInventorySlot NewCursor;
	const bool bPrepared = PreviewDrag(Candidate, NewCursor, OutReason);
	CancelDragDistribute();
	if (!bPrepared) { return false; }
	if (NewCursor.Count == Cursor.Count) { return Click(Start, bRight, OutReason); }
	return Publish(MoveTemp(Candidate), NewCursor, Origin, OutReason);
}

void UCastleInventorySession::CancelDragDistribute()
{
	DragSlots.Reset();
}
