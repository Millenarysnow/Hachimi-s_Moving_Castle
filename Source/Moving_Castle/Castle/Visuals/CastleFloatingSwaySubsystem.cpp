#include "Castle/Visuals/CastleFloatingSwaySubsystem.h"

#include "Castle/Actors/CastleBoard.h"
#include "Castle/Actors/CastleBuildingBase.h"
#include "Castle/Items/CastleRoomTraitComponent.h"
#include "Components/Animation/AssemblyFlightComponent.h"
#include "Components/Animation/BuildingMergeComponent.h"
#include "Components/Building/BuildingGameplayRootComponent.h"
#include "Components/DecalComponent.h"
#include "Components/InstancedSkinnedMeshComponent.h"
#include "Components/PrimitiveComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "GameFramework/WorldSettings.h"
#include "MassEntitySubsystem.h"
#include "MassEntityView.h"
#include "MassRepresentationSubsystem.h"
#include "MassVisualizationComponent.h"
#include "Moving_Castle.h"
#include "Units/Mass/CastleMassFragments.h"
#include "Units/Navigation/Mass/CastleMassPatrolFragments.h"

namespace
{
	const FName PortalVisualTag(TEXT("CastleFloatingSwayPortalVisual"));
	// 各轴独立使用不同周期，避免城堡在几秒内沿原轨迹重复往返。
	double Wave(double Time, double Period, double Amplitude)
	{
		return Amplitude * FMath::Sin(2.0 * UE_DOUBLE_PI * Time / Period);
	}

	// 功能子树和物理表面必须留在棋盘坐标系。检查后代同样重要，因为父节点移动会传播。
	bool IsFixed(const USceneComponent& Component)
	{
		if (Component.CanEverAffectNavigation() || UBuildingGameplayRootComponent::IsInGameplayHierarchy(&Component))
		{
			return true;
		}
		const UPrimitiveComponent* Primitive = Cast<UPrimitiveComponent>(&Component);
		if (!Primitive) { return false; }
		if (Primitive->IsSimulatingPhysics()) { return true; }
		if (Primitive->GetCollisionEnabled() == ECollisionEnabled::NoCollision) { return false; }
		if (Primitive->GetCollisionEnabled() != ECollisionEnabled::QueryOnly || Primitive->GetGenerateOverlapEvents())
		{
			return true;
		}
		// FCollisionResponseContainer::EnumArray 仅包含前 64 个可序列化通道（0～63），
		// ECC_OverlapAll_Deprecated(64) 与 ECC_MAX(65) 越界；Shipping 下读取第 64 字节会落入相邻的 ResponseArray 指针内存。
		const FCollisionResponseContainer& Responses = Primitive->GetCollisionResponseToChannels();
		static_assert(ECC_Visibility < UE_ARRAY_COUNT(FCollisionResponseContainer::EnumArray), "ECC_Visibility 必须在有效通道表内");
		for (int32 Channel = 0; Channel < UE_ARRAY_COUNT(FCollisionResponseContainer::EnumArray); ++Channel)
		{
			if (Channel != ECC_Visibility && Responses.EnumArray[Channel] != ECR_Ignore)
			{
				return true;
			}
		}
		return false;
	}

	bool HasFixedDescendant(const USceneComponent& Component)
	{
		TArray<USceneComponent*> Children;
		Component.GetChildrenComponents(true, Children);
		return Children.ContainsByPredicate([&Component](const USceneComponent* Child)
		{
			return Child->GetOwner() != Component.GetOwner() || IsFixed(*Child)
				|| Child->IsUsingAbsoluteLocation() || Child->IsUsingAbsoluteRotation();
		});
	}
}

UCastleFloatingSwaySubsystem::FVisual::FVisual(const USceneComponent& Component)
	: Relative(Component.GetRelativeTransform()), World(Component.GetComponentTransform())
{
}

