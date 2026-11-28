#if WITH_EDITOR && WITH_DEV_AUTOMATION_TESTS

#include "Components/DirectionalLightComponent.h"
#include "Components/ExponentialHeightFogComponent.h"
#include "Components/SkyAtmosphereComponent.h"
#include "Components/SkyLightComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/VolumetricCloudComponent.h"
#include "Engine/DirectionalLight.h"
#include "Engine/ExponentialHeightFog.h"
#include "Engine/Level.h"
#include "Engine/PostProcessVolume.h"
#include "Engine/SkyLight.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/ToonProfile.h"
#include "Engine/World.h"
#include "MaterialShared.h"
#include "Materials/Material.h"
#include "Materials/MaterialExpressionSubstrate.h"
#include "Materials/MaterialFunction.h"
#include "Misc/AutomationTest.h"
#include "ShaderCompiler.h"
#include "UObject/UnrealType.h"

#include <initializer_list>

namespace
{
	constexpr const TCHAR* StageMaps[] = {TEXT("MainMap"), TEXT("TutorialMap")};

	struct FStageEnvironment
	{
		const UDirectionalLightComponent* Sun = nullptr;
		const USkyLightComponent* SkyLight = nullptr;
		const USkyAtmosphereComponent* Atmosphere = nullptr;
		const UStaticMeshComponent* Dome = nullptr;
		const UExponentialHeightFogComponent* Fog = nullptr;
		const APostProcessVolume* Exposure = nullptr;
		const AActor* Terrain = nullptr;
		const UVolumetricCloudComponent* Cloud = nullptr;
	};

	// 统计同类原生渲染 Actor 和指定标签，以便报出漏放、重复放置或类型不符的对象。
	const AActor* RequireStageActor(FAutomationTestBase& Test, const UWorld& Map, const UClass& Class,
		const TCHAR* Label = nullptr)
	{
		TArray<const AActor*> Matches;
		for (const AActor* Actor : Map.PersistentLevel->Actors)
		{
			if (Actor && Actor->IsA(&Class) && (!Label || Actor->GetActorLabel() == Label))
			{
				Matches.Add(Actor);
			}
		}
		const FString What = FString::Printf(TEXT("%s 必须有唯一 %s"), *Map.GetName(), Label ? Label : *Class.GetName());
		return Test.TestEqual(What, Matches.Num(), 1) ? Matches[0] : nullptr;
	}

	template<typename Component>
	const Component* RequireStageComponent(FAutomationTestBase& Test, const AActor* Actor)
	{
		if (!Actor) { return nullptr; }
		const Component* Found = Actor->FindComponentByClass<Component>();
		Test.TestNotNull(FString::Printf(TEXT("%s 的 %s"), *Actor->GetPathName(), *Component::StaticClass()->GetName()), Found);
		return Found;
	}

