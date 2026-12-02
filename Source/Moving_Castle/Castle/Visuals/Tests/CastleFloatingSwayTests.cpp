#if WITH_EDITOR && WITH_DEV_AUTOMATION_TESTS

#include "Castle/Visuals/CastleFloatingSwaySubsystem.h"

#include "Camera/CameraActor.h"
#include "Camera/PlayerCameraManager.h"
#include "Castle/Actors/CastleBoard.h"
#include "Castle/Actors/CastleBuildingBase.h"
#include "Castle/Actors/CastleGridCursor.h"
#include "Castle/Automation/CastleBuildingTestUtilities.h"
#include "Castle/Automation/CastlePIEAutomation.h"
#include "Castle/Combat/CastleTowerPrism.h"
#include "Castle/Components/CastleMainTowerBalloonComponent.h"
#include "Castle/Components/CastleMainTowerComponent.h"
#include "Castle/Controllers/CastlePlayerController.h"
#include "Castle/MainMenu/CastleMenuModel.h"
#include "Castle/PCG/CastleBuildingPCGComponent.h"
#include "Castle/PCG/CastleBuildingPCGSubsystem.h"
#include "Castle/Placement/CastleTowerSideGridComponent.h"
#include "Components/Animation/BuildingMergeComponent.h"
#include "Components/Building/BuildingGameplayRootComponent.h"
#include "Components/DecalComponent.h"
#include "Components/InstancedSkinnedMeshComponent.h"
#include "EngineUtils.h"
#include "GameFramework/WorldSettings.h"
#include "HAL/FileManager.h"
#include "Kismet/GameplayStatics.h"
#include "MassEntityConfigAsset.h"
#include "MassRepresentationSubsystem.h"
#include "MassVisualizationComponent.h"
#include "Misc/App.h"
#include "Misc/Paths.h"
#include "NavigationSystem.h"
#include "NiagaraComponent.h"
#include "UnrealClient.h"
#include "Units/Mass/CastleMassUnitSubsystem.h"

namespace
{
	constexpr double RestTolerance = 0.0001;
	constexpr double RigidTolerance = 0.05;

	// 保留原有用户档。PIE 的导演会在首帧自动创建本局记录，所以要在打开关卡前备份。
	struct FSaveSlot
	{
		FSaveSlot() : bExisted(UGameplayStatics::DoesSaveGameExist(UCastleMenuModel::Slot, 0)) {}
		bool Capture() { return !bExisted || UGameplayStatics::LoadDataFromSlot(Data, UCastleMenuModel::Slot, 0); }
		bool Restore() const
		{
			if (bExisted) { return UGameplayStatics::SaveDataToSlot(Data, UCastleMenuModel::Slot, 0); }
			return !UGameplayStatics::DoesSaveGameExist(UCastleMenuModel::Slot, 0)
				|| UGameplayStatics::DeleteGameInSlot(UCastleMenuModel::Slot, 0);
		}
		bool bExisted;
		TArray<uint8> Data;
	};

	bool EqualBatches(const TArray<FCastleMenuMeshBatch>& Expected, const TArray<FCastleMenuMeshBatch>& Actual)
	{
		if (Expected.Num() != Actual.Num()) { return false; }
		for (int32 Batch = 0; Batch < Expected.Num(); ++Batch)
		{
			const auto& A = Expected[Batch];
			const auto& B = Actual[Batch];
			if (A.Mesh != B.Mesh || A.Materials != B.Materials || A.PrimitiveData != B.PrimitiveData
				|| A.Placements.Num() != B.Placements.Num()) { return false; }
			for (int32 Index = 0; Index < A.Placements.Num(); ++Index)
			{
				if (!A.Placements[Index].Equals(B.Placements[Index], RestTolerance)) { return false; }
			}
		}
		return true;
	}

	struct FSwayPIE
	{
		explicit FSwayPIE(FAutomationTestBase& InTest) : Test(InTest) {}

