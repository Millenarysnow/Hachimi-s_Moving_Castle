// Copyright Epic Games, Inc. All Rights Reserved.

#if WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"
#include "NiagaraSystem.h"
#include "CastleTowerDispatchConfigDataAsset.h"
#include "Castle/UI/Director/CastleTowerUpgradeRewardWidget.h"
#include "Castle/UI/Items/CastleWildcardRoomPickerWidget.h"

#include "CastleBackpackComponent.h"
#include "CastleBoard.h"
#include "CastleBuildings.h"
#include "CastleBuildingTestUtilities.h"
#include "Items/CastleItemTypes.h"
#include "CastleEconomyComponent.h"
#include "CastleGachaComponent.h"
#include "CastleMainTowerComponent.h"
#include "Castle/Director/CastleDirectorConfigDataAsset.h"
#include "Castle/SkyIslands/CastleSkyIslandWeightsDataAsset.h"
#include "MassEntityConfigAsset.h"
#include "Engine/StaticMesh.h"
#include "Blueprint/UserWidget.h"
#include "Castle/UI/Director/CastleDirectorWidgets.h"
#include "Castle/Combat/CastleCombatConfigDataAsset.h"
#include "Engine/World.h"
#include "Misc/ScopeExit.h"
#include "Items/Tests/CastleInventoryTestAccess.h"
#include <limits>

/** 验证收入、支出、免费操作、非法负数和溢出都具有明确且无副作用的结果。 */
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCastleEconomyTest, "MovingCastle.Logic.Economy",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCastleEconomyTest::RunTest(const FString& Parameters)
{
	UCastleEconomyComponent* Economy = NewObject<UCastleEconomyComponent>();
	FText Reason;
	TestTrue(TEXT("初始账户可以收到金币"), Economy->TryAddGold(100, Reason));
	TestTrue(TEXT("正常消费成功"), Economy->TrySpendGold(30, Reason));
	TestEqual(TEXT("余额准确"), Economy->GetGold(), 70);
	TestFalse(TEXT("不足余额不能扣款"), Economy->TrySpendGold(71, Reason));
	TestFalse(TEXT("负支出不能变成收入"), Economy->TrySpendGold(-1, Reason));
	TestFalse(TEXT("负收入不能变成支出"), Economy->TryAddGold(-1, Reason));
	TestFalse(TEXT("整数溢出必须拒绝"), Economy->TryAddGold(MAX_int32, Reason));
	TestEqual(TEXT("失败路径均保留原余额"), Economy->GetGold(), 70);
	TestTrue(TEXT("免费操作允许零余额扣款"), Economy->TrySpendGold(70, Reason));
	TestTrue(TEXT("零金额支出成功"), Economy->TrySpendGold(0, Reason));
	TestEqual(TEXT("账户不能透支"), Economy->GetGold(), 0);
	return true;
}

