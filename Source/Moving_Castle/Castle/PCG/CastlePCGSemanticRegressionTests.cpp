#if WITH_DEV_AUTOMATION_TESTS

#include "CastlePCGSemanticTestRules.h"
#include "CastleBoard.h"
#include "CastleBuildingBase.h"
#include "CastleBuildingDefinition.h"
#include "CastleBuildingPCGSubsystem.h"
#include "CastleLadderLinkComponent.h"
#include "CastleNavigationSubsystem.h"
#include "BuildingMergeComponent.h"
#include "HachimisV4/CastleHachimisV4PCG.h"
#include "Interaction/CastlePatrolRoute.h"
#include "Algo/AllOf.h"
#include "Components/BoxComponent.h"
#include "Components/Building/BuildingGameplayRootComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"
#include "NavigationSystem.h"
#include "NavMesh/RecastNavMesh.h"
#include "UObject/UnrealType.h"

#if WITH_EDITOR
#include "Castle/Automation/CastlePIEAutomation.h"
#include "Castle/Director/CastleDirectorSubsystem.h"
#include "Castle/Placement/CastleTowerSideGridComponent.h"
#include "Components/SplineMeshComponent.h"
#include "Visualization/CastlePatrolPathVisualizationSubsystem.h"
#endif

namespace CastlePCGTests
{
	// 共用既有自动化世界、正式规则集和飞入完成入口。
	UWorld* World();
	UCastlePCGRuleSetDataAsset* Rules(UObject* Outer);
	void Complete(ACastleBuildingBase* Building);

	bool ConfigurePlacementOnlyPCG(ACastleBoard& Board, FAutomationTestBase& Test)
	{
		if (!Test.TestNotNull(TEXT("放置夹具读取正式 PCG 规则集"), Board.PCGRuleSet.Get())) { return false; }
		// 复制正式配置以保留水平与造型规则。仅替换层界规则以匹配夹具的无导航世界。
		auto* Rules = DuplicateObject(Board.PCGRuleSet.Get(), &Board);
		const int32 Index = Rules->Rules.IndexOfByPredicate([](const UCastleBuildingPCGRule* Rule)
		{
			return Rule && Rule->IsA<UCastlePCGVerticalRule>();
		});
		if (!Test.TestTrue(TEXT("正式规则集具有可替换的梯界规则"), Index != INDEX_NONE)) { return false; }
		Rules->Rules[Index] = NewObject<UCastlePCGTestPlacementVerticalRule>(Rules);
		Board.PCGRuleSet = Rules;
		return true;
	}
}

namespace CastlePCGTests
{
	/** 为回归用例绑定正式资产。不会改动项目地图、默认资产或现有棋盘。 */
	UCastleBuildingDefinition* LoadDefinition(const TCHAR* Family)
	{
		return LoadObject<UCastleBuildingDefinition>(nullptr,
			*FString::Printf(TEXT("/Game/MovingCastle/Data/Buildings/DA_%s.DA_%s"), Family, Family));
	}

	bool SetGreenSevenGround(ACastleBoard& Board, FText& Reason)
	{
		FCastleGroundGenerationResult Ground;
		for (int32 X = 0; X < Board.GridSize.X; ++X)
		for (int32 Y = 0; Y < Board.GridSize.Y; ++Y)
		{
			FCastleGroundCell& Cell = Ground.Cells.AddDefaulted_GetRef();
			Cell.Coordinate = Board.GridOrigin + FIntVector(X, Y, 0);
			Cell.Color = ECastleTileColor::Green;

		}
		return Board.ApplyGroundGenerationResult(Ground, Reason);
	}

	ACastleBuildingBase* Place(FAutomationTestBase& Test, ACastleBoard& Board, const UCastleBuildingDefinition& Definition,
		const FIntVector& Cell, int32 Level, ECastleTileColor Color, bool bMerge = false)
	{
		FCastleBuildingDescriptor Card;
		FText Reason;
		if (!Definition.CreateDescriptor(Level, Color, Definition.BuildingType == ECastleBuildingType::NormalRoom ? ECastleItemRarity::None : ECastleItemRarity::Legendary, Card, Reason)) { Test.AddError(Reason.ToString()); return nullptr; }
		ACastleBuildingBase* Result = Board.PlaceBuilding(Cell, Card, bMerge, Reason);
		if (!Test.TestNotNull(FString::Printf(TEXT("通过棋盘放置 %s 于 %s"), *Definition.GetName(), *Cell.ToString()), Result))
		{
			Test.AddError(Reason.ToString());
			return nullptr;
		}
		Complete(Result);
		for (ACastleBuildingBase* Building : Board.GetPlacedBuildings()) { Complete(Building); }
		// 合成可能销毁刚完成飞入的一级 Actor，后续必须使用棋盘当前占格所有者。
		return Board.GetBuildingAt(Cell);
	}

	int32 CountVisibleParts(const ACastleBuildingBase& Building, FName Tag = NAME_None)
	{
		int32 Count = 0;
		for (const auto* Part : TInlineComponentArray<UStaticMeshComponent*>(&Building))
		{
			Count += Part->IsVisible() && Part->IsRegistered() && Part->GetStaticMesh()
				&& (Tag.IsNone() || Part->ComponentHasTag(Tag));
		}
		return Count;
	}

	bool CheckHatchCursor(FAutomationTestBase& Test, const ACastleBoard& Board, const ACastleBuildingBase& Upper, const FIntVector& Cell)
	{
		// 从带洞楼板四周的短射线寻找真正命中上层作者件的位置，排除上方家具和下层地板。
		const FTransform Frame = CastleV4PCG::CellFrame(Board, Cell);
		const double Stand = Upper.HachimisLayout->StandingHeight;
		for (const double X : {-170.0, -90.0, 0.0, 90.0, 170.0})
		for (const double Y : {-170.0, -90.0, 0.0, 90.0, 170.0})
		{
			const FVector Start = Frame.TransformPosition(FVector(X, Y, Stand + 25));
			const FVector End = Frame.TransformPosition(FVector(X, Y, Stand - 25));
			FHitResult Hit;
			const FCollisionQueryParams Params(SCENE_QUERY_STAT(SemanticPCGUpperFloorCursor), true);
			if (!Board.GetWorld()->LineTraceSingleByChannel(Hit, Start, End, ECC_Visibility, Params)
				|| Hit.GetActor() != &Upper || !Hit.GetComponent()->ComponentHasTag(TEXT("CastlePCGGroup=UpperFloor"))) { continue; }
			FCastleGridCursorTarget Cursor;
			return Test.TestTrue(TEXT("正式建造准星从带洞楼板得到上层格"),
				Board.TryResolveGridCursorTarget(Start, End, Cursor) && Cursor.Cell == Cell && Cursor.Surface == ECastleGridCursorSurface::Building);
		}
		Test.AddError(TEXT("没有找到对上层 UpperFloor 组件的 Visibility 命中。"));
		return false;
	}

	bool HasOpenPassage(const ACastleBoard& Board, const FIntVector& First, const FIntVector& Second, double Tangent = 0.0)
	{
		// 偏离门洞中心的射线可区分整面打通与只打开门洞。
		const FVector View = FVector(0, 0, 135) + FVector::CrossProduct(FVector::UpVector, FVector(Second - First)) * Tangent;
		const FVector Start = CastleV4PCG::CellFrame(Board, First).TransformPosition(View);
		const FVector End = CastleV4PCG::CellFrame(Board, Second).TransformPosition(View);
		FHitResult Hit;
		const FCollisionQueryParams Params(SCENE_QUERY_STAT(SemanticPCGDoorCollision), true);
		return !Board.GetWorld()->LineTraceSingleByChannel(Hit, Start, End, ECC_Pawn, Params);
	}

	/** 从上往下拆本次操作的测试建筑，让正常注销在 Recast 仍存在时完成。 */
	void RemoveFixtureBuildings(FAutomationTestBase& Test, ACastleBoard& Board)
	{
		TArray<ACastleBuildingBase*> Placed = Board.GetPlacedBuildings();
		Placed.Sort([](const ACastleBuildingBase& A, const ACastleBuildingBase& B)
		{
			return A.GetActorLocation().Z > B.GetActorLocation().Z;
		});
		FText Reason;
		for (ACastleBuildingBase* Building : Placed)
		{
			if (!Board.RemoveBuilding(Building, Reason)) { Test.AddError(Reason.ToString()); }
		}
	}
}