		bool BuildFixture(UWorld& World, ACastleBoard& Board, ACastlePlayerController& Player)
		{
			Sway = World.GetSubsystem<UCastleFloatingSwaySubsystem>();
			TowerHealth = Board.MainTowerActor->FindComponentByClass<UCastleMainTowerComponent>();
			Grid = Board.MainTowerActor->FindComponentByClass<UCastleTowerSideGridComponent>();
			const auto* Definition = Board.FindBuildingDefinition(ECastleBuildingType::NormalRoom);
			if (!Test.TestTrue(TEXT("正式棋盘、主塔和侧格已初始化"), Sway && Grid && TowerHealth && Definition)) { return false; }

			FText Reason;
			const FVector Center = Board.GetGridWorldLocation(Board.GetBoardCenterCoordinate());
			FCastleGridCursorTarget TowerTarget;
			const FVector Outside = Center - Board.GetActorForwardVector() * Board.CellSize * 2.0;
			if (!Test.TestTrue(TEXT("通过真实射线找到主塔侧格"), Board.TryResolveGridCursorTarget(Outside, Center, TowerTarget))) { return false; }
			const auto* Side = Board.FindTowerSideCell(TowerTarget.Cell, TowerTarget.Face);
			FCastleBuildingDescriptor Card;
			if (!Test.TestTrue(TEXT("创建与实际塔格匹配的正式房间牌"), Side
				&& Definition->CreateDescriptor(1, Side->Color, ECastleItemRarity::None, Card, Reason))) { return false; }
			auto* Seed = Board.PlaceBuildingAtCursor(TowerTarget, Card, false, Reason);
			if (!Test.TestTrue(TEXT("首间房经过正式飞入并完成放置"), CastleBuildingTests::CompletePlacement(Seed))) { return false; }
			if (!Test.TestTrue(TEXT("通过生产摆放入口扩建到三间房"), CastleBuildingTests::FillRoomCells(Board, *Seed, Card, 3, Reason)))
			{
				Test.AddError(Reason.ToString());
				return false;
			}

			// 摄影测试使用与正式卡片相同的标记，生成在取景区外且从未加入棋盘索引。
			const auto* Level = Definition->FindLevel(1);
			Preview = World.SpawnActor<ACastleBuildingBase>(Level->BuildingClass, Center + FVector(10000, 0, 0), FRotator::ZeroRotator);
			if (!Test.TestNotNull(TEXT("生成同类预览房"), Preview)) { return false; }
			Preview->PrepareForPreview();
			for (auto* Mesh : TInlineComponentArray<UStaticMeshComponent*>(Preview))
			{
				if (Mesh->GetStaticMesh() && !UBuildingGameplayRootComponent::IsInGameplayHierarchy(Mesh))
				{
					PreviewMesh = Mesh;
					break;
				}
			}
			if (!Test.TestNotNull(TEXT("预览房有可采样的美术网格"), PreviewMesh)) { return false; }
			PreviewRest = PreviewMesh->GetComponentTransform();

			// 用正式 Mass 配置生成巡逻单位和空中敌人，采样真实骨骼实例与各自逻辑变换。
			Units = World.GetSubsystem<UCastleMassUnitSubsystem>();
			auto* NPCConfig = LoadObject<UMassEntityConfigAsset>(nullptr, TEXT("/Game/MovingCastle/Mass/DA_MassNPCBase"));
			auto* EnemyConfig = LoadObject<UMassEntityConfigAsset>(nullptr, TEXT("/Game/MovingCastle/Mass/DA_MassEnemyBase"));
			TArray<FCastleMassUnitHandle> NPCs, Enemies;
			const FVector Stand = Seed->GetActorLocation() + FVector(0, 0, 40.8);
			if (!Test.TestTrue(TEXT("生成正式巡逻实体与敌人"),
				Units && NPCConfig && EnemyConfig && Units->SpawnUnits(NPCConfig, {FTransform(Stand)}, NPCs, Reason)
				&& Units->FollowSharedPatrolRoute(NPCs, Reason)
				&& Units->SpawnUnits(EnemyConfig, {FTransform(Center + FVector(400, -900, 700))}, Enemies, Reason)
				&& NPCs.Num() == 1 && Enemies.Num() == 1))
			{
				Test.AddError(Reason.ToString());
				return false;
			}
			NPC = NPCs[0];
			Enemy = Enemies[0];
			if (!Test.TestTrue(TEXT("保留测试敌人在相机取样范围"), Units->StopUnits(Enemies))) { return false; }

			// 固定相机观察塔和相邻房间。使用正侧偏前的位置露出所有连接面与吊挂。
			const FVector LookAt = Center + FVector(-190, 0, 1050);
			const FVector Eye = LookAt + FVector(-3600, -2420, 350);
			auto* Camera = World.SpawnActor<ACameraActor>(Eye, (LookAt - Eye).Rotation());
			if (!Test.TestNotNull(TEXT("创建实际 PIE 验收相机"), Camera)) { return false; }
			Player.SetViewTarget(Camera);
			Player.SetControlMode(ECastleControlMode::Classic, false);
			Player.PlayerCameraManager->UpdateCamera(0.0f);
			ScreenshotCursor = World.SpawnActor<ACastleGridCursor>();
			return Test.TestNotNull(TEXT("创建拍摄用全息指示器"), ScreenshotCursor);
		}

