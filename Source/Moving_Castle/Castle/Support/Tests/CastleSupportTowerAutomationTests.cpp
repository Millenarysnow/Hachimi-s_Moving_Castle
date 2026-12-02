#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR

#include "Castle/Support/CastleSupportFlightActors.h"
#include "Castle/Support/CastleSupportTowerData.h"
#include "Castle/Support/CastleSupportTowerSubsystem.h"
#include "CastleBuildingTestUtilities.h"
#include "CastleMassFragments.h"
#include "CastleMassTraits.h"
#include "CastleMassUnitSubsystem.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Engine/Engine.h"
#include "EngineUtils.h"
#include "MassCommonFragments.h"
#include "MassEntityQuery.h"
#include "MassEntitySubsystem.h"
#include "MassExecutionContext.h"
#include "Misc/AutomationTest.h"
#include "NavigationSystem.h"
#include "Units/Mass/Projectiles/CastleMassHomingProjectileFragments.h"

namespace CastleSupportTests
{
	UCastleBuildingDefinition* LoadDefinition(const TCHAR* Name)
	{
		return LoadObject<UCastleBuildingDefinition>(nullptr, *FString::Printf(TEXT("/Game/MovingCastle/Data/Buildings/DA_%s.DA_%s"), Name, Name));
	}