namespace
{
	/** 使用正式七类定义构造独立抽卡夹具，免除对视口和场景输入的依赖。 */
	ACastleBoard* MakeGachaBoard()
	{
		UClass* Class = LoadClass<ACastleBoard>(nullptr, TEXT("/Game/MovingCastle/BP/BP_CastleBoard.BP_CastleBoard_C"));
		if (!Class) { return nullptr; }
		auto* Board = NewObject<ACastleBoard>();
		Board->BuildingDefinitions = Class->GetDefaultObject<ACastleBoard>()->BuildingDefinitions;
		return Board;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCastleGachaTransactionsTest, "MovingCastle.Logic.GachaTransactions",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCastleGachaTransactionsTest::RunTest(const FString& Parameters)
{
	auto* Board = MakeGachaBoard();
	auto* TwinBoard = MakeGachaBoard();
	auto* Economy = NewObject<UCastleEconomyComponent>();
	auto* TwinEconomy = NewObject<UCastleEconomyComponent>();
	auto* Gacha = NewObject<UCastleGachaComponent>();
	auto* Twin = NewObject<UCastleGachaComponent>();
	FText Reason;
	if (!TestNotNull(TEXT("正式抽卡定义池"), Board) || !TestNotNull(TEXT("同种子第二棋盘"), TwinBoard)
		|| !Gacha->InitializeGacha(Economy, Board, Reason) || !Twin->InitializeGacha(TwinEconomy, TwinBoard, Reason)
		|| !Gacha->TryOpenGacha(Reason) || !Twin->TryOpenGacha(Reason))
	{
		AddError(Reason.ToString());
		return false;
	}
	TArray<FCastleGachaDrawEntry> Results, Expected;
	TestFalse(TEXT("零金币拒绝单抽"), Gacha->TryDrawSingle(Results, Reason));
	TestTrue(TEXT("失败后无牌、无结果"), Results.IsEmpty() && Gacha->GetLastDrawResults().IsEmpty()
		&& Board->PrototypeBackpack->GetItemCount() == 0);
	if (!Economy->TryAddGold(110, Reason) || !TwinEconomy->TryAddGold(10, Reason)
		|| !Gacha->TryDrawSingle(Results, Reason) || !Twin->TryDrawSingle(Expected, Reason)
		|| !TestEqual(TEXT("单抽一张"), Results.Num(), 1) || !TestEqual(TEXT("同种子单抽一张"), Expected.Num(), 1))
	{
		AddError(Reason.ToString());
		return false;
	}
	TestEqual(TEXT("单抽扣十金"), Economy->GetGold(), 100);
	TestTrue(TEXT("扣款失败未推进随机流"), CastleRoomCards::HaveSameIdentity(Results[0].Descriptor, Expected[0].Descriptor));
	TestTrue(TEXT("十连到账"), Gacha->TryDrawTen(Results, Reason));
	TestEqual(TEXT("十连扣一百金"), Economy->GetGold(), 0);
	TestEqual(TEXT("背包增加十一张"), Board->PrototypeBackpack->GetItemCount(), int64{11});
	Gacha->CloseGacha();
	TestTrue(TEXT("重开清空上次结果"), Gacha->TryOpenGacha(Reason) && Gacha->GetLastDrawResults().IsEmpty());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCastleGachaGenerationTest, "MovingCastle.Logic.GachaGenerationAndPity",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCastleGachaGenerationTest::RunTest(const FString& Parameters)
{
	auto* Board = MakeGachaBoard();
	auto* Economy = NewObject<UCastleEconomyComponent>();
	auto* Gacha = NewObject<UCastleGachaComponent>();
	FText Reason;
	if (!TestNotNull(TEXT("正式七类定义"), Board) || !Economy->TryAddGold(40100, Reason)
		|| !Gacha->InitializeGacha(Economy, Board, Reason) || !Gacha->TryOpenGacha(Reason))
	{
		AddError(Reason.ToString());
		return false;
	}
	const auto DefaultWeights = Gacha->FunctionWeights;
	TMap<ECastleBuildingType, int32> Observed;
	TArray<FCastleGachaDrawEntry> Results;
	for (int32 Index = 0; Index < 4000; ++Index)
	{
		if (!Gacha->TryDrawSingle(Results, Reason)) { AddError(Reason.ToString()); return false; }
		++Observed.FindOrAdd(Results[0].Descriptor.GetBuildingType());
	}
	for (const auto& Weight : DefaultWeights)
	{
		TestTrue(TEXT("七类实测概率在固定种子容差内"), FMath::Abs(Observed.FindRef(Weight.Key) - Weight.Value * 40) < 120);
	}
	Gacha->FunctionWeights[ECastleBuildingType::NormalRoom] = -1;
	AddExpectedError(TEXT("抽卡权重缺失或为负"), EAutomationExpectedErrorFlags::Contains, 1);
	TestFalse(TEXT("负权重明确拒绝"), Gacha->TryDrawTen(Results, Reason));
	TestEqual(TEXT("权重错误不扣款"), Economy->GetGold(), 100);
	for (auto& Entry : Gacha->FunctionWeights) { Entry.Value = 0; }
	Gacha->FunctionWeights[ECastleBuildingType::NormalRoom] = MAX_int32;
	Gacha->FunctionWeights[ECastleBuildingType::ArcherTower] = 1;
	if (!TestTrue(TEXT("全普通样本触发十连保底"), Gacha->TryDrawTen(Results, Reason))) { return false; }
	TestEqual(TEXT("保底仍共十张"), Results.Num(), 10);
	TestTrue(TEXT("第十张按功能权重重抽为箭塔"), Results.Last().Source == ECastleGachaDrawSource::Guarantee
		&& Results.Last().Descriptor.GetBuildingType() == ECastleBuildingType::ArcherTower);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCastleGachaConstructionTest, "MovingCastle.Logic.GachaToConstruction",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCastleGachaConstructionTest::RunTest(const FString& Parameters)
{
	const auto Settings = UWorld::InitializationValues().AllowAudioPlayback(false).CreatePhysicsScene(true)
		.CreateNavigation(false).CreateAISystem(false);
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false, NAME_None, nullptr, true, ERHIFeatureLevel::Num, &Settings);
	if (!TestNotNull(TEXT("独立建造测试世界"), World)) { return false; }
	ON_SCOPE_EXIT { World->DestroyWorld(false); };
	auto* Board = World->SpawnActor<ACastleBoard>();
	auto* Pool = MakeGachaBoard();
	if (!Board || !Pool) { return false; }
	Board->BuildingDefinitions = Pool->BuildingDefinitions;
	Board->StandaloneRoomLimit = 1;
	Board->GridSize = FIntVector(1, 1, 2);
	auto* Economy = NewObject<UCastleEconomyComponent>();
	auto* Gacha = NewObject<UCastleGachaComponent>();
	FText Reason;
	TArray<FCastleGachaDrawEntry> Results;
	if (!Economy->TryAddGold(20, Reason) || !Gacha->InitializeGacha(Economy, Board, Reason)
		|| !Gacha->TryOpenGacha(Reason) || !Gacha->TryDrawSingle(Results, Reason))
	{
		AddError(Reason.ToString());
		return false;
	}
	FCastleGroundGenerationResult Ground;
	Ground.Cells.AddDefaulted_GetRef().Color = Results[0].Descriptor.Color;
	if (!Board->ApplyGroundGenerationResult(Ground, Reason)
		|| !CastleBuildingTests::CompletePlacement(Board->PlaceBuildingFromBackpack(FIntVector::ZeroValue,
			Board->PrototypeBackpack, 0, false, Reason)))
	{
		AddError(Reason.ToString());
		return false;
	}
	TestEqual(TEXT("实际占格已达上限"), Board->GetOccupiedRoomCellCount(), 1);
	TestTrue(TEXT("占格上限不阻断再次抽卡"), Gacha->TryDrawSingle(Results, Reason));
	TestEqual(TEXT("二次抽卡已到账"), Board->PrototypeBackpack->GetItemCount(), int64{1});
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCastleDirectorFoundationTest, "MovingCastle.Logic.DirectorFoundation",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCastleDirectorFoundationTest::RunTest(const FString& Parameters)
{
	FText Reason;
	UCastleMainTowerComponent* Tower = NewObject<UCastleMainTowerComponent>();
	Tower->MaxHealth = 100.0f;
	TestTrue(TEXT("主塔生命初始化"), Tower->InitializeHealth());
	TestTrue(TEXT("主塔受到伤害"), Tower->ApplyDamage(40.0f));
	const int32 AttackCountBeforeHealing = Tower->AttackCount;
	TestTrue(TEXT("主塔可以回血"), Tower->ApplyHealing(25.0f));
	TestEqual(TEXT("回血增加生命"), Tower->CurrentHealth, 85.0f);
	TestEqual(TEXT("回血不增加攻击次数"), Tower->AttackCount, AttackCountBeforeHealing);
	TestTrue(TEXT("超出上限的回血成功且封顶"), Tower->ApplyHealing(50.0f));
	TestEqual(TEXT("生命不超过最大值"), Tower->CurrentHealth, 100.0f);
	TestEqual(TEXT("过量回血不增加攻击次数"), Tower->AttackCount, AttackCountBeforeHealing);
	AddExpectedError(TEXT("回血量必须是有限非负数"), EAutomationExpectedErrorFlags::Contains, 2);
	TestFalse(TEXT("负回血拒绝"), Tower->ApplyHealing(-1.0f));
	TestFalse(TEXT("非有限回血拒绝"), Tower->ApplyHealing(std::numeric_limits<float>::infinity()));
	TestEqual(TEXT("失败回血保留生命"), Tower->CurrentHealth, 100.0f);

	UCastleDirectorConfigDataAsset* Config = NewObject<UCastleDirectorConfigDataAsset>();
	// 权重是最先校验的资产。先单独覆盖缺失权重，再验证后续配置分支。
	AddExpectedError(TEXT("字段 SkyIslandWeights 值 None 无效"), EAutomationExpectedErrorFlags::Contains, 1);
	TestFalse(TEXT("缺少空岛权重资产拒绝启动"), Config->ValidateConfig(Reason));
	Config->SkyIslandWeights = LoadObject<UCastleSkyIslandWeightsDataAsset>(nullptr,
		TEXT("/Game/MovingCastle/Data/SkyIslands/DA_SkyIslandWeights.DA_SkyIslandWeights"));
	if (!TestNotNull(TEXT("加载正式空岛权重资产"), Config->SkyIslandWeights.Get())) { return false; }
	AddExpectedError(TEXT("字段 NodePortalSystem 值 None 无效"), EAutomationExpectedErrorFlags::Contains, 1);
	TestFalse(TEXT("缺失资产和界面配置拒绝启动"), Config->ValidateConfig(Reason));
	// 后续校验使用真实的 Niagara 圆环，保证用户参数也经过导演配置校验。
	Config->NodePortalSystem = LoadObject<UNiagaraSystem>(nullptr,
		TEXT("/Game/Portals_VFXPack/Particles/P_Light_SpherePortal.P_Light_SpherePortal"));
	Config->NPCConfiguration = GetMutableDefault<UMassEntityConfigAsset>();
	Config->HUDWidgetClass = UCastleDirectorHUDWidget::StaticClass();
	Config->RewardWidgetClass = UCastleRewardChoiceWidget::StaticClass();
	Config->GameOverWidgetClass = UCastleGameOverWidget::StaticClass();
	Config->DispatchConfig = LoadObject<UCastleTowerDispatchConfigDataAsset>(nullptr, TEXT("/Game/MovingCastle/Data/DA_CastleTowerDispatch"));
	Config->TowerUpgradeRewardWidgetClass = UCastleTowerUpgradeRewardWidget::StaticClass();
	Config->WildcardRoomPickerClass = UCastleWildcardRoomPickerWidget::StaticClass();
	Config->NodeLabelWidgetClass = nullptr;
	AddExpectedError(TEXT("字段 NodeLabelWidgetClass 值 None 无效"), EAutomationExpectedErrorFlags::Contains, 1);
	TestFalse(TEXT("缺少NodeLabelWidgetClass拒绝启动"), Config->ValidateConfig(Reason));
	Config->NodeLabelWidgetClass = UCastleDirectorNodeLabelWidget::StaticClass();
	AddExpectedError(TEXT("字段 CombatConfig 值 None 无效"), EAutomationExpectedErrorFlags::Contains, 1);
	TestFalse(TEXT("缺战斗配置拒绝启动"), Config->ValidateConfig(Reason));
	Config->CombatConfig = LoadObject<UCastleCombatConfigDataAsset>(nullptr, TEXT("/Game/MovingCastle/Data/Combat/DA_CombatConfig.DA_CombatConfig"));
	TestTrue(TEXT("完整有效配置通过校验"), Config->ValidateConfig(Reason));
	Config->NodeCountMin = 1;
	AddExpectedError(TEXT("字段 NodeCountMin/NodeCountMax 值 1/3 无效"), EAutomationExpectedErrorFlags::Contains, 1);
	TestFalse(TEXT("非法节点范围拒绝启动"), Config->ValidateConfig(Reason));
	TestTrue(TEXT("配置错误明确写出字段名"), Reason.ToString().Contains(TEXT("NodeCountMin/NodeCountMax")));
	Config->NodeCountMin = 2;
	// 逐个改变单一字段，错误数固定，证明校验不是只覆盖节点数量一个分支。
	AddExpectedError(TEXT("配置资产"), EAutomationExpectedErrorFlags::Contains, 6);
	Config->NodeHeightOffset = std::numeric_limits<float>::infinity();
	TestFalse(TEXT("无限高度拒绝"), Config->ValidateConfig(Reason));
	Config->NodeHeightOffset = 1200.0f;
	Config->NodePortalScale = 0.0f;
	TestFalse(TEXT("零传送门缩放拒绝"), Config->ValidateConfig(Reason));
	Config->NodePortalScale = 2.5f;
	Config->InitialNPCCount = 0;
	AddExpectedError(TEXT("成长表必须含连续四级"), EAutomationExpectedErrorFlags::Contains, 2);
	TestFalse(TEXT("非正初始NPC数量拒绝"), Config->ValidateConfig(Reason));
	Config->InitialNPCCount = 8;
	Config->EliteEveryNSteps = 1;
	TestFalse(TEXT("非法精英间隔拒绝"), Config->ValidateConfig(Reason));
	Config->EliteEveryNSteps = 5;
	Config->NodeArcDegrees = 181.0f;
	TestFalse(TEXT("超出圆弧角度拒绝"), Config->ValidateConfig(Reason));
	Config->NodeArcDegrees = 60.0f;
	Config->HealFraction = 1.1f;
	TestFalse(TEXT("超出回血比例拒绝"), Config->ValidateConfig(Reason));
	Config->HealFraction = 0.3f;
	Config->RewardGold = 0;
	TestFalse(TEXT("零基础金币奖励拒绝"), Config->ValidateConfig(Reason));
	Config->RewardGold = 60;
	Config->TowerLevels[1].RoomLimit = -1;
	TestFalse(TEXT("负房间上限拒绝"), Config->ValidateConfig(Reason));
	Config->TowerLevels[1].RoomLimit = 80;
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