		bool BeginObservation(UWorld& World, ACastleBoard& Board)
		{
			FString Error;
			if (!Test.TestTrue(TEXT("采录静止塔棱柱"), TowerHealth->GetTowerShaftPrism(Prism, Error))) { return false; }
			// 静息样本独立读取现有正式 PCG 组件及塔身，用于同时验证记录器写盘。
			FCastleMenuModelBuilder ExpectedRooms;
			FCastleMenuModelBuilder ExpectedTower;
			const FTransform TowerFrame = Board.MainTowerActor->GetActorTransform();
			auto* Lift = Board.MainTowerActor->FindComponentByClass<UCastleMainTowerBalloonComponent>();
			if (!Test.TestTrue(TEXT("存档采样在非零摇摆相位发生"), Lift && !Sway->GetWorldSway().Equals(FTransform::Identity, 0.001))) { return false; }
			// 正式记录器已订阅同一个变化事件。这里只通知重新采样，保留主塔血量和吊挂可见性。
			Lift->OnDisplayChanged.Broadcast();
			{
				const FScopedCastleSwayRest Rest(&World);
				if (!Test.TestTrue(TEXT("采录主塔静息存档基准"), Lift && Lift->CollectMenuTower(ExpectedTower, Error))) { return false; }
				for (auto* Room : Board.GetPlacedBuildings())
				{
					LogicalActors.Add(Room, Room->GetActorTransform());
					if (!Test.TestTrue(TEXT("采录房间静息存档基准"), Room->BuildingPCG->CollectMenuParts(ExpectedRooms, TowerFrame, Error))) { return false; }
					CollectComponents(*Room);
				}
				CollectComponents(*Board.MainTowerActor);
			}
			const auto* Saved = Cast<UCastleMenuModel>(UGameplayStatics::LoadGameFromSlot(UCastleMenuModel::Slot, 0));
			Test.TestTrue(TEXT("非零相位时写盘的主塔和房间全部零件与静息基准一致"), Saved
				&& EqualBatches(ExpectedTower.Batches, Saved->Tower) && EqualBatches(ExpectedRooms.Batches, Saved->Rooms));
			Test.TestTrue(TEXT("采集主塔、双门地板、多间房和贴花"), TowerMesh && Fixed.Num() >= 5 && Moving.Num() > 12 && DecalCount >= 3);
			StartTime = Sway->GetSwayTime();
			return TowerMesh != nullptr;
		}

		void CollectComponents(AActor& Actor)
		{
			for (auto* Component : TInlineComponentArray<USceneComponent*>(&Actor))
			{
				FTransform Rest;
				const bool bInSway = Sway->TryGetRestTransform(*Component, Rest);
				bool bParentInSway = false;
				for (USceneComponent* Parent = Component->GetAttachParent(); Parent; Parent = Parent->GetAttachParent())
				{
					FTransform ParentRest;
					if (Sway->TryGetRestTransform(*Parent, ParentRest)) { bParentInSway = true; break; }
				}
				if (bInSway)
				{
					Moving.Add(Component, Rest);
					if (Component->GetFName() == TEXT("TowerBodyMesh")) { TowerMesh = Component; }
					if (Component->IsA<UDecalComponent>()) { ++DecalCount; }
				}
				else if (Component->IsA<UNiagaraComponent>() && bParentInSway)
				{
					// 喷口附着在底座上。采样其静息位置，确认只通过父件继承一次偏移。
					Moving.Add(Component, Component->GetComponentTransform());
				}
				if (Component->CanEverAffectNavigation() || UBuildingGameplayRootComponent::IsInGameplayHierarchy(Component))
				{
					Fixed.Add(Component, Component->GetComponentTransform());
					continue;
				}
				// 非功能子树且无导航影响的纯视觉/仅 Visibility 查询组件必须全部纳入摇摆，不能漏掉任一零件或贴花。
				if (Component != Actor.GetRootComponent() && (Component->IsA<UPrimitiveComponent>() || Component->IsA<UDecalComponent>()))
				{
					const auto* Primitive = Cast<UPrimitiveComponent>(Component);
					const bool bExpectedVisual = !Primitive
						|| Primitive->GetCollisionEnabled() == ECollisionEnabled::NoCollision
						|| (Primitive->GetCollisionEnabled() == ECollisionEnabled::QueryOnly
							&& !Primitive->GetGenerateOverlapEvents()
							&& !Primitive->IsSimulatingPhysics()
							&& Primitive->GetCollisionResponseToChannel(ECC_Pawn) == ECR_Ignore);
					if (bExpectedVisual && !bInSway && !bParentInSway)
					{
						Test.AddError(FString::Printf(TEXT("非功能视觉组件未被浮空摇摆纳管：%s.%s"),
							*Actor.GetName(), *Component->GetName()));
					}
				}
			}
		}