	bool ReadStageEnvironment(FAutomationTestBase& Test, const TCHAR* MapName, FStageEnvironment& Out)
	{
		// 直接从正式包读取持久关卡，测试不执行制作脚本，也不补齐关卡没有序列化的 Actor。
		const FString Path = FString::Printf(TEXT("/Game/MovingCastle/Maps/%s.%s"), MapName, MapName);
		const UWorld* Map = LoadObject<UWorld>(nullptr, *Path);
		if (!Test.TestNotNull(Path, Map) || !Test.TestNotNull(Path + TEXT(" 的持久关卡"), Map->PersistentLevel.Get()))
		{
			return false;
		}
		for (const AActor* Actor : Map->PersistentLevel->Actors)
		{
			if (Actor)
			{
				Test.TestFalse(Path + TEXT(" 未保留旧天气蓝图"),
					Actor->GetClass()->GetName().Contains(TEXT("BP_StylizedWeather_fix")));
			}
		}

		const AActor* Sun = RequireStageActor(Test, *Map, *ADirectionalLight::StaticClass());
		const AActor* SkyLight = RequireStageActor(Test, *Map, *ASkyLight::StaticClass());
		const AActor* Fog = RequireStageActor(Test, *Map, *AExponentialHeightFog::StaticClass());
		const AActor* Exposure = RequireStageActor(Test, *Map, *APostProcessVolume::StaticClass());
		Test.TestTrue(Path + TEXT(" 的灯光、雾和曝光体积使用制作器标签"),
			Sun && Sun->GetActorLabel() == TEXT("Stylized Sun")
			&& SkyLight && SkyLight->GetActorLabel() == TEXT("Stylized Sky Light")
			&& Fog && Fog->GetActorLabel() == TEXT("Stylized Horizon Fog")
			&& Exposure && Exposure->GetActorLabel() == TEXT("Stylized Exposure"));
		Out.Sun = RequireStageComponent<UDirectionalLightComponent>(Test, Sun);
		Out.SkyLight = RequireStageComponent<USkyLightComponent>(Test, SkyLight);
		Out.Fog = RequireStageComponent<UExponentialHeightFogComponent>(Test, Fog);
		Out.Exposure = Cast<APostProcessVolume>(Exposure);
		Out.Atmosphere = RequireStageComponent<USkyAtmosphereComponent>(Test,
			RequireStageActor(Test, *Map, *ASkyAtmosphere::StaticClass()));
		Out.Dome = RequireStageComponent<UStaticMeshComponent>(Test,
			RequireStageActor(Test, *Map, *AStaticMeshActor::StaticClass(), TEXT("Stylized Sky Dome")));
		Out.Cloud = RequireStageComponent<UVolumetricCloudComponent>(Test,
			RequireStageActor(Test, *Map, *AVolumetricCloud::StaticClass()));

		// 远景地表由独立插件拥有。通过完整的原生类路径读取，保持玩法模块的依赖边界。
		const UClass* TerrainClass = LoadObject<UClass>(nullptr, TEXT("/Script/AerialTerrain.AerialTerrainBackdrop"));
		if (Test.TestNotNull(TEXT("AerialTerrainBackdrop 原生类"), TerrainClass))
		{
			Out.Terrain = RequireStageActor(Test, *Map, *TerrainClass);
		}
		return Out.Sun && Out.SkyLight && Out.Atmosphere && Out.Dome && Out.Fog && Out.Exposure && Out.Terrain && Out.Cloud;
	}

	void CheckStageAssets(FAutomationTestBase& Test, const FStageEnvironment& Stage, const TCHAR* MapName)
	{
		const FString Prefix = FString(MapName) + TEXT(" ");
		const auto* Sky = LoadObject<UMaterialInterface>(nullptr,
			TEXT("/Game/MovingCastle/Rendering/Sky/MI_StylizedSkyDome.MI_StylizedSkyDome"));
		const auto* Outline = LoadObject<UMaterialInterface>(nullptr,
			TEXT("/Game/MovingCastle/Rendering/PostProcess/MI_PP_StylizedOutline.MI_PP_StylizedOutline"));
		const auto* CloudMaterial = LoadObject<UMaterialInterface>(nullptr,
			TEXT("/AerialCloudscape/Materials/MI_AerialCloudscape.MI_AerialCloudscape"));
		Test.TestTrue(Prefix + TEXT("天空球绑定正式材质实例"), Sky && Stage.Dome->GetMaterial(0) == Sky);
		// 必须验证序列化的碰撞预设与当前碰撞状态，重载后也不能阻挡玩法 Visibility 射线。
		Test.TestEqual(Prefix + TEXT("天空球碰撞预设"), Stage.Dome->GetCollisionProfileName(), FName(TEXT("NoCollision")));
		Test.TestEqual(Prefix + TEXT("天空球实际碰撞"), Stage.Dome->GetCollisionEnabled(), ECollisionEnabled::NoCollision);
		Test.TestTrue(Prefix + TEXT("体积云绑定正式材质实例"), CloudMaterial && Stage.Cloud->GetMaterial() == CloudMaterial);
		float FadeEndKm = 0.0f;
		if (Test.TestTrue(Prefix + TEXT("云海实例有有效的远距淡出终点"), CloudMaterial &&
			CloudMaterial->GetScalarParameterValue(FMaterialParameterInfo(TEXT("CloudFadeEndKm")), FadeEndKm) && FadeEndKm > 0.0f))
		{
			Test.TestTrue(Prefix + TEXT("两种追踪距离都覆盖材质淡出范围"),
				Stage.Cloud->TracingStartMaxDistance > FadeEndKm && Stage.Cloud->TracingMaxDistance > FadeEndKm);
		}
		Test.TestEqual(Prefix + TEXT("体积云以视点为追踪原点"), Stage.Cloud->TracingMaxDistanceMode,
			EVolumetricCloudTracingMaxDistanceMode::DistanceFromPointOfView);

		const APostProcessVolume& Exposure = *Stage.Exposure;
		Test.TestTrue(Prefix + TEXT("曝光在整个关卡启用"), Exposure.bEnabled && Exposure.bUnbound && Exposure.BlendWeight == 1.0f);
		Test.TestTrue(Prefix + TEXT("曝光覆写为手动档"),
			Exposure.Settings.bOverride_AutoExposureMethod && Exposure.Settings.AutoExposureMethod == AEM_Manual);
		Test.TestTrue(Prefix + TEXT("实际以权重 1 挂载暖棕描边实例"),
			Outline && Exposure.Settings.WeightedBlendables.Array.ContainsByPredicate([Outline](const FWeightedBlendable& Entry)
			{
				return Entry.Object == Outline && Entry.Weight == 1.0f;
			}));
	}

