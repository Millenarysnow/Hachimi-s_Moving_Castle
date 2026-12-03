// Copyright Epic Games, Inc. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "CastleBackpackComponent.h"
#include "CastleInventorySession.generated.h"

/** 背包打开期间的交互会话。负责光标持牌与事务，输入来源和呈现由界面负责。 */
UCLASS()
class MOVING_CASTLE_API UCastleInventorySession : public UObject
{
	GENERATED_BODY()

public:
	bool Open(UCastleBackpackComponent* InBackpack, FText& OutReason);
	bool CloseAndReturnCursor(FText& OutReason);

	const FCastleInventorySlot& GetCursorStack() const { return Cursor; }
	bool IsCursorEmpty() const { return Cursor.IsEmpty(); }
	const FCastleInventoryState* GetInventory() const;
	bool HasDrag() const { return !DragSlots.IsEmpty(); }

	/** 单击左右键、双击收集、跨区快移以及数字键交换均独立于输入事件。 */
	bool HandleLeftClick(FCastleInventorySlotRef Ref, FText& OutReason) { return Click(Ref, false, OutReason); }
	bool HandleRightClick(FCastleInventorySlotRef Ref, FText& OutReason) { return Click(Ref, true, OutReason); }
	bool HandleDoubleClick(FCastleInventorySlotRef Ref, bool bShiftDown, FText& OutReason,
		const FCastleBuildingDescriptor* FirstClickIdentity = nullptr)
	{
		return bShiftDown ? QuickMove(Ref, true, OutReason, FirstClickIdentity) : Collect(Ref, OutReason);
	}
	bool HandleShiftLeftClick(FCastleInventorySlotRef Ref, FText& OutReason) { return QuickMove(Ref, false, OutReason); }
	bool Collect(FCastleInventorySlotRef Ref, FText& OutReason);
	bool QuickMove(FCastleInventorySlotRef Ref, bool bAllMatching, FText& OutReason,
		const FCastleBuildingDescriptor* FirstClickIdentity = nullptr);
	bool HandleHotbarSwapKey(FCastleInventorySlotRef Ref, int32 HotbarIndex, FText& OutReason);

	/** 拖拽按进入顺序记录唯一的合法槽位，预览与提交共用相同分配算法。 */
	bool BeginDragDistribute(bool bRight, FCastleInventorySlotRef Ref, FText& OutReason);
	void AddDragDistributeSlot(FCastleInventorySlotRef Ref);
	bool PreviewDrag(FCastleInventoryState& OutInventory, FCastleInventorySlot& OutCursor, FText& OutReason) const;
	bool CommitDragDistribute(FText& OutReason);
	void CancelDragDistribute();

private:
	bool Click(FCastleInventorySlotRef Ref, bool bRight, FText& OutReason);
	bool CheckReady(FText& OutReason) const;
	bool FindSlot(const FCastleInventoryState& State, FCastleInventorySlotRef Ref, FText& OutReason) const;
	bool Publish(FCastleInventoryState&& Candidate, const FCastleInventorySlot& NewCursor,
		FCastleInventorySlotRef NewOrigin, FText& OutReason);

	UPROPERTY(Transient)
	TObjectPtr<UCastleBackpackComponent> Backpack;

	UPROPERTY(Transient)
	FCastleInventorySlot Cursor;

	FCastleInventorySlotRef Origin;
	TArray<FCastleInventorySlotRef> DragSlots;
	bool bRightDrag = false;
	bool bPublishing = false;
};