		bool Observe(UWorld& World, ACastleBoard& Board, UNavigationSystemV1& Nav)
		{
			// 每个样本都检查所有已登记呈现，连同静止功能组件及独立卡片相机对象。
			const FTransform& TowerRest = Moving.FindChecked(TowerMesh);
			const FTransform TowerVisual = TowerMesh->GetComponentTransform();
			bool bRigid = true;
			for (const auto& Entry : Moving)
			{
				bRigid &= Entry.Key->GetComponentTransform().GetRelativeTransform(TowerVisual)
					.Equals(Entry.Value.GetRelativeTransform(TowerRest), RigidTolerance);
			}
			if (!Test.TestTrue(TEXT("主塔和所有房间呈现保持共同刚体间距"), bRigid)) { return true; }
			bSawMotion |= !TowerVisual.Equals(TowerRest, 1.0);
			bool bStill = !Nav.HasDirtyAreasQueued() && !UNavigationSystemV1::IsNavigationBeingBuilt(&World);
			for (const auto& Entry : Fixed) { bStill &= Entry.Key->GetComponentTransform().Equals(Entry.Value, 0.0); }
			for (const auto& Entry : LogicalActors) { bStill &= Entry.Key->GetActorTransform().Equals(Entry.Value, 0.0); }
			FCastleTowerPrism Current;
			FString Error;
			bStill &= TowerHealth->GetTowerShaftPrism(Current, Error) && Current.BottomCenter == Prism.BottomCenter
				&& Current.Rotation == Prism.Rotation && Current.HalfSize == Prism.HalfSize;
			if (!Test.TestTrue(TEXT("Actor、功能地板、导航脏区与战斗棱柱全程静止"), bStill)) { return true; }
			FTransform PreviewSnapshot;
			if (!Test.TestTrue(TEXT("预览房保持原位且从未登记"), PreviewMesh->GetComponentTransform().Equals(PreviewRest, 0.0)
				&& !Sway->TryGetRestTransform(*PreviewMesh, PreviewSnapshot))) { return true; }

			const double Elapsed = Sway->GetSwayTime() - StartTime;
			if (Elapsed >= 0.4 && FrameIndex == 0)
			{
				// 静息与退出姿态在同一帧读回，同时检查嵌套作用域不会提前恢复。
				TArray<FTransform> Before;
				for (const auto& Entry : Moving) { Before.Add(Entry.Key->GetComponentTransform()); }
				{
					const FScopedCastleSwayRest Rest(&World);
					{ const FScopedCastleSwayRest Nested(&World); }
					for (const auto& Entry : Moving)
					{
						Test.TestTrue(TEXT("嵌套静息守卫精确复原"), Entry.Key->GetComponentTransform().Equals(Entry.Value, RestTolerance));
					}
				}
				int32 Index = 0;
				for (const auto& Entry : Moving)
				{
					Test.TestTrue(TEXT("退出守卫立即恢复同一相位"), Entry.Key->GetComponentTransform().Equals(Before[Index++], RestTolerance));
				}
				if (!AimCursor(Board, true)) { return true; }
				CaptureFrame(0);
				++FrameIndex;
			}
			if (Elapsed < 3.2 || FScreenshotRequest::IsScreenshotRequested()) { return false; }
			if (FrameIndex == 1)
			{
				CaptureFrame(1);
				++FrameIndex;
				return false;
			}
			if (FrameIndex == 2)
			{
				if (!AimCursor(Board, false)) { return true; }
				CaptureFrame(2);
				++FrameIndex;
				return false;
			}
			if (FrameIndex == 3)
			{
				CheckMass(World);
				// 使用引擎暂停入口，等待若干实际编辑器帧并验证相位与画面均保持原样。
				PausedTime = Sway->GetSwayTime();
				PausedTower = TowerMesh->GetComponentTransform();
				if (!Test.TestTrue(TEXT("暂停 PIE 世界"), UGameplayStatics::SetGamePaused(&World, true))) { return true; }
				++FrameIndex;
				return false;
			}
			if (FrameIndex == 4)
			{
				Test.TestTrue(TEXT("暂停期间相位和主塔画面完全静止"), Sway->GetSwayTime() == PausedTime
					&& TowerMesh->GetComponentTransform().Equals(PausedTower, 0.0));
				if (++PausedFrames < 5) { return false; }
				if (!Test.TestTrue(TEXT("解除 PIE 世界暂停"), UGameplayStatics::SetGamePaused(&World, false))) { return true; }
				++FrameIndex;
				return false;
			}
			if (Sway->GetSwayTime() <= PausedTime) { return false; }
			Test.TestTrue(TEXT("解暂停后接续原相位"), Sway->GetSwayTime() - PausedTime < 0.3);
			Test.TestTrue(TEXT("实机观测期间主塔有可测位移"), bSawMotion);
			if (FApp::CanEverRender())
			{
				for (int32 Index = 0; Index < 3; ++Index)
				{
					Test.TestTrue(TEXT("PIE 多帧截图已写盘"), IFileManager::Get().FileSize(*FramePath(Index)) > 0);
				}
			}
			return true;
		}

