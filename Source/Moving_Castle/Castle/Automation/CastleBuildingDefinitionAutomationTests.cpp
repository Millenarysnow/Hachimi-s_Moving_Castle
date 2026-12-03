// Copyright Epic Games, Inc. All Rights Reserved.

#if WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"

#include "CastleBackpackComponent.h"
#include "CastleBuildingTestUtilities.h"
#include "Castle/PCG/HachimisV4/CastleHachimisV4Layout.h"
#include "NavigationSystem.h"
#include "Components/Building/BuildingGameplayRootComponent.h"
#include "Components/ChildActorComponent.h"
#include "Components/SceneComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "Misc/ScopeExit.h"

/** 数据校验只检查等级和类型；模型完整性由生成实例后的视觉配置严格检查。 */
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCastleBuildingDefinitionValidationTest, "MovingCastle.Logic.BuildingDefinitionValidation",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCastleBuildingDefinitionValidationTest::RunTest(const FString& Parameters)
{
	UCastleBuildingDefinition* Definition = CastleBuildingTests::MakeDefinition(ECastleBuildingType::ArcherTower);
	FText Reason;
	TestTrue(TEXT("仅有原生等级类的数据定义通过类型校验"), Definition->ValidateConfiguration(Reason));
	TestTrue(TEXT("二级水平占格解析为水平类"), Definition->ResolveBuildingClassForDimensions(2, FIntVector(2, 1, 1)) == ACastleArcherTowerLevel2::StaticClass());
	TestTrue(TEXT("二级垂直占格解析为垂直类"), Definition->ResolveBuildingClassForDimensions(2, FIntVector(1, 1, 2)) == ACastleArcherTowerLevel2::StaticClass());
	TestNull(TEXT("非法二级占格尺寸不自动回退到其他类"), Definition->ResolveBuildingClassForDimensions(2, FIntVector(2, 2, 1)));
	FCastleBuildingDescriptor Card;
	TestTrue(TEXT("定义工厂创建二级卡牌"), Definition->CreateDescriptor(2, ECastleTileColor::Red, ECastleItemRarity::Rare, Card, Reason));
	TestTrue(TEXT("卡牌保留准确资产身份与等级类"), Card.Definition == Definition && Card.GetBuildingClass() == ACastleArcherTowerLevel2::StaticClass());
	TestFalse(TEXT("不存在的等级不能以其他等级替代"), Definition->CreateDescriptor(6, ECastleTileColor::Red, ECastleItemRarity::Rare, Card, Reason));
	Definition->Levels[1].Level = 3;
	TestFalse(TEXT("重复和跳号等级会被拒绝"), Definition->ValidateConfiguration(Reason));
	Definition->Levels[1].Level = 2;
	Definition->Levels[0].BuildingClass = ACastleArcherTowerLevel2::StaticClass();
	TestFalse(TEXT("等级逻辑类与配置等级不一致时被拒绝"), Definition->ValidateConfiguration(Reason));
	return true;
}