bool UCastleFloatingSwaySubsystem::DoesSupportWorldType(EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

void UCastleFloatingSwaySubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	// Mass 写入渲染实例前归还静息数据，兼容组件局部空间的更新和世界空间的首次添加。
	BeforeActorTickHandle = FWorldDelegates::OnWorldPreActorTick.AddUObject(this, &ThisClass::BeforeActorTick);
}

void UCastleFloatingSwaySubsystem::Deinitialize()
{
	FWorldDelegates::OnWorldPreActorTick.Remove(BeforeActorTickHandle);
	RestorePatrolVisuals();
	Super::Deinitialize();
}

TStatId UCastleFloatingSwaySubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UCastleFloatingSwaySubsystem, STATGROUP_Tickables);
}

FTransform UCastleFloatingSwaySubsystem::ComputeSwayTransform(double TimeSeconds)
{
	// 以厘米和角度表达设计参数。所有波形在零时刻为零，开局姿态与作者模型一致。
	const FVector Offset(Wave(TimeSeconds, 9.1, 4.0), Wave(TimeSeconds, 7.7, 4.0),
		Wave(TimeSeconds, 5.6, 12.0) + Wave(TimeSeconds, 3.1, 3.0));
	const FRotator Tilt(Wave(TimeSeconds, 6.8, 0.55), Wave(TimeSeconds, 11.5, 0.25), Wave(TimeSeconds, 8.3, 0.65));
	return FTransform(Tilt, Offset);
}

bool UCastleFloatingSwaySubsystem::IsActive() const
{
	return Board.IsValid();
}

void UCastleFloatingSwaySubsystem::RegisterBoard(ACastleBoard& InBoard)
{
	const FString MapName = UWorld::RemovePIEPrefix(GetWorld()->GetMapName());
	if (MapName != TEXT("MainMap") && MapName != TEXT("TutorialMap")) { return; }

	if (Board.IsValid() || !IsValid(InBoard.MainTowerActor) || InBoard.GetWorld() != GetWorld())
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("棋盘 %s 无法登记浮空摇摆：本世界已有棋盘、主塔无效或世界不匹配。"), *InBoard.GetPathName());
		return;
	}

	Board = &InBoard;
	SwayTime = 0.0;
	PreviousWorldSway = FTransform::Identity;
	if (UpdateWorldSway()) { RefreshVisuals(); }
}

void UCastleFloatingSwaySubsystem::UnregisterBoard(const ACastleBoard& InBoard)
{
	if (Board.Get() != &InBoard) { return; }
	RestoreVisuals();
	for (const auto& Entry : Portals)
	{
		if (auto* Source = Entry.Key.Get()) { Source->SetHiddenInGame(false); }
		if (auto* Proxy = Entry.Value.Get()) { Proxy->DestroyComponent(); }
	}
	Portals.Reset();
	Visuals.Reset();
	Cursors.Reset();
	PatrolComponents.Reset();
	PatrolInstances.Reset();
	Board.Reset();
}

bool UCastleFloatingSwaySubsystem::UpdateWorldSway()
{
	const AActor* Tower = Board->MainTowerActor;
	if (!IsValid(Tower) || !Tower->GetActorTransform().IsValid() || !FMath::IsFinite(SwayTime))
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("棋盘 %s 的浮空摇摆已注销：主塔 %s、枢轴或相位无效。"),
			*Board->GetPathName(), *GetPathNameSafe(Tower));
		UnregisterBoard(*Board);
		return false;
	}

	// UE 的 FTransform 从左往右应用。枢轴保留主塔方向，刻意移除资产缩放以维持刚体。
	const FTransform Pivot(Tower->GetActorQuat(), Tower->GetActorLocation());
	WorldSway = Pivot.Inverse() * ComputeSwayTransform(SwayTime) * Pivot;
	if (!WorldSway.IsValid())
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("主塔 %s 的浮空摇摆枢轴组合结果无效。"), *Tower->GetPathName());
		UnregisterBoard(*Board);
		return false;
	}
	return true;
}

