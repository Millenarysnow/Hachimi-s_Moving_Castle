// Copyright Epic Games, Inc. All Rights Reserved.
#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"
#include "Castle/Director/CastleDirectorSubsystem.h"
#include "Castle/Director/CastleDirectorConfigDataAsset.h"
#include "CastleBoard.h"
#include "CastlePlayerController.h"
#include "CastleMainTowerComponent.h"
#include "CastleShopComponent.h"
#include "CastleEconomyComponent.h"
#include "CastleBackpackComponent.h"
#include "CastleBuildingTestUtilities.h"
#include "Castle/SkyIslands/CastleSkyIslandWeightsDataAsset.h"
#include "Engine/World.h"
#include "EngineGlobals.h"
#include "HAL/IConsoleManager.h"
#include "Misc/OutputDeviceNull.h"

/** 节点规则用正式纯函数证明：区间、强制精英、跨调用确定性。 */
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCastleDirectorNodeRulesTest, "MovingCastle.Director.NodeRules",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FCastleDirectorNodeRulesTest::RunTest(const FString& Parameters)
{
	UCastleDirectorConfigDataAsset* Config = NewObject<UCastleDirectorConfigDataAsset>();
	for (int32 Step = 1; Step <= 100; ++Step)
	{
		const int32 Count = UCastleDirectorSubsystem::GetNodeCountForStep(*Config, Step);
		TestTrue(TEXT("节点数为2或3"), Count >= 2 && Count <= 3);
		TestEqual(TEXT("同种子同关数确定性"), Count, UCastleDirectorSubsystem::GetNodeCountForStep(*Config, Step));
		TestEqual(TEXT("精英只出现在每5步"), UCastleDirectorSubsystem::GetNodeKindForStep(*Config, Step),
			Step % 5 == 0 ? ECastleDirectorNodeKind::Elite : ECastleDirectorNodeKind::Normal);
		const auto Kinds = UCastleDirectorSubsystem::GetNodeKindsForStep(*Config, Step);
		TestTrue(TEXT("节点批次完全可复现"), Kinds == UCastleDirectorSubsystem::GetNodeKindsForStep(*Config, Step));
		TestEqual(TEXT("完整类型批次满足节点数量"), Kinds.Num(), Count);
		const int32 Rest = Kinds.FilterByPredicate([](ECastleDirectorNodeKind Kind) { return Kind == ECastleDirectorNodeKind::RestIsland; }).Num();
		TestTrue(TEXT("至多一个休息节点"), Rest <= 1);
		if (Step == 1 || Step % 5 == 0)
		{
			for (const auto Kind : Kinds)
			{
				TestEqual(TEXT("首步全普通、五倍数步全精英"), Kind,
					Step == 1 ? ECastleDirectorNodeKind::Normal : ECastleDirectorNodeKind::Elite);
			}
		}
		else
		{
			TestTrue(TEXT("普通步始终有普通战斗节点"), Kinds.Contains(ECastleDirectorNodeKind::Normal));
		}
	}
	return true;
}