/** 在真实 World 中验证缺模型时不消耗卡牌，并验证显式测试模型的合成与回收。 */
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCastleBuildingDefinitionPlacementTest, "MovingCastle.Logic.BuildingDefinitionPlacement",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCastleBuildingDefinitionPlacementTest::RunTest(const FString& Parameters)
{
	const UWorld::InitializationValues Settings = UWorld::InitializationValues().AllowAudioPlayback(false)
		.CreatePhysicsScene(true).CreateNavigation(false).CreateAISystem(false).ShouldSimulatePhysics(false);
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false, NAME_None, nullptr, true, ERHIFeatureLevel::Num, &Settings);
	if (!TestNotNull(TEXT("创建真实建造世界"), World)) { return false; }
	// 合成会真实销毁旧 Actor，因此测试也必须提供 WorldContext，避免走无上下文的销毁路径。
	FWorldContext& Context = GEngine->CreateNewWorldContext(EWorldType::Game);
	Context.SetCurrentWorld(World);
	ON_SCOPE_EXIT { World->DestroyWorld(false); GEngine->DestroyWorldContext(World); };
	ACastleBoard* Board = World->SpawnActor<ACastleBoard>();
	Board->GridSize = FIntVector(2, 2, 3);
	UCastleBuildingDefinition* Definition = CastleBuildingTests::MakeDefinition(ECastleBuildingType::ArcherTower);
	Board->BuildingDefinitions = { Definition };
	FCastleGroundGenerationResult Ground;
	for (int32 X = 0; X < 2; ++X)
	{
		for (int32 Y = 0; Y < 2; ++Y)
		{
			FCastleGroundCell Cell;
			Cell.Coordinate = FIntVector(X, Y, 0);
			Cell.Color = ECastleTileColor::Red;

			Ground.Cells.Add(Cell);
		}
	}
	FText Reason;
	if (!TestTrue(TEXT("配置测试地面"), Board->ApplyGroundGenerationResult(Ground, Reason))) { return false; }
	FCastleBuildingDescriptor Card;
	Definition->CreateDescriptor(1, ECastleTileColor::Red, ECastleItemRarity::Rare, Card, Reason);
	int32 AddedIndex = INDEX_NONE;
	if (!TestTrue(TEXT("先将待放置卡牌加入背包"), Board->PrototypeBackpack->TryAddBuilding(
		Definition, 1, ECastleTileColor::Red, ECastleItemRarity::Rare, AddedIndex, Reason))) { return false; }
	TestNull(TEXT("缺少美术模型时明确拒绝放置"), Board->PlaceBuildingFromBackpack(
		FIntVector::ZeroValue, Board->PrototypeBackpack, AddedIndex, false, Reason));
	TestTrue(TEXT("错误指出缺少模型并包含实际类名"), Reason.ToString().Contains(TEXT("缺少可见美术模型"))
		&& Reason.ToString().Contains(TEXT("CastleArcherTowerLevel1")));
	TestEqual(TEXT("缺模型不消耗背包卡牌"), Board->PrototypeBackpack->GetItemCount(), int64{1});
	TestEqual(TEXT("缺模型不提交建筑索引"), Board->GetPlacedBuildingCount(), 0);
	TestEqual(TEXT("缺模型不提交格子占用"), Board->GetOccupiedRoomCellCount(), 0);
	FCastleBuildingDescriptor UnusedCard;
	Board->PrototypeBackpack->TryTakeOneFromHotbarSilent(AddedIndex, UnusedCard, Reason);
	// 缺模型失败边界验证完毕后，为后续合成测试显式提供模型输入。
	CastleBuildingTests::FScopedNativeBuildingModels TestModels(World);
	ACastleBuildingBase* First = Board->PlaceBuilding(FIntVector(0, 0, 0), Card, false, Reason);
	if (!TestNotNull(TEXT("一级模型放置成功"), First)) { AddError(Reason.ToString()); return false; }
	TestFalse(TEXT("首次放置先播放原有飞入"), First->bHasCompletedPlacement);
	TestTrue(TEXT("原有放置飞入完整完成"), CastleBuildingTests::CompletePlacement(First));
	TestNull(TEXT("建筑不再包含原生占位网格"), First->GetDefaultSubobjectByName(TEXT("PrototypeMesh")));
	ACastleBuildingBase* Merged = Board->PlaceBuilding(FIntVector(1, 0, 0), Card, true, Reason);
	if (!TestNotNull(TEXT("第二张一级卡先放入棋盘"), Merged)) { AddError(Reason.ToString()); return false; }
	TestEqual(TEXT("第二座建筑飞入期间仍保持一级"), Board->GetPlacedBuildingCount(), 2);
	CastleBuildingTests::CompletePlacement(Merged);
	Merged = CastleBuildingTests::FindPlacedLevel(Board, 2);
	if (!TestNotNull(TEXT("飞入完成后两张一级卡自动合成"), Merged)) { return false; }
	TestEqual(TEXT("合成结果为二级"), Merged->GetBuildingLevel(), 2);
	TestTrue(TEXT("升级后仍引用同一建筑定义"), Merged->GetBuildingDefinition() == Definition);
	TestTrue(TEXT("二级使用测试显式提供的模型"), Merged->GetVisualBounds().IsValid != 0);
	TestEqual(TEXT("合成建筑占用两格"), Merged->GetOccupiedCoordinates().Num(), 2);
	if (!TestTrue(TEXT("指定格回收成功"), Board->DemolishBuildingCellToBackpack(
		Merged, FIntVector::ZeroValue, Board->PrototypeBackpack, Reason))) { AddError(Reason.ToString()); return false; }
	auto* Survivor = Board->GetBuildingAt(FIntVector(1, 0, 0));
	if (!TestNotNull(TEXT("另一格仍有降级建筑"), Survivor)) { return false; }
	TestEqual(TEXT("另一格降级成一级"), Survivor->GetBuildingLevel(), 1);
	FCastleBuildingDescriptor Recovered;
	TestTrue(TEXT("回收后的卡牌存在"), Board->PrototypeBackpack->TryGetItemAt(0, Recovered));
	TestTrue(TEXT("背包保留同一 Data Asset、色号并返还一级"), Recovered.Definition == Definition
		&& Recovered.Level == 1 && Recovered.Color == Card.Color && Recovered.Rarity == Card.Rarity);
	ACastleBuildingBase* Replaced = Board->PlaceBuildingFromBackpack(FIntVector(0, 0, 0), Board->PrototypeBackpack, 0, false, Reason);
	if (!TestNotNull(TEXT("回收的一级卡可放回原格"), Replaced)) { AddError(Reason.ToString()); return false; }
	TestTrue(TEXT("重新放置仍播放原有 Assembly Flight"), CastleBuildingTests::CompletePlacement(Replaced));
	TestEqual(TEXT("回收卡重新放置只占瞄准格"), Replaced->GetOccupiedCoordinates().Num(), 1);
	TestTrue(TEXT("重新放置仍引用同一定义"), Replaced->GetBuildingDefinition() == Definition);
	Board->RemoveBuilding(Replaced, Reason);
	Board->RemoveBuilding(Survivor, Reason);

	// 同类逻辑类、颜色和数字相同，但不同资产定义的建筑不能混合升级。
	ACastleBuildingBase* Original = Board->PlaceBuilding(FIntVector(0, 0, 0), Card, false, Reason);
	CastleBuildingTests::CompletePlacement(Original);
	UCastleBuildingDefinition* OtherDefinition = CastleBuildingTests::MakeDefinition(ECastleBuildingType::ArcherTower);
	OtherDefinition->CreateDescriptor(1, ECastleTileColor::Red, ECastleItemRarity::Rare, Card, Reason);
	ACastleBuildingBase* Other = Board->PlaceBuilding(FIntVector(1, 0, 0), Card, true, Reason);
	CastleBuildingTests::CompletePlacement(Other);
	TestTrue(TEXT("不同定义的同类建筑不会误合成"), Original != nullptr && Other != nullptr && Board->GetPlacedBuildingCount() == 2);
	return true;
}

