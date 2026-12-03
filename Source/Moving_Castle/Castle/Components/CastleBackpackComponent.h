// Copyright Epic Games, Inc. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "CastleGameplayTypes.h"
#include "CastleBackpackComponent.generated.h"

DECLARE_DYNAMIC_MULTICAST_DELEGATE(FCastleBackpackChanged);

/** 槽位地址由存储区标识和该区内的零起始索引组成，两个区的索引分别保持稳定。 */
USTRUCT(BlueprintType)
struct MOVING_CASTLE_API FCastleInventorySlotRef
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "背包")
	bool bStorage = false;

	UPROPERTY(BlueprintReadOnly, Category = "背包")
	int32 Index = INDEX_NONE;

	bool operator==(const FCastleInventorySlotRef&) const = default;
};

/** 同一槽位的全部卡共用一张完整牌面，数量为零时槽位为空。 */
USTRUCT(BlueprintType)
struct MOVING_CASTLE_API FCastleInventorySlot
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "背包")
	FCastleBuildingDescriptor Descriptor;

	UPROPERTY(BlueprintReadOnly, Category = "背包")
	int32 Count = 0;

	bool IsEmpty() const { return Count == 0; }
};

/** 背包的可提交快照，事务在副本中验证完整结果后一次替换两区状态。 */
USTRUCT()
struct MOVING_CASTLE_API FCastleInventoryState
{
	GENERATED_BODY()

	UPROPERTY()
	TArray<FCastleInventorySlot> Hotbar;

	UPROPERTY()
	TArray<FCastleInventorySlot> Storage;

	const FCastleInventorySlot* Find(FCastleInventorySlotRef Slot) const;
	FCastleInventorySlot* Find(FCastleInventorySlotRef Slot);
};

