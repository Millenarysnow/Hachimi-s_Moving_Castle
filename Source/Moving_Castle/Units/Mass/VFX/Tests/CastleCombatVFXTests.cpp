#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR

#include "AssetRegistry/AssetRegistryModule.h"
#include "CastleMassFragments.h"
#include "CastleMassProcessors.h"
#include "CastleMassTraits.h"
#include "CastleMassUnitSubsystem.h"
#include "Editor.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "GameFramework/GameModeBase.h"
#include "GameFramework/PlayerStart.h"
#include "GameFramework/WorldSettings.h"
#include "MassCommonFragments.h"
#include "MassEntityConfigAsset.h"
#include "MassEntitySubsystem.h"
#include "MassExecutor.h"
#include "MassProcessingContext.h"
#include "MaterialShared.h"
#include "Materials/MaterialInterface.h"
#include "Misc/AutomationTest.h"
#include "NiagaraComponent.h"
#include "NiagaraSystem.h"
#include "Particles/ParticleSystem.h"
#include "Particles/ParticleSystemComponent.h"
#include "Projectiles/CastleMassHomingProjectileFragments.h"
#include "Projectiles/CastleMassHomingProjectileProcessor.h"
#include "Projectiles/CastleMassHomingProjectileTrait.h"
#include "ShaderCompiler.h"
#include "Tests/AutomationEditorCommon.h"
#include "VFX/CastleCombatVFXSettings.h"
#include "VFX/CastleCombatVFXSubsystem.h"
#include "VFX/CastleMassProjectileTrailProcessor.h"
#include "VFX/CastleMassProjectileTrailTrait.h"

/** 测试从实际组件与索引读取结果，不为测试增加运行时计数或调试命令。 */
struct FCastleCombatVFXTestAccess
{
	static const auto& Hits(const UCastleCombatVFXSubsystem& VFX) { return VFX.ActiveImpacts; }
	static const auto& Trails(const UCastleCombatVFXSubsystem& VFX) { return VFX.ActiveTrails; }
	static const auto& Fading(const UCastleCombatVFXSubsystem& VFX) { return VFX.FadingTrails; }
	static auto CooldownCount(const UCastleCombatVFXSubsystem& VFX) { return VFX.ImmediateHitExpiry.Num(); }
};

namespace CastleCombatVFXTests
{
	const TCHAR* const ProjectileAssets[] = {
		TEXT("/Game/MovingCastle/Mass/DA_MassArrowProjectile"),
		TEXT("/Game/MovingCastle/Mass/DA_MassCannonProjectile"),
		TEXT("/Game/MovingCastle/Mass/DA_MassEnemyMiasmaProjectile")
	};

	/** 让测试显式步进 Mass，避免其他玩法处理器或实际关卡推进战斗。 */
	struct FScopedWorld
	{
		UWorld* World;
		FScopedWorld()
		{
			const auto Settings = UWorld::InitializationValues().AllowAudioPlayback(false).RequiresHitProxies(false)
				.CreatePhysicsScene(true).CreateNavigation(false).CreateAISystem(false).ShouldSimulatePhysics(false).SetTransactional(false);
			World = UWorld::CreateWorld(EWorldType::Game, false, NAME_None, nullptr, true, ERHIFeatureLevel::Num, &Settings);
			GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
		}
		~FScopedWorld()
		{
			World->DestroyWorld(false);
			GEngine->DestroyWorldContext(World);
		}
		FMassEntityManager& Mass() const { return World->GetSubsystem<UMassEntitySubsystem>()->GetMutableEntityManager(); }
		UCastleMassUnitSubsystem& Units() const { return *World->GetSubsystem<UCastleMassUnitSubsystem>(); }
		UCastleCombatVFXSubsystem& VFX() const { return *World->GetSubsystem<UCastleCombatVFXSubsystem>(); }
	};

	template<typename T> void Step(FScopedWorld& Scope, float DeltaTime)
	{
		Scope.Mass().FlushCommands();
		T* Processor = NewObject<T>(Scope.World);
		Processor->CallInitialize(Scope.World, Scope.Mass().AsShared());
		UE::Mass::FProcessingContext Context(Scope.Mass(), DeltaTime);
		UE::Mass::Executor::Run(*Processor, Context);
	}