	// 利用反射比较实际序列化值，涵盖 UE 子结构和私有插件属性；属性不存在时也会报出名称。
	void CheckStageProperties(FAutomationTestBase& Test, const UObject& Main, const UObject& Tutorial,
		std::initializer_list<const TCHAR*> Names)
	{
		for (const TCHAR* Name : Names)
		{
			const FProperty* Property = FindFProperty<FProperty>(Main.GetClass(), Name);
			const FString Key = FString::Printf(TEXT("%s.%s"), *Main.GetClass()->GetName(), Name);
			if (Test.TestNotNull(Key, Property))
			{
				Test.TestTrue(Key + TEXT(" 在两图一致"), Property->Identical_InContainer(&Main, &Tutorial));
			}
		}
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCastleRenderingEnvironmentParity, "MovingCastle.Rendering.EnvironmentParity",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCastleRenderingEnvironmentParity::RunTest(const FString& Parameters)
{
	FStageEnvironment Main;
	FStageEnvironment Tutorial;
	const bool bMainValid = ReadStageEnvironment(*this, StageMaps[0], Main);
	const bool bTutorialValid = ReadStageEnvironment(*this, StageMaps[1], Tutorial);
	if (!bMainValid || !bTutorialValid) { return false; }
	CheckStageAssets(*this, Main, StageMaps[0]);
	CheckStageAssets(*this, Tutorial, StageMaps[1]);

	// 朝向和雾的高度属于世界变换；仅比较组件的曝光或散射数值无法发现这些差异。
	// 这些组件是各自 Actor 的根，比较已序列化变换，独立于测试世界是否注册了组件。
	TestTrue(TEXT("两图太阳世界方向一致"), Main.Sun->GetRelativeRotation().Equals(Tutorial.Sun->GetRelativeRotation()));
	TestTrue(TEXT("两图地平线雾的世界高度一致"), Main.Fog->GetRelativeLocation().Equals(Tutorial.Fog->GetRelativeLocation()));
	TestTrue(TEXT("两图天空球网格与变换一致"), Main.Dome->GetStaticMesh() == Tutorial.Dome->GetStaticMesh()
		&& Main.Dome->GetRelativeTransform().Equals(Tutorial.Dome->GetRelativeTransform()));
	TestTrue(TEXT("两图大气根组件变换一致"), Main.Atmosphere->GetRelativeTransform().Equals(Tutorial.Atmosphere->GetRelativeTransform()));
	CheckStageProperties(*this, *Main.Sun, *Tutorial.Sun, {TEXT("Mobility"), TEXT("Intensity"), TEXT("LightColor"),
		TEXT("LightSourceAngle"), TEXT("ContactShadowLength"), TEXT("bAtmosphereSunLight"), TEXT("AtmosphereSunLightIndex"),
		TEXT("bCastCloudShadows"), TEXT("CloudScatteredLuminanceScale"), TEXT("bTransmission")});
	CheckStageProperties(*this, *Main.SkyLight, *Tutorial.SkyLight, {TEXT("Mobility"), TEXT("SourceType"), TEXT("Cubemap"),
		TEXT("Intensity"), TEXT("LightColor"), TEXT("bRealTimeCapture"), TEXT("bLowerHemisphereIsBlack"),
		TEXT("LowerHemisphereColor")});
	CheckStageProperties(*this, *Main.Atmosphere, *Tutorial.Atmosphere, {TEXT("TransformMode"), TEXT("BottomRadius"),
		TEXT("GroundAlbedo"), TEXT("AtmosphereHeight"), TEXT("MultiScatteringFactor"), TEXT("TraceSampleCountScale"),
		TEXT("RayleighScatteringScale"), TEXT("RayleighScattering"), TEXT("RayleighExponentialDistribution"),
		TEXT("MieScatteringScale"), TEXT("MieScattering"), TEXT("MieAbsorptionScale"), TEXT("MieAbsorption"),
		TEXT("MieAnisotropy"), TEXT("MieExponentialDistribution"), TEXT("OtherAbsorptionScale"), TEXT("OtherAbsorption"),
		TEXT("SkyLuminanceFactor"), TEXT("SkyAndAerialPerspectiveLuminanceFactor"), TEXT("AerialPespectiveViewDistanceScale"),
		TEXT("HeightFogContribution"), TEXT("TransmittanceMinLightElevationAngle"), TEXT("AerialPerspectiveStartDepth")});
	CheckStageProperties(*this, *Main.Fog, *Tutorial.Fog, {TEXT("FogDensity"), TEXT("FogHeightFalloff"),
		TEXT("FogInscatteringLuminance"), TEXT("StartDistance"), TEXT("FogMaxOpacity"), TEXT("bEnableVolumetricFog"),
		TEXT("SecondFogData"), TEXT("FogCutoffDistance")});
	CheckStageProperties(*this, *Main.Exposure, *Tutorial.Exposure, {TEXT("Priority"), TEXT("BlendRadius"),
		TEXT("BlendWeight"), TEXT("bEnabled"), TEXT("bUnbound"), TEXT("Settings")});
	CheckStageProperties(*this, *Main.Terrain, *Tutorial.Terrain, {TEXT("HazeColor"), TEXT("SunDirection")});
	CheckStageProperties(*this, *Main.Cloud, *Tutorial.Cloud, {TEXT("LayerBottomAltitude"), TEXT("LayerHeight"),
		TEXT("TracingStartMaxDistance"), TEXT("TracingStartDistanceFromCamera"), TEXT("TracingMaxDistanceMode"),
		TEXT("TracingMaxDistance"), TEXT("PlanetRadius"), TEXT("GroundAlbedo"), TEXT("bUsePerSampleAtmosphericLightTransmittance"),
		TEXT("SkyLightCloudBottomOcclusion"), TEXT("ViewSampleCountScale"), TEXT("ReflectionViewSampleCountScaleValue"),
		TEXT("ShadowViewSampleCountScale"), TEXT("ShadowReflectionViewSampleCountScaleValue"), TEXT("ShadowTracingDistance"),
		TEXT("StopTracingTransmittanceThreshold"), TEXT("AerialPespectiveRayleighScatteringStartDistance"),
		TEXT("AerialPespectiveRayleighScatteringFadeDistance"), TEXT("AerialPespectiveMieScatteringStartDistance"),
		TEXT("AerialPespectiveMieScatteringFadeDistance")});
	return !HasAnyErrors();
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCastleStylizedAssets, "MovingCastle.Rendering.StylizedAssetIntegrity",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCastleStylizedAssets::RunTest(const FString& Parameters)
{
	for (const TCHAR* MapName : StageMaps)
	{
		FStageEnvironment Stage;
		if (ReadStageEnvironment(*this, MapName, Stage))
		{
			CheckStageAssets(*this, Stage, MapName);
		}
	}

	const FString Root(TEXT("/Game/MovingCastle/Rendering/"));
	for (const TCHAR* Kind : {TEXT("Surface"), TEXT("Unit"), TEXT("Metal")})
	{
		const UToonProfile* Profile = LoadObject<UToonProfile>(nullptr, *(Root + FString::Printf(TEXT("Profiles/TP_%s.TP_%s"), Kind, Kind)));
		if (TestNotNull(FString::Printf(TEXT("%s Profile"), Kind), Profile))
		{
			TestTrue(TEXT("漫反射色阶包含 VSM 阴影"), Profile->Settings.bDiffuseRampIncludeShadow);
			// 零消光在发行版的 VSM 透射路径中会使 Toon 接收面的遮挡失效。
			TestEqual(TEXT("Toon 近景 VSM 投影消光系数"), Profile->Settings.ShadowExtinctionCoefficient, 0.65f);
			// 过强的间接光会盖过色阶。检查序列化的 Profile 和制作器使用同一补光比例。
			TestEqual(TEXT("限制间接漫反射以保留受光和背光反差"), Profile->Settings.DiffuseIndirectScale, 0.30f);
			TestEqual(TEXT("漫反射色阶有四个控制点"), Profile->Settings.DiffuseRamp.ColorCurves[0].GetNumKeys(), 4);
		}
		const UMaterialFunction* Function = LoadObject<UMaterialFunction>(nullptr,
			*(Root + FString::Printf(TEXT("Functions/MF_ToonSurface_%s.MF_ToonSurface_%s"), Kind, Kind)));
		if (TestNotNull(FString::Printf(TEXT("%s 表面函数"), Kind), Function))
		{
			int32 ToonNodes = 0;
			for (const UMaterialExpression* Expression : Function->GetExpressions())
			{
				const auto* Toon = Cast<UMaterialExpressionSubstrateToonBSDF>(Expression);
				if (Toon)
				{
					++ToonNodes;
					TestTrue(TEXT("节点绑定同族 Profile"), Toon->ToonProfile == Profile);
				}
			}
			TestEqual(TEXT("共享表面内恰有一个原生 Toon 节点"), ToonNodes, 1);
		}
	}

	// 检查发行版 Win64 的 SM6 资源，等待异步编译后读取着色器和错误。
	const TCHAR* Paths[] = {
		TEXT("/Game/MovingCastle/Rendering/Sky/M_StylizedSkyDome.M_StylizedSkyDome"),
		TEXT("/Game/MovingCastle/Rendering/PostProcess/M_PP_StylizedOutline.M_PP_StylizedOutline"),
		TEXT("/Game/MovingCastle/Rendering/Materials/M_Toon_BasicColor.M_Toon_BasicColor"),
		TEXT("/Game/MovingCastle/Rendering/Materials/M_Info_UnlitColor.M_Info_UnlitColor"),
		TEXT("/Game/MovingCastle/Rendering/Materials/M_Toon_FBXPhong.M_Toon_FBXPhong"),
		TEXT("/Game/MovingCastle/Rendering/Materials/M_Toon_NPCPolyart.M_Toon_NPCPolyart"),
		TEXT("/Game/MovingCastle/Rendering/Materials/M_Toon_EnemyPolyart.M_Toon_EnemyPolyart"),
		TEXT("/Game/MovingCastle/Rendering/Materials/M_Toon_EnemyPolyartMask.M_Toon_EnemyPolyartMask"),
		TEXT("/Game/MovingCastle/Rendering/Materials/M_Toon_MassHumanoid.M_Toon_MassHumanoid"),
		TEXT("/Game/MovingCastle/Rendering/Materials/M_Toon_TutorialLord.M_Toon_TutorialLord"),
		TEXT("/Game/MovingCastle/Mass/M_MassEnemyTint.M_MassEnemyTint"),
		TEXT("/AerialCloudscape/Materials/M_AerialCloudscape.M_AerialCloudscape"),
		TEXT("/AerialTerrain/Materials/M_AerialTerrainSurface.M_AerialTerrainSurface"),
	};
	TArray<UMaterial*> Materials;
	for (const TCHAR* Path : Paths)
	{
		UMaterial* Material = LoadObject<UMaterial>(nullptr, Path);
		if (TestNotNull(Path, Material)) { Materials.Add(Material); }
	}
	if (GShaderCompilingManager) { GShaderCompilingManager->FinishAllCompilation(); }
	for (const UMaterial* Material : Materials)
	{
		const FMaterialResource* Resource = Material->GetMaterialResource(SP_PCD3D_SM6);
		TestTrue(Material->GetPathName(), Resource && Resource->GetCompileErrors().IsEmpty() && Resource->GetGameThreadShaderMap());
		for (const UMaterialExpression* Expression : Material->GetExpressions())
		{
			TestFalse(TEXT("母材质不直接放置 Toon 节点"), Expression && Expression->IsA<UMaterialExpressionSubstrateToonBSDF>());
		}
		const FString Name = Material->GetName();
		if (Name.StartsWith(TEXT("M_Toon_")) || Name == TEXT("M_MassEnemyTint"))
		{
			TestTrue(Name + TEXT(" 声明骨骼、实例化静态与 Mass 骨骼用途"), Material->GetUsageByFlag(MATUSAGE_SkeletalMesh)
				&& Material->GetUsageByFlag(MATUSAGE_InstancedStaticMeshes) && Material->GetUsageByFlag(MATUSAGE_InstancedSkinnedMesh));
		}
		if (Name == TEXT("M_PP_StylizedOutline"))
		{
			TestEqual(TEXT("混合位置在 TSR 之前"), Material->BlendableLocation.GetValue(), BL_SceneColorBeforeDOF);
			for (const TCHAR* Parameter : {TEXT("OutlineThicknessPx"), TEXT("OutlineStrength"), TEXT("NormalEdgeStrength"),
				TEXT("FadeStartMeters"), TEXT("FadeEndMeters")})
			{
				float Value = 0.0f;
				TestTrue(Parameter, Material->GetScalarParameterValue(FMaterialParameterInfo(Parameter), Value));
			}
		}
		if (Name == TEXT("M_StylizedSkyDome"))
		{
			FLinearColor MistColor;
			float Width = 0.0f;
			float Strength = 0.0f;
			// 地平线混合带的宽度和强度必须能从天空材质实例独立调节。
			TestTrue(TEXT("天空有地平线雾色"), Material->GetVectorParameterValue(FMaterialParameterInfo(TEXT("HorizonMistColor")), MistColor));
			TestTrue(TEXT("天空有有效地平线雾宽"), Material->GetScalarParameterValue(FMaterialParameterInfo(TEXT("HorizonMistWidth")), Width)
				&& Width > 0.0f && Width < 1.0f);
			TestTrue(TEXT("天空有有效地平线雾强度"), Material->GetScalarParameterValue(FMaterialParameterInfo(TEXT("HorizonMistStrength")), Strength)
				&& Strength > 0.0f && Strength <= 1.0f);
		}
		if (Name == TEXT("M_AerialCloudscape"))
		{
			for (const TCHAR* Parameter : {TEXT("CloudPeriodKm"), TEXT("CloudExtinction"), TEXT("CloudFadeStartKm"),
				TEXT("CloudFadeEndKm"), TEXT("CloudBandLower"), TEXT("CloudBandUpper")})
			{
				float Value = 0.0f;
				TestTrue(Parameter, Material->GetScalarParameterValue(FMaterialParameterInfo(Parameter), Value));
			}
			for (const TCHAR* Parameter : {TEXT("CloudTravelPhase"), TEXT("CloudSunlitTint"), TEXT("CloudInteriorTint")})
			{
				FLinearColor Value;
				TestTrue(Parameter, Material->GetVectorParameterValue(FMaterialParameterInfo(Parameter), Value));
			}
			for (const TCHAR* Parameter : {TEXT("CloudCoverage"), TEXT("CloudShape")})
			{
				UTexture* Value = nullptr;
				TestTrue(Parameter, Material->GetTextureParameterValue(FMaterialParameterInfo(Parameter), Value) && Value);
			}
		}
	}
	return !HasAnyErrors();
}

#endif