void UCastleFloatingSwaySubsystem::Tick(float DeltaTime)
{
	if (!IsActive() || RestDepth != 0 || GetWorld()->IsPaused() || GetWorld()->GetWorldSettings()->TimeDilation <= 0.0f)
	{
		return;
	}

	// Tick 的步长已经过世界时间膨胀，暂停帧不会累计到下一帧。
	SwayTime += DeltaTime;
	PreviousWorldSway = WorldSway;
	if (UpdateWorldSway())
	{
		// WorldSubsystem 的 Tick 位于 Actor Tick（含 Mass 表现提交）之后。
		CapturePatrolVisuals();
		SyncPortalVisibility();
		ApplyVisuals();
	}
}

void UCastleFloatingSwaySubsystem::CaptureActorVisuals(AActor& Actor)
{
	TInlineComponentArray<USceneComponent*> Components(&Actor);
	TSet<USceneComponent*> Eligible;
	for (USceneComponent* Component : Components)
	{
		// 根节点是 Actor 的逻辑坐标。只收集有呈现的组件，锚点本身无需移动。
		if (Component == Actor.GetRootComponent() || (!Component->IsA<UPrimitiveComponent>() && !Component->IsA<UDecalComponent>())
			|| IsFixed(*Component) || HasFixedDescendant(*Component))
		{
			continue;
		}
		if (!Component->IsRegistered() || Component->Mobility != EComponentMobility::Movable
			|| !Component->GetRelativeTransform().IsValid() || !Component->GetComponentTransform().IsValid())
		{
			UE_LOG(LogMoving_Castle, Error, TEXT("组件 %s 无法登记浮空摇摆：组件未注册、不可移动或变换无效。"), *Component->GetPathName());
			continue;
		}
		Eligible.Add(Component);
	}

	for (USceneComponent* Component : Eligible)
	{
		// 同一层级只移动最高的呈现组件，避免其子组件因继承变换而重复应用偏移。
		bool bMovesWithParent = false;
		for (USceneComponent* Parent = Component->GetAttachParent(); Parent; Parent = Parent->GetAttachParent())
		{
			if (Eligible.Contains(Parent))
			{
				bMovesWithParent = true;
				break;
			}
		}
		if (!bMovesWithParent) { Visuals.Emplace(Component, FVisual(*Component)); }
	}
}

void UCastleFloatingSwaySubsystem::RefreshVisuals()
{
	Visuals.Reset();
	CaptureActorVisuals(*Board->MainTowerActor);
	for (ACastleBuildingBase* Building : Board->GetPlacedBuildings())
	{
		if (!IsValid(Building))
		{
			UE_LOG(LogMoving_Castle, Error, TEXT("棋盘 %s 的浮空摇摆快照包含无效建筑。"), *Board->GetPathName());
			continue;
		}
		// 棋盘索引提供所有真实建筑，放置完成门槛另行排除预览和两类动画中的目标。
		if (Building->CanReceiveBuildingTrigger() && !Building->AssemblyFlight->bIsPlaying && !Building->BuildingMerge->bIsPlaying)
		{
			if (auto* Portal = Building->GetRoomTraitComponent(); Portal && Building->GetRoomTrait() == ECastleRoomTrait::SkyIslandPortal)
			{
				RegisterPortal(*Portal);
			}
			CaptureActorVisuals(*Building);
		}
	}
}

void UCastleFloatingSwaySubsystem::BeforeActorTick(UWorld* World, ELevelTick, float)
{
	if (World == GetWorld() && IsActive() && !World->IsPaused() && World->GetWorldSettings()->TimeDilation > 0.0f)
	{
		RestorePatrolVisuals();
		PatrolComponents.Reset();
		PatrolInstances.Reset();
	}
}

