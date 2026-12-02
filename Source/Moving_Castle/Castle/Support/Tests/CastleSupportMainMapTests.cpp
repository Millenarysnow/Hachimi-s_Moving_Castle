#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR

#include "Castle/Automation/CastlePIEAutomation.h"
#include "Castle/Support/CastleSupportFlightActors.h"
#include "Castle/Support/CastleSupportTowerSubsystem.h"
#include "CastleBoard.h"
#include "CastleBuildingDefinition.h"
#include "CastleMassFragments.h"
#include "CastlePlayerController.h"
#include "Engine/Engine.h"
#include "EngineUtils.h"
#include "HAL/IConsoleManager.h"
#include "Mass/CastleMassPatrolFragments.h"
#include "MassEntityQuery.h"
#include "MassEntitySubsystem.h"
#include "MassExecutionContext.h"
#include "Misc/AutomationTest.h"
#include "Misc/OutputDeviceNull.h"
#include "Tests/AutomationCommon.h"

namespace
{
	UWorld* FindSupportPIE()
	{
		for (const auto& Context : GEngine->GetWorldContexts())
		{
			if (Context.WorldType == EWorldType::PIE && Context.World()) { return Context.World(); }
		}
		return nullptr;
	}

	/** 使用实际 MainMap 航线、地面、配置和 Mass 实体，验证蓝色招募与在途人员接回。 */
	class FExerciseSupportMainMap final : public IAutomationLatentCommand
	{
	public:
		FExerciseSupportMainMap(FAutomationTestBase* InTest, const int32 InLevel) : Test(InTest), Level(InLevel) {}
		virtual bool Update() override
		{
			if (FPlatformTime::Seconds() > Deadline)
			{
				Test->AddError(FString::Printf(TEXT("主关支援验证超时：阶段 %d"), Stage));
				return true;
			}
			UWorld* World = FindSupportPIE();
			if (!World) { return false; }
			if (Stage == 0)
			{
				TActorIterator<ACastleBoard> Board(World);
				if (!Test->TestTrue(TEXT("主关棋盘可用"), static_cast<bool>(Board))) { return true; }
				FText Reason;
				Test->TestTrue(TEXT("从已保存的主关加载两个定义并通过商店池校验"),
					Board->FindBuildingDefinition(ECastleBuildingType::BeeHive) && Board->FindBuildingDefinition(ECastleBuildingType::BalloonTower)
					&& Board->ValidateBuildingDefinitions(Reason) && Board->BuildingDefinitions.Num() == 7);
				FOutputDeviceNull Output;
				if (!Test->TestTrue(TEXT("执行用户验收命令"), IConsoleManager::Get().ProcessUserConsoleInput(
					*FString::Printf(TEXT("Castle.SupportDemo Balloon %d Blue"), Level), Output, World))) { return true; }
				Stage = 1;
				return false;
			}
			const auto* Nav = World->GetSubsystem<UCastleNavigationSubsystem>();
			if (Stage == 1)
			{
				TActorIterator<ACastleSupplyBalloon> Balloon(World);
				if (!Balloon || !Nav->IsNavigationReady()) { return false; }
				const FVector Location = Balloon->GetActorLocation();
				const uint64 TargetId = Balloon->GetTargetId();
				auto* Controller = Cast<ACastlePlayerController>(World->GetFirstPlayerController());
				if (!Test->TestNotNull(TEXT("正式玩家控制器"), Controller)) { return true; }
				bool bConsumed = false;
				// 给正式左键入口提供确定的可见性射线，命中判定与玩家在视口中手点一致。
				if (!Test->TestTrue(TEXT("左键 Visibility 射线锁定真实气球并释放货箱"),
					Controller->TryPopBalloonFromRay(Location + FVector(-650, 0, 180), Location, bConsumed) && bConsumed)) { return true; }
				FVector Unused;
				Test->TestFalse(TEXT("命中立即撤销气球目标"), World->GetSubsystem<UCastleSupportTowerSubsystem>()->GetBalloonTarget(TargetId, Unused));
				Stage = 2;
				return false;
			}
			FMassEntityManager& Manager = World->GetSubsystem<UMassEntitySubsystem>()->GetMutableEntityManager();
			FMassEntityQuery Query(Manager.AsShared());
			Query.AddTagRequirement<FCastleMassNPCTag>(EMassFragmentPresence::All);
			Query.AddRequirement<FCastleMassPatrolFragment>(EMassFragmentAccess::ReadOnly);
			int32 NPCs = 0;
			int32 Diverting = 0;
			FMassExecutionContext Context(Manager, 0.0f, false);
			Query.ForEachEntityChunk(Context, [&](FMassExecutionContext& Chunk)
			{
				NPCs += Chunk.GetNumEntities();
				for (const auto& Patrol : Chunk.GetFragmentView<FCastleMassPatrolFragment>()) { Diverting += Patrol.bSupportJourney ? 1 : 0; }
			});
			// 双格传说正好是 10，能区分直接招募与旧的个位数结算。四级场景保留在途人员的集结验证。
			if (Stage == 2 && Level == 2 && NPCs == 10)
			{
				Test->TestEqual(TEXT("二级蓝气球直接招募十人并且没有四级集结"), Diverting, 0);
				return true;
			}
			if (Stage == 2 && Level == 4 && NPCs == 41)
			{
				Test->TestEqual(TEXT("八格传说直接招募 40 名，只调动原本在途的一人"), Diverting, 1);
				Stage = 3;
			}
			if (Stage == 3 && Diverting == 0)
			{
				Test->TestEqual(TEXT("临时路线走毕并解除，招募人员仍在场"), NPCs, 41);
				return true;
			}
			return false;
		}
	private:
		FAutomationTestBase* Test;
		const int32 Level;
		double Deadline = FPlatformTime::Seconds() + 28.0;
		int32 Stage = 0;
	};
}

IMPLEMENT_COMPLEX_AUTOMATION_TEST(FCastleSupportMainMapTest, "MovingCastle.Support.MainMapBlueAirdrop",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

void FCastleSupportMainMapTest::GetTests(TArray<FString>& OutNames, TArray<FString>& OutCommands) const
{
	OutNames = {TEXT("Lv2Recruitment"), TEXT("Lv4Diversion")};
	OutCommands = {TEXT("2"), TEXT("4")};
}

bool FCastleSupportMainMapTest::RunTest(const FString& Parameters)
{
	// 与其它主图回归共用 PIE 生命周期。引擎通用入口可能把前一用例的世界当作本次有效世界。
	if (!CastlePIEAutomation::StartPIE(*this, TEXT("/Game/MovingCastle/Maps/MainMap"))) { return false; }
	ADD_LATENT_AUTOMATION_COMMAND(FExerciseSupportMainMap(this, FCString::Atoi(*Parameters)));
	FAutomationTestFramework::Get().EnqueueLatentCommand(MakeShared<FFunctionLatentCommand>(CastlePIEAutomation::StopPIE()));
	return true;
}

#endif