/** 七个正式楼板梯资产均使用持久化组；用相同上层独立房检查两侧 Actor 和准星。 */
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCastlePCGStairOwnership, "MovingCastle.Castle.PCG.StairOwnership",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FCastlePCGStairOwnership::RunTest(const FString& Parameters)
{
	using namespace CastlePCGTests;
	UWorld* Fixture = World();
	ON_SCOPE_EXIT { Fixture->DestroyWorld(false); GEngine->DestroyWorldContext(Fixture); };
	auto* Board = Fixture->SpawnActor<ACastleBoard>();
	ON_SCOPE_EXIT { RemoveFixtureBuildings(*this, *Board); };
	Board->GridSize = FIntVector(7, 2, 3);
	Board->PCGRuleSet = Rules(Board);
	FText Reason;
	if (!TestTrue(TEXT("布置七族验收地面"), SetGreenSevenGround(*Board, Reason))) { AddError(Reason.ToString()); return false; }
	UCastleBuildingDefinition* Room = LoadDefinition(TEXT("NormalRoom"));
	if (!TestNotNull(TEXT("正式普通房定义"), Room)) { return false; }
	int32 Column = 0;
	for (const TCHAR* Family : {TEXT("NormalRoom"), TEXT("ArcherTower"), TEXT("CannonTower"), TEXT("Farm"),
		TEXT("BalloonTower"), TEXT("BeeHive"), TEXT("ShieldTower")})
	{
		UCastleBuildingDefinition* Definition = LoadDefinition(Family);
		if (!TestNotNull(Family, Definition)) { return false; }
		Board->BuildingDefinitions = {Definition, Room};
		const FIntVector Cell(Column++, 0, 0);
		ACastleBuildingBase* Lower = Place(*this, *Board, *Definition, Cell, 1, ECastleTileColor::Green);
		ACastleBuildingBase* Upper = Place(*this, *Board, *Room, Cell + FCastlePCGBoardQuery::Up, 1, ECastleTileColor::Green);
		if (!Lower || !Upper || !TestNotNull(TEXT("正式本族布局"), Lower->HachimisLayout.Get())
			|| !TestNotNull(TEXT("正式本族梯资产"), Lower->HachimisLayout->Ladder.Get())) { return false; }
		int32 Ladders = 0;
		int32 Floors = 0;
		const UCastleV4LadderKit& Kit = *Lower->HachimisLayout->Ladder;
		for (const FCastleV4Part& Part : Kit.Parts)
		{
			Ladders += Part.Group == TEXT("Ladder");
			Floors += Part.Group == TEXT("UpperFloor");
			TestTrue(Kit.GetName() + TEXT(" 包含有效的作者网格与分组"), Part.Mesh
				&& (Part.Group == TEXT("Ladder") || Part.Group == TEXT("UpperFloor")));
			if (Part.Node.ToString().StartsWith(TEXT("Ladder_Shoe")) || Part.Node.ToString().StartsWith(TEXT("Hatch_SideLip")))
			{
				TestEqual(TEXT("梯脚和梯口压条沿用资产原有的 Ladder 分组"), Part.Group, FName(TEXT("Ladder")));
			}
		}
		TestTrue(TEXT("每一族均有两个非空组"), Ladders > 0 && Floors > 0);
		TestEqual(TEXT("下层拥有套件全部竖梯零件"), CountVisibleParts(*Lower, TEXT("CastlePCGGroup=Ladder")), Ladders);
		TestEqual(TEXT("上层拥有套件全部带洞楼板零件"), CountVisibleParts(*Upper, TEXT("CastlePCGGroup=UpperFloor")), Floors);
		TestEqual(TEXT("下层无上层组"), CountVisibleParts(*Lower, TEXT("CastlePCGGroup=UpperFloor")), 0);
		TestEqual(TEXT("上层无梯子组"), CountVisibleParts(*Upper, TEXT("CastlePCGGroup=Ladder")), 0);
		TestNotNull(TEXT("竖梯 Link 归下层"), Lower->FindComponentByClass<UCastleLadderLinkComponent>());
		CheckHatchCursor(*this, *Board, *Upper, Cell + FCastlePCGBoardQuery::Up);
		AddInfo(FString::Printf(TEXT("%s：Ladder=%d UpperFloor=%d"), *Kit.GetName(), Ladders, Floors));
		if (!Board->RemoveBuilding(Upper, Reason) || !Board->RemoveBuilding(Lower, Reason)) { AddError(Reason.ToString()); return false; }
	}
	return true;
}

/** 通过真实棋盘放置水平二级塔与上层普通房，验证楼板与切洞碰撞的空间归属。 */
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCastlePCGHorizontalStepHatch, "MovingCastle.Castle.PCG.HorizontalStepHatch",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FCastlePCGHorizontalStepHatch::RunTest(const FString& Parameters)
{
	using namespace CastlePCGTests;
	UWorld* Fixture = World();
	ON_SCOPE_EXIT { Fixture->DestroyWorld(false); GEngine->DestroyWorldContext(Fixture); };
	auto* Board = Fixture->SpawnActor<ACastleBoard>();
	ON_SCOPE_EXIT { RemoveFixtureBuildings(*this, *Board); };
	Board->GridSize = FIntVector(4, 3, 3);
	Board->PCGRuleSet = Rules(Board);
	auto* Archer = LoadDefinition(TEXT("ArcherTower"));
	auto* Room = LoadDefinition(TEXT("NormalRoom"));
	if (!TestNotNull(TEXT("正式箭塔定义"), Archer) || !TestNotNull(TEXT("正式普通房定义"), Room)) { return false; }
	Board->BuildingDefinitions = {Archer, Room};
	FText Reason;
	if (!SetGreenSevenGround(*Board, Reason)) { AddError(Reason.ToString()); return false; }
	const FIntVector Base = Board->GridOrigin + FIntVector(1, 1, 0);
	const FIntVector Above = Base + FCastlePCGBoardQuery::Up;
	auto* Lower = Place(*this, *Board, *Archer, Base, 2, ECastleTileColor::Green);
	auto* Upper = Place(*this, *Board, *Room, Above, 1, ECastleTileColor::Green);
	if (!Lower || !Upper || !TestTrue(TEXT("底层为两格水平箭塔"), Lower->HachimisLayout
		&& Lower->HachimisLayout->Grid == FIntVector(2, 1, 1) && Lower->GetOccupiedCoordinates().Num() == 2)) { return false; }
	const auto* Kit = Lower->HachimisLayout->Ladder.Get();
	const auto* Link = Lower->FindComponentByClass<UCastleLadderLinkComponent>();
	if (!TestNotNull(TEXT("下层箭塔使用正式 FloorLadder 套件"), Kit)
		|| !TestNotNull(TEXT("下层箭塔拥有实际梯链接"), Link) || !Upper->HachimisLayout) { return false; }
	TestTrue(TEXT("下层梯链接已注册"), Link->GetId().IsValid());
	TestEqual(TEXT("外露侧有箭塔斜坡屋顶"), CountVisibleParts(*Lower, TEXT("CastlePCGNode=SM_HC515_Archer_Slope")), 1);
	TestEqual(TEXT("外露侧有箭塔墙裙"), CountVisibleParts(*Lower, TEXT("CastlePCGNode=SM_HC515_Archer_WallApron")), 1);
	TestEqual(TEXT("上层没有箭塔无孔 Deck 覆写"), CountVisibleParts(*Upper, TEXT("CastlePCGNode=SM_HC515_Archer_Deck")), 0);
	const double Walk = CastleV4PCG::CellFrame(*Board, Above).GetLocation().Z + Upper->HachimisLayout->StandingHeight;
	FVector Opening = Link->GetComponentTransform().TransformPosition(Kit->Hatch.Opening.GetCenter());
	Opening.Z = Walk;
	const FVector Delta(0, 0, 18);
	const FCollisionQueryParams Query(SCENE_QUERY_STAT(HorizontalStepHatchTrace), true);
	int32 FloorParts = 0;
	for (auto* Mesh : TInlineComponentArray<UStaticMeshComponent*>(Upper))
	{
		if (!Mesh->IsVisible() || !Mesh->ComponentHasTag(TEXT("CastlePCGGroup=UpperFloor"))) { continue; }
		++FloorParts;
		TestTrue(TEXT("上层带孔件与下层箭塔套件引用一致"), Kit->Parts.ContainsByPredicate([&](const FCastleV4Part& Part)
		{
			return Part.Group == TEXT("UpperFloor") && Mesh->GetStaticMesh() == Part.Mesh
				&& Mesh->ComponentHasTag(FName(TEXT("CastlePCGNode=") + Part.Node.ToString()));
		}));
		FHitResult Hit;
		TestFalse(TEXT("带孔视觉网格实际留出梯井中心"), Mesh->LineTraceComponent(Hit, Opening + Delta, Opening - Delta, Query));
	}
	TestTrue(TEXT("上层确实装配带孔楼板"), FloorParts > 0);
	int32 CutDeckCount = 0;
	for (const auto* Box : TInlineComponentArray<UBoxComponent*>(Upper))
	{
		// 四片切洞功能板的上表面与带孔楼板接驳标高一致。
		const double Top = Box->GetComponentLocation().Z + Box->GetScaledBoxExtent().Z;
		CutDeckCount += Box->GetAttachParent() == Upper->GameplayRoot && Box->IsRegistered()
			&& Box->GetCollisionResponseToChannel(ECC_Pawn) == ECR_Block
			&& FMath::IsNearlyEqual(Box->GetScaledBoxExtent().Z, 2.5, 0.1) && FMath::IsNearlyEqual(Top, Walk, 0.1);
	}
	TestEqual(TEXT("上层梯井由四片 CutDeck 围出"), CutDeckCount, 4);
	FHitResult Hit;
	TestFalse(TEXT("功能切洞也允许射线穿过梯井中心"), Fixture->LineTraceSingleByChannel(Hit, Opening + Delta, Opening - Delta, ECC_Pawn, Query));
	CheckHatchCursor(*this, *Board, *Upper, Above);
	return true;
}

