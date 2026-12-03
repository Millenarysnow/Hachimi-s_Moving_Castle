// Copyright Epic Games, Inc. All Rights Reserved.

#pragma once

#include "CastleBackpackComponent.h"

/** 测试可直接准备极大栈，避免为了验证 int32 上限创建数十亿份建筑描述。 */
struct FCastleInventoryTestAccess
{
	static void SetCount(UCastleBackpackComponent& Backpack, FCastleInventorySlotRef Slot, int32 Count)
	{
		check(Count > 0);
		FCastleInventorySlot* Stack = Backpack.Inventory.Find(Slot);
		check(Stack && !Stack->IsEmpty());
		Stack->Count = Count;
	}

	/** 只用于有限尺寸的测试夹具，将槽位序列展开为原有按张比较的样本。 */
	static TArray<FCastleBuildingDescriptor> Expand(TConstArrayView<FCastleInventorySlot> Slots)
	{
		TArray<FCastleBuildingDescriptor> Cards;
		for (const FCastleInventorySlot& Slot : Slots)
		{
			check(Slot.Count <= 1024);
			for (int32 Index = 0; Index < Slot.Count; ++Index) { Cards.Add(Slot.Descriptor); }
		}
		return Cards;
	}
};
