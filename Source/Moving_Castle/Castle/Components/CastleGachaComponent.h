// Copyright Epic Games, Inc. All Rights Reserved.

#pragma once

#include "Components/ActorComponent.h"
#include "Data/CastleAffixTypes.h"
#include "CastleGameplayTypes.h"
#include "CastleGachaComponent.generated.h"

class ACastleBoard;
class UCastleBackpackComponent;
class UCastleEconomyComponent;
class UCastleBadgeRuntimeSubsystem;
class UCastleBadgeSubsystem;

UENUM()
enum class ECastleGachaDrawSource : uint8
{
	Primary,
	Guarantee,
	Rebate,
	SameSlotBadge
};

/** 一张到账房间卡与其来源，保底替换仍计入十连的十张展示牌。 */
USTRUCT()
struct MOVING_CASTLE_API FCastleGachaDrawEntry
{
	GENERATED_BODY()

	UPROPERTY()
	FCastleBuildingDescriptor Descriptor;

	UPROPERTY()
	ECastleGachaDrawSource Source = ECastleGachaDrawSource::Primary;
};

DECLARE_DYNAMIC_MULTICAST_DELEGATE(FCastleGachaChanged);

/** 抽卡单局组件。所有随机、扣费、徽章进度和卡牌入包在一个交易中生效。 */
UCLASS(ClassGroup = (Castle))
class MOVING_CASTLE_API UCastleGachaComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	UCastleGachaComponent();

	UPROPERTY(EditAnywhere, Category = "房间抽卡")
	int32 SingleDrawBaseCost = 10;

	UPROPERTY(EditAnywhere, Category = "房间抽卡")
	int32 TenDrawBaseCost = 100;

	UPROPERTY(EditAnywhere, Category = "房间抽卡")
	int32 RandomSeed = 20261108;

	UPROPERTY(EditAnywhere, Category = "房间抽卡")
	TMap<ECastleBuildingType, int32> FunctionWeights;

	UPROPERTY(BlueprintAssignable, Category = "房间抽卡")
	FCastleGachaChanged OnGachaChanged;

	bool InitializeGacha(UCastleEconomyComponent* InEconomy, ACastleBoard* InBoard, FText& OutReason);
	bool TryOpenGacha(FText& OutReason);
	void CloseGacha();
	bool IsGachaOpen() const { return bOpen; }
	bool IsInitialized() const { return Board != nullptr; }

	/** 稀有度配置已校验后可在升级提交段写入，与 UI 开关独立。 */
	bool TrySetRarityWeights(const FCastleShopRarityWeights& Weights, FText& OutReason);
	const FCastleShopRarityWeights& GetRarityWeights() const { return RarityWeights; }

	bool GrantBonusFreeSingleDraws(int32 Count, FText& OutReason);
	int32 GetBonusFreeSingleDraws() const { return BonusFreeSingleDraws; }
	int32 GetBadgeFreeSingleDraws() const;
	int64 GetTotalFreeSingleDraws() const { return static_cast<int64>(GetBonusFreeSingleDraws()) + GetBadgeFreeSingleDraws(); }
	int32 GetSingleDrawCost() const;
	int32 GetTenDrawCost() const;

	bool TryDrawSingle(TArray<FCastleGachaDrawEntry>& OutResults, FText& OutReason);
	bool TryDrawTen(TArray<FCastleGachaDrawEntry>& OutResults, FText& OutReason);
	const TArray<FCastleGachaDrawEntry>& GetLastDrawResults() const { return LastDrawResults; }

private:
	struct FWeightedDefinition
	{
		UCastleBuildingDefinition* Definition = nullptr;
		int32 Weight = 0;
	};
	bool TryPreparePool(const ACastleBoard& InBoard, TArray<FWeightedDefinition>& OutPool, FText& OutReason) const;
	bool TryDraw(int32 Count, TArray<FCastleGachaDrawEntry>& OutResults, FText& OutReason);
	bool TryGenerate(TConstArrayView<FWeightedDefinition> Pool, FRandomStream& CandidateStream,
		ECastleGachaDrawSource Source, const FCastleBuildingDescriptor* Matching,
		TArray<FCastleGachaDrawEntry>& Results, FText& OutReason) const;
	bool Reject(const FText& Reason, FText& OutReason) const;

	UPROPERTY(Transient)
	TObjectPtr<UCastleEconomyComponent> Economy;

	UPROPERTY(Transient)
	TObjectPtr<ACastleBoard> Board;

	UPROPERTY(Transient)
	TObjectPtr<UCastleBackpackComponent> Backpack;

	UPROPERTY(Transient)
	TObjectPtr<UCastleBadgeRuntimeSubsystem> BadgeRuntime;

	UPROPERTY(Transient)
	TObjectPtr<UCastleBadgeSubsystem> Badges;

	UPROPERTY(Transient)
	TArray<FCastleGachaDrawEntry> LastDrawResults;

	FCastleShopRarityWeights RarityWeights;
	FRandomStream RandomStream;
	int32 BonusFreeSingleDraws = 0;
	bool bOpen = false;
	bool bDrawing = false;
};