/** 同一轮先提交门洞和梯链，指定一栋动画失败后其余视觉仍可完成。 */
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCastlePCGChannelIsolation, "MovingCastle.Castle.PCG.ChannelIsolation",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FCastlePCGChannelIsolation::RunTest(const FString& Parameters)
{
	using namespace CastlePCGTests;
	UWorld* Fixture = World();
	ON_SCOPE_EXIT { Fixture->DestroyWorld(false); GEngine->DestroyWorldContext(Fixture); };
	auto* Board = Fixture->SpawnActor<ACastleBoard>();
	ON_SCOPE_EXIT { RemoveFixtureBuildings(*this, *Board); };
	Board->GridSize = FIntVector(4, 4, 4);
	Board->PCGRuleSet = DuplicateObject(Rules(Board), Board);
	auto* Planar = NewObject<UCastlePCGTestClosedPlanarRule>(Board->PCGRuleSet);
	auto& ConfiguredRules = Board->PCGRuleSet->Rules;
	const int32 PlanarIndex = ConfiguredRules.IndexOfByPredicate([](const UCastleBuildingPCGRule* Rule)
	{
		return Rule && Rule->IsA<UCastlePCGPlanarRule>();
	});
	if (!TestTrue(TEXT("通过类型找到正式水平规则"), PlanarIndex != INDEX_NONE)) { return false; }
	ConfiguredRules[PlanarIndex] = Planar;
	UCastleBuildingDefinition* Farm = LoadDefinition(TEXT("Farm"));
	UCastleBuildingDefinition* Room = LoadDefinition(TEXT("NormalRoom"));
	if (!TestNotNull(TEXT("正式农田"), Farm) || !TestNotNull(TEXT("正式普通房"), Room)) { return false; }
	Board->BuildingDefinitions = {Farm, Room};
	FText Reason;
	if (!SetGreenSevenGround(*Board, Reason)) { AddError(Reason.ToString()); return false; }
	const FIntVector Base(1, 1, 0), Side(2, 1, 0), Above(1, 1, 1);
	ACastleBuildingBase* Lower = Place(*this, *Board, *Farm, Base, 1, ECastleTileColor::Green);
	ACastleBuildingBase* Neighbor = Place(*this, *Board, *Room, Side, 1, ECastleTileColor::Green);
	if (!Lower || !Neighbor) { return false; }
	TestFalse(TEXT("Planar 显式关闭后，同色农田与普通房不会另开门洞"), HasOpenPassage(*Board, Base, Side));
	if (!TestNotNull(TEXT("农田有正式 V4 墙槽布局"), Lower->HachimisLayout.Get())) { return false; }
	// 将正式作者方向转回世界方向，避免正交旋转的浮点误差把零轴误判为有符号的方向。
	const auto* Wall = Lower->HachimisLayout->Walls.FindByPredicate([&](const FCastleV4WallSlot& Slot)
	{
		return Lower->GetActorQuat().RotateVector(FVector(Slot.Facing)).Equals(Board->GetActorForwardVector(), KINDA_SMALL_NUMBER);
	});
	if (!TestNotNull(TEXT("相邻方向有正式 V4 墙槽"), Wall)) { return false; }
	TArray<UPrimitiveComponent*> OriginalWall;
	const auto& Parts = Lower->BuildingPCG->GetOriginalParts();
	for (int32 Index = 0; Index < Parts.Num(); ++Index)
	{
		if (Lower->HachimisLayout->Parts[Index].Group == Wall->Node && Parts[Index].Component->IsVisible())
		{
			OriginalWall.Add(Parts[Index].Component);
		}
	}
	TestTrue(TEXT("封闭侧面保有可见的正式作者原墙"), !OriginalWall.IsEmpty());
	const FString Before = Lower->BuildingPCG->GetAppliedKey();
	const FString NeighborVisual = Neighbor->BuildingPCG->GetAppliedVisualKey();
	auto* PCG = Fixture->GetSubsystem<UCastleBuildingPCGSubsystem>();
	FString Error;
	ConfiguredRules.RemoveAt(PlanarIndex);
	AddExpectedError(TEXT("必须配齐 Planar"), EAutomationExpectedErrorFlags::Contains, 1);
	TestFalse(TEXT("移除必需 Planar 后整轮拒绝"), PCG->Recompute(Board, FVector::ZeroVector, Error));
	TestEqual(TEXT("拒绝时保留上次组件签名"), Lower->BuildingPCG->GetAppliedKey(), Before);
	ConfiguredRules.Insert(Planar, PlanarIndex);
	ConfiguredRules.Add(NewObject<UCastlePCGPlanarRule>(Board->PCGRuleSet));
	AddExpectedError(TEXT("重复或阶段错误"), EAutomationExpectedErrorFlags::Contains, 1);
	TestFalse(TEXT("重复声明必需规则时拒绝整轮"), PCG->Recompute(Board, FVector::ZeroVector, Error));
	ConfiguredRules.Pop();
	const int32 VerticalIndex = ConfiguredRules.IndexOfByPredicate([](const UCastleBuildingPCGRule* Rule)
	{
		return Rule && Rule->IsA<UCastlePCGVerticalRule>();
	});
	if (!TestTrue(TEXT("通过类型找到正式垂直规则"), VerticalIndex != INDEX_NONE)) { return false; }
	ConfiguredRules.Swap(PlanarIndex, VerticalIndex);
	AddExpectedError(TEXT("Planar 须位于 Vertical 前"), EAutomationExpectedErrorFlags::Contains, 1);
	TestFalse(TEXT("垂直规则先于水平规则时拒绝整轮"), PCG->Recompute(Board, FVector::ZeroVector, Error));
	ConfiguredRules.Swap(PlanarIndex, VerticalIndex);
	TestEqual(TEXT("配置错误均保持既有装配"), Lower->BuildingPCG->GetAppliedKey(), Before);

	// 当前两座建筑同层，只改变墙盒。借反射模拟关卡中明确设置为静态的正式 Recast 数据。
	auto* Navigation = FNavigationSystem::GetCurrent<UNavigationSystemV1>(Fixture);
	auto* Data = Cast<ARecastNavMesh>(Navigation->GetDefaultNavDataInstance(FNavigationSystem::DontCreate));
	const auto* GenerationProperty = FindFProperty<FEnumProperty>(ANavigationData::StaticClass(), TEXT("RuntimeGeneration"));
	if (!TestNotNull(TEXT("夹具具有 Recast 数据"), Data) || !TestNotNull(TEXT("导航数据有运行时生成模式"), GenerationProperty)) { return false; }
	void* Generation = GenerationProperty->ContainerPtrToValuePtr<void>(Data);
	const auto* Underlying = GenerationProperty->GetUnderlyingProperty();
	Underlying->SetIntPropertyValue(Generation, static_cast<uint64>(ERuntimeGenerationType::Static));
	Planar->bCloseDoors = false;
	AddExpectedError(TEXT("要求有效的动态 Recast"), EAutomationExpectedErrorFlags::Contains, 1);
	TestFalse(TEXT("静态 Recast 拒绝只更新墙盒的变化"), PCG->Recompute(Board, FVector::ZeroVector, Error));
	Underlying->SetIntPropertyValue(Generation, static_cast<uint64>(ERuntimeGenerationType::Dynamic));
	TestEqual(TEXT("静态 Recast 拒绝后签名仍保持稳定"), Lower->BuildingPCG->GetAppliedKey(), Before);
	TestFalse(TEXT("静态 Recast 拒绝后墙盒仍阻挡"), HasOpenPassage(*Board, Base, Side));

	const double Duration = Lower->BuildingMerge->Duration;
	Lower->BuildingMerge->Duration = 0;
	AddExpectedError(TEXT("零件合并失败：动画时长"), EAutomationExpectedErrorFlags::Contains, 1);
	AddExpectedError(TEXT("的建筑 PCG 视觉过渡失败"), EAutomationExpectedErrorFlags::Contains, 1);
	ACastleBuildingBase* Upper = Place(*this, *Board, *Room, Above, 1, ECastleTileColor::Green);
	Lower->BuildingMerge->Duration = Duration;
	if (!Upper) { return false; }
	TestTrue(TEXT("动画启动失败后本轮已提交门洞碰撞"), HasOpenPassage(*Board, Base, Side));
	TestTrue(TEXT("同轮邻房也应用了开放门洞表现"), Neighbor->BuildingPCG->GetAppliedVisualKey() != NeighborVisual);
	TestTrue(TEXT("同轮上层楼板视觉已就位"), CountVisibleParts(*Upper, TEXT("CastlePCGGroup=UpperFloor")) > 0);
	auto* Link = Lower->FindComponentByClass<UCastleLadderLinkComponent>();
	TestTrue(TEXT("同轮玩法事务的 NavLink 已登记且保留"), Link && Link->GetId().IsValid());
	const FString After = Lower->BuildingPCG->GetAppliedKey();
	TestTrue(TEXT("相同布局重算不重试失败的动画"), PCG->Recompute(Board, FVector::ZeroVector, Error));
	TestEqual(TEXT("动画失败后推进稳定键"), Lower->BuildingPCG->GetAppliedKey(), After);

	// 将错误限定在瞬态副本。无效梯高必须在取得导航变更锁前被拒绝，原链接保持有效。
	auto* Layout = Lower->HachimisLayout.Get();
	if (!TestNotNull(TEXT("农田原布局"), Layout) || !TestNotNull(TEXT("农田原梯套件"), Layout->Ladder.Get())) { return false; }
	auto* InvalidLayout = DuplicateObject(Layout, Lower);
	InvalidLayout->Ladder = DuplicateObject(Layout->Ladder.Get(), InvalidLayout);
	InvalidLayout->Ladder->Hatch.LadderTop.Z = InvalidLayout->Ladder->Hatch.LadderBottom.Z;
	Lower->HachimisLayout = InvalidLayout;
	auto* Nav = Fixture->GetSubsystem<UCastleNavigationSubsystem>();
	const auto OriginalPath = Nav->AcquireSharedPath();
	const int32 Changes = Nav->ActiveChangeCount;
	AddExpectedError(TEXT("梯链接世界高度"), EAutomationExpectedErrorFlags::Contains, 1);
	TestFalse(TEXT("拒绝高度为零的梯子"), PCG->Recompute(Board, FVector::ZeroVector, Error));
	Lower->HachimisLayout = Layout;
	TestTrue(TEXT("拒绝无效梯高不发布导航变更"), Nav->ActiveChangeCount == Changes && Nav->AcquireSharedPath() == OriginalPath);
	TestEqual(TEXT("拒绝无效梯高后保留原链接"), Lower->FindComponentByClass<UCastleLadderLinkComponent>(), Link);
	TestEqual(TEXT("拒绝无效梯高后保留签名"), Lower->BuildingPCG->GetAppliedKey(), After);

	// 先恢复作者墙，再把相同墙槽直接切到 MergedOpen，验证墙视觉与墙盒均随语义移除。
	Planar->bCloseDoors = true;
	if (!PCG->Recompute(Board, FVector::ZeroVector, Error)) { AddError(Error); return false; }
	Complete(Lower);
	Complete(Neighbor);
	TestTrue(TEXT("封闭状态恢复作者原墙"), Algo::AllOf(OriginalWall, [](const UPrimitiveComponent* Piece) { return Piece->IsVisible(); }));
	Planar->bMergeDoors = true;
	if (!PCG->Recompute(Board, FVector::ZeroVector, Error)) { AddError(Error); return false; }
	Complete(Lower);
	Complete(Neighbor);
	TestTrue(TEXT("MergedOpen 隐藏正式作者原墙"), Algo::AllOf(OriginalWall, [](const UPrimitiveComponent* Piece) { return !Piece->IsVisible(); }));
	TestTrue(TEXT("MergedOpen 在门洞外也不生成阻隔盒"), HasOpenPassage(*Board, Base, Side, -190)
		&& HasOpenPassage(*Board, Base, Side, 190));
	return true;
}