		bool CheckMass(UWorld& World)
		{
			auto* Representation = World.GetSubsystem<UMassRepresentationSubsystem>();
			const auto* Visualization = Representation ? Representation->GetVisualizationComponent() : nullptr;
			if (!Test.TestTrue(TEXT("Mass 正式骨骼表现 Actor 已存在"), Visualization && Visualization->GetOwner())) { return false; }
			TSet<const UInstancedSkinnedMeshComponent*> NPCBatches;
			TSet<const UInstancedSkinnedMeshComponent*> EnemyBatches;
			// 以实例 ID 认定归属，不以网格名猜测敌人与 NPC 的渲染批次。
			for (auto* Component : TInlineComponentArray<UInstancedSkinnedMeshComponent*>(Visualization->GetOwner()))
			{
				const auto* Shared = Visualization->GetSharedDataForInstancedSkinnedMeshComponent(Component);
				if (!Shared) { continue; }
				for (const auto& Entry : Shared->GetEntityToPrimitiveIdMap())
				{
					const bool bNPC = Entry.Key == NPC.Entity;
					if (!bNPC && Entry.Key != Enemy.Entity) { continue; }
					FTransform Posed, Rest;
					FCastleMassUnitSnapshot Before, After;
					bool bValid = Component->GetInstanceTransform(Entry.Value, Posed, true)
						&& Units->GetUnitSnapshot(bNPC ? NPC : Enemy, Before);
					{
						const FScopedCastleSwayRest Scope(&World);
						bValid &= Component->GetInstanceTransform(Entry.Value, Rest, true)
							&& Units->GetUnitSnapshot(bNPC ? NPC : Enemy, After);
					}
					const FTransform Expected = bNPC ? Rest * Sway->GetWorldSway() : Rest;
					if (!Test.TestTrue(TEXT("Mass 仅巡逻实例采用刚体偏移，逻辑片段和敌人呈现保持原姿态"),
						bValid && Posed.Equals(Expected, RigidTolerance) && Before.Transform.Equals(After.Transform, 0.0))) { return false; }
					(bNPC ? NPCBatches : EnemyBatches).Add(Component);
				}
			}
			Test.AddInfo(FString::Printf(TEXT("同帧 Mass 骨骼批次：巡逻 %d，敌人 %d，共享 %d。"),
				NPCBatches.Num(), EnemyBatches.Num(), NPCBatches.Intersect(EnemyBatches).Num()));
			return Test.TestTrue(TEXT("同帧找到了巡逻 NPC 与敌人的骨骼实例"), !NPCBatches.IsEmpty() && !EnemyBatches.IsEmpty());
		}

