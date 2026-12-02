#if WITH_DEV_AUTOMATION_TESTS
#include "CastleBuildingPCGSubsystem.h"
#include "CastleBuildingPCGRule.h"
#include "HachimisV4/CastleHachimisV4PCG.h"
#include "CastleBackpackComponent.h"
#include "CastleLadderLinkComponent.h"
#include "CastleLegacyPCGAdapter.h"
#include "Components/BoxComponent.h"
#include "CastlePCGSemantics.h"
#include "CastleDeterministicPCGNoise.h"
#include "CastleBoard.h"
#include "CastleBuildingBase.h"
#include "CastleBuildingDefinition.h"
#include "BuildingMergeComponent.h"
#include "AssemblyFlightComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"
#include "Algo/Reverse.h"
#include "Algo/AllOf.h"
#include "NavigationSystem.h"
#include <limits>

namespace CastlePCGTests
{
	/** 测试显式提供正式资产与规则，生产路径只读取 DA 配置。 */
	UCastlePCGRuleSetDataAsset* Rules(UObject* Outer)
	{
		return LoadObject<UCastlePCGRuleSetDataAsset>(nullptr,
			TEXT("/Game/MovingCastle/Data/DA_CastlePCGRuleSet.DA_CastlePCGRuleSet"));
	}
	/** 游戏世界保留正式放置和快照组件语义，但夹具提供动态 Recast 数据，路径在真实地图验证。 */
	UWorld* World()
	{
		const auto Settings = UWorld::InitializationValues().AllowAudioPlayback(false).CreatePhysicsScene(true)
			.CreateNavigation(true).CreateAISystem(false).ShouldSimulatePhysics(false);
		auto* W = UWorld::CreateWorld(EWorldType::Game, false, NAME_None, nullptr, true, ERHIFeatureLevel::Num, &Settings);
		GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(W);
        // 夹具显式建立 Recast 数据，允许真实梯子注册/注销请求刷新，实际路径留给地图测试。
        auto* Navigation=FNavigationSystem::GetCurrent<UNavigationSystemV1>(W);
        check(Navigation && Navigation->GetDefaultNavDataInstance(FNavigationSystem::Create));
		return W;
	}
	void Complete(ACastleBuildingBase* B)
	{
		if (B->AssemblyFlight->bIsPlaying) { B->AssemblyFlight->TickComponent(100.0f, LEVELTICK_All, nullptr); }
		if (IsValid(B) && B->BuildingMerge->bIsPlaying) { B->BuildingMerge->TickComponent(100.0f, LEVELTICK_All, nullptr); }
	}
}

/** 正式蓝图全量提取：各角色数量和覆盖格关系必须适用于水平、垂直与90度旋转。 */
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCastlePCGSemanticsTest, "MovingCastle.Castle.PCG.FormalBlueprintSemantics",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FCastlePCGSemanticsTest::RunTest(const FString& Parameters)
{
	UWorld* World = CastlePCGTests::World();
	ON_SCOPE_EXIT { World->DestroyWorld(false); GEngine->DestroyWorldContext(World); };
	auto* Board = World->SpawnActor<ACastleBoard>();
	for (const TCHAR* Family : {TEXT("NormalRoom"),TEXT("ArcherTower"),TEXT("CannonTower"),TEXT("Farm"),TEXT("ShieldTower"),TEXT("BalloonTower"),TEXT("BeeHive")})
	{
		const FString Path = FString::Printf(TEXT("/Game/MovingCastle/Data/Buildings/DA_%s.DA_%s"), Family, Family);
		auto* Definition = LoadObject<UCastleBuildingDefinition>(nullptr, *Path);
		if (!TestNotNull(Path, Definition)) { return false; }
		for (const auto& Level : Definition->Levels)
		{
			for (const bool bVertical : {false,true})
			{
				if (bVertical && !Level.VerticalBuildingClass) { continue; }
				for (const bool bRotated : {false,true})
				{
					const FIntVector Shape = Level.Level == 1 || Level.Level == 5 ? FIntVector(1,1,1) : (Level.Level == 2
						? (bVertical ? FIntVector(1,1,2) : FIntVector(2,1,1))
						: (Level.Level == 3 ? (bVertical ? FIntVector(2,1,2) : FIntVector(2,2,1)) : FIntVector(2,2,2)));
					TArray<FIntVector> Cells;
					for(int32 X=0;X<Shape.X;++X) for(int32 Y=0;Y<Shape.Y;++Y) for(int32 Z=0;Z<Shape.Z;++Z)
					{ Cells.Add(bRotated ? FIntVector(Y,X,Z) : FIntVector(X,Y,Z)); }
					FCastleBuildingDescriptor Card;
					FText Reason;
					Definition->CreateDescriptor(Level.Level, ECastleTileColor::Red, ECastleItemRarity::Rare, Card, Reason);
					auto* Building = World->SpawnActor<ACastleBuildingBase>(bVertical ? Level.VerticalBuildingClass : Level.BuildingClass);
					if (!TestNotNull(TEXT("正式蓝图实例"), Building)) { return false; }
					if (!TestTrue(TEXT("初始化正式占格"), Building->InitializeBuilding(Card, Cells))) { return false; }
					if (Definition->BuildingType == ECastleBuildingType::ShieldTower)
					{
						// 七个现有 BP（含五级）都必须读取本族正式装配，不能只通过旧几何提取的断言。
						const UCastleHachimisV4Layout* Layout = Building->HachimisLayout;
						if (!TestNotNull(Building->GetClass()->GetPathName() + TEXT(" 的盾塔 V4 装配"), Layout)) { return false; }
						TestEqual(TEXT("盾塔使用本族装配"), Layout->Family, FName(TEXT("Shield")));
						TestEqual(TEXT("盾塔每层每个外侧格面都绑定作者墙位"), Layout->Walls.Num(), 2 * (Shape.X + Shape.Y) * Shape.Z);
						for (const FCastleV4WallSlot& Wall : Layout->Walls)
						{
							const TCHAR* Kind = (Wall.Facing.X == 0 ? Shape.X : Shape.Y) == 1 ? TEXT("Bay") : TEXT("Edge");
							const FName Expected(*FString::Printf(TEXT("Shield_L%d_%s"), Level.Level, Kind));
							if (!TestNotNull(Wall.Node.ToString(), Wall.Kit.Get())) { return false; }
							TestEqual(Wall.Node.ToString() + TEXT(" 使用本级与本跨度的墙套件"), Wall.Kit->WallKey, Expected);
						}
					}
					Building->SetActorRotation(FRotator(0,bRotated ? 90 : 0,0));
					Building->SetActorLocation(FVector(bRotated ? (Shape.Y-1)*Board->CellSize*0.5 : (Shape.X-1)*Board->CellSize*0.5,
						bRotated ? (Shape.X-1)*Board->CellSize*0.5 : (Shape.Y-1)*Board->CellSize*0.5, Board->WorldBaseHeight - 280.0));
					TArray<FCastlePCGPartAnnotation> Parts;
					FString Error;
					if (!TestTrue(TEXT("提取正式语义"), CastlePCGSemantics::Extract(Building,Board,Parts,Error))) { AddError(Error); return false; }
					int32 Roof=0,Slab=0,Rail=0,Double=0;
					for (const auto& Part : Parts)
					{
						Roof += Part.Role == ECastlePCGPartRole::Roof;
						Slab += Part.Role == ECastlePCGPartRole::TopCeilingSlab;
						Rail += Part.Role == ECastlePCGPartRole::PerimeterRailing;
						Double += Part.Role == ECastlePCGPartRole::PerimeterRailing && Part.CoveredCellOffsets.Num()==2;
						for (const auto& Cell : Part.CoveredCellOffsets) { TestTrue(TEXT("语义覆盖格必须属于建筑"),Cells.Contains(Cell)); }
					}
					if (const UCastleHachimisV4Layout* Layout = Building->HachimisLayout)
					{
						TestEqual(TEXT("工艺分件逐一对应作者节点"), Parts.Num(), Layout->Parts.Num());
						TestEqual(TEXT("保持作者占格"), Layout->Grid, Shape);
						TestEqual(TEXT("所有墙位拆件都映射到单一外侧格面"), Double, 0);
						TSet<FIntVector> RoofCells;
						for (const auto& Part : Parts)
						{
							if (Part.Role == ECastlePCGPartRole::Roof) { RoofCells.Append(Part.CoveredCellOffsets); }
						}
						TestEqual(TEXT("屋面覆盖每个实际顶层格"), RoofCells.Num(), Layout->bChassisOnly ? 0 : Shape.X * Shape.Y);
						TestEqual(TEXT("仅双层作者造型含内楼板"), Slab > 0, Shape.Z == 2);
						TestEqual(TEXT("墙节点数量供给"), Rail > 0, !Layout->bChassisOnly);
					}
					else
					{
						const bool bFlat = FString(Family)==TEXT("NormalRoom");
						const int32 TopCount = Shape.X*Shape.Y;
						TestEqual(TEXT("屋顶数量对应每个顶层格"),Roof,FString(Family)==TEXT("NormalRoom") ? 0 : TopCount);
						TestEqual(TEXT("平板数量含内部层和封闭顶层"),Slab,Shape.X*Shape.Y*(Shape.Z-1)+(bFlat ? TopCount:0));
						TestEqual(TEXT("跨格护栏只出现在水平二级和四级"),Double,(!bVertical && (Level.Level==2 || Level.Level==4)) ? 1:0);
						const int32 ExpectedRails = Level.Level==1 ? 0 : (bVertical ? (Level.Level==2?4:8) : (Level.Level==2?3:(Level.Level==3?4:11)));
						TestEqual(TEXT("正式模型护栏数精确对应等级结构"),Rail,ExpectedRails);
					}
					if (Level.Level==1 && !bRotated)
					{
						auto* Tagged=CastChecked<UStaticMeshComponent>(Parts[0].Component);
						Tagged->ComponentTags.Add(TEXT("PCGRole=InvalidRole"));
						TArray<FCastlePCGPartAnnotation> InvalidParts;
						TestFalse(TEXT("非法显式标签拒绝整轮提取"),CastlePCGSemantics::Extract(Building,Board,InvalidParts,Error));
						TestTrue(TEXT("标签错误包含建筑与组件名"),Error.Contains(Building->GetPathName())&&Error.Contains(Tagged->GetName()));
						TestEqual(TEXT("失败不提交部分标注"),InvalidParts.Num(),0);
						Tagged->ComponentTags.Remove(TEXT("PCGRole=InvalidRole"));
					}
					if (!bRotated) { AddInfo(FString::Printf(TEXT("PCG统计 %s Roof=%d Slab=%d Railing=%d Double=%d"),*Building->GetClass()->GetName(),Roof,Slab,Rail,Double)); }
					Building->Destroy();
				}
			}
		}
	}
	return true;
}