/** 使用正式种子与入岛派生规则，对多局样本验证权重分布和固定种子复现。 */
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCastleDirectorRunSeedTest, "MovingCastle.Director.RunSeed",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FCastleDirectorRunSeedTest::RunTest(const FString& Parameters)
{
	auto* Config = NewObject<UCastleDirectorConfigDataAsset>();
	TestFalse(TEXT("新配置默认逐局随机"), Config->bUseFixedRunSeed);
	auto* Weights = NewObject<UCastleSkyIslandWeightsDataAsset>();
	Weights->RewardShopWeight = 1;
	Weights->RewardNPCWeight = 8;
	Weights->RewardGambleWeight = 1;
	constexpr int32 SampleCount = 1024;
	TSet<int32> Seeds;
	int32 NPCCount = 0;
	FText Reason;
	for (int32 Sample = 0; Sample < SampleCount; ++Sample)
	{
		const int32 Seed = UCastleDirectorSubsystem::SelectRunSeed(*Config);
		Seeds.Add(Seed);
		// 固定关号和节点序号，仅改变正式开局的种子，隔离并检验种子对空岛抽样的影响。
		FRandomStream Stream(UCastleDirectorSubsystem::GetSkyIslandNodeSeed(Seed, 3, 1));
		ECastleSkyIslandType Type;
		if (!TestTrue(TEXT("按正式空岛权重抽样"), Weights->TrySelectRewardSkyIsland(Stream, Type, Reason)))
		{
			AddError(Reason.ToString());
			return false;
		}
		NPCCount += Type == ECastleSkyIslandType::NPC;
	}
	// 容忍 32 位哈希碰撞和有限样本的统计波动，同时能识别恒定种子和权重失效。
	TestTrue(TEXT("正式开局种子随局变化"), Seeds.Num() > SampleCount * 99 / 100);
	TestTrue(FString::Printf(TEXT("NPC 八成权重的抽样次数为 %d/%d"), NPCCount, SampleCount),
		NPCCount > SampleCount * 72 / 100 && NPCCount < SampleCount * 88 / 100);
	Config->bUseFixedRunSeed = true;
	for (int32 Step = 1; Step <= 100; ++Step)
	{
		const int32 FixedSeed = UCastleDirectorSubsystem::SelectRunSeed(*Config);
		TestEqual(TEXT("固定模式复用配置种子"), FixedSeed, Config->RunSeed);
		TestTrue(TEXT("节点序列复现原先配置种子的规则"), UCastleDirectorSubsystem::GetNodeKindsForStep(*Config, Step, FixedSeed)
			== UCastleDirectorSubsystem::GetNodeKindsForStep(*Config, Step));
		for (int32 NodeIndex = 0; NodeIndex < 3; ++NodeIndex)
		{
			const uint32 OldSeed = static_cast<uint32>(Config->RunSeed) ^ (static_cast<uint32>(Step) * 0x9e3779b9u)
				^ (static_cast<uint32>(NodeIndex) * 0x85ebca6bu);
			TestEqual(TEXT("同一固定种子得到原来的节点入岛种子"),
				UCastleDirectorSubsystem::GetSkyIslandNodeSeed(FixedSeed, Step, NodeIndex), static_cast<int32>(OldSeed));
		}
	}
	return true;
}