/**
 * 使用正式定义与正式箭塔蓝图验证完整生成链路。
 * 先保存蓝图直接生成时的组件变换，再与棋盘合成、回收重新放置的结果比较，
 * 防止未来再次由生成流程覆盖模型作者在蓝图里填写的缩放或局部变换。
 */
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCastleDirectBuildingBlueprintTest, "MovingCastle.Logic.DirectBuildingBlueprint",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCastleDirectBuildingBlueprintTest::RunTest(const FString& Parameters)
{
	UCastleBuildingDefinition* Definition = LoadObject<UCastleBuildingDefinition>(nullptr,
		TEXT("/Game/MovingCastle/Data/Buildings/DA_ArcherTower.DA_ArcherTower"));
	if (!TestNotNull(TEXT("加载正式箭塔定义"), Definition)) { return false; }
	FText Reason;
	if (!TestTrue(TEXT("正式定义配置有效"), Definition->ValidateConfiguration(Reason))) { AddError(Reason.ToString()); return false; }
	const FCastleBuildingLevelDefinition* Level2 = Definition->FindLevel(2);
	if (!TestNotNull(TEXT("定义存在二级"), Level2)) { return false; }
	// 从正式等级定义取得蓝图，资产移动到 BP 目录后仍验证真实生成类，不依赖旧导入目录。
	UClass* BlueprintClass = Level2->BuildingClass.Get();
	if (!TestNotNull(TEXT("加载二级建筑蓝图"), BlueprintClass)) { return false; }
	TestTrue(TEXT("Data Asset 直接选择二级蓝图"), BlueprintClass->HasAnyClassFlags(CLASS_CompiledFromBlueprint));
	TestTrue(TEXT("二级蓝图继承对应 C++ 等级类"), BlueprintClass->IsChildOf(ACastleArcherTowerLevel2::StaticClass()));

	const UWorld::InitializationValues Settings = UWorld::InitializationValues().AllowAudioPlayback(false)
		.CreatePhysicsScene(true).CreateNavigation(true).CreateAISystem(false).ShouldSimulatePhysics(false);
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false, NAME_None, nullptr, true, ERHIFeatureLevel::Num, &Settings);
	if (!TestNotNull(TEXT("创建蓝图回归测试世界"), World)) { return false; }
	FWorldContext& Context = GEngine->CreateNewWorldContext(EWorldType::Game);
	Context.SetCurrentWorld(World);
	ON_SCOPE_EXIT { World->DestroyWorld(false); GEngine->DestroyWorldContext(World); };

	// 四级作者模型有原生内梯。夹具与真实地图一样提供动态 Recast 数据。
	UNavigationSystemV1* Navigation = FNavigationSystem::GetCurrent<UNavigationSystemV1>(World);
	if (!TestTrue(TEXT("正式蓝图夹具创建导航数据"), Navigation && Navigation->GetDefaultNavDataInstance(FNavigationSystem::Create))) { return false; }
	// 原生 SpawnActor 的结果作为存档配置基线，独立检查作者变换。
	ACastleBuildingBase* Reference = World->SpawnActor<ACastleBuildingBase>(BlueprintClass);
	if (!TestNotNull(TEXT("直接生成蓝图基线 Actor"), Reference)) { return false; }
	TArray<USceneComponent*> ReferenceComponents;
	Reference->GetComponents<USceneComponent>(ReferenceComponents);
	TMap<FName, FTransform> AuthoredTransforms;
	for (const USceneComponent* Component : ReferenceComponents)
	{
		if (Component->CreationMethod == EComponentCreationMethod::SimpleConstructionScript)
		{
			AuthoredTransforms.Add(Component->GetFName(), Component->GetRelativeTransform());
		}
	}
	TestTrue(TEXT("蓝图包含直接模型组件"), !AuthoredTransforms.IsEmpty());
	const FVector AuthoredRootScale = Reference->GetActorScale3D();
	Reference->Destroy();

	ACastleBoard* Board = World->SpawnActor<ACastleBoard>();
	Board->GridSize = FIntVector(2, 2, 3);
	Board->BuildingDefinitions = { Definition };
	FCastleGroundGenerationResult Ground;
	for (int32 X = 0; X < 2; ++X)
	{
		for (int32 Y = 0; Y < 2; ++Y)
		{
			FCastleGroundCell Cell;
			Cell.Coordinate = FIntVector(X, Y, 0);
			Cell.Color = ECastleTileColor::Red;

			Ground.Cells.Add(Cell);
		}
	}
	if (!TestTrue(TEXT("配置正式蓝图测试地面"), Board->ApplyGroundGenerationResult(Ground, Reason))) { return false; }
	FCastleBuildingDescriptor Card;
	Definition->CreateDescriptor(1, ECastleTileColor::Red, ECastleItemRarity::Rare, Card, Reason);
	ACastleBuildingBase* FirstPlacement = Board->PlaceBuilding(FIntVector(0, 0, 0), Card, false, Reason);
	if (!TestNotNull(TEXT("放置第一座一级箭塔"), FirstPlacement)) { return false; }
	if (!CastleBuildingTests::CompletePlacement(FirstPlacement)) { AddError(TEXT("第一座箭塔飞入失败。")); return false; }
	ACastleBuildingBase* Merged = Board->PlaceBuilding(FIntVector(1, 0, 0), Card, true, Reason);
	if (!TestNotNull(TEXT("第二座正式蓝图先进入棋盘"), Merged)) { AddError(Reason.ToString()); return false; }
	CastleBuildingTests::CompletePlacement(Merged);
	Merged = CastleBuildingTests::FindPlacedLevel(Board, 2);
	if (!TestNotNull(TEXT("两座正式蓝图在飞入完成后合成为二级"), Merged)) { AddError(Reason.ToString()); return false; }

	const auto CheckDirectBlueprint = [this, &AuthoredTransforms, BlueprintClass, AuthoredRootScale](ACastleBuildingBase* Building)
	{
		TestTrue(TEXT("实际建筑自身就是等级蓝图"), Building->GetClass() == BlueprintClass);
		TestNull(TEXT("正式蓝图不含原生占位组件"), Building->GetDefaultSubobjectByName(TEXT("PrototypeMesh")));
		TestTrue(TEXT("原生根缩放未被覆盖"), Building->GetActorScale3D().Equals(AuthoredRootScale));
		TArray<UChildActorComponent*> ChildActors;
		Building->GetComponents<UChildActorComponent>(ChildActors);
		TestEqual(TEXT("建筑不再创建模型 Child Actor"), ChildActors.Num(), 0);
		TArray<USceneComponent*> Components;
		Building->GetComponents<USceneComponent>(Components);
		int32 Compared = 0;
		for (const USceneComponent* Component : Components)
		{
			if (const FTransform* Authored = AuthoredTransforms.Find(Component->GetFName()))
			{
				TestTrue(FString::Printf(TEXT("组件 %s 保留蓝图局部变换"), *Component->GetName()),
					Component->GetRelativeTransform().Equals(*Authored));
				++Compared;
			}
		}
		TestEqual(TEXT("全部蓝图模型组件得到保留"), Compared, AuthoredTransforms.Num());
	};
	CheckDirectBlueprint(Merged);
	if (!TestTrue(TEXT("二级建筑指定格回收"), Board->DemolishBuildingCellToBackpack(
		Merged, FIntVector::ZeroValue, Board->PrototypeBackpack, Reason))) { AddError(Reason.ToString()); return false; }
	ACastleBuildingBase* Replaced = Board->PlaceBuildingFromBackpack(FIntVector::ZeroValue, Board->PrototypeBackpack, 0, true, Reason);
	if (!TestNotNull(TEXT("背包一级卡可放回原格"), Replaced)) { AddError(Reason.ToString()); return false; }
	CastleBuildingTests::CompletePlacement(Replaced);
	Replaced = CastleBuildingTests::FindPlacedLevel(Board, 2);
	if (!TestNotNull(TEXT("重放后与剩余格合并为正式二级蓝图"), Replaced)) { return false; }
	CheckDirectBlueprint(Replaced);
	Board->RemoveBuilding(Replaced, Reason);

	FirstPlacement = Board->PlaceBuilding(FIntVector(0, 0, 0), Card, false, Reason);
	CastleBuildingTests::CompletePlacement(FirstPlacement);
	ACastleBuildingBase* MergedAlongY = Board->PlaceBuilding(FIntVector(0, 1, 0), Card, true, Reason);
	if (!TestNotNull(TEXT("沿 Y 放置后启动飞入"), MergedAlongY)) { AddError(Reason.ToString()); return false; }
	CastleBuildingTests::CompletePlacement(MergedAlongY);
	MergedAlongY = CastleBuildingTests::FindPlacedLevel(Board, 2);
	if (!TestNotNull(TEXT("沿 Y 飞入完成后仍生成二级蓝图"), MergedAlongY)) { AddError(Reason.ToString()); return false; }
	CheckDirectBlueprint(MergedAlongY);
	TestTrue(TEXT("沿 Y 轴时整体旋转 90 度"), MergedAlongY->GetActorRotation().Equals(FRotator(0.0f, 90.0f, 0.0f)));
	Board->RemoveBuilding(MergedAlongY, Reason);

	// 三级已经显式绑定正式蓝图，必须通过与其他等级相同的生成和飞入链路。
	Definition->CreateDescriptor(3, ECastleTileColor::Red, ECastleItemRarity::Rare, Card, Reason);
	ACastleBuildingBase* Level3Building = Board->PlaceBuilding(FIntVector(0, 0, 0), Card, false, Reason);
	if (!TestNotNull(TEXT("三级正式箭塔模型实际放置成功"), Level3Building)) { AddError(Reason.ToString()); return false; }
	TestTrue(TEXT("三级完成原有飞入"), CastleBuildingTests::CompletePlacement(Level3Building));
	TestTrue(TEXT("三级绑定匹配 C++ 父类的正式蓝图"), Level3Building->GetClass()->IsChildOf(ACastleArcherTowerLevel3::StaticClass())
		&& Level3Building->GetClass()->HasAnyClassFlags(CLASS_CompiledFromBlueprint));
	Board->RemoveBuilding(Level3Building, Reason);
	Definition->CreateDescriptor(4, ECastleTileColor::Red, ECastleItemRarity::Rare, Card, Reason);
	ACastleBuildingBase* Level4Building = Board->PlaceBuilding(FIntVector(0, 0, 0), Card, false, Reason);
	if (!TestNotNull(TEXT("直接放置四级卡"), Level4Building)) { AddError(Reason.ToString()); return false; }
	CastleBuildingTests::CompletePlacement(Level4Building);
	TestTrue(TEXT("四级直接使用定义中的蓝图并占八格"), Level4Building->GetClass() == Definition->FindLevel(4)->BuildingClass
		&& Level4Building->GetClass()->IsChildOf(ACastleArcherTowerLevel4::StaticClass())
		&& Level4Building->GetOccupiedCoordinates().Num() == 8);
	TArray<UStaticMeshComponent*> Level4Meshes;
	Level4Building->GetComponents<UStaticMeshComponent>(Level4Meshes);
	const int32 Level4PartCount = Level4Meshes.FilterByPredicate([](const UStaticMeshComponent* Component)
	{
		// 独立统计蓝图作者节点。运行时 PCG 可用同目录网格重建其他视觉部件。
		return Component->CreationMethod == EComponentCreationMethod::SimpleConstructionScript
			&& Component->GetStaticMesh() != nullptr && Component->GetStaticMesh()->GetPathName().StartsWith(
			TEXT("/Game/MovingCastle/Model/Buildings/HachimisV4/Archer/Parts/"));
	}).Num();
	if (!TestNotNull(TEXT("四级有 V4 作者装配"), Level4Building->HachimisLayout.Get())) { return false; }
	TestEqual(TEXT("四级清单的作者节点全部保留"), Level4PartCount, Level4Building->HachimisLayout->Parts.Num());
	Board->RemoveBuilding(Level4Building, Reason);
	Definition->CreateDescriptor(5, ECastleTileColor::Red, ECastleItemRarity::Rare, Card, Reason);
	ACastleBuildingBase* Level5Building = Board->PlaceBuilding(FIntVector::ZeroValue, Card, false, Reason);
	if (!TestNotNull(TEXT("五级正式箭塔模型实际放置成功"), Level5Building)) { AddError(Reason.ToString()); return false; }
	TestTrue(TEXT("五级完成原有飞入并保留单格占用"), CastleBuildingTests::CompletePlacement(Level5Building)
		&& Level5Building->GetOccupiedCoordinates().Num() == 1);
	TestTrue(TEXT("五级蓝图直接继承五级 C++ 类"), Level5Building->GetClass()->GetSuperClass() == ACastleArcherTowerLevel5::StaticClass());
	TArray<USceneComponent*> Level5Components;
	Level5Building->GetComponents<USceneComponent>(Level5Components);
	TestTrue(TEXT("五级显式提供 GameplayRoot 下的功能地板"), Level5Components.ContainsByPredicate([Level5Building](const USceneComponent* Component)
	{
		return Component->GetAttachParent() == Level5Building->GameplayRoot && Component->IsA<UStaticMeshComponent>();
	}));
	return true;
}

#endif