/** 塔和普通房共用层界择梯。从正式规则集读取，覆写的纯数据不会触碰世界。 */
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCastlePCGRuleTest, "MovingCastle.Castle.PCG.RuleEvaluation",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FCastlePCGRuleTest::RunTest(const FString& Parameters)
{
	UCastlePCGRuleSetDataAsset* Config = DuplicateObject(CastlePCGTests::Rules(nullptr), GetTransientPackage());
	if (!TestNotNull(TEXT("正式规则集"), Config)) { return false; }
	UObject* Noise = NewObject<UCastleDeterministicPCGNoise>();
	const FIntVector A(0, 0, 0), B(1, 0, 0), Up(0, 0, 1);
	FString Error;
	auto CheckSelection = [&](const FCastlePCGSemanticField& Field, const FIntVector& Selected)
	{
		int32 Ladders = 0;
		for (const auto& Entry : Field.VerticalInterfaces) { Ladders += Entry.Value.State == ECastlePCGVertical::Ladder; }
		TestEqual(TEXT("一对上下分量恰好一个梯井"), Ladders, 1);
		TestTrue(TEXT("层界在期望的格有梯"), Field.VerticalInterfaces.FindChecked(Selected).State == ECastlePCGVertical::Ladder);
		TestTrue(TEXT("上格只在选中的层界开洞"), Field.Cells.FindChecked(Selected + Up).Deck == ECastlePCGDeck::Hatch);
	};

	// 共用 BuildingRoot 模拟上下各一座横跨两格的功能塔。
	TMap<FIntVector, FCastlePCGBoardCell> Towers;
	for (const FIntVector& Cell : {A, B, A + Up, B + Up})
	{
		FCastlePCGBoardCell& Entry = Towers.Add(Cell);
		Entry.BuildingRoot = FIntVector(0, 0, Cell.Z);
		Entry.Color = ECastleTileColor::Red;
		Entry.BuildingType = ECastleBuildingType::Farm;
	}
	FCastlePCGSemanticField Field;
	if (!Config->Solve(FCastlePCGBoardQuery(Towers, *Config, Noise, 0, 0), Field, Error)) { AddError(Error); return false; }
	CheckSelection(Field, A);

	// 四个独立房各自使用自己的根格。每层同色联通，仍应只择一个梯位。
	const UCastleHachimisV4Layout* Room = Config->RoomExamples.FindRef(TEXT("L1"));
	if (!TestNotNull(TEXT("正式 L1 房模型"), Room)) { return false; }
	TMap<FIntVector, FCastlePCGBoardCell> Rooms;
	TMap<FIntVector, FCastlePCGBoardCell> ReverseRooms;
	const TArray<FIntVector> Order{A, B, A + Up, B + Up};
	for (const FIntVector& Cell : Order) { Rooms.Add(Cell, {Cell, Room, ECastleTileColor::Red, ECastleBuildingType::NormalRoom, 0.0, true}); }
	for (int32 Index = Order.Num() - 1; Index >= 0; --Index) { ReverseRooms.Add(Order[Index], Rooms.FindChecked(Order[Index])); }
	if (!Config->Solve(FCastlePCGBoardQuery(Rooms, *Config, Noise, 0, 0), Field, Error)) { AddError(Error); return false; }
	CheckSelection(Field, A);
	TestTrue(TEXT("同色房合并底盘与双包边"), Field.Cells.FindChecked(B).Deck == ECastlePCGDeck::Merged
		&& Field.SideFaces.FindChecked({A, ECastlePCGFace::PositiveX}).State == ECastlePCGSide::MergedOpen);

	int32 Seed = INDEX_NONE;
	for (int32 Candidate = 0; Candidate < 64; ++Candidate)
	{
		const FName Channel = Config->LadderSelectionNoiseChannel;
		if (UCastleDeterministicPCGNoise::SampleNoiseValue(Candidate, B, Channel)
			> UCastleDeterministicPCGNoise::SampleNoiseValue(Candidate, A, Channel))
		{
			Seed = Candidate;
			break;
		}
	}
	if (!TestTrue(TEXT("选到明确偏好次格的确定性种子"), Seed != INDEX_NONE)) { return false; }
	Config->bUseNoiseForLadderCellSelection = true;
	if (!Config->Solve(FCastlePCGBoardQuery(Rooms, *Config, Noise, Seed, 0), Field, Error)) { AddError(Error); return false; }
	CheckSelection(Field, B);
	FCastlePCGSemanticField ReverseField;
	if (!Config->Solve(FCastlePCGBoardQuery(ReverseRooms, *Config, Noise, Seed, 0), ReverseField, Error)) { AddError(Error); return false; }
	CheckSelection(ReverseField, B);
	TestEqual(TEXT("不同占用插入顺序保持相同梯向"), ReverseField.VerticalInterfaces.FindChecked(B).BoardYaw,
		Field.VerticalInterfaces.FindChecked(B).BoardYaw);

	Rooms.FindChecked(B).Color = ECastleTileColor::Blue;
	if (!Config->Solve(FCastlePCGBoardQuery(Rooms, *Config, Noise, Seed, 0), Field, Error)) { AddError(Error); return false; }
	const auto& Shared = Field.SideFaces.FindChecked({A, ECastlePCGFace::PositiveX});
	const auto& FarSide = Field.SideFaces.FindChecked({B, ECastlePCGFace::NegativeX});
	TestTrue(TEXT("异色同功能保留带洞共享墙，归坐标较小侧"), Shared.State == ECastlePCGSide::OpenDoor
		&& Shared.bOwnsWall && FarSide.State == ECastlePCGSide::OpenDoor && !FarSide.bOwnsWall);
	Rooms.FindChecked(B).BuildingType = ECastleBuildingType::Farm;
	if (!Config->Solve(FCastlePCGBoardQuery(Rooms, *Config, Noise, Seed, 0), Field, Error)) { AddError(Error); return false; }
	TestTrue(TEXT("异色异功能按闭墙求解"), Field.SideFaces.FindChecked({A, ECastlePCGFace::PositiveX}).State == ECastlePCGSide::Closed);
	TestTrue(TEXT("异色异功能交界不产生梯子"), Field.VerticalInterfaces.FindChecked(B).State == ECastlePCGVertical::Closed);
	return true;
}