	/** 棋盘几何、等级蓝图与落地碰撞均走生产边界；敌人用不自移的 Mass 模板验证准确伤害。 */
	struct FFixture
	{
		UWorld* World;
		ACastleBoard* Board = nullptr;
		UCastleSupportTowerSubsystem* Support = nullptr;
		UCastleMassUnitSubsystem* Units = nullptr;
		FFixture()
		{
			const auto Settings = UWorld::InitializationValues().AllowAudioPlayback(false).CreatePhysicsScene(true)
				.CreateNavigation(true).CreateAISystem(false).ShouldSimulatePhysics(false);
			World = UWorld::CreateWorld(EWorldType::Game, false, NAME_None, nullptr, true, ERHIFeatureLevel::Num, &Settings);
			GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
			// V4 多层支援塔保有可登记的内梯，夹具提供它需要的导航数据。
			UNavigationSystemV1* Navigation = FNavigationSystem::GetCurrent<UNavigationSystemV1>(World);
			check(Navigation && Navigation->GetDefaultNavDataInstance(FNavigationSystem::Create));
			Board = World->SpawnActor<ACastleBoard>();
			Support = World->GetSubsystem<UCastleSupportTowerSubsystem>();
			Units = World->GetSubsystem<UCastleMassUnitSubsystem>();
		}
		~FFixture()
		{
			// 先走正式移除边界，保证内梯在导航系统释放之前注销。
			const auto Buildings = Board->GetPlacedBuildings();
			for (ACastleBuildingBase* Building : Buildings)
			{
				FText Reason;
				const bool bRemoved = Board->RemoveBuilding(Building, Reason);
				ensureMsgf(bRemoved, TEXT("支援塔夹具关闭失败：%s"), *Reason.ToString());
			}
			World->DestroyWorld(false);
			GEngine->DestroyWorldContext(World);
		}
		FMassEntityManager& Manager() const { return World->GetSubsystem<UMassEntitySubsystem>()->GetMutableEntityManager(); }
		/** 使用正式格距和层高，只按测试布局指定棋盘尺寸。 */
		bool Ground(const int32 Width, const int32 Height, const ECastleTileColor Color, FText& Reason, const int32 Layers = 3, TOptional<FIntVector> BlueCell = {})
		{
			Board->GridSize = FIntVector(Width, Height, Layers);
			FCastleGroundGenerationResult Result;
			for (int32 X = 0; X < Width; ++X) for (int32 Y = 0; Y < Height; ++Y)
			{
				FCastleGroundCell& Cell = Result.Cells.AddDefaulted_GetRef();
				Cell.Coordinate = FIntVector(X, Y, 0);
				Cell.Color = BlueCell.IsSet() && Cell.Coordinate == BlueCell.GetValue() ? ECastleTileColor::Blue : Color;
			}
			return Board->ApplyGroundGenerationResult(Result, Reason);
		}
		ACastleBuildingBase* Place(UCastleBuildingDefinition* Definition, const FIntVector& Cell, const int32 Level,
			const ECastleTileColor Color, const int32 AffixValue, FText& Reason, const bool bMerge = false)
		{
			FCastleBuildingDescriptor Card;
			if (!Definition || !Definition->CreateDescriptor(Level, Color, static_cast<ECastleItemRarity>(AffixValue), Card, Reason)) { return nullptr; }
			ACastleBuildingBase* Building = Board->PlaceBuilding(Cell, Card, bMerge, Reason);
			return CastleBuildingTests::CompletePlacement(Building) ? Building : nullptr;
		}
		bool Enemies(const TArray<FTransform>& Transforms, TArray<FCastleMassUnitHandle>& Out, FText& Reason) const
		{
			UMassEntityConfigAsset* Config = NewObject<UMassEntityConfigAsset>();
			auto* Trait = NewObject<UCastleMassEnemyTrait>(Config);
			Trait->MaxHealth = 1000.0f;
			Config->GetMutableConfig().AddTrait(*Trait);
			return Units->SpawnUnits(Config, Transforms, Out, Reason);
		}
		/** 用实际楼板交点布置测试对象，让同高和水平边界用例对准本次落点。 */
		bool TraceLanding(const FVector& Balloon, const UCastleSupportTowerData& Data, FHitResult& Hit) const
		{
			return World->LineTraceSingleByChannel(Hit, Balloon, Balloon - FVector::UpVector * Data.MaxDropDepth, ECC_Pawn)
				&& !Hit.bStartPenetrating && Hit.ImpactNormal.Z > 0.0;
		}
		FCastleMassUnitFragment& Vital(const FCastleMassUnitHandle& Unit) const
		{
			return Manager().GetFragmentDataChecked<FCastleMassUnitFragment>(Unit.Entity);
		}
		TArray<int32> BeeCounts() const
		{
			TArray<int32> Counts;
			for (TActorIterator<ACastleBeeSwarmVisual> It(World); It; ++It)
			{
				TArray<UInstancedStaticMeshComponent*> Components;
				It->GetComponents(Components);
				for (const auto* Mesh : Components)
				{
					if (Mesh->GetFName() == FName(TEXT("BeeBodies"))) { Counts.Add(Mesh->GetInstanceCount()); }
				}
			}
			Counts.Sort();
			return Counts;
		}
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCastleSupportAssetTest, "MovingCastle.Support.AssetsAndMerge",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCastleSupportAssetTest::RunTest(const FString& Parameters)
{
	using namespace CastleSupportTests;
	FFixture Game;
	FText Reason;
	if (!TestTrue(TEXT("建立正式蓝图使用的棋盘地面"), Game.Ground(8, 5, ECastleTileColor::Red, Reason))) { AddError(Reason.ToString()); return false; }
	const TCHAR* Names[] = {TEXT("BeeHive"), TEXT("BalloonTower")};
	for (int32 Family = 0; Family < 2; ++Family)
	{
		auto* Definition = LoadDefinition(Names[Family]);
		if (!TestNotNull(Names[Family], Definition) || !TestTrue(TEXT("正式定义四级完整"), Definition->ValidateConfiguration(Reason))) { return false; }
		TestNull(TEXT("没有借用箭塔攻击定义"), Definition->AttackData.Get());
		TestNull(TEXT("没有五级替代类"), Definition->FindLevel(5));
		for (const int32 Level : {2, 3})
		{
			const auto* Entry = Definition->FindLevel(Level);
			TestTrue(TEXT("显式区分竖向和水平美术类"), Entry && Entry->VerticalBuildingClass != Entry->BuildingClass);
		}
		const int32 Y = Family * 2;
		if (!TestNotNull(TEXT("放置同色的第一张一级卡"), Game.Place(Definition, FIntVector(0, Y, 0), 1, ECastleTileColor::Red, 4, Reason, true))) { AddError(Reason.ToString()); return false; }
		Game.Place(Definition, FIntVector(1, Y, 0), 1, ECastleTileColor::Red, 4, Reason, true);
		const auto Buildings = Game.Board->GetPlacedBuildings();
		TestTrue(TEXT("使用真实美术与合成流程生成同定义二级"), Buildings.ContainsByPredicate([&](const ACastleBuildingBase* Building)
		{
			return Building->GetBuildingDefinition() == Definition && Building->GetBuildingLevel() == 2 && Building->GetOccupiedCoordinates().Num() == 2;
		}));
		for (int32 Level = 3; Level <= 4; ++Level)
		{
			if (!TestNotNull(TEXT("放置已配置高等级塔，可见美术通过检查"), Game.Place(Definition, FIntVector(Level * 2 - 2, Y, 0), Level, ECastleTileColor::Red, 4, Reason)))
			{ AddError(Reason.ToString()); return false; }
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCastleHiveCombatTest, "MovingCastle.Support.HiveCombat",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCastleHiveCombatTest::RunTest(const FString& Parameters)
{
	using namespace CastleSupportTests;
	FFixture Game;
	FText Reason;
	const auto Color = ECastleTileColor::Red;
	if (!TestTrue(TEXT("生成棋盘"), Game.Ground(6, 4, Color, Reason))) { return false; }
	auto* Definition = LoadDefinition(TEXT("BeeHive"));
	auto* A = Game.Place(Definition, FIntVector(0, 0, 0), 2, Color, 5, Reason);
	auto* B = Game.Place(Definition, FIntVector(0, 1, 0), 1, Color, 2, Reason);
	auto* C = Game.Place(Definition, FIntVector(1, 1, 0), 1, Color, 1, Reason);
	if (!TestNotNull(TEXT("10 蜜蜂主塔"), A) || !TestNotNull(TEXT("2 蜜蜂主塔"), B) || !TestNotNull(TEXT("第 13 只蜜蜂"), C))
	{ AddError(Reason.ToString()); return false; }
	TArray<FCastleMassUnitHandle> Enemies;
	const FVector Target = A->GetActorLocation() + FVector(0, 0, 650);
	if (!TestTrue(TEXT("生成两个固定目标"), Game.Enemies({FTransform(Target), FTransform(Target + FVector(10, 15, 30))}, Enemies, Reason))) { return false; }
	Game.Vital(Enemies[0]).Health = 900.0f;
	// 较近的敌人生命更低；两批必须都弃近选当前生命最高者。
	if (!Game.Support->QueueLaunch(*A) || !Game.Support->QueueLaunch(*B)) { return false; }
	Game.Support->Tick(1.0f);
	float Health = Game.Vital(Enemies[1]).Health;
	Game.Support->Tick(1.0f);
	TestEqual(TEXT("12 只时维持每秒两次"), Health - Game.Vital(Enemies[1]).Health, 6.0f);
	TestEqual(TEXT("较近但生命较低者未被命中"), Game.Vital(Enemies[0]).Health, 900.0f);
	if (!Game.Support->QueueLaunch(*C)) { return false; }
	Game.Support->Tick(1.0f);
	Health = Game.Vital(Enemies[1]).Health;
	Game.Support->Tick(1.0f);
	TestEqual(TEXT("13 只时连同一级蜂群翻倍"), Health - Game.Vital(Enemies[1]).Health, 13.0f);
	Game.Vital(Enemies[1]).Health = 1.0f;
	Game.Support->Tick(1.0f);
	Game.Support->Tick(1.0f);
	TestEqual(TEXT("击杀只扣至死亡，不重复命中"), Game.Vital(Enemies[1]).Health, 0.0f);
	TestTrue(TEXT("存活蜂换到剩余敌人并开始新攻击窗口"), Game.Vital(Enemies[0]).Health < 900.0f);
	// Level4 在真实阵亡坐标生成半数实例，且不与备用巢队列混淆。
	TestTrue(TEXT("先回收上一段测试出击"), Game.Support->EndBattleSupport());
	auto* D = Game.Place(Definition, FIntVector(3, 0, 0), 4, Color, 4, Reason);
	if (!TestNotNull(TEXT("四级蜂巢"), D)) { return false; }
	Game.Vital(Enemies[0]).Health = 1.0f;
	Game.Support->QueueLaunch(*D);
	Game.Support->Tick(3.0f);
	bool bChildAtDeath = false;
	for (TActorIterator<ACastleBeeSwarmVisual> It(Game.World); It; ++It)
	{
		if (!It->GetActorLocation().Equals(Target, 0.1)) { continue; }
		TArray<UInstancedStaticMeshComponent*> Components;
		It->GetComponents(Components);
		bChildAtDeath |= Components.ContainsByPredicate([](const UInstancedStaticMeshComponent* Mesh)
		{ return Mesh->GetFName() == FName(TEXT("BeeBodies")) && Mesh->GetInstanceCount() == 16; });
	}
	TestTrue(TEXT("32 只致死后在阵亡点孵化 16 只"), bChildAtDeath);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCastleBalloonCombatTest, "MovingCastle.Support.BalloonCombat",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCastleBalloonCombatTest::RunTest(const FString& Parameters)
{
	using namespace CastleSupportTests;
	FFixture Game;
	FText Reason;
	const auto Color = ECastleTileColor::Yellow;
	if (!TestTrue(TEXT("准备四层标准尺寸棋盘"), Game.Ground(6, 4, Color, Reason, 4))) { return false; }
	auto* Definition = LoadDefinition(TEXT("BalloonTower"));
	if (!TestNotNull(TEXT("正式气球塔定义"), Definition)) { return false; }
	const auto& Data = *Definition->SupportData;
	const double Radius = Data.LandingRadius;
	auto* Tower = Game.Place(Definition, FIntVector(0, 0, 0), 2, Color, 4, Reason);
	auto* ArcherDefinition = LoadDefinition(TEXT("ArcherTower"));
	const FIntVector ArcherCell(0, 1, 0);
	const FIntVector UpperArcherCell(0, 1, 3);
	auto* Archer = Game.Place(ArcherDefinition, ArcherCell, 1, Color, 3, Reason);
	if (!TestNotNull(TEXT("二级黄色空投"), Tower) || !TestNotNull(TEXT("下层箭塔"), Archer)) { AddError(Reason.ToString()); return false; }
	// 叠放正式房间抬高上层箭塔。两座箭塔与落点的水平距离相同，且棋盘仍匹配正式楼板和屋顶。
	auto* Room = LoadDefinition(TEXT("NormalRoom"));
	if (!TestNotNull(TEXT("第二层支撑房间"), Game.Place(Room, FIntVector(0, 1, 1), 1, Color, 0, Reason))
		|| !TestNotNull(TEXT("第三层支撑房间"), Game.Place(Room, FIntVector(0, 1, 2), 1, Color, 0, Reason)))
	{ AddError(Reason.ToString()); return false; }
	auto* UpperArcher = Game.Place(ArcherDefinition, UpperArcherCell, 1, Color, 3, Reason);
	if (!TestNotNull(TEXT("同列上层箭塔"), UpperArcher)) { AddError(Reason.ToString()); return false; }
	if (!Game.Support->QueueLaunch(*Tower)) { return false; }
	// 在首航点释放，避免气球帧内位移干扰水平圆周的精确坐标。
	Game.Support->Tick(0.0f);
	uint64 Id = 0;
	FVector Balloon;
	if (!TestTrue(TEXT("气球起飞并成为仇恨目标"), Game.Support->FindBalloonTarget(Tower->GetActorLocation() + FVector(0, 0, 800), Id, Balloon))) { return false; }
	FHitResult GroundHit;
	if (!TestTrue(TEXT("首航点下方有货箱落地面"), Game.TraceLanding(Balloon, Data, GroundHit))) { return false; }
	const FVector Landing = GroundHit.ImpactPoint;
	const FVector LowerArcherPosition = Game.Board->GetGridWorldLocation(ArcherCell);
	const FVector UpperArcherPosition = Game.Board->GetGridWorldLocation(UpperArcherCell);
	TestTrue(TEXT("下层箭塔在落地球体内"), FVector::DistSquared(Landing, LowerArcherPosition) <= FMath::Square(Radius));
	TestTrue(TEXT("上层箭塔的水平距离在半径内，高度使它超出球体"),
		FVector::DistSquared2D(Landing, UpperArcherPosition) <= FMath::Square(Radius)
		&& FVector::DistSquared(Landing, UpperArcherPosition) > FMath::Square(Radius));
	// 高空、低空、带高度差的圆周和同高度的圆外各放一个静止敌人。
	TArray<FCastleMassUnitHandle> Enemies;
	if (!TestTrue(TEXT("生成四个边界测试敌人"), Game.Enemies({
		FTransform(Landing + FVector(0, 0, Radius * 3)),
		FTransform(Landing + FVector(0, 0, -Radius * 3)),
		FTransform(Landing + FVector(Radius, 0, Radius * 3)),
		FTransform(Landing + FVector(Radius + 1, 0, 0))}, Enemies, Reason))) { AddError(Reason.ToString()); return false; }
	TestTrue(TEXT("非致命攻击不会破裂"), Game.Support->DamageBalloon(Id, 1.0f) && Game.Support->GetBalloonTarget(Id, Balloon));
	if (!TestTrue(TEXT("致命攻击使气球破裂"), Game.Support->DamageBalloon(Id, Data.BalloonHealth))) { return false; }
	TestFalse(TEXT("落下的货箱不可被锁定"), Game.Support->GetBalloonTarget(Id, Balloon));
	Game.Support->Tick(0.05f);
	TestEqual(TEXT("货箱还在空中，不结算"), Game.Vital(Enemies[0]).Health, 1000.0f);
	Game.Support->Tick(3.0f);
	// 分别核对三处命中的伤害和减速，再用世界时钟核对减速的到期边界。
	const double LandedAt = Game.World->GetTimeSeconds();
	const TCHAR* HitCases[] = {TEXT("高空"), TEXT("低空"), TEXT("水平圆周上的高空")};
	for (int32 Index = 0; Index < UE_ARRAY_COUNT(HitCases); ++Index)
	{
		TestEqual(FString::Printf(TEXT("%s敌人落地时扣 8 点生命"), HitCases[Index]), Game.Vital(Enemies[Index]).Health, 992.0f);
		TestEqual(FString::Printf(TEXT("%s敌人落地时减速 8%%"), HitCases[Index]), Game.Vital(Enemies[Index]).SupportMovementMultiplier, 0.92f);
	}
	TestEqual(TEXT("同高圆外敌人无伤害"), Game.Vital(Enemies[3]).Health, 1000.0f);
	TestEqual(TEXT("同高圆外敌人无减速"), Game.Vital(Enemies[3]).SupportMovementMultiplier, 1.0f);
	TestTrue(TEXT("黄气球按双格词条总和 给箭塔提速 8%"), FMath::IsNearlyEqual(Game.Support->GetArcherRateMultiplier(*Archer), 1.08f));
	TestEqual(TEXT("同列上层箭塔不获得射速增益"), Game.Support->GetArcherRateMultiplier(*UpperArcher), 1.0f);
	TestEqual(TEXT("黄色不增加箭塔伤害"), Game.Support->GetTowerDamageMultiplier(*Archer), 1.0f);
	Game.World->TimeSeconds = LandedAt + 4.99;
	Game.Support->Tick(0.0f);
	for (int32 Index = 0; Index < UE_ARRAY_COUNT(HitCases); ++Index)
	{
		TestEqual(FString::Printf(TEXT("%s敌人的减速未满 5 秒仍有效"), HitCases[Index]), Game.Vital(Enemies[Index]).SupportMovementMultiplier, 0.92f);
	}
	Game.World->TimeSeconds = LandedAt + 5.0;
	Game.Support->Tick(0.0f);
	for (int32 Index = 0; Index < UE_ARRAY_COUNT(HitCases); ++Index)
	{
		TestEqual(FString::Printf(TEXT("%s敌人的减速满 5 秒解除"), HitCases[Index]), Game.Vital(Enemies[Index]).SupportMovementMultiplier, 1.0f);
	}
	TestTrue(TEXT("结束战斗清理已有增减速"), Game.Support->EndBattleSupport());
	TestEqual(TEXT("不向下场带入箭塔增益"), Game.Support->GetArcherRateMultiplier(*Archer), 1.0f);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCastleBalloonGreenBuffTest, "MovingCastle.Support.BalloonGreenBuff",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCastleBalloonGreenBuffTest::RunTest(const FString& Parameters)
{
	using namespace CastleSupportTests;
	FFixture Game;
	FText Reason;
	const auto Color = ECastleTileColor::Green;
	if (!TestTrue(TEXT("准备绿色空投的真实地板"), Game.Ground(6, 4, Color, Reason))) { return false; }
	auto* Tower = Game.Place(LoadDefinition(TEXT("BalloonTower")), FIntVector(0, 0, 0), 2, Color, 4, Reason);
	if (!TestNotNull(TEXT("放置二级绿色空投塔"), Tower) || !Game.Support->QueueLaunch(*Tower)) { return false; }
	Game.Support->Tick(0.0f);
	uint64 Id = 0;
	FVector Balloon;
	if (!TestTrue(TEXT("找到起飞的绿色气球"), Game.Support->FindBalloonTarget(Tower->GetActorLocation() + FVector(0, 0, 800), Id, Balloon))) { return false; }
	const auto& Data = *Tower->GetBuildingDefinition()->SupportData;
	FHitResult GroundHit;
	if (!TestTrue(TEXT("绿色气球下方有货箱落地面"), Game.TraceLanding(Balloon, Data, GroundHit))) { return false; }

	// 低处与高处人员的 XY 相同，只有低处人员在三维球体内。
	auto* Config = NewObject<UMassEntityConfigAsset>();
	Config->GetMutableConfig().AddTrait(*NewObject<UCastleMassNPCTrait>(Config));
	TArray<FCastleMassUnitHandle> People;
	const FVector Landing = GroundHit.ImpactPoint;
	const double Radius = Data.LandingRadius;
	if (!TestTrue(TEXT("生成落点正上方一低一高两名静止人员"), Game.Units->SpawnUnits(Config, {
		FTransform(Landing + FVector::UpVector * (Radius * 0.25)),
		FTransform(Landing + FVector::UpVector * (Radius * 3))}, People, Reason))) { AddError(Reason.ToString()); return false; }
	if (!TestTrue(TEXT("手动点破绿色气球"), Game.Support->PopBalloon(Id))) { return false; }
	Game.Support->Tick(3.0f);
	TestEqual(TEXT("低处人员获得 8% 移速增益"), Game.Vital(People[0]).SupportMovementMultiplier, 1.08f);
	TestEqual(TEXT("球体外的高处人员无移速增益"), Game.Vital(People[1]).SupportMovementMultiplier, 1.0f);
	// 用世界时钟验证人员增益独立于对敌减速，持续整整 10 秒。
	const double LandedAt = Game.World->GetTimeSeconds();
	Game.World->TimeSeconds = LandedAt + 9.99;
	Game.Support->Tick(0.0f);
	TestEqual(TEXT("未满 10 秒人员增益仍生效"), Game.Vital(People[0]).SupportMovementMultiplier, 1.08f);
	Game.World->TimeSeconds = LandedAt + 10.0;
	Game.Support->Tick(0.0f);
	TestEqual(TEXT("满 10 秒恢复人员原移速"), Game.Vital(People[0]).SupportMovementMultiplier, 1.0f);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCastleHiveChainTest, "MovingCastle.Support.HiveReturnAndChain",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCastleHiveChainTest::RunTest(const FString& Parameters)
{
	using namespace CastleSupportTests;
	FFixture Game;
	FText Reason;
	const auto Color = ECastleTileColor::Red;
	// 两座相邻备用巢的距离相同，另一个备用巢需要经过普通房；蓝色蜂巢即使贴主巢也不会参与。
	const FIntVector BlueCell(2, 1, 0);
	if (!TestTrue(TEXT("生成带异色支路的棋盘"), Game.Ground(8, 4, Color, Reason, 3, BlueCell))) { return false; }
	auto* Definition = LoadDefinition(TEXT("BeeHive"));
	auto* Hive = Game.Place(Definition, FIntVector(0, 0, 0), 3, Color, 4, Reason);
	if (!TestNotNull(TEXT("16 只的三级主巢"), Hive)
		|| !TestNotNull(TEXT("同跳数坐标较大的备用巢"), Game.Place(Definition, FIntVector(2, 0, 0), 1, Color, 3, Reason))
		|| !TestNotNull(TEXT("同跳数坐标较小的备用巢"), Game.Place(Definition, FIntVector(0, 2, 0), 1, Color, 2, Reason))
		|| !TestNotNull(TEXT("同色普通房桥接"), Game.Place(LoadDefinition(TEXT("NormalRoom")), FIntVector(3, 0, 0), 1, Color, 0, Reason))
		|| !TestNotNull(TEXT("远端备用巢"), Game.Place(Definition, FIntVector(4, 0, 0), 1, Color, 5, Reason))
		|| !TestNotNull(TEXT("异色蜂巢支路"), Game.Place(Definition, BlueCell, 1, ECastleTileColor::Blue, 4, Reason)))
	{ AddError(Reason.ToString()); return false; }
	TArray<FCastleMassUnitHandle> Enemies;
	const FVector Target = Hive->GetActorLocation() + FVector(600, 0, 650);
	if (!Game.Enemies({FTransform(Target)}, Enemies, Reason) || !Game.Support->QueueLaunch(*Hive)) { return false; }
	Game.Support->Tick(0.5f);
	TestEqual(TEXT("主巢首次只出四格合计 16 只"), Game.BeeCounts(), TArray<int32>({16}));
	Game.Support->Tick(10.0f);
	TestEqual(TEXT("主巢返航途中没有备用蜂群"), Game.BeeCounts(), TArray<int32>({16}));
	Game.Support->Tick(1.0f);
	TestEqual(TEXT("主巢全返后先出动同跳数坐标较小的备用巢"), Game.BeeCounts(), TArray<int32>({2}));
	Game.Vital(Enemies[0]).Health = 0.0f;
	Game.Support->Tick(1.0f);
	TestEqual(TEXT("随后出动同跳数坐标较大的备用巢"), Game.BeeCounts(), TArray<int32>({3}));
	Game.Support->Tick(1.0f);
	TestEqual(TEXT("再出动由普通房接通的远端备用巢"), Game.BeeCounts(), TArray<int32>({5}));
	Game.Support->Tick(1.0f);
	TestTrue(TEXT("异色支路始终不出蜂"), Game.BeeCounts().IsEmpty());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCastleAirdropAmmunitionTest, "MovingCastle.Support.AirdropAmmunition",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCastleAirdropAmmunitionTest::RunTest(const FString& Parameters)
{
	using namespace CastleSupportTests;
	FFixture Game;
	FText Reason;
	const auto Red = ECastleTileColor::Red;
	if (!TestTrue(TEXT("建立测试地面"), Game.Ground(7, 4, Red, Reason))) { return false; }
	auto* Tower = Game.Place(LoadDefinition(TEXT("BalloonTower")), FIntVector(0, 0, 0), 3, Red, 4, Reason);
	auto* Storage = Game.Place(LoadDefinition(TEXT("NormalRoom")), FIntVector(2, 0, 0), 1, Red, 0, Reason);
	auto* Archer = Game.Place(LoadDefinition(TEXT("ArcherTower")), FIntVector(1, 2, 0), 1, Red, 5, Reason);
	auto* Cannon = Game.Place(LoadDefinition(TEXT("CannonTower")), FIntVector(3, 0, 0), 2, Red, 4, Reason);
	auto* Shield = Game.Place(LoadDefinition(TEXT("ShieldTower")), FIntVector(0, 2, 0), 1, Red, 5, Reason);
	if (!TestNotNull(TEXT("三级红色空投"), Tower) || !TestNotNull(TEXT("只把弹药库贴空投塔"), Storage)
		|| !TestNotNull(TEXT("炮塔离空投塔两格"), Cannon) || !TestNotNull(TEXT("范围内盾塔"), Shield)
		|| !TestNotNull(TEXT("紧邻的传说箭塔"), Archer)) { AddError(Reason.ToString()); return false; }
	TArray<FCastleMassUnitHandle> Enemies;
	const FVector Target = Game.Board->GetGridWorldLocation(FIntVector(0, 0, 0)) + FVector(0, 0, 410);
	if (!Game.Enemies({FTransform(Target)}, Enemies, Reason) || !Game.Support->QueueLaunch(*Tower)) { return false; }
	Game.Support->Tick(0.02f);
	uint64 Id = 0;
	FVector Location;
	if (!Game.Support->FindBalloonTarget(Target, Id, Location) || !Game.Support->PopBalloon(Id)) { return false; }
	// 普通房可入弹药库，词条折半为零时应只留下日志，传说箭塔仍正常从落点发射。
	AddExpectedMessagePlain(TEXT("词条值折半为 0，跳过落点协击"), ELogVerbosity::Warning, EAutomationExpectedMessageFlags::Contains, 1);
	Game.Support->Tick(3.0f);
	TestEqual(TEXT("按四格词条总和 16 结算基础伤害"), Game.Vital(Enemies[0]).Health, 984.0f);
	TestEqual(TEXT("按四格词条总和减速 16%"), Game.Vital(Enemies[0]).SupportMovementMultiplier, 0.84f);
	TestTrue(TEXT("范围内防御塔取得四格总和 16% 的红色增伤"), FMath::IsNearlyEqual(Game.Support->GetTowerDamageMultiplier(*Shield), 1.16f));
	TestEqual(TEXT("范围外炮塔无红色增伤"), Game.Support->GetTowerDamageMultiplier(*Cannon), 1.0f);
	FMassEntityManager& Manager = Game.Manager();
	FMassEntityQuery Query(Manager.AsShared());
	Query.AddTagRequirement<FCastleMassProjectileTag>(EMassFragmentPresence::All);
	Query.AddRequirement<FTransformFragment>(EMassFragmentAccess::ReadOnly);
	Query.AddRequirement<FCastleMassProjectileFragment>(EMassFragmentAccess::ReadOnly);
	Query.AddRequirement<FCastleMassHomingProjectileFragment>(EMassFragmentAccess::ReadOnly);
	FMassExecutionContext Context(Manager, 0.0f, false);
	int32 Shots = 0;
	Query.ForEachEntityChunk(Context, [&](FMassExecutionContext& Chunk)
	{
		const auto Targets = Chunk.GetFragmentView<FCastleMassHomingProjectileFragment>();
		const auto ShotsData = Chunk.GetFragmentView<FCastleMassProjectileFragment>();
		const auto Positions = Chunk.GetFragmentView<FTransformFragment>();
		for (FMassExecutionContext::FEntityIterator It = Chunk.CreateEntityIterator(); It; ++It)
		{
			++Shots;
			TestEqual(TEXT("传说箭塔 5 点词条折半取整为 2 点协击伤害"), ShotsData[It].Damage, 2.0f);
			TestTrue(TEXT("协击从气球落点而非炮塔处生成"), FVector::DistSquared2D(Positions[It].GetTransform().GetLocation(), Location) < 1.0);
			TestTrue(TEXT("协击锁定目标敌人"), Targets[It].Target == Enemies[0].Entity);
		}
	});
	TestEqual(TEXT("只产生传说箭塔的一枚协击投射物"), Shots, 1);
	return true;
}

#endif