void UCastleFloatingSwaySubsystem::CapturePatrolVisuals()
{
	auto* Representation = GetWorld()->GetSubsystem<UMassRepresentationSubsystem>();
	const auto* Entities = GetWorld()->GetSubsystem<UMassEntitySubsystem>();
	const auto* Visualization = Representation ? Representation->GetVisualizationComponent() : nullptr;
	if (!Visualization || !Entities || !Visualization->GetOwner())
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("棋盘 %s 无法采集巡逻表现：Mass 实体或可视化组件未就绪。"), *Board->GetPathName());
		return;
	}

	const FMassEntityManager& Manager = Entities->GetEntityManager();
	const TInlineComponentArray<UInstancedSkinnedMeshComponent*> Components(Visualization->GetOwner());
	for (UInstancedSkinnedMeshComponent* Component : Components)
	{
		const auto* Shared = Visualization->GetSharedDataForInstancedSkinnedMeshComponent(Component);
		if (!Shared || Component->GetInstanceCount() == 0) { continue; }
		TArray<FPrimitiveInstanceId, TInlineAllocator<16>> PatrolIds;
		for (const auto& Entry : Shared->GetEntityToPrimitiveIdMap())
		{
			if (!Manager.IsEntityActive(Entry.Key)) { continue; }
			const FMassEntityView View(Manager, Entry.Key);
			if (!View.HasTag<FCastleMassNPCTag>() || View.HasTag<FCastleMassEnemyTag>()) { continue; }
			const auto* Patrol = View.GetFragmentDataPtr<FCastleMassPatrolFragment>();
			if (Patrol && (Patrol->bEnabled || Patrol->bSupportJourney || Patrol->bTowerDispatched))
			{
				PatrolIds.Add(Entry.Value);
			}
		}
		if (PatrolIds.IsEmpty()) { continue; }
		if (IsFixed(*Component) || Component->Mobility != EComponentMobility::Movable
			|| !Component->GetComponentTransform().IsValid())
		{
			UE_LOG(LogMoving_Castle, Error, TEXT("巡逻表现组件 %s 参与功能碰撞、不可移动或其变换无效。"), *Component->GetPathName());
			continue;
		}
		if (PatrolIds.Num() == Component->GetInstanceCount())
		{
			// 整个组件当前只包含巡逻单位，所有实例（包括配件）共享一次偏移。
			PatrolComponents.Emplace(Component, FVisual(*Component));
			continue;
		}
		// 引擎可能按网格描述合批。共享组件只更新 NPC 的有主实例 ID，敌人与非巡逻单位保持原位。
		for (FPrimitiveInstanceId Id : PatrolIds)
		{
			FTransform Local;
			FTransform PreviousLocal;
			if (!Component->GetInstanceTransform(Id, Local) || !Component->GetInstancePrevTransform(Id, PreviousLocal)
				|| !Local.IsValid() || !PreviousLocal.IsValid())
			{
				UE_LOG(LogMoving_Castle, Error, TEXT("巡逻表现组件 %s 的实例 ID %d 或静息变换无效。"), *Component->GetPathName(), Id.GetAsIndex());
				continue;
			}
			PatrolInstances.Add({Component, Id, Local, PreviousLocal});
		}
	}
}

void UCastleFloatingSwaySubsystem::RestorePatrolVisuals()
{
	for (const auto& Entry : PatrolComponents)
	{
		if (auto* Component = Entry.Key.Get()) { Component->SetRelativeTransform(Entry.Value.Relative); }
	}
	for (const FPatrolInstance& Entry : PatrolInstances)
	{
		if (auto* Component = Entry.Component.Get(); Component && !Component->SetInstanceTransforms(Entry.Id, Entry.Local, Entry.PreviousLocal))
		{
			UE_LOG(LogMoving_Castle, Error, TEXT("巡逻表现组件 %s 无法还原实例 ID %d。"), *Component->GetPathName(), Entry.Id.GetAsIndex());
		}
	}
}

void UCastleFloatingSwaySubsystem::RestoreVisuals()
{
	RestorePatrolVisuals();
	for (const auto* Entries : {&Visuals, &Cursors})
	{
		for (const auto& Entry : *Entries)
		{
			if (USceneComponent* Component = Entry.Key.Get()) { Component->SetRelativeTransform(Entry.Value.Relative); }
		}
	}
}