namespace CastlePCGTests
{
	/** 纯数据夹具通过正式定义取作者布局，避免用手造尺寸替代 V4 的内梯和家具。 */
	const UCastleHachimisV4Layout* FarmLayout(int32 Level, bool bVertical)
	{
		const auto* Farm = LoadObject<UCastleBuildingDefinition>(nullptr, TEXT("/Game/MovingCastle/Data/Buildings/DA_Farm.DA_Farm"));
		const FCastleBuildingLevelDefinition* Entry = Farm ? Farm->FindLevel(Level) : nullptr;
		const auto* BuildingClass = Entry ? (bVertical ? Entry->VerticalBuildingClass.Get() : Entry->BuildingClass.Get()) : nullptr;
		return BuildingClass ? BuildingClass->GetDefaultObject<ACastleBuildingBase>()->HachimisLayout.Get() : nullptr;
	}

	/** 用资产原始数据独立核对结果，禁止调用被测求解器的净空判定。 */
	bool ClearsLadder(const FBox& Opening, const FTransform& IncomingFrame, const FCastleV4Hatch& Outgoing,
		const FTransform& OutgoingFrame)
	{
		const FBox Clearance = Opening.TransformBy(IncomingFrame.ToMatrixWithScale()).ExpandBy(FVector(35.0, 35.0, 0.0));
		return !Clearance.IsInsideOrOnXY(OutgoingFrame.TransformPosition(Outgoing.BottomStand))
			&& !Clearance.IsInsideOrOnXY(OutgoingFrame.TransformPosition(Outgoing.LadderBottom));
	}

	FTransform LadderFrame(const FCastlePCGVerticalSpec& Stair)
	{
		return FTransform(FRotator(0.0, Stair.BoardYaw, 0.0));
	}
}

/** 同列不同楼层与布局插入顺序都使用同一套净空和决胜规则。 */
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCastlePCGStackedLadderColumns, "MovingCastle.Castle.PCG.StackedLadder.Columns",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FCastlePCGStackedLadderColumns::RunTest(const FString& Parameters)
{
	using namespace CastlePCGTests;
	const auto* Config = Rules(nullptr);
	if (!TestNotNull(TEXT("正式规则集"), Config)) { return false; }
	const auto* Farm = FarmLayout(1, false);
	const UCastleHachimisV4Layout* Room = Config->RoomExamples.FindRef(TEXT("L1"));
	if (!TestNotNull(TEXT("一级农田布局"), Farm) || !TestNotNull(TEXT("一级普通房布局"), Room)) { return false; }
	UObject* Noise = NewObject<UCastleDeterministicPCGNoise>();
	FString Error;
	const FIntVector Up = FCastlePCGBoardQuery::Up;
	auto CheckStack = [&](const TCHAR* Name, TConstArrayView<const UCastleHachimisV4Layout*> Layouts)
	{
		TMap<FIntVector, FCastlePCGBoardCell> Cells, Reversed;
		for (int32 Z = 0; Z < Layouts.Num(); ++Z)
		{
			const FIntVector Cell = Up * Z;
			Cells.Add(Cell, {Cell, Layouts[Z], ECastleTileColor::Red, ECastleBuildingType::Farm, 0.0, Layouts[Z] == Room});
		}
		for (int32 Z = Layouts.Num() - 1; Z >= 0; --Z) { Reversed.Add(Up * Z, Cells.FindChecked(Up * Z)); }
		FCastlePCGSemanticField Field, ReverseField;
		const FCastlePCGBoardQuery Query(Cells, *Config, Noise, 0, 0);
		if (!Config->Solve(Query, Field, Error)
			|| !Config->Solve(FCastlePCGBoardQuery(Reversed, *Config, Noise, 0, 0), ReverseField, Error))
		{
			AddError(FString::Printf(TEXT("%s：%s"), Name, *Error));
			return false;
		}
		TestTrue(FString(Name) + TEXT(" 通过全盘语义域校验"), CastlePCGSemantics::ValidateDomains(Query, Field, true, true, Error));
		TestEqual(FString(Name) + TEXT(" 每道层界均有梯"), Field.VerticalInterfaces.Num(), Layouts.Num() - 1);
		for (int32 Z = 0; Z < Layouts.Num() - 1; ++Z)
		{
			const FIntVector Cell = Up * Z;
			const auto* Stair = Field.VerticalInterfaces.Find(Cell);
			const auto* ReverseStair = ReverseField.VerticalInterfaces.Find(Cell);
			if (!TestTrue(FString(Name) + TEXT(" 已启用层界"),
				Stair && ReverseStair && Stair->State == ECastlePCGVertical::Ladder)) { return false; }
			TestEqual(FString(Name) + TEXT(" 反向插入保持梯向"), ReverseStair->BoardYaw, Stair->BoardYaw);
			if (Z == 0) { continue; }
			const auto& Below = Field.VerticalInterfaces.FindChecked(Cell - Up);
			const FCastleV4Hatch Incoming = Below.Kit ? Below.Kit->Hatch : CastleLegacyPCG::LadderHatch(Query.GetLayerHeight());
			const FCastleV4Hatch Outgoing = Stair->Kit ? Stair->Kit->Hatch : CastleLegacyPCG::LadderHatch(Query.GetLayerHeight());
			TestTrue(FString(Name) + TEXT(" 相邻外梯两处下端均在 35 cm 净空外"),
				ClearsLadder(Incoming.Opening, LadderFrame(Below), Outgoing, LadderFrame(*Stair)));
		}
		if (Layouts.Num() >= 3 && Algo::AllOf(Layouts, [Room](const auto* Layout) { return Layout == Room; }))
		{
			const int32 TopStair = Layouts.Num() - 2;
			TestEqual(TEXT("普通房顶梯避开上层家具并保持 0°"), Field.VerticalInterfaces.FindChecked(Up * TopStair).BoardYaw, 0.0);
			TestEqual(TEXT("普通房顶梯下方旋转至第一个可行家具象限"),
				Field.VerticalInterfaces.FindChecked(Up * (TopStair - 1)).BoardYaw, 180.0);
			if (Layouts.Num() == 4)
			{
				TestEqual(TEXT("四层普通房只旋转中间外梯"), Field.VerticalInterfaces.FindChecked(FIntVector::ZeroValue).BoardYaw, 0.0);
			}
		}
		if (Algo::AllOf(Layouts, [Farm](const auto* Layout) { return Layout == Farm; }))
		{
			for (int32 Z = 0; Z < Layouts.Num() - 1; ++Z)
			{
				TestEqual(TEXT("功能塔最少旋转且由列底字典序决胜"),
					Field.VerticalInterfaces.FindChecked(Up * Z).BoardYaw, Z % 2 ? 90.0 : 0.0);
			}
		}
		return true;
	};
	for (int32 Layers = 2; Layers <= 9; ++Layers)
	{
		TArray<const UCastleHachimisV4Layout*> TowerStack;
		TowerStack.Init(Farm, Layers);
		if (!CheckStack(*FString::Printf(TEXT("%d 层单格功能塔"), Layers), TowerStack)) { return false; }
	}
	const UCastleHachimisV4Layout* ThreeRooms[] = {Room, Room, Room};
	const UCastleHachimisV4Layout* FourRooms[] = {Room, Room, Room, Room};
	const UCastleHachimisV4Layout* TowerBelow[] = {Farm, Room, Room};
	const UCastleHachimisV4Layout* TowerAbove[] = {Room, Room, Farm};
	const UCastleHachimisV4Layout* MixedLegacy[] = {nullptr, Room, Farm, nullptr};
	if (!CheckStack(TEXT("三层普通房"), ThreeRooms) || !CheckStack(TEXT("四层普通房"), FourRooms)
		|| !CheckStack(TEXT("塔→房→房"), TowerBelow) || !CheckStack(TEXT("房→房→塔"), TowerAbove)
		|| !CheckStack(TEXT("旧占位与 V4 混接"), MixedLegacy)) { return false; }

	// 记录实际家具归属，并分别用纵向三级、旋转纵向三级、四级木构求解跨格四层房。
	const FName Forms[] = {TEXT("L2V"), TEXT("L3V"), TEXT("L4")};
	for (const FName Form : Forms)
	{
		const UCastleHachimisV4Layout* Sample = Config->RoomExamples.FindRef(Form);
		if (!TestNotNull(Form.ToString(), Sample)) { return false; }
		for (const FCastleV4Part& Part : Sample->Parts)
		{
			if (Part.Group != TEXT("Furniture")) { continue; }
			if (!TestNotNull(Part.Node.ToString(), Part.Mesh.Get())) { return false; }
			const FIntVector Owner = CastlePCGSemantics::RoomFramePartOwner(*Sample, Part);
			const FVector Local = Part.Local.TransformPosition(Part.Mesh->GetBoundingBox().GetCenter()) - Sample->CellBottom(Owner);
			const int32 Quarter = Local.Y >= 0.0 ? (Local.X >= 0.0 ? 0 : 1) : (Local.X < 0.0 ? 2 : 3);
			AddInfo(FString::Printf(TEXT("%s 家具 %s：作者格 %s，格内 XY=(%.1f, %.1f)，象限 %d°"),
				*Form.ToString(), *Part.Node.ToString(), *Owner.ToString(), Local.X, Local.Y, Quarter * 90));
		}
		for (const bool bTurn : {false, true})
		{
			if (bTurn && Form != TEXT("L3V")) { continue; }
			TMap<FIntVector, FCastlePCGBoardCell> Cells;
			for (int32 X = 0; X < Sample->Grid.X; ++X)
			for (int32 Y = 0; Y < Sample->Grid.Y; ++Y)
			for (int32 Z = 0; Z < 4; ++Z)
			{
				const FIntVector Cell = bTurn ? FIntVector(Y, X, Z) : FIntVector(X, Y, Z);
				Cells.Add(Cell, {Cell, Room, ECastleTileColor::Red, ECastleBuildingType::NormalRoom, 0.0, true});
			}
			FCastlePCGSemanticField Field;
			if (!Config->Solve(FCastlePCGBoardQuery(Cells, *Config, Noise, 0, 0), Field, Error))
			{
				AddError(FString::Printf(TEXT("四层 %s 木构（旋转=%d）：%s"), *Form.ToString(), bTurn, *Error));
				return false;
			}
			const auto& Frame = Field.Cells.FindChecked(FIntVector::ZeroValue).RoomFrame;
			TestTrue(TEXT("梯井所在框架使用预期实际木构"), Frame.Layout == Sample && Frame.bTurn == bTurn);
		}
	}
	return true;
}