	/** 测试敌人使用最小合法模板，受击位置明确且不受移动和标签逻辑干扰。 */
	UMassEntityConfigAsset* MakeEnemy()
	{
		auto* Config = NewObject<UMassEntityConfigAsset>();
		auto* Trait = NewObject<UCastleMassEnemyTrait>(Config);
		Trait->MaxHealth = 100.0f;
		Trait->Radius = 10.0f;
		Config->GetMutableConfig().AddTrait(*Trait);
		return Config;
	}

	/** Cascade 的世界粒子管理器需要跨实际引擎帧派发完成委托。用空白 PIE 单独验证自然回收。 */
	class FWaitForParticleCompletion : public IAutomationLatentCommand
	{
	public:
		explicit FWaitForParticleCompletion(FAutomationTestBase& InTest) : Test(InTest) {}

		virtual bool Update() override
		{
			if (FPlatformTime::Seconds() >= Deadline)
			{
				Test.AddError(TEXT("PIE 未在 30 秒内完成 Cascade 和 Niagara 自然回收。"));
				return true;
			}
			UWorld* World = GEditor->PlayWorld;
			if (!World || !World->HasBegunPlay()) { return false; }
			auto& VFX = *World->GetSubsystem<UCastleCombatVFXSubsystem>();
			if (Components.IsEmpty())
			{
				for (int32 Index = 0; Index < UE_ARRAY_COUNT(ProjectileAssets); ++Index)
				{
					const auto* Config = LoadObject<UMassEntityConfigAsset>(nullptr, ProjectileAssets[Index]);
					const auto* Trait = Config ? Cast<UCastleMassProjectileTrailTrait>(Config->FindTrait(UCastleMassProjectileTrailTrait::StaticClass())) : nullptr;
					if (!Test.TestNotNull(TEXT("实帧回收使用同一正式拖尾配置"), Trait)) { return true; }
					FCastleMassProjectileTrailFragment Trail;
					Trail.TrailSystem = Trait->TrailSystem.Get();
					Trail.Scale = Trait->Scale;
					Trail.LocalOffset = Trait->LocalOffset;
					const FMassEntityHandle Entity(Index + 1, 1);
					const FTransform Launch(FVector(220.0, Index * 80.0, 160.0));
					if (!Test.TestTrue(TEXT("PIE 注册并激活正式 Cascade"), VFX.StartProjectileTrail(Entity, Trail, Launch))) { return true; }
					Components.Add(FCastleCombatVFXTestAccess::Trails(VFX).FindChecked(Entity).Get());
				}
				Test.TestTrue(TEXT("PIE 播放单次 Niagara 爆发"), VFX.NotifyEnemyHit(FMassEntityHandle(4, 1), FVector(440, 0, 160), ECastleEnemyHitVFX::Arrow));
				StopAt = World->GetTimeSeconds() + 0.15;
				return false;
			}
			if (!bStopped)
			{
				if (World->GetTimeSeconds() < StopAt) { return false; }
				for (int32 Index = 0; Index < Components.Num(); ++Index) { VFX.StopProjectileTrail(FMassEntityHandle(Index + 1, 1)); }
				Test.TestEqual(TEXT("停止发射帧保留三套渐隐组件"), FCastleCombatVFXTestAccess::Fading(VFX).Num(), 3);
				bStopped = true;
				return false;
			}
			if (!FCastleCombatVFXTestAccess::Fading(VFX).IsEmpty() || !FCastleCombatVFXTestAccess::Hits(VFX).IsEmpty()) { return false; }
			for (const auto& Component : Components) { Test.TestFalse(TEXT("完成的拖尾组件已注销"), Component.IsValid() && Component->IsRegistered()); }
			return true;
		}