void UCastleFloatingSwaySubsystem::ApplyVisuals()
{
	if (SwayTime == 0.0)
	{
		RestoreVisuals();
		return;
	}
	for (auto* Entries : {&Visuals, &Cursors, &PatrolComponents})
	{
		for (auto It = Entries->CreateIterator(); It; ++It)
		{
			USceneComponent* Component = It.Key().Get();
			const FTransform Target = It.Value().World * WorldSway;
			if (!IsValid(Component) || !Component->IsRegistered() || !Target.IsValid())
			{
				UE_LOG(LogMoving_Castle, Error, TEXT("棋盘 %s 的浮空摇摆条目 %s 已注销：组件或目标变换无效。"),
					*Board->GetPathName(), *GetPathNameSafe(Component));
				It.RemoveCurrent();
				continue;
			}
			// 从静息快照绝对求值，绝不把上一帧渲染姿态带进本帧计算。
			Component->SetWorldTransform(Target);
		}
	}
	for (const FPatrolInstance& Entry : PatrolInstances)
	{
		UInstancedSkinnedMeshComponent* Component = Entry.Component.Get();
		if (Component)
		{
			const FTransform ComponentWorld = Component->GetComponentTransform();
			const FTransform Current = (Entry.Local * ComponentWorld * WorldSway).GetRelativeTransform(ComponentWorld);
			const FTransform Previous = (Entry.PreviousLocal * ComponentWorld * PreviousWorldSway).GetRelativeTransform(ComponentWorld);
			if (Current.IsValid() && Previous.IsValid() && Component->SetInstanceTransforms(Entry.Id, Current, Previous)) { continue; }
		}
		UE_LOG(LogMoving_Castle, Error, TEXT("巡逻表现组件 %s 无法更新实例 ID %d。"), *GetPathNameSafe(Component), Entry.Id.GetAsIndex());
	}
}

bool UCastleFloatingSwaySubsystem::TryGetRestTransform(const USceneComponent& Component, FTransform& OutTransform) const
{
	const FVisual* Visual = Visuals.Find(&Component);
	if (!Visual) { Visual = Cursors.Find(&Component); }
	if (!Visual) { Visual = PatrolComponents.Find(&Component); }
	if (!Visual) { return false; }
	OutTransform = Visual->World;
	return true;
}

FTransform UCastleFloatingSwaySubsystem::GetHitSway(const USceneComponent* Component) const
{
	// 台阶等嵌套网格继承已登记父件的变换；地面、功能碰撞和静息守卫期间用原世界坐标。
	if (RestDepth == 0)
	{
		for (const USceneComponent* Part = Component; Part; Part = Part->GetAttachParent())
		{
			if (Visuals.Contains(Part)) { return WorldSway; }
		}
	}
	return FTransform::Identity;
}

void UCastleFloatingSwaySubsystem::UpdateCursor(USceneComponent& Cursor)
{
	if (!IsActive()) { return; }
	const FVisual Rest(Cursor);
	if (!Rest.World.IsValid() || !Rest.Relative.IsValid())
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("全息光标 %s 的浮空摇摆变换无效，拒绝登记。"), *Cursor.GetPathName());
		Cursors.Remove(&Cursor);
		return;
	}
	Cursors.Add(&Cursor, Rest);
	if (RestDepth == 0) { Cursor.SetWorldTransform(Rest.World * WorldSway); }
}

void UCastleFloatingSwaySubsystem::RemoveCursor(USceneComponent& Cursor)
{
	if (FVisual Rest; Cursors.RemoveAndCopyValue(&Cursor, Rest)) { Cursor.SetRelativeTransform(Rest.Relative); }
}

bool UCastleFloatingSwaySubsystem::IsPortalVisual(const USceneComponent& Component)
{
	return Component.ComponentHasTag(PortalVisualTag);
}