/** 使用真实世界、控制器和组件验证奖励状态、失败原子性、编辑锁和死亡转移。 */
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCastleDirectorStateTest, "MovingCastle.Director.StateAndRewards",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FCastleDirectorStateTest::RunTest(const FString& Parameters)
{
	const UWorld::InitializationValues Init = UWorld::InitializationValues().AllowAudioPlayback(false)
		.CreatePhysicsScene(true).CreateNavigation(false).CreateAISystem(false).ShouldSimulatePhysics(false);
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false, NAME_None, nullptr, true, ERHIFeatureLevel::Num, &Init);
	if (!TestNotNull(TEXT("创建导演测试世界"), World)) { return false; }
	ON_SCOPE_EXIT { World->DestroyWorld(false); };
	ACastleBoard* Board = World->SpawnActor<ACastleBoard>();
	CastleBuildingTests::ConfigureBoard(Board);
	ACastlePlayerController* Controller = World->SpawnActor<ACastlePlayerController>();
	AActor* TowerActor = World->SpawnActor<AActor>();
	UCastleMainTowerComponent* Tower = NewObject<UCastleMainTowerComponent>(TowerActor);
	Tower->InitializeHealth();
	TestTrue(TEXT("注册控制台验收主塔"), World->GetSubsystem<UCastleMainTowerSubsystem>()->RegisterMainTower(Tower));
	FOutputDeviceNull CommandOutput;
	AddExpectedError(TEXT("CastleDamageMainTower 失败"), EAutomationExpectedErrorFlags::Contains, 6);
	for (const TCHAR* Command : {TEXT("CastleDamageMainTower"), TEXT("CastleDamageMainTower 0"), TEXT("CastleDamageMainTower -1"),
		TEXT("CastleDamageMainTower nan"), TEXT("CastleDamageMainTower inf"), TEXT("CastleDamageMainTower 100abc")})
	{
		TestTrue(TEXT("命令由正式控制台识别"), IConsoleManager::Get().ProcessUserConsoleInput(Command, CommandOutput, World));
		TestEqual(TEXT("非法伤害不改生命"), Tower->CurrentHealth, 1000.0f);
	}
	IConsoleManager::Get().ProcessUserConsoleInput(TEXT("CastleDamageMainTower 50"), CommandOutput, World);
	TestEqual(TEXT("合法伤害经过主塔接口扣血"), Tower->CurrentHealth, 950.0f);
	Tower->InitializeHealth();
	UCastleDirectorSubsystem* Director = World->GetSubsystem<UCastleDirectorSubsystem>();
	UCastleDirectorConfigDataAsset* Config = NewObject<UCastleDirectorConfigDataAsset>();
	FText Reason;
	Board->PlacementSurfaceMode = ECastlePlacementSurfaceMode::GroundBoard;
	Board->GridSize = FIntVector(3, 3, 8);
	if (!TestTrue(TEXT("导演测试显式生成旧地面建造面"), Board->GenerateGround(Reason))) { AddError(Reason.ToString()); return false; }
	TestTrue(TEXT("导演未运行时允许编辑"), Director->IsEditingAllowed(Reason));
	TestTrue(TEXT("导演未运行时允许旧商店"), Director->IsShopAccessAllowed(Reason));
	Director->ConfigureForAutomation(Config, Board, Controller, Tower);
	int32 AddedIndex = INDEX_NONE;
	// 以两张一级卡验证 HUD 独立于商店的数据来源，保持期望的总占格数。
	for (int32 Index = 0; Index < 2; ++Index)
	{
		TestTrue(TEXT("为 HUD 计数配置一张一级卡"), Board->PrototypeBackpack->TryAddBuilding(
			Board->FindBuildingDefinition(ECastleBuildingType::ArcherTower), 1, ECastleTileColor::Red, ECastleItemRarity::Rare, AddedIndex, Reason));
	}
	TestFalse(TEXT("HUD读取不提前初始化商店"), Controller->GetShop()->IsInitialized());
	TestTrue(TEXT("商店未初始化时 HUD 只计场内，库存两张仍显示零格"), Director->GetHUDSummary().Contains(TEXT("房间 0/30")));
	// 正式单局的编辑阶段从开局起允许使用普通商店，商店权限与通关奖励独立。
	TestTrue(TEXT("开局编辑可用"), Director->IsEditingAllowed(Reason));
	TestTrue(TEXT("正式单局开局即可使用普通商店"), Director->IsShopAccessAllowed(Reason));
	TestEqual(TEXT("开局房间上限30"), Controller->GetShop()->RoomLimit, 30);
	Director->SetPhaseForAutomation(ECastleDirectorPhase::Battle);
	TestFalse(TEXT("战斗禁止编辑"), Director->IsEditingAllowed(Reason));
	TestFalse(TEXT("战斗阶段仍禁止打开普通商店"), Director->IsShopAccessAllowed(Reason));
	Director->SetPhaseForAutomation(ECastleDirectorPhase::Reward);
	TestFalse(TEXT("奖励禁止编辑"), Director->IsEditingAllowed(Reason));
	TestFalse(TEXT("奖励选择期间仍禁止打开普通商店"), Director->IsShopAccessAllowed(Reason));
	// 独立地面关卡保留原有奖励与失败验证，正式塔身成长由 MainMap 集成测试覆盖。
	UCastleEconomyComponent* Economy = Controller->GetEconomy();
	const int32 InitialGold = Economy->GetGold();
	if (!TestTrue(TEXT("金币奖励成功"), Director->TryChooseReward(ECastleDirectorReward::Gold, Reason))) { AddError(Reason.ToString()); return false; }
	TestTrue(TEXT("选择金币后普通商店仍可用"), Director->IsShopAccessAllowed(Reason));
	TestEqual(TEXT("金币奖励不改变主塔等级"), Director->GetLevel(), 1);
	TestEqual(TEXT("净发放60金币"), Economy->GetGold() - InitialGold, 60);
	TestEqual(TEXT("房间上限仍为30"), Controller->GetShop()->RoomLimit, 30);
	Director->SetPhaseForAutomation(ECastleDirectorPhase::Reward);
	Tower->ApplyDamage(500.0f);
	const int32 AttackCount = Tower->AttackCount;
	if (!TestTrue(TEXT("回血奖励成功"), Director->TryChooseReward(ECastleDirectorReward::Healing, Reason))) { AddError(Reason.ToString()); return false; }
	TestTrue(TEXT("后续编辑阶段仍可使用普通商店"), Director->IsShopAccessAllowed(Reason));
	TestEqual(TEXT("回复最大生命30%"), Tower->CurrentHealth, 800.0f);
	TestEqual(TEXT("回血不增加攻击次数"), Tower->AttackCount, AttackCount);
	Director->SetPhaseForAutomation(ECastleDirectorPhase::Reward);
	// 仅有普通房时，按钮查询与直接提交一致拒绝，且保留阶段及两栏内容。
	CastleBuildingTests::FScopedNativeBuildingModels Models(World);
	// 地面通过正式生成器着色，测试牌读取对应目标格的真实色号。
	const FIntVector NormalCell = Board->GridOrigin;
	const FIntVector TowerCell = NormalCell + FIntVector(0, 1, 0);
	FCastleGroundCell NormalGround, TowerGround;
	if (!TestTrue(TEXT("两个测试落点具有生成的地面格"), Board->TryGetGroundCell(NormalCell, NormalGround)
		&& Board->TryGetGroundCell(TowerCell, TowerGround))) { return false; }
	FCastleBuildingDescriptor NormalCard;
	if (!TestTrue(TEXT("准备普通房测试牌"), Board->FindBuildingDefinition(ECastleBuildingType::NormalRoom)
		->CreateDescriptor(1, NormalGround.Color, ECastleItemRarity::None, NormalCard, Reason))
		|| !TestTrue(TEXT("完成普通房放置"), CastleBuildingTests::CompletePlacement(
			Board->PlaceBuilding(NormalCell, NormalCard, false, Reason)))) { AddError(Reason.ToString()); return false; }
	auto* Backpack = Board->PrototypeBackpack.Get();
	const int32 BeforeMainCount = Backpack->GetItemCount();
	TestFalse(TEXT("普通房不能启用复制按钮"), Director->CanChooseCopyFunctionalBuildingReward(Reason));
	TestEqual(TEXT("普通房时提供禁用原因"), Reason.ToString(), FString(TEXT("当前没有可复制的功能建筑")));
	TestFalse(TEXT("普通房不能直接提交复制奖励"), Director->TryChooseReward(ECastleDirectorReward::CopyFunctionalBuilding, Reason));
	TestEqual(TEXT("无目标仍保留奖励阶段"), Director->GetPhase(), ECastleDirectorPhase::Reward);
	TestEqual(TEXT("无目标保留主栏"), Backpack->GetItemCount(), BeforeMainCount);
	TestEqual(TEXT("无目标保留临时栏"), Backpack->GetTempItemCount(), 0);
	TestEqual(TEXT("自动化夹具始终使用配置种子"), Director->ActiveRunSeed, Config->RunSeed);

	// 施工中塔不具资格。完工后同一座二级塔必须可有放回复制，生成的牌一律还原为一级单格。
	Director->SetPhaseForAutomation(ECastleDirectorPhase::Editing);
	FCastleBuildingDescriptor TowerCard;
	if (!TestTrue(TEXT("准备二级箭塔测试牌"), Board->FindBuildingDefinition(ECastleBuildingType::ArcherTower)
		->CreateDescriptor(2, TowerGround.Color, ECastleItemRarity::Rare, TowerCard, Reason))) { AddError(Reason.ToString()); return false; }
	auto* Placed = Board->PlaceBuilding(TowerCell, TowerCard, false, Reason);
	if (!TestNotNull(TEXT("成功放置二级功能塔"), Placed)) { AddError(Reason.ToString()); return false; }
	Placed->SetPlacementComplete(false);
	TestFalse(TEXT("普通房加施工中的功能塔仍不具复制资格"), Director->CanChooseCopyFunctionalBuildingReward(Reason));
	if (!TestTrue(TEXT("二级塔完成放置"), CastleBuildingTests::CompletePlacement(Placed))) { return false; }
	Placed->SetPlacementComplete(true);
	TestTrue(TEXT("完成功能塔后复制可选"), Director->CanChooseCopyFunctionalBuildingReward(Reason));
	const float BeforeHealth = Tower->CurrentHealth;
	const int32 BeforeGold = Economy->GetGold();

	for (int32 Tier = 1; Tier <= 4; ++Tier)
	{
		// 主塔成长由正式地图专项测试验收。这里独立验证每档选择与发牌事务。
		Director->Level = Tier;
		Director->SetPhaseForAutomation(ECastleDirectorPhase::Reward);
		TestEqual(TEXT("每档文案含当期复制数量"), Director->GetRewardLabel(ECastleDirectorReward::CopyFunctionalBuilding).ToString(),
			FString::Printf(TEXT("随机复制 %d 张场上功能建筑"), Tier));
		const int32 MainBefore = Backpack->GetItemCount();
		const int32 TempBefore = Backpack->GetTempItemCount();
		if (Tier == 1)
		{
			TestTrue(TEXT("还原清场时的隐藏建造面"), Board->SetPlacementSurfacePresentationHidden(true, Reason));
			// 容量错误发生在下一批节点与本轮背包准备过程中，验证同关重试可提交。
			TGuardValue<int32> InvalidCapacity(Backpack->Capacity, 0);
			AddExpectedError(TEXT("发放失败"), EAutomationExpectedErrorFlags::Contains, 1);
			AddExpectedError(TEXT("导演奖励失败"), EAutomationExpectedErrorFlags::Contains, 1);
			TestFalse(TEXT("无效容量拒绝复制"), Director->TryChooseReward(ECastleDirectorReward::CopyFunctionalBuilding, Reason));
			TestEqual(TEXT("失败不推进阶段"), Director->GetPhase(), ECastleDirectorPhase::Reward);
			TestEqual(TEXT("失败不改主栏"), Backpack->GetItemCount(), MainBefore);
			TestEqual(TEXT("失败不改临时栏"), Backpack->GetTempItemCount(), TempBefore);
			TestTrue(TEXT("失败保持建造面隐藏"), Board->IsPlacementSurfacePresentationHidden());
		}
		if (!TestTrue(TEXT("单座功能塔可有放回抽满"), Director->TryChooseReward(ECastleDirectorReward::CopyFunctionalBuilding, Reason)))
		{
			AddError(Reason.ToString());
			return false;
		}
		TestEqual(TEXT("复制直接返回编辑"), Director->GetPhase(), ECastleDirectorPhase::Editing);
		TestFalse(TEXT("复制奖励不打开商店"), Controller->GetShop()->IsShopOpen());
		TestEqual(TEXT("复制卡数量按等级增长且包含临时栏"), Backpack->GetItemCount() + Backpack->GetTempItemCount(),
			MainBefore + TempBefore + Tier);
		const auto VerifyCopy = [&](const FCastleBuildingDescriptor& Card)
		{
			TestTrue(TEXT("复制保留建筑定义、颜色、数字且生成无特质一级牌"), Card.Definition == TowerCard.Definition
				&& Card.Color == TowerCard.Color && Card.Rarity == TowerCard.Rarity && Card.Level == 1
				&& Card.RoomTrait == ECastleRoomTrait::None && Card.TraitRemainingRounds == 0);
		};
		const auto Main = Backpack->GetItems();
		const auto Temp = Backpack->GetTempItems();
		for (int32 Index = MainBefore; Index < Main.Num(); ++Index) { VerifyCopy(Main[Index]); }
		for (int32 Index = TempBefore; Index < Temp.Num(); ++Index) { VerifyCopy(Temp[Index]); }
	}
	TestTrue(TEXT("满栏时复制奖励进入临时栏"), Backpack->GetTempItemCount() > 0);
	TestEqual(TEXT("复制不会增加或扣除金币"), Economy->GetGold(), BeforeGold);
	TestEqual(TEXT("复制不会修改主塔生命"), Tower->CurrentHealth, BeforeHealth);
	Director->SetPhaseForAutomation(ECastleDirectorPhase::Reward);
	Tower->MaxHealth = -1.0f;
	AddExpectedError(TEXT("导演奖励失败"), EAutomationExpectedErrorFlags::Contains, 1);
	TestFalse(TEXT("无效主塔配置拒绝回血奖励"), Director->TryChooseReward(ECastleDirectorReward::Healing, Reason));
	TestEqual(TEXT("回血失败保留生命"), Tower->CurrentHealth, BeforeHealth);
	TestEqual(TEXT("回血失败保留奖励阶段"), Director->GetPhase(), ECastleDirectorPhase::Reward);
	Tower->MaxHealth = 1000.0f;
	for (const ECastleDirectorPhase Phase : {ECastleDirectorPhase::Editing, ECastleDirectorPhase::Battle, ECastleDirectorPhase::Reward})
	{
		Tower->InitializeHealth();
		Director->SetPhaseForAutomation(Phase);
		Tower->ApplyDamage(99999.0f);
		TestEqual(TEXT("任意阶段主塔死亡都结束游戏"), Director->GetPhase(), ECastleDirectorPhase::GameOver);
		TestFalse(TEXT("结束后禁止编辑"), Director->IsEditingAllowed(Reason));
	}
	return true;
}
/** 连续开启/关闭奖励和商店时，两种输入忽略计数都必须完整归零。 */
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCastleDirectorModalInputTest, "MovingCastle.Director.ModalInput",
 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FCastleDirectorModalInputTest::RunTest(const FString& Parameters)
{
	// 该独立测试世界不跑整张地图 BeginPlay；显式允许 Actor 动态事件，使商店正式通知链路可执行。
	TGuardValue<bool> AllowActorEvents(GAllowActorScriptExecutionInEditor, true);
 const UWorld::InitializationValues Init = UWorld::InitializationValues().AllowAudioPlayback(false)
  .CreatePhysicsScene(true).CreateNavigation(false).CreateAISystem(false).ShouldSimulatePhysics(false);
 UWorld* World = UWorld::CreateWorld(EWorldType::Game, false, NAME_None, nullptr, true, ERHIFeatureLevel::Num, &Init);
 if (!TestNotNull(TEXT("创建输入测试世界"), World)) { return false; }
 ON_SCOPE_EXIT { World->DestroyWorld(false); };
 ACastleBoard* Board = World->SpawnActor<ACastleBoard>();
 CastleBuildingTests::ConfigureBoard(Board);
 ACastlePlayerController* Controller = World->SpawnActor<ACastlePlayerController>();
 FText Reason;
 Controller->SetDirectorModalState(true, false, nullptr);
 TestTrue(TEXT("奖励打开忽略移动"), Controller->IsMoveInputIgnored());
 TestTrue(TEXT("奖励打开忽略视角"), Controller->IsLookInputIgnored());
 Controller->SetDirectorModalState(true, false, nullptr);
 TestTrue(TEXT("奖励期间商店事务打开"), Controller->GetShop()->TryOpenForReward(Controller->GetEconomy(), Board, Reason));
 Controller->SetDirectorModalState(false, false, nullptr);
 TestTrue(TEXT("奖励关闭但商店仍打开时移动仍锁定"), Controller->IsMoveInputIgnored());
 Controller->GetShop()->CloseShop();
 TestFalse(TEXT("奖励到商店再关闭后移动归零"), Controller->IsMoveInputIgnored());
 TestFalse(TEXT("奖励到商店再关闭后视角归零"), Controller->IsLookInputIgnored());
 Controller->SetDirectorModalState(true, false, nullptr);
 Controller->SetDirectorModalState(false, false, nullptr);
 TestFalse(TEXT("单独奖励关闭移动归零"), Controller->IsMoveInputIgnored());
 TestFalse(TEXT("单独奖励关闭视角归零"), Controller->IsLookInputIgnored());
 return true;
}


#endif