	private:
		FAutomationTestBase& Test;
		const double Deadline = FPlatformTime::Seconds() + 30.0;
		TArray<TWeakObjectPtr<UParticleSystemComponent>> Components;
		double StopAt = 0.0;
		bool bStopped = false;
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCastleCombatVFXAssetsTest, "MovingCastle.Combat.VFX.AssetsAndSM6",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCastleCombatVFXAssetsTest::RunTest(const FString& Parameters)
{
	using namespace CastleCombatVFXTests;
	UNiagaraSystem* Impact = GetDefault<UCastleCombatVFXSettings>()->EnemyHitSystem.LoadSynchronous();
	if (!TestNotNull(TEXT("正式受击 Niagara 资产"), Impact)) { return false; }
	TestTrue(TEXT("Niagara 系统校验通过"), Impact->IsValid());
	TArray<FName> Packages{ Impact->GetPackage()->GetFName() };
	TSet<UParticleSystem*> Trails;
	for (const TCHAR* Path : ProjectileAssets)
	{
		auto* Config = LoadObject<UMassEntityConfigAsset>(nullptr, Path);
		if (!TestNotNull(Path, Config)) { return false; }
		const auto* Trail = Cast<UCastleMassProjectileTrailTrait>(Config->FindTrait(UCastleMassProjectileTrailTrait::StaticClass()));
		if (!TestNotNull(TEXT("正式配置装有拖尾 Trait"), Trail)
			|| !TestNotNull(TEXT("Trait 绑定 Cascade 资产"), Trail->TrailSystem.Get())) { return false; }
		TestTrue(TEXT("拖尾在飞行全程持续发射"), Trail->TrailSystem->IsLooping());
		Trails.Add(Trail->TrailSystem.Get());
		Packages.Add(Trail->TrailSystem->GetPackage()->GetFName());
	}
	TestEqual(TEXT("三类投掷物使用三套不同拖尾"), Trails.Num(), 3);

	// 查遍资产注册表记录的硬/软包依赖，加载每份项目资产并检查正式目录没有未用资产或重定向器。
	IAssetRegistry& Registry = FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry")).Get();
	TSet<FName> Visited;
	TSet<UMaterialInterface*> Materials;
	while (!Packages.IsEmpty())
	{
		const FName Package = Packages.Pop();
		if (Visited.Contains(Package)) { continue; }
		Visited.Add(Package);
		const FString Path = Package.ToString();
		TestTrue(Path, Path.StartsWith(TEXT("/Game/MovingCastle/FX/Impacts/")) || Path.StartsWith(TEXT("/Game/MovingCastle/FX/Projectiles/")));
		TArray<FAssetData> Entries;
		Registry.GetAssetsByPackageName(Package, Entries, true);
		if (!TestFalse(Path, Entries.IsEmpty())) { continue; }
		for (const FAssetData& Entry : Entries)
		{
			TestFalse(Entry.GetObjectPathString(), Entry.IsRedirector());
			UObject* Asset = Entry.GetAsset();
			if (TestNotNull(Entry.GetObjectPathString(), Asset))
			{
				if (auto* Material = Cast<UMaterialInterface>(Asset))
				{
					Material->CacheShaders();
					Materials.Add(Material);
				}
			}
		}
		TArray<FName> Dependencies;
		Registry.GetDependencies(Package, Dependencies, UE::AssetRegistry::EDependencyCategory::Package);
		for (FName Dependency : Dependencies)
		{
			if (Dependency.ToString().StartsWith(TEXT("/Game/"))) { Packages.Add(Dependency); }
		}
	}
	for (const FName Folder : { FName(TEXT("/Game/MovingCastle/FX/Impacts")), FName(TEXT("/Game/MovingCastle/FX/Projectiles")) })
	{
		TArray<FAssetData> Imported;
		Registry.GetAssetsByPath(Folder, Imported, true, true);
		for (const FAssetData& Entry : Imported) { TestTrue(Entry.GetObjectPathString(), Visited.Contains(Entry.PackageName)); }
	}
	TestFalse(TEXT("依赖闭环包含实际材质"), Materials.IsEmpty());
	if (GShaderCompilingManager) { GShaderCompilingManager->FinishAllCompilation(); }
	for (const UMaterialInterface* Material : Materials)
	{
		const FMaterialResource* Resource = Material->GetMaterialResource(SP_PCD3D_SM6);
		TestTrue(Material->GetPathName(), Resource && Resource->GetCompileErrors().IsEmpty() && Resource->GetGameThreadShaderMap());
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCastleCombatVFXHitsTest, "MovingCastle.Combat.VFX.HitContract",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCastleCombatVFXHitsTest::RunTest(const FString& Parameters)
{
	using namespace CastleCombatVFXTests;
	FScopedWorld Scope;
	const auto& Hits = FCastleCombatVFXTestAccess::Hits(Scope.VFX());
	const auto* Settings = GetDefault<UCastleCombatVFXSettings>();
	const FVector Target(1350, 120, 380);
	TArray<FCastleMassUnitHandle> Enemies, Shots;
	FText Reason;
	if (!TestTrue(TEXT("生成存活受击与提前销毁的敌人"), Scope.Units().SpawnUnits(MakeEnemy(),
		{ FTransform(Target), FTransform(Target + FVector(100, 0, 0)) }, Enemies, Reason))) { AddError(Reason.ToString()); return false; }

	const auto Fire = [&](int32 AssetIndex, float Damage, FCastleMassUnitHandle Enemy)
	{
		FCastleMassHomingProjectileSpawn Spawn;
		Spawn.Origin = Target - FVector(90, 0, 0);
		Spawn.Target = Enemy;
		Spawn.Damage = Damage;
		auto* Config = LoadObject<UMassEntityConfigAsset>(nullptr, ProjectileAssets[AssetIndex]);
		if (!TestTrue(TEXT("走正式追踪弹生成入口"), Scope.Units().SpawnHomingProjectiles(Config, { Spawn }, Shots, Reason)))
		{
			AddError(Reason.ToString());
			return false;
		}
		// 复现箭塔在发射后写入的箭矢标记，炮塔保持未标记。
		Scope.Mass().GetFragmentDataChecked<FCastleMassHomingProjectileFragment>(Shots[0].Entity).bArcherTowerArrow = AssetIndex == 0;
		return true;
	};
	const auto HasEffect = [&](float Scale)
	{
		for (const auto& Entry : Hits)
		{
			const UNiagaraComponent* Component = Entry.Key;
			if (Component->GetComponentLocation().Equals(Target) && Component->GetComponentScale().Equals(FVector(Scale))) { return true; }
		}
		return false;
	};
	if (!Fire(0, 7.0f, Enemies[0])) { return false; }
	Step<UCastleMassHomingProjectileProcessor>(Scope, 0.5f);
	TestEqual(TEXT("箭矢结算增加一次受击 VFX"), Hits.Num(), 1);
	TestTrue(TEXT("箭矢受击落在敌人位置并使用配置尺度"), HasEffect(Settings->ArrowHitScale));
	if (!Fire(1, 8.0f, Enemies[0])) { return false; }
	Step<UCastleMassHomingProjectileProcessor>(Scope, 0.5f);
	TestEqual(TEXT("炮弹结算增加一次受击 VFX"), Hits.Num(), 2);
	TestTrue(TEXT("炮弹在同一敌人位置播放更大受击"), HasEffect(Settings->CannonHitScale));
	TestTrue(TEXT("蜂群即时伤害入口成功"), Scope.Units().ApplyImmediateDamageToEnemy(Enemies[0], 4.0f));
	TestEqual(TEXT("即时结算增加一次受击 VFX"), Hits.Num(), 3);
	TestTrue(TEXT("即时受击在敌人位置并使用即时尺度"), HasEffect(Settings->ImmediateHitScale));
	AddExpectedMessage(TEXT("即时表现冷却内，本次只结算伤害"), ELogVerbosity::Warning, EAutomationExpectedMessageFlags::Contains, 1, false);
	TestTrue(TEXT("冷却内即时伤害照常扣血"), Scope.Units().ApplyImmediateDamageToEnemy(Enemies[0], 4.0f));
	TestEqual(TEXT("同一实体冷却内不叠放即时特效"), Hits.Num(), 3);
	TestEqual(TEXT("两发和两次即时伤害均已扣血"), Scope.Mass().GetFragmentDataChecked<FCastleMassUnitFragment>(Enemies[0].Entity).Health, 77.0f);
	TestTrue(TEXT("零伤害依然是合法即时调用"), Scope.Units().ApplyImmediateDamageToEnemy(Enemies[0], 0.0f));
	if (!Fire(0, 0.0f, Enemies[0])) { return false; }
	Step<UCastleMassHomingProjectileProcessor>(Scope, 0.5f);
	TestEqual(TEXT("即时和弹体零伤害都不作表现"), Hits.Num(), 3);
	if (!Fire(1, 100.0f, Enemies[1])) { return false; }
	Scope.Units().DespawnUnits({ Enemies[1] });
	Scope.Mass().FlushCommands();
	TestEqual(TEXT("清场不触发受击"), Hits.Num(), 3);
	AddExpectedMessage(TEXT("已死亡或消失，本发回收且不造成伤害"), ELogVerbosity::Warning, EAutomationExpectedMessageFlags::Contains, 1, false);
	Step<UCastleMassHomingProjectileProcessor>(Scope, 0.5f);
	TestEqual(TEXT("目标提前死亡回收弹体不触发受击"), Hits.Num(), 3);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCastleCombatVFXTrailTest, "MovingCastle.Combat.VFX.TrailLifecycle",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCastleCombatVFXTrailTest::RunTest(const FString& Parameters)
{
	using namespace CastleCombatVFXTests;
	FScopedWorld Scope;
	const auto& Active = FCastleCombatVFXTestAccess::Trails(Scope.VFX());
	const auto& Fading = FCastleCombatVFXTestAccess::Fading(Scope.VFX());
	TArray<FCastleMassUnitHandle> Enemies, Spawned;
	FText Reason;
	const FVector Origin(910, 570, 430);
	if (!TestTrue(TEXT("准备攻击源与锁定敌人"), Scope.Units().SpawnUnits(MakeEnemy(),
		{ FTransform(FVector(3800, 910, 430)) }, Enemies, Reason))) { AddError(Reason.ToString()); return false; }
	TArray<FMassEntityHandle> Entities;
	TArray<UParticleSystemComponent*> Components;
	for (int32 Index = 0; Index < UE_ARRAY_COUNT(ProjectileAssets); ++Index)
	{
		const FVector Launch = Origin + FVector(0, Index * 240, 0);
		auto* Config = LoadObject<UMassEntityConfigAsset>(nullptr, ProjectileAssets[Index]);
		const auto* Trait = Config ? Cast<UCastleMassProjectileTrailTrait>(Config->FindTrait(UCastleMassProjectileTrailTrait::StaticClass())) : nullptr;
		if (!TestNotNull(TEXT("正式弹体拖尾配置"), Trait)) { return false; }
		bool bSpawned;
		if (Index == 2)
		{
			FCastleMassEnemyProjectileSpawn Shot;
			Shot.Attacker = Enemies[0];
			Shot.Origin = Launch;
			Shot.ShieldId = 1;
			Shot.Damage = 1.0f;
			bSpawned = Scope.Units().SpawnEnemyProjectiles(Config, { Shot }, Spawned, Reason);
		}
		else
		{
			FCastleMassHomingProjectileSpawn Shot;
			Shot.Origin = Launch;
			Shot.Target = Enemies[0];
			Shot.Damage = 1.0f;
			bSpawned = Scope.Units().SpawnHomingProjectiles(Config, { Shot }, Spawned, Reason);
		}
		if (!TestTrue(TEXT("正式入口生成投掷物"), bSpawned)) { AddError(Reason.ToString()); return false; }
		const FMassEntityHandle Entity = Spawned[0].Entity;
		const auto* Entry = Active.Find(Entity);
		if (!TestNotNull(TEXT("创建 Observer 在首次移动之前绑定拖尾"), Entry)) { return false; }
		UParticleSystemComponent* Component = Entry->Get();
		TestTrue(TEXT("绑定该弹体配置的独立拖尾"), Component->Template == Trait->TrailSystem);
		TestTrue(TEXT("激活位置在发射点及配置偏移处"), Component->GetComponentLocation().Equals(Launch + Trait->LocalOffset));
		Entities.Add(Entity);
		Components.Add(Component);
	}
	const FVector Travel(560, 220, 110);
	const FQuat Rotation(FVector::UpVector, UE_HALF_PI);
	for (const FMassEntityHandle Entity : Entities)
	{
		FTransform& Transform = Scope.Mass().GetFragmentDataChecked<FTransformFragment>(Entity).GetMutableTransform();
		Transform.AddToTranslation(Travel);
		Transform.SetRotation(Rotation);
	}
	Step<UCastleMassProjectileTrailProcessor>(Scope, 0.0f);
	for (int32 Index = 0; Index < Entities.Num(); ++Index)
	{
		const auto Entity = Entities[Index];
		const auto& Trail = Scope.Mass().GetFragmentDataChecked<FCastleMassProjectileTrailFragment>(Entity);
		const FTransform& Transform = Scope.Mass().GetFragmentDataChecked<FTransformFragment>(Entity).GetTransform();
		TestTrue(TEXT("每帧同步位置与朝向到原组件"), Components[Index]->GetComponentTransform().Equals(Trail.MakeWorldTransform(Transform)));
	}
	// 三条路径都经过真正的 Mass Observer。独立世界用于检查同帧交接与退出清理。
	Scope.Mass().DestroyEntity(Entities[0]);
	Scope.Mass().GetFragmentDataChecked<FCastleMassUnitFragment>(Entities[1]).Health = 0.0f;
	auto& Timed = Scope.Mass().GetFragmentDataChecked<FCastleMassUnitFragment>(Entities[2]);
	Timed.Age = Timed.Lifetime;
	Step<UCastleMassLifetimeProcessor>(Scope, 0.0f);
	Scope.Mass().FlushCommands();
	TestEqual(TEXT("销毁路径均摘除实体索引"), Active.Num(), 0);
	TestEqual(TEXT("保留三套组件自然渐隐"), Fading.Num(), 3);
	for (auto* Component : Components) { TestTrue(TEXT("渐隐开始时组件仍注册在世界"), Component->IsRegistered()); }
	const FMassEntityHandle NewShot(40, 1);
	auto* Config = LoadObject<UMassEntityConfigAsset>(nullptr, ProjectileAssets[0]);
	const auto* Trait = CastChecked<UCastleMassProjectileTrailTrait>(Config->FindTrait(UCastleMassProjectileTrailTrait::StaticClass()));
	FCastleMassProjectileTrailFragment Trail;
	Trail.TrailSystem = Trait->TrailSystem.Get();
	Trail.Scale = Trait->Scale;
	Trail.LocalOffset = Trait->LocalOffset;
	TestTrue(TEXT("退出前仍有飞行中的新弹"), Scope.VFX().StartProjectileTrail(NewShot, Trail, FTransform(Origin)));
	Scope.VFX().OnWorldEndPlay(*Scope.World);
	TestTrue(TEXT("退出世界时所有特效与冷却索引为空"), Active.IsEmpty() && Fading.IsEmpty()
		&& FCastleCombatVFXTestAccess::Hits(Scope.VFX()).IsEmpty() && FCastleCombatVFXTestAccess::CooldownCount(Scope.VFX()) == 0);

	// 新建临时 PIE 关卡，跨真实世界帧验证引擎完成回调。地图不保存，也不触发项目棋盘逻辑。
	UWorld* PreviewMap = FAutomationEditorCommonUtils::CreateNewMap();
	if (!TestNotNull(TEXT("创建粒子回收专用临时地图"), PreviewMap)) { return false; }
	PreviewMap->GetWorldSettings()->DefaultGameMode = AGameModeBase::StaticClass();
	PreviewMap->SpawnActor<APlayerStart>(FVector(0, 0, 120), FRotator::ZeroRotator);
	ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
	ADD_LATENT_AUTOMATION_COMMAND(CastleCombatVFXTests::FWaitForParticleCompletion(*this));
	ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([] { return GEditor->PlayWorld == nullptr; }));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCastleCombatVFXMissingTest, "MovingCastle.Combat.VFX.MissingConfiguration",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCastleCombatVFXMissingTest::RunTest(const FString& Parameters)
{
	using namespace CastleCombatVFXTests;
	FScopedWorld Scope;
	auto* Config = NewObject<UMassEntityConfigAsset>();
	Config->GetMutableConfig().AddTrait(*NewObject<UCastleMassHomingProjectileTrait>(Config));
	auto* Trail = NewObject<UCastleMassProjectileTrailTrait>(Config);
	Trail->Scale = 1.0f;
	Config->GetMutableConfig().AddTrait(*Trail);
	AddExpectedMessage(TEXT("Mass 投掷物拖尾配置无效"), ELogVerbosity::Error, EAutomationExpectedMessageFlags::Contains, 1, false);
	AddExpectedMessage(TEXT("trait-specific validation failed"), ELogVerbosity::Error, EAutomationExpectedMessageFlags::Contains, 1, false);
	AddExpectedMessage(TEXT("Mass Entity Template validation:"), ELogVerbosity::Error, EAutomationExpectedMessageFlags::Contains, 1, false);
	TestFalse(TEXT("缺失拖尾资产拒绝 Mass 模板"), Config->GetMutableConfig().ValidateEntityTemplate(*Scope.World));
	// 临时清空项目受击引用，真实通知入口必须拒绝。作用域结束后恢复 CDO。
	auto* Settings = GetMutableDefault<UCastleCombatVFXSettings>();
	TGuardValue<TSoftObjectPtr<UNiagaraSystem>> Missing(Settings->EnemyHitSystem, TSoftObjectPtr<UNiagaraSystem>());
	AddExpectedMessage(TEXT("战斗受击 VFX 配置无效"), ELogVerbosity::Error, EAutomationExpectedMessageFlags::Contains, 1, false);
	TestFalse(TEXT("缺失受击配置明确返回失败"), Scope.VFX().NotifyEnemyHit(FMassEntityHandle(1, 1), FVector(100, 0, 0), ECastleEnemyHitVFX::Arrow));
	TestTrue(TEXT("缺失配置时未创建任何受击组件"), FCastleCombatVFXTestAccess::Hits(Scope.VFX()).IsEmpty());
	return true;
}

#endif