/** 单局一级房间卡库存，快捷栏索引始终对应玩家键位，存储区以十列为单位增长。 */
UCLASS(ClassGroup = (Castle), meta = (BlueprintSpawnableComponent))
class MOVING_CASTLE_API UCastleBackpackComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	static constexpr int32 HotbarSize = 10;
	static constexpr int32 StorageColumns = 10;
	static constexpr int32 MinStorageRows = 4;

	UCastleBackpackComponent();

	UPROPERTY(BlueprintAssignable, Category = "移动城堡|背包")
	FCastleBackpackChanged OnBackpackChanged;

	const FCastleInventoryState& GetInventory() const { return Inventory; }
	int32 GetStorageRowCount() const { return Inventory.Storage.Num() / StorageColumns; }

	/** 总卡数可能大于单槽上限，因此跨槽总计使用 int64。 */
	UFUNCTION(BlueprintPure, Category = "移动城堡|背包")
	int64 GetItemCount() const;

	/** 区内视图保留空槽，查询同款张数时横跨两个区域。 */
	const TArray<FCastleInventorySlot>& GetHotbarSlots() const { return Inventory.Hotbar; }
	const TArray<FCastleInventorySlot>& GetStorageSlots() const { return Inventory.Storage; }
	bool TryGetSlot(const FCastleInventorySlotRef& Ref, FCastleInventorySlot& OutSlot) const;
	bool TryGetHotbarSlot(int32 HotbarIndex, FCastleInventorySlot& OutSlot) const;
	bool TryGetFirstHotbarCard(int32& OutHotbarIndex, FCastleBuildingDescriptor& OutDescriptor) const;
	int64 GetTotalCardCount() const { return GetItemCount(); }
	int32 CountOccupiedSlots() const;
	int64 GetStorageItemCount() const;
	int64 CountMatchingCards(const FCastleBuildingDescriptor& Descriptor) const;
	int32 FindFirstHotbarSlot() const;

	/** 放置入口只读取快捷栏，空槽也保留自己的地址。 */
	UFUNCTION(BlueprintPure, Category = "移动城堡|背包")
	bool TryGetItemAt(int32 Index, FCastleBuildingDescriptor& OutDescriptor) const;

	/** 允许一次发放一个完整卡栈，所有写入统一维护尾部空行。 */
	bool TryAddCard(const FCastleBuildingDescriptor& Descriptor, int32 Count, FText& OutReason);
	bool TrySetSlot(const FCastleInventorySlotRef& Ref, const FCastleInventorySlot& NewSlot, FText& OutReason);
	bool TryApplySlotEdits(TConstArrayView<TPair<FCastleInventorySlotRef, FCastleInventorySlot>> Edits, FText& OutReason);
	/** 预留行的内存供后续发牌使用，可见槽数仍由最高非空行确定。 */
	void EnsureStorageRows(int32 MinRows);
	void NormalizeStorageRows();
	void NotifyBackpackChanged() { OnBackpackChanged.Broadcast(); }

	/** 单张写入可由棋盘在提交后统一广播，返回实际落点供调用者显示。 */
	bool TryAddItem(const FCastleBuildingDescriptor& Descriptor, FCastleInventorySlotRef& OutSlot,
		FText& OutFailureReason, bool bNotify = false);

	/** 调试发牌及旧调用点常用快捷栏索引，存储区索引排在十个快捷栏槽之后。 */
	UFUNCTION(BlueprintCallable, Category = "移动城堡|背包")
	bool TryAddItem(const FCastleBuildingDescriptor& Descriptor, int32& OutIndex, FText& OutFailureReason);

	/** 批量发牌只在所有卡均能存入时写入并广播一次。 */
	bool TryAddCards(TConstArrayView<FCastleBuildingDescriptor> Descriptors, FText& OutFailureReason);

	UFUNCTION(BlueprintCallable, Category = "移动城堡|背包")
	bool TryAddBuilding(UCastleBuildingDefinition* Definition, int32 Level, ECastleTileColor Color,
		ECastleItemRarity Rarity, int32& OutIndex, FText& OutFailureReason);

	/** 暂取或恢复快捷栏的一张卡。放置事务负责在成功后广播。 */
	bool TryTakeOneFromHotbarSilent(int32 Index, FCastleBuildingDescriptor& OutDescriptor, FText& OutFailureReason);
	bool TryRestoreOneToHotbarSilent(int32 Index, const FCastleBuildingDescriptor& Descriptor, FText& OutFailureReason);
	bool TryConsumeOneFromHotbar(int32 Index, FCastleBuildingDescriptor& OutDescriptor, FText& OutFailureReason);

	/** 兼容供快捷栏读取的反射接口。返回固定十槽，空槽返回空描述。 */
	UFUNCTION(BlueprintPure, Category = "移动城堡|背包")
	TArray<FCastleBuildingDescriptor> GetItems() const;

private:
	friend class UCastleItemGrantLibrary;
	friend class UCastleDirectorSubsystem;
	friend class UCastleInventorySession;
	friend class UCastleGachaComponent;
	friend class UCastleShopComponent;
	friend struct FCastleInventoryTestAccess;

	struct FPreparedSelfOrbitingRound
	{
		FCastleInventoryState After;
		int64 GrantedCount = 0;
	};

	/** 所有编排方共用堆叠校验及四级入包优先级。写入的是候选状态。 */
	bool TryAddStack(FCastleInventoryState& Candidate, const FCastleInventorySlot& Stack,
		FCastleInventorySlotRef& OutSlot, FText& OutReason) const;
	bool TryAddBatch(FCastleInventoryState& Candidate, TConstArrayView<FCastleBuildingDescriptor> Descriptors,
		FText& OutReason) const;
	bool TryMergeStack(FCastleInventorySlot& Destination, const FCastleInventorySlot& Stack, FText& OutReason) const;
	bool TryNormalizeStorage(FCastleInventoryState& Candidate, FText& OutReason) const;
	bool RejectInventory(const FText& Reason, FText& OutReason, const UCastleBuildingDefinition* Definition = nullptr) const;
	bool ValidateDescriptorForStorage(const FCastleBuildingDescriptor& Descriptor, FText& OutReason) const;
	bool TryPrepareSelfOrbitingRound(TConstArrayView<TObjectPtr<UCastleBuildingDefinition>> DefinitionPool,
		FRandomStream& Random, FPreparedSelfOrbitingRound& OutRound, FText& OutReason) const;

	UPROPERTY(VisibleInstanceOnly, Category = "背包")
	FCastleInventoryState Inventory;
};