/** 外梯上下两侧都要避开旋转后的双层造型内梯，非法结果由规则域拒绝。 */
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCastlePCGStackedInternalLadder, "MovingCastle.Castle.PCG.StackedLadder.InternalAndValidation",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FCastlePCGStackedInternalLadder::RunTest(const FString& Parameters)
{
	using namespace CastlePCGTests;
	const auto* Config = Rules(nullptr);
	const auto* Farm = FarmLayout(1, false);
	if (!TestNotNull(TEXT("正式规则集"), Config) || !TestNotNull(TEXT("一级农田布局"), Farm)) { return false; }
	UObject* Noise = NewObject<UCastleDeterministicPCGNoise>();
	const FIntVector Up = FCastlePCGBoardQuery::Up;
	FString Error;
	for (const int32 Level : {2, 3, 4})
	for (const bool bRotate : {false, true})
	for (const bool bDoubleAbove : {false, true})
	{
		const UCastleHachimisV4Layout* Double = FarmLayout(Level, Level < 4);
		if (!TestNotNull(TEXT("正式双层农田布局"), Double)) { return false; }
		const FIntVector Start = bDoubleAbove ? Up : FIntVector::ZeroValue;
		const double Yaw = bRotate ? 90.0 : 0.0;
		const FIntVector LocalOwner(Double->InternalHatch.BottomStand.X > 0.0 ? Double->Grid.X - 1 : 0,
			Double->InternalHatch.BottomStand.Y > 0.0 ? Double->Grid.Y - 1 : 0, 0);
		TMap<FIntVector, FCastlePCGBoardCell> Cells;
		FIntVector Root = Start;
		FIntVector InternalBottom = Start;
		for (int32 X = 0; X < Double->Grid.X; ++X)
		for (int32 Y = 0; Y < Double->Grid.Y; ++Y)
		for (int32 Z = 0; Z < Double->Grid.Z; ++Z)
		{
			const FIntVector Local(X, Y, Z);
			const FIntVector Cell = Start + (bRotate ? FIntVector(-Y, X, Z) : Local);
			Root = Root.ComponentMin(Cell);
			Cells.Add(Cell, {Start, Double, ECastleTileColor::Red, ECastleBuildingType::Farm, Yaw, false, FTransform(FRotator(0, -Yaw, 0), Double->CellBottom(Local))});
			if (Local == LocalOwner) { InternalBottom = Cell; }
		}
		for (auto& Entry : Cells) { Entry.Value.BuildingRoot = Root; }
		const FIntVector Single = bDoubleAbove ? InternalBottom - Up : InternalBottom + Up * 2;
		Cells.Add(Single, {Single, Farm, ECastleTileColor::Red, ECastleBuildingType::Farm, Yaw});
		const FIntVector StairCell = bDoubleAbove ? Single : Single - Up;
		const FCastlePCGBoardQuery Query(Cells, *Config, Noise, 0, 0);
		FCastlePCGSemanticField Field;
		if (!Config->Solve(Query, Field, Error)) { AddError(Error); return false; }
		const FCastlePCGVerticalSpec* Stair = Field.VerticalInterfaces.Find(StairCell);
		if (!TestTrue(TEXT("双层造型接出有效外梯"), Stair && Stair->State == ECastlePCGVertical::Ladder && Stair->Kit)) { return false; }
		const FIntVector InternalCell = bDoubleAbove ? InternalBottom : InternalBottom + Up;
		const FTransform InternalFrame = Cells.FindChecked(InternalCell).CellInBuilding.Inverse();
		TestTrue(FString::Printf(TEXT("%s 双层建筑在%s、旋转=%d，内外梯留足净空"),
			*Double->Form.ToString(), bDoubleAbove ? TEXT("上") : TEXT("下"), bRotate),
			bDoubleAbove
				? ClearsLadder(Stair->Kit->Hatch.Opening, LadderFrame(*Stair), Double->InternalHatch, InternalFrame)
				: ClearsLadder(Double->InternalHatch.Opening, InternalFrame, Stair->Kit->Hatch, LadderFrame(*Stair)));
	}

	TMap<FIntVector, FCastlePCGBoardCell> Stack;
	for (int32 Z = 0; Z < 3; ++Z) { Stack.Add(Up * Z, {Up * Z, Farm, ECastleTileColor::Red, ECastleBuildingType::Farm}); }
	const FCastlePCGBoardQuery Query(Stack, *Config, Noise, 0, 0);
	FCastlePCGSemanticField Field;
	if (!Config->Solve(Query, Field, Error)) { AddError(Error); return false; }
	auto& Broken = Field.VerticalInterfaces.FindChecked(Up);
	Broken.BoardYaw = Field.VerticalInterfaces.FindChecked(FIntVector::ZeroValue).BoardYaw;
	TestFalse(TEXT("人工令邻梯同向时规则域拒绝"), CastlePCGSemantics::ValidateDomains(Query, Field, true, true, Error));
	TestTrue(TEXT("净空错误包含冲突格和套件路径"), Error.Contains(Up.ToString())
		&& Error.Contains(Broken.Kit->GetPathName()) && Error.Contains(TEXT("35 cm")));
	auto* InvalidKit = DuplicateObject(Broken.Kit, GetTransientPackage());
	InvalidKit->Hatch.Opening.Min.X = std::numeric_limits<double>::quiet_NaN();
	Broken.Kit = InvalidKit;
	TestFalse(TEXT("含 NaN 的开口被规则域拒绝"), CastlePCGSemantics::ValidateDomains(Query, Field, true, true, Error));
	TestTrue(TEXT("非法开口错误包含格、套件和原因"), Error.Contains(Up.ToString())
		&& Error.Contains(InvalidKit->GetPathName()) && Error.Contains(TEXT("开口")));
	Broken.Kit = nullptr;
	TestFalse(TEXT("V4 外梯缺少正式套件时拒绝"), CastlePCGSemantics::ValidateDomains(Query, Field, true, true, Error));
	TestTrue(TEXT("缺少正式套件时报告布局资产"), Error.Contains(Farm->GetPathName()));
	return true;
}
/** 正式棋盘放置/移除验证唯一梯子、双格护栏局部替换和动画中连续撤回的精确复原。 */
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCastlePCGRuntimeTest, "MovingCastle.Castle.PCG.ReversiblePlacement",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FCastlePCGRuntimeTest::RunTest(const FString& Parameters)
{
	UWorld* World=CastlePCGTests::World();
	ON_SCOPE_EXIT {World->DestroyWorld(false);GEngine->DestroyWorldContext(World);};
	auto* Board=World->SpawnActor<ACastleBoard>();
	Board->GridSize=FIntVector(6,6,4);
	Board->PCGRuleSet=CastlePCGTests::Rules(Board);
	auto* Definition=LoadObject<UCastleBuildingDefinition>(nullptr,TEXT("/Game/MovingCastle/Data/Buildings/DA_ArcherTower.DA_ArcherTower"));
	auto* Normal=LoadObject<UCastleBuildingDefinition>(nullptr,TEXT("/Game/MovingCastle/Data/Buildings/DA_NormalRoom.DA_NormalRoom"));
	Board->BuildingDefinitions={Definition,Normal};
	FCastleGroundGenerationResult Ground;
	for(int32 X=0;X<6;++X)for(int32 Y=0;Y<6;++Y){FCastleGroundCell C;C.Coordinate=FIntVector(X,Y,0);C.Color=ECastleTileColor::Red;Ground.Cells.Add(C);}
	FText Reason;
	if(!TestTrue(TEXT("正式地面配置"),Board->ApplyGroundGenerationResult(Ground,Reason))){AddError(Reason.ToString());return false;}
	FCastleBuildingDescriptor Card;
	Definition->CreateDescriptor(3,ECastleTileColor::Red,ECastleItemRarity::Rare,Card,Reason);
	auto* Lower=Board->PlaceBuilding(FIntVector::ZeroValue,Card,false,Reason);
	if(!TestNotNull(TEXT("放置四格下层"),Lower)){AddError(Reason.ToString());return false;}
	CastlePCGTests::Complete(Lower);
	CastlePCGTests::Complete(Lower);
	TArray<UStaticMeshComponent*> Initial;
	Lower->GetComponents(Initial);
	TMap<UStaticMeshComponent*,bool> Visibility;
	for(auto* Mesh:Initial){Visibility.Add(Mesh,Mesh->IsVisible());}
	Card.Rarity = ECastleItemRarity::Epic;
	auto* Upper=Board->PlaceBuilding(FIntVector(0,0,1),Card,false,Reason);
	if(!TestNotNull(TEXT("同色四格上层"),Upper)){AddError(Reason.ToString());return false;}
	TArray<FCastleActiveLadderConnection> Ladders;
	auto* PCG=World->GetSubsystem<UCastleBuildingPCGSubsystem>();
	PCG->GetActiveLadderConnections(Board,Ladders);
	TestEqual(TEXT("上层飞入中不改变下层"),Ladders.Num(),0);
	CastlePCGTests::Complete(Upper);
	PCG->GetActiveLadderConnections(Board,Ladders);
	TestEqual(TEXT("四重合格只一把梯子"),Ladders.Num(),1);
	if(Ladders.Num()!=1){return false;}
	TestEqual(TEXT("确定性默认选择首格"),Ladders[0].LowerCell,FIntVector::ZeroValue);
	TestTrue(TEXT("梯子顶面精确高560厘米"),FMath::IsNearlyEqual(Ladders[0].TopWorldLocation.Z-Ladders[0].BottomWorldLocation.Z,560.0,0.01));
	TestTrue(TEXT("PCG变化走原生StartChange"),Lower->BuildingMerge->bIsPlaying);
	const FString Applied=Lower->BuildingPCG->GetAppliedKey();
	FString Error;
	TestTrue(TEXT("同一布局幂等重算"),PCG->Recompute(Board,FVector::ZeroVector,Error));
	TestEqual(TEXT("幂等重算不改目标"),Lower->BuildingPCG->GetAppliedKey(),Applied);
	// 视觉过渡与已登记的玩法 Link 独立。非法时长只使过渡失败，最终视觉签名仍提交。
	const UCastleLadderLinkComponent* PriorLink = Lower->FindComponentByClass<UCastleLadderLinkComponent>();
	const FString GameplayKey = Lower->BuildingPCG->GetAppliedGameplayKey();
	const double Duration = Lower->BuildingMerge->Duration;
	Lower->BuildingMerge->Duration = 0.0;
	AddExpectedError(TEXT("零件合并失败：动画时长"), EAutomationExpectedErrorFlags::Contains, 1);
	AddExpectedError(TEXT("的建筑 PCG 视觉过渡失败"), EAutomationExpectedErrorFlags::Contains, 1);
	FCastlePCGVisualPlan VisualPlan;
	VisualPlan.Key = TEXT("RestoredOriginalVisuals");
	Lower->BuildingPCG->ApplyVisual(*Board, VisualPlan, FVector::ZeroVector, false);
	Lower->BuildingMerge->Duration = Duration;
	TestEqual(TEXT("过渡失败推进视觉键"), Lower->BuildingPCG->GetAppliedVisualKey(), VisualPlan.Key);
	TestEqual(TEXT("过渡失败保留玩法键"), Lower->BuildingPCG->GetAppliedGameplayKey(), GameplayKey);
	TestTrue(TEXT("目标失败保留登记过的原梯组件"), PriorLink && PriorLink == Lower->FindComponentByClass<UCastleLadderLinkComponent>()
		&& PriorLink->GetId().IsValid());
	// 用恢复后的原状态撤回上层，检查最终显隐和导航组件全部复原。
	TestTrue(TEXT("动画中删除上层"),Board->RemoveBuilding(Upper,Reason));
	CastlePCGTests::Complete(Lower);
	PCG->GetActiveLadderConnections(Board,Ladders);
	TestEqual(TEXT("撤回后无残留梯子"),Ladders.Num(),0);
	for(const auto& Pair:Visibility){TestEqual(TEXT("原组件显隐100%恢复"),Pair.Key->IsVisible(),Pair.Value);}
	TArray<UStaticMeshComponent*> After;Lower->GetComponents(After);
	TestEqual(TEXT("撤回不残留动态或快照网格"),After.Num(),Initial.Num());
	Board->RemoveBuilding(Lower,Reason);

	Definition->CreateDescriptor(2,ECastleTileColor::Red,ECastleItemRarity::Rare,Card,Reason);
	Lower=Board->PlaceBuilding(FIntVector(2,2,0),Card,false,Reason);
	if(!TestNotNull(TEXT("双格护栏建筑"),Lower)){return false;}
	CastlePCGTests::Complete(Lower);
	TestTrue(TEXT("显式提取原件缓存"),Lower->BuildingPCG->CacheOriginalParts(Board,Error));
	const auto& Parts = Lower->BuildingPCG->GetOriginalParts();
	const auto* Side = Parts.FindByPredicate([](const FCastlePCGPartAnnotation& Part)
	{
		return Part.Role == ECastlePCGPartRole::PerimeterRailing && Part.BoardFacing == ECastlePCGFace::PositiveY;
	});
	if (!TestNotNull(TEXT("找到一侧的独立作者墙位"), Side)) { return false; }
	const FIntVector WorldCell = FIntVector(2,2,0) + Side->LocalCellOffset;
	const auto* OtherSide = Parts.FindByPredicate([&](const FCastlePCGPartAnnotation& Part)
	{
		return Part.Role == Side->Role && Part.BoardFacing == Side->BoardFacing && Part.LocalCellOffset != Side->LocalCellOffset;
	});
	if (!TestNotNull(TEXT("同面另有独立墙位"), OtherSide)) { return false; }
	Normal->CreateDescriptor(1, ECastleTileColor::Red, ECastleItemRarity::None, Card, Reason);
	Upper = Board->PlaceBuilding(WorldCell + FIntVector(0,1,0), Card, false, Reason);
	if (!TestNotNull(TEXT("只连同面的一半"), Upper)) { AddError(Reason.ToString()); return false; }
	CastlePCGTests::Complete(Upper);
	CastlePCGTests::Complete(Lower);
	TestFalse(TEXT("只隐藏相邻格的原闭墙"), Side->Component->IsVisible());
	TestTrue(TEXT("不触碰同面另一槽的闭墙"), OtherSide->Component->IsVisible());
	TestTrue(TEXT("撤回侧邻居"), Board->RemoveBuilding(Upper, Reason));
	CastlePCGTests::Complete(Lower);
	TestTrue(TEXT("原闭墙和拾取资格恢复"), Side->Component->IsVisible() && Side->Component->GetCollisionEnabled() == ECollisionEnabled::QueryOnly);
	Board->RemoveBuilding(Lower,Reason);

	// 双侧护栏各自替换；同色不同数字不会自动合并，能独立检查两栋目标集合。
	Definition->CreateDescriptor(2,ECastleTileColor::Red,ECastleItemRarity::Rare,Card,Reason);
	Lower=Board->PlaceBuilding(FIntVector(0,0,0),Card,false,Reason);CastlePCGTests::Complete(Lower);
	Card.Rarity = ECastleItemRarity::Epic;Upper=Board->PlaceBuilding(FIntVector(0,1,0),Card,false,Reason);CastlePCGTests::Complete(Upper);CastlePCGTests::Complete(Lower);
	for(auto* Building:TArray<ACastleBuildingBase*>{Lower,Upper})
	{
		TArray<UStaticMeshComponent*> Visuals;Building->GetComponents(Visuals);
		int32 Variants=0;for(auto* Mesh:Visuals){Variants+=Mesh->ComponentHasTag(TEXT("CastlePCGDynamic"));}
		TestTrue(TEXT("相邻双方各自生成开口护栏"),Variants>=2);
	}
	Board->RemoveBuilding(Upper,Reason);CastlePCGTests::Complete(Lower);Board->RemoveBuilding(Lower,Reason);

	// 上层二级的一端匹配红色3号，另一端覆盖异色异数字；覆盖格必须封闭且零梯子。
	Normal->CreateDescriptor(1,ECastleTileColor::Red,ECastleItemRarity::None,Card,Reason);
	Lower=Board->PlaceBuilding(FIntVector(0,0,0),Card,false,Reason);CastlePCGTests::Complete(Lower);
	FCastleBuildingDescriptor Other;Normal->CreateDescriptor(1,ECastleTileColor::Blue,ECastleItemRarity::None,Other,Reason);
	FCastleGroundGenerationResult Mixed=Ground;for(auto& C:Mixed.Cells){if(C.Coordinate==FIntVector(1,0,0)){C.Color=Other.Color;}}
	// 不改已有占格的地面状态；只把第二座支撑建筑所需地面作为显式输入重新配置。
	Board->RemoveBuilding(Lower,Reason);
	TestTrue(TEXT("配置异色异数字支撑地面"),Board->ApplyGroundGenerationResult(Mixed,Reason));
	Lower=Board->PlaceBuilding(FIntVector(0,0,0),Card,false,Reason);CastlePCGTests::Complete(Lower);
	auto* ClosedSupport=Board->PlaceBuilding(FIntVector(1,0,0),Other,false,Reason);
	if(!TestNotNull(TEXT("异色异数字支撑建筑"),ClosedSupport)){AddError(Reason.ToString());return false;}
	CastlePCGTests::Complete(ClosedSupport);CastlePCGTests::Complete(Lower);
	Definition->CreateDescriptor(2,ECastleTileColor::Red,ECastleItemRarity::Rare,Card,Reason);
	Upper=Board->PlaceBuilding(FIntVector(0,0,1),Card,false,Reason);
	if(!TestNotNull(TEXT("二级跨两种属性支撑"),Upper)){AddError(Reason.ToString());return false;}
	CastlePCGTests::Complete(Upper);PCG->GetActiveLadderConnections(Board,Ladders);
	TestEqual(TEXT("仅匹配一端生成一把梯子，封闭端零梯子"),Ladders.Num(),1);
	if(Ladders.Num()==1){TestTrue(TEXT("梯子只属于匹配下层"),Ladders[0].Building==Lower);}
	Board->RemoveBuilding(Upper,Reason);CastlePCGTests::Complete(Lower);CastlePCGTests::Complete(ClosedSupport);
	Board->RemoveBuilding(ClosedSupport,Reason);Board->RemoveBuilding(Lower,Reason);
	return true;
}
/** 逐房原样例在正式棋盘入口拼装。保留初始 Actor 和原卡片数据，拆除验证洞、屋面和组件复原。 */
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCastleV4IndependentRooms, "MovingCastle.Castle.PCG.HachimisV4.IndependentRooms",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FCastleV4IndependentRooms::RunTest(const FString& Parameters)
{
	UWorld* World = CastlePCGTests::World();
	ON_SCOPE_EXIT { World->DestroyWorld(false); GEngine->DestroyWorldContext(World); };
	ACastleBoard* Board = World->SpawnActor<ACastleBoard>();
	Board->GridSize = FIntVector(5, 5, 4);
	Board->PCGRuleSet = CastlePCGTests::Rules(Board);
	UCastleBuildingDefinition* Definition = LoadObject<UCastleBuildingDefinition>(nullptr,
		TEXT("/Game/MovingCastle/Data/Buildings/DA_NormalRoom.DA_NormalRoom"));
	if (!TestNotNull(TEXT("正式普通房定义"), Definition) || !TestNotNull(TEXT("正式 PCG 规则"), Board->PCGRuleSet.Get())) { return false; }
	Board->BuildingDefinitions = {Definition};
	FText Failure;
	FCastleGroundGenerationResult Ground;
	for (int32 X = 0; X < 5; ++X)
	for (int32 Y = 0; Y < 5; ++Y)
	{
		FCastleGroundCell& Cell = Ground.Cells.AddDefaulted_GetRef();
		Cell.Coordinate = FIntVector(X, Y, 0);
		Cell.Color = ECastleTileColor::Red;

	}
	if (!Board->ApplyGroundGenerationResult(Ground, Failure)) { AddError(Failure.ToString()); return false; }
	FCastleBuildingDescriptor Card;
	if (!Definition->CreateDescriptor(1, ECastleTileColor::Red, ECastleItemRarity::Rare, Card, Failure)) { AddError(Failure.ToString()); return false; }
	TMap<FIntVector, ACastleBuildingBase*> Placed;
	UCastleBuildingPCGSubsystem* PCG = World->GetSubsystem<UCastleBuildingPCGSubsystem>();
	auto CompleteAll = [&]()
	{
		for (auto& Pair : Placed) { CastlePCGTests::Complete(Pair.Value); }
	};
	auto Place = [&](const FIntVector& Cell)
	{
		ACastleBuildingBase* Room = Board->PlaceBuilding(Cell, Card, false, Failure);
		if (!TestNotNull(TEXT("通过正式棋盘放置一级房"), Room)) { AddError(Failure.ToString()); return false; }
		Placed.Add(Cell, Room);
		CompleteAll();
		CompleteAll();
		return TestTrue(TEXT("原房完成放置并保留明确 PCG 目标"), Room->bHasCompletedPlacement && !Room->BuildingPCG->GetAppliedKey().IsEmpty());
	};
	auto Verify = [&](FName DeckForm, FName FrameForm, int32 Links)
	{
		for (auto& Pair : Placed)
		{
			const ACastleBuildingBase* Room = Board->GetBuildingAt(Pair.Key);
			TestEqual(TEXT("相邻 PCG 后原 Actor 独立存在"), Room, static_cast<const ACastleBuildingBase*>(Pair.Value));
			if (!Room) { return false; }
			TestTrue(TEXT("每房仍保留原色、数、一级及单格"), Room->GetBuildingDefinition() == Definition && Room->GetBuildingLevel() == 1
				&& Room->GetBuildingColor() == Card.Color && Room->GetHighestCellRarity() == Card.Rarity
				&& Room->GetOccupiedCoordinates() == TArray<FIntVector>{Pair.Key});
		}
		TArray<FCastleActiveLadderConnection> Ladders;
		PCG->GetActiveLadderConnections(Board, Ladders);
		TestEqual(TEXT("互达层界择出期望梯数"), Ladders.Num(), Links);
		FString Error;
		const FCastlePCGBoardQuery Query(*Board, Placed, NewObject<UCastleDeterministicPCGNoise>());
		FCastlePCGSemanticField Field;
		if (!Board->PCGRuleSet->Solve(Query, Field, Error)) { AddError(Error); return false; }
		const auto& Origin = Field.Cells.FindChecked(FIntVector::ZeroValue);
		TestEqual(TEXT("普通房使用对应作者底盘"), Origin.RoomDeck.Layout->Form, DeckForm);
		TestEqual(TEXT("同一格拥有自己的样例结构或保持露天"), Origin.RoomFrame.Layout ? Origin.RoomFrame.Layout->Form : NAME_None, FrameForm);
		return true;
	};
	// 保持上下两层 Actor 集合不变，单独改变垂直通行资格。这样开、封、再开使用同一套作者家具。
	auto VerifyReversibleHatch = [&](const FIntVector& LowerCell, const FIntVector& Other, bool bTurn)
	{
		using namespace CastleV4PCG;
		const FIntVector Up(0,0,1);
		const FCastlePCGBoardQuery BoardQuery(*Board, Placed, NewObject<UCastleDeterministicPCGNoise>());
		FCastlePCGSemanticField Field;
		FStairs Stairs;
		FString Error;
		if (!Board->PCGRuleSet->Solve(BoardQuery, Field, Error)
			|| !BuildStairs(*Board, Placed, Field, Stairs, Error)) { AddError(Error); return false; }
		const FStairInterface* Stair = Stairs.Find(LowerCell);
		const FCastlePCGRoomSample& Sample = Field.Cells.FindChecked(LowerCell).RoomFrame;
		if (!TestNotNull(TEXT("相同格局按字典序保留一个梯格"), Stair)
			|| !TestNotNull(TEXT("取得独立房的作者木构"), Sample.Layout)
			|| !TestEqual(TEXT("多格样例保持作者 L3V"), Sample.Layout->Form, FName(TEXT("L3V")))
			|| !TestEqual(TEXT("按实际房格方向装配 L3V"), Sample.bTurn, bTurn)) { return false; }
		const FBox Opening = Stair->Hatch.Opening;
		FVector TopCenter = Opening.GetCenter();
		TopCenter.Z = Opening.Max.Z;
		const FVector TestCenter = Stair->WorldFrame.TransformPosition(TopCenter);
		const FCollisionQueryParams Query(SCENE_QUERY_STAT(HachimisRoomHatch), true);
		auto TraceDeck = [&](const FVector& Center) -> const AActor*
		{
			FHitResult Hit;
			World->LineTraceSingleByChannel(Hit, Center + FVector(0,0,60), Center - FVector(0,0,20), ECC_Pawn, Query);
			return Hit.GetActor();
		};
		// 通过作者装配坐标直接核对网格与变换，不使用被测的家具归属函数来构造预期。
		const FTransform SampleFrame = FTransform(-Sample.Layout->CellBottom(FIntVector::ZeroValue))
			* FTransform(FQuat(FVector::UpVector, bTurn ? HALF_PI : 0.0)) * CellFrame(*Board, Sample.Origin);
		auto VerifyFurniture = [&](bool bOpen)
		{
			int32 Count = 0;
			for (const FCastleV4Part& Part : Sample.Layout->Parts)
			{
				if (Part.Group != TEXT("Furniture")) { continue; }
				++Count;
				const FTransform Expected = Part.Local * SampleFrame;
				int32 Matches = 0;
				for (const auto& Pair : Placed)
				{
					TArray<UStaticMeshComponent*> Visuals;
					Pair.Value->GetComponents(Visuals);
					for (const UStaticMeshComponent* Mesh : Visuals)
					{
						if (Mesh->IsVisible() && Mesh->IsRegistered() && Mesh->GetStaticMesh() == Part.Mesh
							&& Mesh->GetComponentTransform().Equals(Expected, 0.01)) { ++Matches; }
					}
				}
				TestEqual(FString::Printf(TEXT("%s 在开封切换前后保持网格和作者变换"), *Part.Node.ToString()), Matches, 1);
				if (bOpen)
				{
					// 只用真实套件的洞口、世界变换及整个家具包围盒检查，不用家具中心代替几何。
					FBox Shaft = Opening;
					Shaft.Min.Z = Stair->Hatch.BottomStand.Z;
					Shaft.Max.Z += Board->LayerHeight;
					const FTransform InStair = Expected.GetRelativeTransform(Stair->WorldFrame);
					TestFalse(FString::Printf(TEXT("%s 完整范围不堵旋转后的梯井"), *Part.Node.ToString()),
						Part.Mesh->GetBoundingBox().TransformBy(InStair.ToMatrixWithScale()).Intersect(Shaft));
				}
			}
			TestEqual(TEXT("L3V 作者家具拆件一个不丢"), Count, 19);
			TArray<FCastleActiveLadderConnection> Links;
			PCG->GetActiveLadderConnections(Board, Links);
			TestEqual(TEXT("本层界仅开洞时注册一个真实 Link"), Links.Num(), bOpen ? 1 : 0);
			const AActor* ExpectedDeck = bOpen ? nullptr : Placed.FindChecked(LowerCell + Up);
			TestEqual(TEXT("原梯井同坐标开时无 Pawn 阻挡，封时命中上房功能地板"), TraceDeck(TestCenter), ExpectedDeck);
			const ACastleBuildingBase* UpperNeighbor = Placed.FindChecked(Other + Up);
			const FVector NeighborDeck = CellFrame(*Board, Other + Up).TransformPosition(FVector(0,0,UpperNeighbor->HachimisLayout->StandingHeight));
			TestEqual(TEXT("另一个上层房的地板不被切走"), TraceDeck(NeighborDeck), static_cast<const AActor*>(UpperNeighbor));
		};
		const FCastleBuildingDescriptor OpenCard = Card;
		FCastleBuildingDescriptor ClosedCard;
		if (!Definition->CreateDescriptor(1, ECastleTileColor::Blue, ECastleItemRarity::Epic, ClosedCard, Failure)) { AddError(Failure.ToString()); return false; }
		auto SetUpper = [&](const FCastleBuildingDescriptor& Desired)
		{
			for (const FIntVector& Cell : {LowerCell + Up, Other + Up})
			{
				if (!Placed.FindChecked(Cell)->InitializeBuilding(Desired, {Cell})) { return false; }
			}
			if (!PCG->Recompute(Board, FVector::ZeroVector, Error)) { AddError(Error); return false; }
			CompleteAll();
			return true;
		};
		VerifyFurniture(true);
		if (!SetUpper(ClosedCard)) { return false; }
		VerifyFurniture(false);
		if (!SetUpper(OpenCard)) { return false; }
		VerifyFurniture(true);
		AddInfo(FString::Printf(TEXT("L3V %s：洞口世界点 %s，同一上下层 Actor 开→封→再开，19 件作者家具不变"),
			bTurn ? TEXT("沿 +Y，旋转 90°") : TEXT("沿 +X，原始朝向"), *TestCenter.ToCompactString()));
		return true;
	};

	const FIntVector A(0,0,0), B(1,0,0), C(0,1,0), D(1,1,0), Up(0,0,1);
	if (!Place(A) || !Verify(TEXT("L1"), NAME_None, 0)) { return false; }
	if (!Place(A + Up) || !Verify(TEXT("L1"), TEXT("L2V"), 1)) { return false; }
	auto* Backpack = NewObject<UCastleBackpackComponent>(Board);
	Backpack->RegisterComponent();
	if (!TestTrue(TEXT("竖向房可单独回收为一级卡"), Board->RemoveBuildingToBackpack(Placed.FindChecked(A + Up), Backpack, Failure)))
	{ AddError(Failure.ToString()); return false; }
	Placed.Remove(A + Up);
	CompleteAll();
	FCastleBuildingDescriptor Recovered;
	TestTrue(TEXT("背包恰好返回被回收房间的一张原卡"), Backpack->GetItemCount() == 1 && Backpack->TryGetItemAt(0, Recovered)
		&& Recovered.Level == 1 && Recovered.Color == Card.Color && Recovered.Rarity == Card.Rarity && Recovered.Definition == Definition);
	if (!Place(C) || !Verify(TEXT("L2H"), NAME_None, 0)) { return false; }
	if (!Place(C + Up) || !Place(A + Up) || !Verify(TEXT("L2H"), TEXT("L3V"), 1)) { return false; }
	if (!VerifyReversibleHatch(A, C, true)) { return false; }
	if (!Place(D) || !Place(B) || !Verify(TEXT("L3H"), TEXT("L3V"), 1)) { return false; }
	if (!Place(D + Up) || !Place(B + Up) || !Verify(TEXT("L3H"), TEXT("L4"), 1)) { return false; }
	// 天面以上，从格心发射选择射线。命中的造型部件必须属于该房，而非整座样例的共同演员。
	const FVector DTop = Board->GetGridWorldLocation(D + Up);
	FHitResult Hit;
	const FCollisionQueryParams Query(SCENE_QUERY_STAT(HachimisRoomSelect), true);
	TestTrue(TEXT("屋面选中命中被指向的独立边角房"), World->LineTraceSingleByChannel(Hit, DTop + FVector(0,0,650),
		DTop - FVector(0,0,200), ECC_Visibility, Query) && Hit.GetActor() == Placed.FindChecked(D + Up));
	if (!TestTrue(TEXT("移除一个角变为七格"), Board->RemoveBuilding(Placed.FindChecked(D + Up), Failure)))
	{ AddError(Failure.ToString()); return false; }
	Placed.Remove(D + Up);
	CompleteAll();
	if (!Verify(TEXT("L3H"), TEXT("L3V"), 1) || !Place(D + Up) || !Verify(TEXT("L3H"), TEXT("L4"), 1)) { return false; }
	TMap<ACastleBuildingBase*, FString> Keys;
	for (auto& Pair : Placed) { Keys.Add(Pair.Value, Pair.Value->BuildingPCG->GetAppliedKey()); }
	FString Error;
	if (!PCG->Recompute(Board, FVector::ZeroVector, Error)) { AddError(Error); return false; }
	for (auto& Pair : Keys)
	{
		TestEqual(TEXT("重算后相同的 Room 计划保持原键"), Pair.Key->BuildingPCG->GetAppliedKey(), Pair.Value);
		TestFalse(TEXT("幂等布局不重播局部动画"), Pair.Key->BuildingMerge->bIsPlaying);
	}
	// 在世界释放导航前拿掉所有测试楼层。撤除后还可按另一顺序重建相同格局。
	auto ClearRooms = [&]()
	{
		TArray<FIntVector> Cells;
		Placed.GenerateKeyArray(Cells);
		Cells.Sort([](const FIntVector& First, const FIntVector& Second){ return First.Z > Second.Z; });
		for (const FIntVector& Cell : Cells)
		{
			if (!Board->RemoveBuilding(Placed.FindChecked(Cell), Failure)) { AddError(Failure.ToString()); return false; }
			Placed.Remove(Cell);
			CompleteAll();
		}
		return true;
	};
	TMap<FIntVector, FString> LayoutBefore;
	for (const auto& Pair : Placed) { LayoutBefore.Add(Pair.Key, Pair.Value->BuildingPCG->GetAppliedKey()); }
	if (!ClearRooms()) { return false; }
	for (const FIntVector& Cell : {D, B, C, A, D+Up, B+Up, C+Up, A+Up}) { if (!Place(Cell)) { return false; } }
	for (const auto& Pair : Placed)
	{
		TestEqual(TEXT("逐层倒序放置后同一格得到同一套构件"), Pair.Value->BuildingPCG->GetAppliedKey(), LayoutBefore.FindChecked(Pair.Key));
	}
	if (!ClearRooms()) { return false; }

	// 同一作者多格造型也沿原生 X 轴装配，开封切换不依靠棋盘坐标的固定矩形。
	for (const FIntVector& Cell : {A, B, A + Up, B + Up}) { if (!Place(Cell)) { return false; } }
	if (!VerifyReversibleHatch(A, B, false) || !ClearRooms()) { return false; }

	// 下层横向互达时，两个不相连的上层岛也要各有入口。连起中间格后只保留一个确定性梯位。
	const FIntVector E(2,0,0);
	for (const FIntVector& Cell : {A, B, E, A+Up, E+Up}) { if (!Place(Cell)) { return false; } }
	TArray<FCastleActiveLadderConnection> Links;
	PCG->GetActiveLadderConnections(Board, Links);
	TestEqual(TEXT("上下分量配对保留两个不互达入口"), Links.Num(), 2);
	if (!Place(B + Up) || !Place(E + Up * 2)) { return false; }
	PCG->GetActiveLadderConnections(Board, Links);
	TestEqual(TEXT("三层错位时两道层界分别择梯"), Links.Num(), 2);
	TestTrue(TEXT("三层梯的上下格都属于真实占用"), Algo::AllOf(Links, [&](const FCastleActiveLadderConnection& Link)
	{
		return Placed.Contains(Link.LowerCell) && Placed.Contains(Link.UpperCell);
	}));
	return ClearRooms();
}
#endif
