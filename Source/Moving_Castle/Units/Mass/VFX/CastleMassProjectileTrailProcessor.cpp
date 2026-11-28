#include "CastleMassProjectileTrailProcessor.h"

#include "CastleCombatVFXSubsystem.h"
#include "CastleMassProcessors.h"
#include "CastleMassProjectileTrailTrait.h"
#include "Engine/World.h"
#include "MassCommonFragments.h"
#include "MassCommonTypes.h"
#include "MassExecutionContext.h"
#include "MassRepresentationTypes.h"

UCastleMassProjectileTrailProcessor::UCastleMassProjectileTrailProcessor() : Query(*this)
{
	ExecutionFlags = static_cast<int32>(EProcessorExecutionFlags::AllNetModes);
	ExecutionOrder.ExecuteInGroup = UE::Mass::ProcessorGroupNames::Representation;
	ExecutionOrder.ExecuteAfter.Add(UE::Mass::ProcessorGroupNames::Movement);
	ExecutionOrder.ExecuteBefore.Add(UCastleMassLifetimeProcessor::StaticClass()->GetFName());
	bRequiresGameThreadExecution = true;
}

void UCastleMassProjectileTrailProcessor::ConfigureQueries(const TSharedRef<FMassEntityManager>& EntityManager)
{
	Query.AddRequirement<FCastleMassProjectileTrailFragment>(EMassFragmentAccess::ReadOnly);
	Query.AddRequirement<FTransformFragment>(EMassFragmentAccess::ReadOnly);
}

void UCastleMassProjectileTrailProcessor::Execute(FMassEntityManager& EntityManager, FMassExecutionContext& Context)
{
	UCastleCombatVFXSubsystem* VFX = GetWorld()->GetSubsystem<UCastleCombatVFXSubsystem>();
	Query.ForEachEntityChunk(Context, [VFX](FMassExecutionContext& Chunk)
	{
		const auto Trails = Chunk.GetFragmentView<FCastleMassProjectileTrailFragment>();
		const auto Transforms = Chunk.GetFragmentView<FTransformFragment>();
		for (FMassExecutionContext::FEntityIterator It = Chunk.CreateEntityIterator(); It; ++It)
		{
			VFX->UpdateProjectileTrail(Chunk.GetEntity(It), Trails[It].MakeWorldTransform(Transforms[It].GetTransform()));
		}
	});
}

UCastleMassProjectileTrailObserver::UCastleMassProjectileTrailObserver() : Query(*this)
{
	ObservedTypes.Add(FCastleMassProjectileTrailFragment::StaticStruct());
	ObservedOperations = EMassObservedOperationFlags::All;
	ExecutionFlags = static_cast<int32>(EProcessorExecutionFlags::AllNetModes);
	bRequiresGameThreadExecution = true;
}

void UCastleMassProjectileTrailObserver::ConfigureQueries(const TSharedRef<FMassEntityManager>& EntityManager)
{
	Query.AddRequirement<FCastleMassProjectileTrailFragment>(EMassFragmentAccess::ReadOnly);
	Query.AddRequirement<FTransformFragment>(EMassFragmentAccess::ReadOnly);
}

void UCastleMassProjectileTrailObserver::Execute(FMassEntityManager& EntityManager, FMassExecutionContext& Context)
{
	UCastleCombatVFXSubsystem* VFX = GetWorld()->GetSubsystem<UCastleCombatVFXSubsystem>();
	const EMassObservedOperation Observed = Context.GetAuxData().Get<FMassObserverExecutionContext>().GetOperationType();
	const bool bAdded = Observed == EMassObservedOperation::CreateEntity || Observed == EMassObservedOperation::AddElement;
	Query.ForEachEntityChunk(Context, [VFX, bAdded](FMassExecutionContext& Chunk)
	{
		const auto Trails = Chunk.GetFragmentView<FCastleMassProjectileTrailFragment>();
		const auto Transforms = Chunk.GetFragmentView<FTransformFragment>();
		for (FMassExecutionContext::FEntityIterator It = Chunk.CreateEntityIterator(); It; ++It)
		{
			const FMassEntityHandle Entity = Chunk.GetEntity(It);
			if (bAdded)
			{
				// Mass 生成器结束创建上下文时，发射位置已写入。激活必须早于首帧移动。
				VFX->StartProjectileTrail(Entity, Trails[It], Transforms[It].GetTransform());
			}
			else
			{
				VFX->StopProjectileTrail(Entity);
			}
		}
	});
}