void UCastleFloatingSwaySubsystem::RegisterPortal(UCastleRoomTraitComponent& Source)
{
	if (!IsActive() || Portals.Contains(&Source)) { return; }
	AActor* Owner = Source.GetOwner();
	if (!IsValid(Owner) || !IsValid(Source.GetStaticMesh()) || !Source.GetComponentTransform().IsValid())
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("传送门 %s 缺少有效网格、所属 Actor 或静息变换，无法登记浮空摇摆。"), *Source.GetPathName());
		return;
	}
	// 与命中原件同类使既有建筑高亮排除规则仍识别门体。副本没有碰撞或可交互身份。
	auto* Proxy = NewObject<UCastleRoomTraitComponent>(Owner, NAME_None, RF_Transient);
	Proxy->ComponentTags.Add(PortalVisualTag);
	Proxy->SetStaticMesh(Source.GetStaticMesh());
	for (int32 Index = 0; Index < Source.GetNumMaterials(); ++Index)
	{
		Proxy->SetMaterial(Index, Source.GetMaterial(Index));
	}
	Proxy->SetupAttachment(Owner->GetRootComponent());
	Proxy->SetRelativeTransform(Source.GetComponentTransform().GetRelativeTransform(Owner->GetActorTransform()));
	Owner->AddInstanceComponent(Proxy);
	Proxy->RegisterComponent();
	if (!Proxy->IsRegistered())
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("传送门 %s 无法注册独立呈现组件 %s。"), *Source.GetPathName(), *Proxy->GetPathName());
		Proxy->DestroyComponent();
		return;
	}
	Source.SetHiddenInGame(true);
	Proxy->SetVisibility(Source.IsVisible());
	Portals.Add(&Source, Proxy);
}

void UCastleFloatingSwaySubsystem::UnregisterPortal(UCastleRoomTraitComponent& Source)
{
	if (TWeakObjectPtr<UCastleRoomTraitComponent> Found; Portals.RemoveAndCopyValue(&Source, Found))
	{
		Source.SetHiddenInGame(false);
		if (auto* Proxy = Found.Get())
		{
			Visuals.Remove(Proxy);
			Proxy->DestroyComponent();
		}
	}
}

void UCastleFloatingSwaySubsystem::SyncPortalVisibility()
{
	for (auto It = Portals.CreateIterator(); It; ++It)
	{
		const auto* Source = It.Key().Get();
		auto* Proxy = It.Value().Get();
		if (!Source || !Proxy)
		{
			if (Proxy)
			{
				Visuals.Remove(Proxy);
				Proxy->DestroyComponent();
			}
			UE_LOG(LogMoving_Castle, Error, TEXT("传送门 %s 的浮空摇摆登记已清除：交互原件或呈现副本失效。"), *GetPathNameSafe(Source));
			It.RemoveCurrent();
			continue;
		}
		// 只同步作者组件的显示开关。源组件的交互、碰撞和变换仍归玩法层所有。
		Proxy->SetVisibility(Source->IsVisible());
	}
}

void UCastleFloatingSwaySubsystem::EnterRest(bool bRefreshVisuals)
{
	if (RestDepth++ == 0) { RestoreVisuals(); }
	bRefreshAtScopeExit |= bRefreshVisuals;
}

void UCastleFloatingSwaySubsystem::LeaveRest()
{
	if (--RestDepth != 0) { return; }
	const bool bRefresh = bRefreshAtScopeExit;
	bRefreshAtScopeExit = false;
	if (!IsActive() || !UpdateWorldSway()) { return; }
	if (bRefresh) { RefreshVisuals(); }
	ApplyVisuals();
}

FScopedCastleSwayRest::FScopedCastleSwayRest(UWorld* World, bool bRefreshVisuals)
{
	if (auto* Sway = World ? World->GetSubsystem<UCastleFloatingSwaySubsystem>() : nullptr; Sway && Sway->IsActive())
	{
		Subsystem = Sway;
		Sway->EnterRest(bRefreshVisuals);
	}
}

FScopedCastleSwayRest::~FScopedCastleSwayRest()
{
	if (auto* Sway = Subsystem.Get()) { Sway->LeaveRest(); }
}