		bool AimCursor(ACastleBoard& Board, bool bTower)
		{
			// 从实景取射线目标，再验证光标网格与其静息格心精确采用相同刚体变换。
			FVector Destination = Board.GetGridWorldLocation(Board.GetBoardCenterCoordinate() + FIntVector(0, 0, 1));
			FVector Outside = Destination - Board.GetActorRightVector() * Board.CellSize * 3.0;
			if (!bTower)
			{
				ACastleBuildingBase* Outermost = nullptr;
				for (const auto& Entry : LogicalActors)
				{
					if (!Outermost || Entry.Key->GetActorLocation().X < Outermost->GetActorLocation().X) { Outermost = Entry.Key; }
				}
				// 普通房是开放平台。选用实际地板中心的竖向射线，避免在平台上方水平穿空。
				Destination = Outermost->GetActorLocation() - FVector(0.0, 0.0, 80.0);
				Outside = Destination + FVector(0.0, 0.0, 380.0);
			}
			FCastleGridCursorTarget Target;
			const ECastleGridCursorSurface Surface = bTower ? ECastleGridCursorSurface::MainTowerSide : ECastleGridCursorSurface::Building;
			if (!Test.TestTrue(TEXT("使用真实射线命中截图中的塔面或房面"), Board.TryResolveGridCursorTarget(Outside, Destination, Target)
				&& Target.Surface == Surface)) { return false; }
			ScreenshotCursor->ApplyTarget(Target, true);
			const auto* Mesh = ScreenshotCursor->FindComponentByClass<UStaticMeshComponent>();
			return Test.TestTrue(TEXT("全息网格同步偏移，逻辑格心保持静息变换"), !ScreenshotCursor->IsHidden()
				&& ScreenshotCursor->GetActorTransform().Equals(Target.IndicatorTransform, RestTolerance)
				&& Mesh && Mesh->GetComponentTransform().Equals(Target.IndicatorTransform * Sway->GetWorldSway(), RigidTolerance));
		}

		static FString FramePath(int32 Index)
		{
			return FPaths::ProjectSavedDir() / TEXT("Coordinator") / FString::Printf(TEXT("Temp-W4-FloatingSway-%d.png"), Index);
		}

		static void CaptureFrame(int32 Index)
		{
			if (!FApp::CanEverRender()) { return; }
			const FString Path = FramePath(Index);
			IFileManager::Get().MakeDirectory(*FPaths::GetPath(Path), true);
			FScreenshotRequest::RequestScreenshot(Path, false, false, false, FIntRect(), true);
		}