/** 斜撑、屋顶覆写以规则声明接入，同步验证重复写入、功能键隔离和撤销。 */
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCastlePCGStructureExtensions, "MovingCastle.Castle.PCG.StructureExtensions",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FCastlePCGStructureExtensions::RunTest(const FString& Parameters)
{
	using namespace CastlePCGTests;
	UWorld* Fixture = World();
	ON_SCOPE_EXIT { Fixture->DestroyWorld(false); GEngine->DestroyWorldContext(Fixture); };
	auto* Board = Fixture->SpawnActor<ACastleBoard>();
	ON_SCOPE_EXIT { RemoveFixtureBuildings(*this, *Board); };
	Board->GridSize = FIntVector(5, 4, 4);
	Board->GridOrigin = FIntVector(0, 0, 3);
	Board->PCGRuleSet = DuplicateObject(Rules(Board), Board);
	UCastleBuildingDefinition* Archer = LoadDefinition(TEXT("ArcherTower"));
	UCastleBuildingDefinition* Room = LoadDefinition(TEXT("NormalRoom"));
	if (!TestNotNull(TEXT("正式箭塔"), Archer) || !TestNotNull(TEXT("正式普通房"), Room)) { return false; }
	Board->BuildingDefinitions = {Archer, Room};
	FText Reason;
	const FIntVector Support = Board->GridOrigin + FIntVector(1, 1, 0);
	const FIntVector Above = Support + FCastlePCGBoardQuery::Up;
	const FIntVector Overhang = Above + FIntVector(1, 0, 0);
	if (!SetGreenSevenGround(*Board, Reason)) { AddError(Reason.ToString()); return false; }
	auto* SupportRoom = Place(*this, *Board, *Room, Support, 1, ECastleTileColor::Green);
	if (!SupportRoom) { return false; }
	// 正式棋盘快照应以配置的地面层为基准，即使绝对 Z 大于零也不产生悬挑。
	const TMap<FIntVector, ACastleBuildingBase*> Occupancy{{Support, SupportRoom}};
	const FCastlePCGBoardQuery GroundQuery(*Board, Occupancy, nullptr);
	TestEqual(TEXT("非零 GridOrigin.Z 的地面支撑格悬挑深度为零"), GroundQuery.GetOverhangDepth(Support), 0);
	ACastleBuildingBase* Tower = Place(*this, *Board, *Archer, Above, 2, ECastleTileColor::Green);
	if (!Tower || !TestTrue(TEXT("正式二级尾格悬挑"), Tower->GetOccupiedCoordinates().Contains(Overhang)
		&& !Board->GetBuildingAt(Overhang - FCastlePCGBoardQuery::Up))) { return false; }
	const FName BraceTag(TEXT("CastlePCGNode=SM_HC515_Archer_Cantilever"));
	TestEqual(TEXT("侧下方普通房没有承托立面，尾格不生成正式斜撑"), CountVisibleParts(*Tower, BraceTag), 0);
	// 换成真正提供立面的功能塔，验证正式挂件装配与射线、导航隔离。
	if (!Board->RemoveBuilding(SupportRoom, Reason)
		|| !Place(*this, *Board, *Archer, Support, 1, ECastleTileColor::Green))
	{
		AddError(Reason.ToString());
		return false;
	}
	Complete(Tower);
	TestEqual(TEXT("尾格所属二级箭塔实际生成一套单格悬挑斜撑"), CountVisibleParts(*Tower, BraceTag), 1);
	for (const auto* Mesh : TInlineComponentArray<UStaticMeshComponent*>(Tower))
	{
		if (!Mesh->ComponentHasTag(BraceTag)) { continue; }
		TestTrue(TEXT("正式斜撑不拦截选择射线或导航"), Mesh->GetCollisionResponseToChannel(ECC_Visibility) == ECR_Ignore
			&& !Mesh->CanEverAffectNavigation());
	}
	const UCastleHachimisV4Layout& Layout = *Tower->HachimisLayout;
	const FCastleV4Part* RoofPart = Layout.Parts.FindByPredicate([](const FCastleV4Part& Part)
	{
		return Part.Group == TEXT("Roof") && Part.Cells.Contains(FIntVector(1, 0, 0));
	});
	if (!TestNotNull(TEXT("取真实塔尾格作者屋顶"), RoofPart)) { return false; }
	const auto& Original = Tower->BuildingPCG->GetOriginalParts();
	const UPrimitiveComponent* OriginalRoof = Original[RoofPart - Layout.Parts.GetData()].Component;
	const FString Gameplay = Tower->BuildingPCG->GetAppliedGameplayKey();
	const FString Visual = Tower->BuildingPCG->GetAppliedVisualKey();

	auto* Brace = NewObject<UCastlePCGTestBraceRule>(Board->PCGRuleSet);
	auto* Roof = NewObject<UCastlePCGTestRoofRule>(Board->PCGRuleSet);
	Brace->Owner = Roof->Owner = Overhang;
	Brace->Kit = NewObject<UCastlePCGAttachmentKit>(Brace);
	Roof->Kit = NewObject<UCastlePCGAttachmentKit>(Roof);
	for (UCastlePCGAttachmentKit* Kit : {Brace->Kit.Get(), Roof->Kit.Get()})
	{
		FCastleV4Part Part = *RoofPart;
		Part.Local = FTransform::Identity;
		Part.Node = Kit == Brace->Kit ? TEXT("RegressionBrace") : TEXT("RegressionRoof");
		Kit->Parts.Add(Part);
	}
	Board->PCGRuleSet->Rules.Append({Brace, Roof});
	auto* PCG = Fixture->GetSubsystem<UCastleBuildingPCGSubsystem>();
	auto* Nav = Fixture->GetSubsystem<UCastleNavigationSubsystem>();
	const auto Before = Nav->GetSharedPath();
	FString Error;
	if (!PCG->Recompute(Board, FVector::ZeroVector, Error)) { AddError(Error); return false; }
	Complete(Tower);
	TestEqual(TEXT("纯表现规则保持 GameplayKey"), Tower->BuildingPCG->GetAppliedGameplayKey(), Gameplay);
	TestTrue(TEXT("悬挑和覆写都改变 VisualKey"), Tower->BuildingPCG->GetAppliedVisualKey() != Visual);
	TestEqual(TEXT("纯表现变化未请求导航失效"), Nav->GetSharedPath().PathRevision, Before.PathRevision);
	TestEqual(TEXT("纯表现变化未推进 Recast 构建版本"), Nav->GetSharedPath().NavigationRevision, Before.NavigationRevision);
	TestFalse(TEXT("覆写隐藏对应作者屋顶"), OriginalRoof->IsVisible());
	TestEqual(TEXT("斜撑挂件由悬挑格 Actor 拥有"), CountVisibleParts(*Tower, TEXT("CastlePCGNode=RegressionBrace")), 1);
	TestEqual(TEXT("替换屋顶由悬挑格 Actor 拥有"), CountVisibleParts(*Tower, TEXT("CastlePCGNode=RegressionRoof")), 1);

	Brace->bDuplicate = true;
	const FString Current = Tower->BuildingPCG->GetAppliedKey();
	AddExpectedError(TEXT("重复或无效"), EAutomationExpectedErrorFlags::Contains, 1);
	TestFalse(TEXT("重复挂载键拒绝整轮"), PCG->Recompute(Board, FVector::ZeroVector, Error));
	TestEqual(TEXT("拒绝保留上一稳定目标"), Tower->BuildingPCG->GetAppliedKey(), Current);
	Brace->bDuplicate = false;
	// 新的直接支撑只改变悬挑条件，之前只读六邻会遗漏某些更远的斜撑规则依赖。
	if (!Place(*this, *Board, *Room, Overhang - FCastlePCGBoardQuery::Up, 1, ECastleTileColor::Green)) { return false; }
	TestEqual(TEXT("直接支撑到位后卸下正式斜撑"), CountVisibleParts(*Tower, BraceTag), 0);
	TestEqual(TEXT("补齐支撑后移除斜撑"), CountVisibleParts(*Tower, TEXT("CastlePCGNode=RegressionBrace")), 0);
	TestEqual(TEXT("补齐支撑后移除覆写"), CountVisibleParts(*Tower, TEXT("CastlePCGNode=RegressionRoof")), 0);
	// 扩展规则退出后回到常规四分屋面，作者原装屋面仍由四分规则隐藏。
	TestFalse(TEXT("原装屋顶继续隐藏"), OriginalRoof->IsVisible());
	TestEqual(TEXT("正式常规屋面四片恢复"), CountVisibleParts(*Tower, TEXT("CastlePCGGroup=RoofQuarter")), 4);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCastlePCGRoofQuarterReversible, "MovingCastle.Castle.PCG.Structure.RoofQuarterReversible",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCastlePCGRoofQuarterReversible::RunTest(const FString& Parameters)
{
	using namespace CastlePCGTests;
	UWorld* Fixture = World();
	ON_SCOPE_EXIT { Fixture->DestroyWorld(false); GEngine->DestroyWorldContext(Fixture); };
	auto* Board = Fixture->SpawnActor<ACastleBoard>();
	ON_SCOPE_EXIT { RemoveFixtureBuildings(*this, *Board); };
	Board->GridSize = FIntVector(5, 4, 4);
	Board->PCGRuleSet = Rules(Board);
	auto* Archer = LoadDefinition(TEXT("ArcherTower"));
	auto* Room = LoadDefinition(TEXT("NormalRoom"));
	if (!TestNotNull(TEXT("正式箭塔"), Archer) || !TestNotNull(TEXT("正式普通房"), Room)) { return false; }
	Board->BuildingDefinitions = {Archer, Room};
	FText Reason;
	if (!SetGreenSevenGround(*Board, Reason)) { AddError(Reason.ToString()); return false; }

	// 从相隔两列的上层房朝箭塔侧悬挑建造，箭塔同层邻位始终为空。
	const FIntVector Cell = Board->GridOrigin + FIntVector(1, 1, 1);
	const FIntVector Side(1, 0, 0);
	const FIntVector Up = FCastlePCGBoardQuery::Up;
	if (!Place(*this, *Board, *Room, Cell - Up, 1, ECastleTileColor::Green)
		|| !Place(*this, *Board, *Room, Cell + Side * 2 - Up, 1, ECastleTileColor::Green)
		|| !Place(*this, *Board, *Room, Cell + Side * 2, 1, ECastleTileColor::Green)
		|| !Place(*this, *Board, *Room, Cell + Side * 2 + Up, 1, ECastleTileColor::Green)) { return false; }
	auto* Tower = Place(*this, *Board, *Archer, Cell, 1, ECastleTileColor::Green);
	if (!Tower) { return false; }
	const FString Visual = Tower->BuildingPCG->GetAppliedVisualKey();
	const FString Gameplay = Tower->BuildingPCG->GetAppliedGameplayKey();
	const FName RoofTag(TEXT("CastlePCGGroup=RoofQuarter"));
	// 悬挑邻居可触发收檐。检查最终在用的四片屋角，包含刷新后重新创建的组件。
	const auto CheckRoofColor = [&](ACastleBuildingBase& Owner)
	{
		TArray<UStaticMeshComponent*> Parts;
		Owner.GetComponents(Parts);
		int32 Count = 0;
		for (const UStaticMeshComponent* Part : Parts)
		{
			if (Part->IsVisible() && Part->ComponentHasTag(RoofTag))
			{
				const auto& Data = Part->GetCustomPrimitiveData().Data;
				TestTrue(Part->GetName() + TEXT(" 使用屋角所属卡的颜色"), Data.IsValidIndex(0) && Data[0] == static_cast<uint8>(Owner.GetBuildingColor()));
				++Count;
			}
		}
		TestEqual(TEXT("被检查的正式屋角数"),Count,4);
	};
	TestEqual(TEXT("初始四片常规屋面"), CountVisibleParts(*Tower, RoofTag), 4);
	CheckRoofColor(*Tower);
	FCastleBuildingDescriptor Card;
	if (!Archer->CreateDescriptor(1, ECastleTileColor::Green, ECastleItemRarity::Legendary, Card, Reason)) { AddError(Reason.ToString()); return false; }
	FCastleGridCursorTarget Cursor;
	Cursor.bValid = true;
	Cursor.Surface = ECastleGridCursorSurface::Building;
	Cursor.Cell = Cell + Side * 2 + Up;
	Cursor.Face = ECastleGridFace::NegativeX;
	Cursor.AdjacentCell = Cell + Side + Up;
	auto* Upper = Board->PlaceBuildingAtCursor(Cursor, Card, false, Reason);
	if (!Upper) { AddError(Reason.ToString()); return false; }
	for (auto* Building : Board->GetPlacedBuildings()) { Complete(Building); }
	TestNotEqual(TEXT("增加侧上方邻居切换视觉签名"), Tower->BuildingPCG->GetAppliedVisualKey(), Visual);
	TestEqual(TEXT("侧上方邻居不改变被收檐塔的玩法签名"), Tower->BuildingPCG->GetAppliedGameplayKey(), Gameplay);
	TestEqual(TEXT("收檐后仍显示四片"), CountVisibleParts(*Tower, RoofTag), 4);
	CheckRoofColor(*Tower);
	CheckRoofColor(*Upper);
	if (!Board->RemoveBuilding(Upper, Reason)) { AddError(Reason.ToString()); return false; }
	Complete(Tower);
	TestEqual(TEXT("删除邻居恢复先前屋面视觉"), Tower->BuildingPCG->GetAppliedVisualKey(), Visual);
	CheckRoofColor(*Tower);
	TestEqual(TEXT("删除邻居保持玩法签名"), Tower->BuildingPCG->GetAppliedGameplayKey(), Gameplay);

	// 二级横向箭塔的 +Y 长边只在 +X 端放邻房，两个顶格的 +Y 屋角都要切换。
	const FIntVector LongStart = Board->GridOrigin + FIntVector(1, 2, 0);
	const FIntVector LongEnd = LongStart + Side;
	ACastleBuildingBase* LongRoof = Place(*this, *Board, *Archer, LongStart, 2, ECastleTileColor::Green);
	if (!TestNotNull(TEXT("正式棋盘放置二级横向建筑"), LongRoof)
		|| !TestTrue(TEXT("长边跨越两个 X 顶格"), LongRoof->GetOccupiedCoordinates().Contains(LongEnd))) { return false; }
	const auto CountYTrim = [LongRoof, RoofTag]()
	{
		int32 Count = 0;
		for (const auto* Part : TInlineComponentArray<UStaticMeshComponent*>(LongRoof))
		{
			// 以最终发布的网格状态验证两个顶格同步换檐。
			if (Part->IsRegistered() && Part->IsVisible() && Part->ComponentHasTag(RoofTag)
				&& GetNameSafe(Part->GetStaticMesh()).EndsWith(TEXT("_FlushY"))) { ++Count; }
		}
		return Count;
	};
	const FString LongVisual = LongRoof->BuildingPCG->GetAppliedVisualKey();
	const FString LongGameplay = LongRoof->BuildingPCG->GetAppliedGameplayKey();
	const int32 Before = CountYTrim();
	ACastleBuildingBase* HalfNeighbor = Place(*this, *Board, *Room, LongEnd + FIntVector(0, 1, 0), 1, ECastleTileColor::Green);
	if (!HalfNeighbor) { return false; }
	TestNull(TEXT("同一条长边的另一端保持无邻居"), Board->GetBuildingAt(LongStart + FIntVector(0, 1, 0)));
	TestEqual(TEXT("半条长边相邻时追加两片同轴收檐"), CountYTrim(), Before + 2);
	if (!Board->RemoveBuilding(HalfNeighbor, Reason)) { AddError(Reason.ToString()); return false; }
	Complete(LongRoof);
	TestEqual(TEXT("拆掉邻居后整条长边恢复"), CountYTrim(), Before);
	TestEqual(TEXT("整边收缩可逆恢复原视觉签名"), LongRoof->BuildingPCG->GetAppliedVisualKey(), LongVisual);
	TestEqual(TEXT("整边收缩与拆除都保持玩法签名"), LongRoof->BuildingPCG->GetAppliedGameplayKey(), LongGameplay);
	return true;
}

namespace CastlePCGTests
{
	/** 截图拓扑通过正常棋盘入口复现；垂直二级农田由上下两张一级卡实际合成。 */
	struct FScreenshotStack
	{
		ACastleBuildingBase* Farm = nullptr;
		ACastleBuildingBase* Top = nullptr;
		ACastleBuildingBase* Archer = nullptr;
		ACastleBuildingBase* Corner = nullptr;
		FIntVector Base;
		FIntVector TopCell;
		FIntVector ArcherStart;
		FIntVector CornerCell;

		bool Build(FAutomationTestBase& Test, ACastleBoard& Board)
		{
			UCastleBuildingDefinition* FarmDefinition = LoadDefinition(TEXT("Farm"));
			UCastleBuildingDefinition* ArcherDefinition = LoadDefinition(TEXT("ArcherTower"));
			UCastleBuildingDefinition* Room = LoadDefinition(TEXT("NormalRoom"));
			if (!Test.TestNotNull(TEXT("农田定义"), FarmDefinition) || !Test.TestNotNull(TEXT("箭塔定义"), ArcherDefinition)
				|| !Test.TestNotNull(TEXT("普通房定义"), Room)) { return false; }
			FText Reason;
			Board.BuildingDefinitions = {FarmDefinition, ArcherDefinition, Room};
			if (!SetGreenSevenGround(Board, Reason)) { Test.AddError(Reason.ToString()); return false; }

			Base = Board.GridOrigin + FIntVector(1, 1, 0);
			TopCell = Base + FIntVector(0, 0, 2);
			CornerCell = Base + FIntVector(1, 0, 0);
			ArcherStart = CornerCell + FIntVector(0, 1, 0);
			if (!Place(Test, Board, *FarmDefinition, Base, 1, ECastleTileColor::Green)
				|| !Place(Test, Board, *FarmDefinition, Base + FCastlePCGBoardQuery::Up, 1, ECastleTileColor::Green, true)) { return false; }
			Farm = Board.GetBuildingAt(Base);
			if (!Test.TestTrue(TEXT("两张绿色农田实际合成二级垂直农田"), Farm && Farm->GetBuildingLevel() == 2
				&& Farm == Board.GetBuildingAt(Base + FCastlePCGBoardQuery::Up) && Farm->GetOccupiedCoordinates().Num() == 2))
			{
				return false;
			}
			Top = Place(Test, Board, *Room, TopCell, 1, ECastleTileColor::Green);
			Archer = Place(Test, Board, *ArcherDefinition, ArcherStart, 2, ECastleTileColor::Green);
			Corner = Place(Test, Board, *Room, CornerCell, 1, ECastleTileColor::Green);
			if (!Top || !Archer || !Corner) { return false; }
			Test.TestTrue(TEXT("绿色箭塔沿 X 横跨两格"), Archer->GetOccupiedCoordinates().Contains(ArcherStart + FIntVector(1, 0, 0)));
			Test.TestTrue(TEXT("孤立上层房保留可见且可选中的带洞楼板"), CountVisibleParts(*Top, TEXT("CastlePCGGroup=UpperFloor")) > 0);
			Test.TestTrue(TEXT("上层房可独立捕获合并所需可见零件"), CountVisibleParts(*Top) > 0);
			Test.TestTrue(TEXT("拐角普通房连通农田和箭塔两侧门洞"), HasOpenPassage(Board, Base, CornerCell)
				&& HasOpenPassage(Board, CornerCell, ArcherStart));
			TArray<FCastleActiveLadderConnection> Links;
			Board.GetWorld()->GetSubsystem<UCastleBuildingPCGSubsystem>()->GetActiveLadderConnections(&Board, Links);
			Test.TestTrue(TEXT("农田上层格持有上行到独立房的梯子"), Links.ContainsByPredicate([&](const auto& Link)
			{
				return Link.Building == Farm && Link.LowerCell == Base + FCastlePCGBoardQuery::Up && Link.UpperCell == TopCell;
			}));
			return CheckHatchCursor(Test, Board, *Top, TopCell);
		}

		bool RemoveTop(FAutomationTestBase& Test, ACastleBoard& Board)
		{
			FText Reason;
			if (!Board.RemoveBuilding(Top, Reason)) { Test.AddError(Reason.ToString()); return false; }
			Complete(Farm);
			Test.TestEqual(TEXT("撤除上层房后农田恢复四分屋面"), CountVisibleParts(*Farm, TEXT("CastlePCGGroup=RoofQuarter")), 4);
			TArray<FCastleActiveLadderConnection> Links;
			Board.GetWorld()->GetSubsystem<UCastleBuildingPCGSubsystem>()->GetActiveLadderConnections(&Board, Links);
			Test.TestEqual(TEXT("撤除独立房后仅保留农田本身的内梯"), Links.Num(), 1);
			Test.TestTrue(TEXT("撤除顶层房保留拐角两面通行"), HasOpenPassage(Board, Base, CornerCell)
				&& HasOpenPassage(Board, CornerCell, ArcherStart));
			Top = nullptr;
			return true;
		}
	};

	/** 使用真实地图、动态 Recast 和正式巡逻入口验证截图中的四点闭环。 */
	class FScreenshotPatrolCommand final : public IAutomationLatentCommand
	{
	public:
		explicit FScreenshotPatrolCommand(FAutomationTestBase& InTest) : Test(InTest) {}
		virtual bool Update() override
		{
			if (FPlatformTime::Seconds() >= Deadline)
			{
				Test.AddError(TEXT("截图拓扑的真实地图和动态 Recast 未在 120 秒内就绪。"));
				Cleanup();
				return true;
			}
			if (!Board)
			{
				for (const FWorldContext& Context : GEngine->GetWorldContexts())
				{
					if (Context.WorldType != EWorldType::Game || !Context.World()) { continue; }
					for (TActorIterator<ACastleBoard> It(Context.World()); It; ++It) { Board = *It; break; }
					if (Board) { break; }
				}
				if (!Board) { return false; }
				if (!Test.TestEqual(TEXT("截图巡逻用空白验收地图"), Board->GetPlacedBuildingCount(), 0)) { return true; }
				Nav = Board->GetWorld()->GetSubsystem<UCastleNavigationSubsystem>();
				if (!Test.TestNotNull(TEXT("动态导航子系统"), Nav)) { return true; }
			}
			if (!Nav->IsNavigationReady()) { return false; }
			if (!bBuilt)
			{
				// 恢复测试地图数据，防止同一命令行的其他验收用例受本测试影响。
				for (int32 X = 0; X < Board->GridSize.X; ++X)
				for (int32 Y = 0; Y < Board->GridSize.Y; ++Y)
				{
					FCastleGroundCell Cell;
					if (!Board->TryGetGroundCell(Board->GridOrigin + FIntVector(X, Y, 0), Cell))
					{
						Test.AddError(TEXT("TestMap1 的验收地面必须完整。"));
						return true;
					}
					Ground.Cells.Add(Cell);
				}
				Definitions = Board->BuildingDefinitions;
				bOwnsFixture = true;
				if (!Stack.Build(Test, *Board)) { Cleanup(); return true; }
				bBuilt = true;
				return false;
			}
			TActorIterator<ACastlePatrolRoute> Route(Board->GetWorld());
			if (!Test.TestTrue(TEXT("TestMap1 注册正式巡逻入口"), static_cast<bool>(Route))) { Cleanup(); return true; }
			auto* System = FNavigationSystem::GetCurrent<UNavigationSystemV1>(Board->GetWorld());
			int32 ExternalLinks = 0;
			const FTransform TopFrame = CastleV4PCG::CellFrame(*Board, Stack.TopCell);
			for (const auto* Link : TInlineComponentArray<UCastleLadderLinkComponent*>(Stack.Farm))
			{
				const FTransform Frame = Link->GetComponentTransform();
				const FVector TopStand = Frame.TransformPosition(Link->TopStandOffset);
				if (TopFrame.InverseTransformPosition(TopStand).Z < 0.0) { continue; }
				++ExternalLinks;
				// 使用与功能 Link 相同的落脚点，校验入口和出口在各自楼板的多边形内。
				for (const FVector Stand : {Frame.TransformPosition(Link->BottomStandOffset), TopStand})
				{
					FNavLocation Projected;
					Test.TestTrue(FString::Printf(TEXT("外梯落脚点 %s 精确投影到 Recast"), *Stand.ToString()),
						System && System->ProjectPointToNavigation(Stand, Projected, FVector(10, 10, 20))
						&& FVector::Dist2D(Stand, Projected.Location) < 1.0);
				}
			}
			Test.TestEqual(TEXT("垂直农田顶层恰有一个可通向独立房的外梯"), ExternalLinks, 1);
			TArray<FVector> Points;
			auto AddPoint = [&](ACastleBuildingBase& Building, const FIntVector& Cell)
			{
				const FTransform Frame = CastleV4PCG::CellFrame(*Board, Cell);
				const double Height = Building.HachimisLayout->StandingHeight;
				FVector WorldPoint;
				FText Reason;
				// 通过和按 P 相同的 Pawn 射线入口选取各自楼板，保持所测路径点的真实层归属。
				for (const double X : {0.0, -100.0, 100.0})
				for (const double Y : {0.0, -100.0, 100.0})
				{
					const FVector Eye = Frame.TransformPosition(FVector(X, Y, Height + 55));
					const FVector Below = Frame.TransformPosition(FVector(X, Y, Height - 10));
					if (ACastlePatrolRoute::TryResolveWaypointFromRay(Board->GetWorld(), Eye, Below, WorldPoint, Reason))
					{
						Points.Add(WorldPoint);
						return true;
					}
				}
				Test.AddError(Reason.ToString());
				return false;
			};
			FText Reason;
			const bool bFarm = AddPoint(*Stack.Farm, Stack.Base);
			const bool bTop = AddPoint(*Stack.Top, Stack.TopCell);
			const bool bCorner = AddPoint(*Stack.Corner, Stack.CornerCell);
			const bool bArcher = AddPoint(*Stack.Archer, Stack.ArcherStart);
			if (bFarm && bTop && bCorner && bArcher)
			{
				const bool bSubmitted = Route->SetWorldWaypoints(Points, Reason);
				const FCastleSharedNavigationPath Path = Nav->GetSharedPath();
				if (!Test.TestTrue(TEXT("农田底层、独立顶房、拐角房和箭塔形成可走通的四点 Recast 闭环"),
					bSubmitted && Path.bValid && Path.bClosedLoop && Path.Waypoints.Num() == 4))
				{
					Test.AddError(Reason.IsEmpty() ? Nav->LastFailure.ToString() : Reason.ToString());
				}
			}
			Stack.RemoveTop(Test, *Board);
			Cleanup();
			return true;
		}
	private:
		void Cleanup()
		{
			if (!bOwnsFixture) { return; }
			bOwnsFixture = false;
			Nav->ClearSharedRoute();
			FText Reason;
			// 此处只有本测试拥有的空棋盘才会进入清理。
			RemoveFixtureBuildings(Test, *Board);
			Board->BuildingDefinitions = Definitions;
			if (!Board->ApplyGroundGenerationResult(Ground, Reason)) { Test.AddError(Reason.ToString()); }
		}

		FAutomationTestBase& Test;
		double Deadline = FPlatformTime::Seconds() + 120.0;
		ACastleBoard* Board = nullptr;
		UCastleNavigationSubsystem* Nav = nullptr;
		FCastleGroundGenerationResult Ground;
		TArray<TObjectPtr<UCastleBuildingDefinition>> Definitions;
		FScreenshotStack Stack;
		bool bOwnsFixture = false;
		bool bBuilt = false;
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCastlePCGScreenshotStack, "MovingCastle.Castle.PCG.ScreenshotStack",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FCastlePCGScreenshotStack::RunTest(const FString& Parameters)
{
	UWorld* World = CastlePCGTests::World();
	ON_SCOPE_EXIT { World->DestroyWorld(false); GEngine->DestroyWorldContext(World); };
	auto* Board = World->SpawnActor<ACastleBoard>();
	ON_SCOPE_EXIT { CastlePCGTests::RemoveFixtureBuildings(*this, *Board); };
	Board->GridSize = FIntVector(6, 6, 5);
	Board->PCGRuleSet = CastlePCGTests::Rules(Board);
	CastlePCGTests::FScreenshotStack Stack;
	return Stack.Build(*this, *Board) && Stack.RemoveTop(*this, *Board);
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCastlePCGScreenshotPatrol, "MovingCastle.Castle.PCG.ScreenshotPatrol",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FCastlePCGScreenshotPatrol::RunTest(const FString& Parameters)
{
	ADD_LATENT_AUTOMATION_COMMAND(CastlePCGTests::FScreenshotPatrolCommand(*this));
	return true;
}

#if WITH_EDITOR
namespace CastlePCGTests
{
	/** 使用 MainMap 原有棋盘、Recast 与巡逻入口。各布局依次建造并拆除，PIE 结束后整套夹具随世界销毁。 */
	class FMainMapStackedLadderPatrol final : public IAutomationLatentCommand
	{
		using EType = ECastleBuildingType;
		struct FScenario
		{
			const TCHAR* Name;
			TArray<EType> Floors;
			bool bMergeTop = false;
		};

	public:
		explicit FMainMapStackedLadderPatrol(FAutomationTestBase& InTest) : Test(InTest) {}

		bool Update() override
		{
			if (FPlatformTime::Seconds() >= Deadline)
			{
				Test.AddError(FString::Printf(TEXT("MainMap PIE 或动态 Recast 等待超时，布局索引 %d。"), ScenarioIndex));
				return true;
			}
			UWorld* World = GEditor->PlayWorld;
			if (!World || !World->HasBegunPlay()) { return false; }
			if (!Board)
			{
				const auto* Director = World->GetSubsystem<UCastleDirectorSubsystem>();
				const TActorIterator<ACastleBoard> BoardIt(World);
				const TActorIterator<ACastlePatrolRoute> RouteIt(World);
				if (!Test.TestTrue(TEXT("正式 MainMap 提供导演、棋盘和巡逻入口"),
					Director && BoardIt && RouteIt)) { return true; }
				// MainMap 在 BeginPlay 后的世界 Tick 启动导演，沿用本用例的总超时时间等待就绪。
				if (!Director->IsRunning()) { return false; }
				Board = *BoardIt;
				Route = *RouteIt;
				Nav = World->GetSubsystem<UCastleNavigationSubsystem>();
				if (!Test.TestNotNull(TEXT("正式动态导航子系统"), Nav)
					|| !Test.TestEqual(TEXT("正式地图使用空棋盘"), Board->GetPlacedBuildingCount(), 0)) { return true; }
				FText Reason;
				if (!Board->ExpandMainTowerLayers(5, Reason)) { Test.AddError(Reason.ToString()); return true; }
			}
			if (!Nav->IsNavigationReady()) { return false; }
			const FScenario& Scenario = Scenarios[ScenarioIndex];
			const FIntVector Tower = Board->GetBoardCenterCoordinate();
			const FIntVector Base = Tower + FIntVector(1, 0, 0);
			if (!bPlaced)
			{
				if (!Build(Scenario, Tower, Base)) { return true; }
				bPlaced = true;
				return false;
			}
			if (!CheckRoute(Scenario, Base)) { return true; }
			++ScenarioIndex;
			if (ScenarioIndex == UE_ARRAY_COUNT(Scenarios)) { return true; }

			// 保留同一张真实地图的塔面和导航配置，清除上一组路线与其建筑后才进入下一组。
			Nav->ClearSharedRoute();
			RemoveFixtureBuildings(Test, *Board);
			bPlaced = false;
			return false;
		}

	private:
		bool Build(const FScenario& Scenario, const FIntVector& Tower, const FIntVector& Base)
		{
			FText Reason;
			const auto* Side = Board->FindTowerSideCell(Tower, ECastleGridFace::PositiveX);
			if (!Test.TestNotNull(TEXT("正式塔正门侧有匹配面"), Side)) { return false; }
			const ECastleTileColor Color = Side->Color;
			auto PlaceFrom = [&](EType Type, const FCastleGridCursorTarget& Target, ECastleTileColor CardColor)
			{
				const auto* Definition = Board->FindBuildingDefinition(Type);
				if (!Test.TestNotNull(TEXT("棋盘配有正式建筑定义"), Definition)) { return false; }
				FCastleBuildingDescriptor Card;
				if (!Definition->CreateDescriptor(1, CardColor, Type == EType::NormalRoom ? ECastleItemRarity::None : ECastleItemRarity::Rare, Card, Reason)) { Test.AddError(Reason.ToString()); return false; }
				auto* Building = Board->PlaceBuildingAtCursor(Target, Card, false, Reason);
				if (!Test.TestNotNull(Target.AdjacentCell.ToString(), Building)) { Test.AddError(Reason.ToString()); return false; }
				Complete(Building);
				for (ACastleBuildingBase* Placed : Board->GetPlacedBuildings()) { Complete(Placed); }
				return true;
			};
			auto PlaceAtTower = [&](EType Type, const FIntVector& Offset, ECastleGridFace Face)
			{
				const auto* Panel = Board->FindTowerSideCell(Tower, Face);
				if (!Test.TestNotNull(TEXT("正式塔面存在"), Panel)) { return false; }
				FCastleGridCursorTarget Target;
				Target.bValid = true;
				Target.Surface = ECastleGridCursorSurface::MainTowerSide;
				Target.Cell = Tower;
				Target.AdjacentCell = Tower + Offset;
				Target.Face = Face;
				return PlaceFrom(Type, Target, Panel->Color);
			};
			const FIntVector South(0, -1, 0);
			if (!PlaceAtTower(Scenario.Floors[0], FIntVector(1, 0, 0), ECastleGridFace::PositiveX)
				|| !PlaceAtTower(EType::NormalRoom, FIntVector(-1, 0, 0), ECastleGridFace::NegativeX)
				|| !PlaceAtTower(EType::NormalRoom, South, ECastleGridFace::NegativeY)) { return false; }
			// 主塔门内地板彼此隔离。南侧三格从塔外接通两扇门，保证返程经过实际房间。
			for (const int32 X : {-1, 1})
			{
				FCastleGridCursorTarget Corner;
				Corner.bValid = true;
				Corner.Surface = ECastleGridCursorSurface::Building;
				// 从两座门房各自向南接出同色普通房，再由普通房的同功能匹配接通中段。
				Corner.Cell = Tower + FIntVector(X, 0, 0);
				Corner.AdjacentCell = Corner.Cell + South;
				Corner.Face = ECastleGridFace::NegativeY;
				const auto* Source = Board->GetBuildingAt(Corner.Cell);
				if (!Test.TestNotNull(TEXT("两侧门房已完成放置"), Source)
					|| !PlaceFrom(EType::NormalRoom, Corner, Source->GetBuildingColor())) { return false; }
			}
			for (int32 Floor = 1; Floor < Scenario.Floors.Num(); ++Floor)
			{
				const auto* Definition = Board->FindBuildingDefinition(Scenario.Floors[Floor]);
				if (!Test.TestNotNull(TEXT("竖叠楼层的正式建筑定义"), Definition)
					|| !Place(Test, *Board, *Definition, Base + FIntVector(0, 0, Floor), 1, Color,
						Scenario.bMergeTop && Floor == Scenario.Floors.Num() - 1)) { return false; }
			}
			if (Scenario.bMergeTop)
			{
				const FIntVector Second = Base + FCastlePCGBoardQuery::Up;
				const auto* Double = Board->GetBuildingAt(Second);
				return Test.TestTrue(TEXT("2F 和 3F 的两张农田确实合成竖向二级农田"), Double
					&& Double->GetBuildingLevel() == 2 && Double == Board->GetBuildingAt(Second + FCastlePCGBoardQuery::Up));
			}
			return true;
		}

		bool CheckRoute(const FScenario& Scenario, const FIntVector& Base)
		{
			UWorld* World = Board->GetWorld();
			auto* Navigation = FNavigationSystem::GetCurrent<UNavigationSystemV1>(World);
			auto* PCG = World->GetSubsystem<UCastleBuildingPCGSubsystem>();
			const auto* Drawing = World->GetSubsystem<UCastlePatrolPathVisualizationSubsystem>();
			if (!Test.TestTrue(TEXT("使用 MainMap 原有 Recast、PCG 和巡逻线子系统"), Navigation && PCG && Drawing
				&& Cast<ARecastNavMesh>(Navigation->GetDefaultNavDataInstance(FNavigationSystem::DontCreate))
				&& Drawing->IsPathDrawingEnabled())) { return false; }

			TArray<FCastleActiveLadderConnection> Links;
			PCG->GetActiveLadderConnections(Board, Links);
			const int32 ExpectedLadders = Scenario.Floors.Num() - 1;
			if (!Test.TestEqual(Scenario.Name + FString(TEXT(" 梯子总数")), Links.Num(), ExpectedLadders)) { return false; }
			for (int32 Floor = 0; Floor < ExpectedLadders; ++Floor)
			{
				const FIntVector Lower = Base + FIntVector(0, 0, Floor);
				const auto* Connection = Links.FindByPredicate([&](const FCastleActiveLadderConnection& Link)
				{
					return Link.LowerCell == Lower && Link.UpperCell == Lower + FCastlePCGBoardQuery::Up;
				});
				if (!Test.TestNotNull(Lower.ToString() + TEXT(" 已注册跨层梯"), Connection)) { return false; }
				const TInlineComponentArray<UCastleLadderLinkComponent*> Components(Connection->Building.Get());
				const auto* Match = Components.FindByPredicate([&](const UCastleLadderLinkComponent* Component)
				{
					const FTransform& Frame = Component->GetComponentTransform();
					return Component->IsRegistered() && Component->GetId().IsValid()
						&& Frame.TransformPosition(Component->LadderBottomOffset).Equals(Connection->BottomWorldLocation, 0.1);
				});
				if (!Test.TestNotNull(Lower.ToString() + TEXT(" 注册了对应的实际梯组件"), Match)) { return false; }
				const auto* Link = *Match;
				const FTransform& Frame = Link->GetComponentTransform();
				for (const FVector& Offset : {Link->BottomStandOffset, Link->TopStandOffset})
				{
					const FVector Stand = Frame.TransformPosition(Offset);
					FNavLocation Projected;
					Test.TestTrue(FString::Printf(TEXT("%s 格 %s 的梯子落脚点 %s 精确投影到 Recast"),
						Scenario.Name, *Lower.ToString(), *Stand.ToString()), Navigation->ProjectPointToNavigation(Stand, Projected, FVector(10, 10, 20))
						&& FVector::Dist2D(Stand, Projected.Location) < 1.0);
				}
			}

			TArray<FVector> Points;
			FText Reason;
			for (int32 Floor = 0; Floor < Scenario.Floors.Num(); ++Floor)
			{
				const FIntVector Cell = Base + FIntVector(0, 0, Floor);
				const auto* Building = Board->GetBuildingAt(Cell);
				if (!Test.TestTrue(TEXT("选点格有正式楼板资产"), Building && Building->HachimisLayout)) { return false; }
				const auto Frame = CastleV4PCG::CellFrame(*Board, Cell);
				const FVector Expected = Frame.TransformPosition(FVector(0, 0, Building->HachimisLayout->StandingHeight));
				// 用各层格心的短射线命中本层实际铺面，并从独立格高核对解析结果。
				const FVector Z = Frame.TransformVector(FVector::UpVector);
				FVector Waypoint;
				if (!Test.TestTrue(Cell.ToString() + TEXT(" 通过正式放点解析获得本层格心"),
					ACastlePatrolRoute::TryResolveWaypointFromRay(World, Expected + 55.0 * Z, Expected - 10.0 * Z, Waypoint, Reason)
					&& Waypoint.Equals(Expected, 0.1)))
				{
					Test.AddError(Reason.ToString());
					return false;
				}
				Points.Add(Waypoint);
			}
			const bool bSubmitted = Route->SetWorldWaypoints(Points, Reason);
			const FCastleSharedNavigationPath Path = Nav->GetSharedPath();
			if (!Test.TestTrue(Scenario.Name + FString(TEXT(" 经过各层并从门 A 通往门 B")),
				bSubmitted && Path.bValid && Path.bTowerDispatch && Path.Waypoints.Num() == Points.Num() + 2))
			{
				Test.AddError(bSubmitted ? Nav->LastFailure.ToString() : Reason.ToString());
				return false;
			}
			Test.TestEqual(TEXT("所有梯子各有一次上行、一次下行攀爬区间"), Path.LadderRanges.Num(), 2 * ExpectedLadders);
			int32 Ascending = 0;
			int32 Descending = 0;
			for (const auto& Range : Path.LadderRanges)
			{
				FVector Start, End, Direction;
				Path.SamplePatrol(Range.StartDist, Start, Direction);
				Path.SamplePatrol(Range.EndDist, End, Direction);
				Ascending += End.Z - Start.Z > Board->LayerHeight * 0.5;
				Descending += Start.Z - End.Z > Board->LayerHeight * 0.5;
			}
			Test.TestEqual(TEXT("上行攀爬跨越预期楼层"), Ascending, ExpectedLadders);
			Test.TestEqual(TEXT("下行攀爬回到 1F 后绕塔回门 B"), Descending, ExpectedLadders);

			int32 VisibleSegments = 0;
			for (TActorIterator<AActor> It(World); It; ++It)
			{
				const USceneComponent* Root = It->GetRootComponent();
				if (!Root || Root->GetFName() != TEXT("CastlePatrolPathSegments")) { continue; }
				for (const auto* Segment : TInlineComponentArray<USplineMeshComponent*>(*It))
				{
					VisibleSegments += Segment->IsRegistered() && Segment->IsVisible() && Segment->GetStaticMesh();
				}
			}
			Test.TestTrue(Scenario.Name + FString(TEXT(" 真实共享巡逻轨迹已生成完整可见线段")),
				VisibleSegments > 0 && VisibleSegments == Path.PatrolPoints.Num() - 1);
			return true;
		}

		const FScenario Scenarios[5] = {
			{TEXT("房→农田→蜂巢→箭塔"), {EType::NormalRoom, EType::Farm, EType::BeeHive, EType::ArcherTower}},
			{TEXT("四层普通房"), {EType::NormalRoom, EType::NormalRoom, EType::NormalRoom, EType::NormalRoom}},
			{TEXT("蜂巢→房→房"), {EType::BeeHive, EType::NormalRoom, EType::NormalRoom}},
			{TEXT("房→房→蜂巢"), {EType::NormalRoom, EType::NormalRoom, EType::BeeHive}},
			{TEXT("房→竖向二级农田"), {EType::NormalRoom, EType::Farm, EType::Farm}, true},
		};
		FAutomationTestBase& Test;
		double Deadline = FPlatformTime::Seconds() + 120.0;
		ACastleBoard* Board = nullptr;
		ACastlePatrolRoute* Route = nullptr;
		UCastleNavigationSubsystem* Nav = nullptr;
		int32 ScenarioIndex = 0;
		bool bPlaced = false;
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCastlePCGMainMapStackedLadderPatrol, "MovingCastle.Castle.PCG.StackedLadder.MainMapPatrol",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FCastlePCGMainMapStackedLadderPatrol::RunTest(const FString& Parameters)
{
	if (!CastlePIEAutomation::StartPIE(*this, TEXT("/Game/MovingCastle/Maps/MainMap"))) { return false; }
	ADD_LATENT_AUTOMATION_COMMAND(CastlePCGTests::FMainMapStackedLadderPatrol(*this));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand(CastlePIEAutomation::StopPIE()));
	return true;
}
#endif

#endif