		FAutomationTestBase& Test;
		UCastleFloatingSwaySubsystem* Sway = nullptr;
		UCastleMainTowerComponent* TowerHealth = nullptr;
		UCastleTowerSideGridComponent* Grid = nullptr;
		USceneComponent* TowerMesh = nullptr;
		ACastleBuildingBase* Preview = nullptr;
		ACastleGridCursor* ScreenshotCursor = nullptr;
		UCastleMassUnitSubsystem* Units = nullptr;
		FCastleMassUnitHandle NPC;
		FCastleMassUnitHandle Enemy;
		USceneComponent* PreviewMesh = nullptr;
		FTransform PreviewRest;
		FCastleTowerPrism Prism;
		TMap<ACastleBuildingBase*, FTransform> LogicalActors;
		TMap<USceneComponent*, FTransform> Moving;
		TMap<USceneComponent*, FTransform> Fixed;
		int32 DecalCount = 0;
		double StartTime = 0.0;
		int32 FrameIndex = 0;
		int32 PausedFrames = 0;
		double PausedTime = 0.0;
		FTransform PausedTower;
		bool bSawMotion = false;
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCastleFloatingSwayCurveTest, "MovingCastle.Visuals.FloatingSway.CurveBounds",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCastleFloatingSwayCurveTest::RunTest(const FString& Parameters)
{
	TestTrue(TEXT("零时刻精确返回静息相位"), UCastleFloatingSwaySubsystem::ComputeSwayTransform(0.0).Equals(FTransform::Identity, 0.0));
	bool bBounded = true;
	bool bSmooth = true;
	FTransform Previous = FTransform::Identity;
	// 足够长的采样覆盖多个波形叠加，以秒计时间步，幅度条件仍按厘米和角度表达。
	for (int32 Step = 1; Step <= 12000; ++Step)
	{
		const FTransform Sway = UCastleFloatingSwaySubsystem::ComputeSwayTransform(Step * 0.01);
		const FVector Offset = Sway.GetTranslation().GetAbs();
		const FRotator Tilt = Sway.Rotator();
		bBounded &= Offset.X <= 4.00001 && Offset.Y <= 4.00001 && Offset.Z <= 15.00001
			&& FMath::Abs(Tilt.Pitch) <= 0.55001 && FMath::Abs(Tilt.Roll) <= 0.65001 && FMath::Abs(Tilt.Yaw) <= 0.25001;
		bSmooth &= FVector::Dist(Sway.GetTranslation(), Previous.GetTranslation()) < 0.21;
		Previous = Sway;
	}
	TestTrue(TEXT("复合波位移与角度均在设计范围"), bBounded);
	TestTrue(TEXT("相邻采样点连续且缓慢"), bSmooth);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCastleFloatingSwayCollisionBoundsTest, "MovingCastle.Visuals.FloatingSway.CollisionResponseBounds",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCastleFloatingSwayCollisionBoundsTest::RunTest(const FString& Parameters)
{
	// 回归锁定：FCollisionResponseContainer::EnumArray 只有 64 项（0～63），而 ECC_MAX 为 65。
	// 当组件通过 SetCollisionResponseToChannel 在堆上分配非空 ResponseArray 时，若按 < ECC_MAX 越界读取，
	// 会把相邻指针的低字节误判为非 Ignore 碰撞响应，导致视觉网格被错误归类为静止组件。
	static_assert(UE_ARRAY_COUNT(FCollisionResponseContainer::EnumArray) < ECC_MAX,
		"确认引擎中 EnumArray 长度仍小于 ECC_MAX，越界回归测试才有意义");
	const auto Settings = UWorld::InitializationValues().AllowAudioPlayback(false).RequiresHitProxies(false)
		.CreatePhysicsScene(false).CreateNavigation(false).CreateAISystem(false).ShouldSimulatePhysics(false).SetTransactional(false);
	// UWorld::GetMapName() 读取最外层包资产名；将临时世界放入末段为 MainMap 的瞬态包，使 RegisterBoard 正常启用。
	UPackage* WorldPackage = CreatePackage(TEXT("/Temp/CastleSwayTest/MainMap"));
	WorldPackage->SetFlags(RF_Transient);
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false, FName(TEXT("MainMap")), WorldPackage, true, ERHIFeatureLevel::Num, &Settings);
	if (!TestTrue(TEXT("创建浮空摇摆回归测试世界且地图名为 MainMap"), World && World->GetMapName() == TEXT("MainMap"))) { return false; }
	FWorldContext& WorldContext = GEngine->CreateNewWorldContext(EWorldType::Game);
	WorldContext.SetCurrentWorld(World);
	ON_SCOPE_EXIT
	{
		World->BeginTearingDown();
		World->DestroyWorld(false);
		GEngine->DestroyWorldContext(World);
	};

	auto* Sway = World->GetSubsystem<UCastleFloatingSwaySubsystem>();
	auto* Board = World->SpawnActor<ACastleBoard>();
	auto* Tower = World->SpawnActor<AActor>();
	if (!TestTrue(TEXT("初始化测试棋盘与主塔宿主"), Sway && Board && Tower)) { return false; }
	auto* Root = NewObject<USceneComponent>(Tower, TEXT("Root"));
	Tower->SetRootComponent(Root);
	Root->RegisterComponent();
	Board->MainTowerActor = Tower;

	// 创建 32 个仅阻挡 ECC_Visibility 的 QueryOnly 视觉组件并显式写入自定义通道表，迫使各自 ResponseArray 在堆上获得不同低字节地址。
	TArray<UStaticMeshComponent*> QueryVisuals;
	constexpr int32 VisualCount = 32;
	QueryVisuals.Reserve(VisualCount);
	for (int32 Index = 0; Index < VisualCount; ++Index)
	{
		auto* Mesh = NewObject<UStaticMeshComponent>(Tower, *FString::Printf(TEXT("QueryVisual_%02d"), Index));
		Mesh->SetupAttachment(Root);
		Mesh->SetMobility(EComponentMobility::Movable);
		Mesh->SetCanEverAffectNavigation(false);
		Mesh->SetGenerateOverlapEvents(false);
		Mesh->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
		Mesh->SetCollisionProfileName(TEXT("Custom"));
		Mesh->SetCollisionResponseToAllChannels(ECR_Ignore);
		Mesh->SetCollisionResponseToChannel(ECC_Visibility, ECR_Block);
		Mesh->RegisterComponent();
		QueryVisuals.Add(Mesh);
	}

	auto* FixedPawnBlocker = NewObject<UStaticMeshComponent>(Tower, TEXT("FixedPawnBlocker"));
	FixedPawnBlocker->SetupAttachment(Root);
	FixedPawnBlocker->SetMobility(EComponentMobility::Movable);
	FixedPawnBlocker->SetCanEverAffectNavigation(false);
	FixedPawnBlocker->SetGenerateOverlapEvents(false);
	FixedPawnBlocker->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
	FixedPawnBlocker->SetCollisionProfileName(TEXT("Custom"));
	FixedPawnBlocker->SetCollisionResponseToAllChannels(ECR_Ignore);
	FixedPawnBlocker->SetCollisionResponseToChannel(ECC_Visibility, ECR_Block);
	FixedPawnBlocker->SetCollisionResponseToChannel(ECC_Pawn, ECR_Block);
	FixedPawnBlocker->RegisterComponent();

	Sway->RegisterBoard(*Board);
	int32 RegisteredCount = 0;
	for (UStaticMeshComponent* Mesh : QueryVisuals)
	{
		FTransform Rest;
		if (Sway->TryGetRestTransform(*Mesh, Rest)) { ++RegisteredCount; }
	}
	TestEqual(TEXT("全部 32 个仅阻挡 Visibility 的视觉组件均纳入摇摆"), RegisteredCount, VisualCount);
	FTransform FixedRest;
	TestFalse(TEXT("阻挡 Pawn 的组件必须保持静止不纳入摇摆"), Sway->TryGetRestTransform(*FixedPawnBlocker, FixedRest));
	Sway->UnregisterBoard(*Board);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCastleFloatingSwayMainMapTest, "MovingCastle.Visuals.FloatingSway.MainMapRigidRestNavigationAndSave",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCastleFloatingSwayMainMapTest::RunTest(const FString& Parameters)
{
	const auto Save = MakeShared<FSaveSlot>();
	if (!TestTrue(TEXT("备份用户原有展示槽"), Save->Capture())) { return false; }
	if (!CastlePIEAutomation::StartPIE(*this, TEXT("/Game/MovingCastle/Maps/MainMap"), FIntPoint(1440, 1000))) { return false; }
	const auto Fixture = MakeShared<FSwayPIE>(*this);
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, Fixture, Phase = 0, QuietFrames = 0,
		Deadline = FPlatformTime::Seconds() + 120.0]() mutable
	{
		if (FPlatformTime::Seconds() >= Deadline)
		{
			AddError(FString::Printf(TEXT("浮空摇摆 MainMap 实机验收超时，阶段 %d。"), Phase));
			return true;
		}
		UWorld* World = GEditor->PlayWorld;
		if (!World || !World->HasBegunPlay()) { return false; }
		TActorIterator<ACastleBoard> Boards(World);
		auto* Player = Cast<ACastlePlayerController>(World->GetFirstPlayerController());
		if (!Boards || !IsValid(Boards->MainTowerActor) || !Player || !Player->GetPawn()) { return false; }
		auto* Nav = FNavigationSystem::GetCurrent<UNavigationSystemV1>(World);
		if (!TestNotNull(TEXT("MainMap 使用真实导航系统"), Nav)) { return true; }
		if (Phase == 0)
		{
			FText Reason;
			if (!Player->IsCastleEditingAllowed(Reason)) { return false; }
			if (!Fixture->BuildFixture(*World, **Boards, *Player)) { return true; }
			++Phase;
			return false;
		}
		if (Phase == 1)
		{
			// 等正常建造导致的导航更新完成，随后连续观察数秒。
			const bool bTransition = Boards->GetPlacedBuildings().ContainsByPredicate([](const ACastleBuildingBase* Building)
			{
				return !Building->bHasCompletedPlacement || Building->BuildingMerge->bIsPlaying;
			});
			if (bTransition || Nav->HasDirtyAreasQueued() || UNavigationSystemV1::IsNavigationBeingBuiltOrLocked(World))
			{
				QuietFrames = 0;
				return false;
			}
			if (++QuietFrames < 8) { return false; }
			if (!Fixture->BeginObservation(*World, **Boards)) { return true; }
			++Phase;
		}
		return Fixture->Observe(*World, **Boards, *Nav);
	}));
	FAutomationTestFramework::Get().EnqueueLatentCommand(MakeShared<FFunctionLatentCommand>(CastlePIEAutomation::StopPIE()));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, Save]()
	{
		TestTrue(TEXT("原有展示槽已恢复"), Save->Restore());
		return true;
	}));
	return true;
}

#endif
