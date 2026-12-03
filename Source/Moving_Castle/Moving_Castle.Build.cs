// Copyright Epic Games, Inc. All Rights Reserved.

using UnrealBuildTool;

public class Moving_Castle : ModuleRules
{
	public Moving_Castle(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

		PublicDependencyModuleNames.AddRange(new string[] {
			"Core",
			"CoreUObject",
			"Engine",
			"InputCore",
			"EnhancedInput",
			"AIModule",
			"NavigationSystem",
			"StateTreeModule",
			"GameplayStateTreeModule",
			"MassEntity",
			"MassCore",
			"MassCommon",
			"MassActors",
			"MassSpawner",
			"MassSimulation",
			"MassMovement",
			"MassLOD",
			"MassRepresentation",
			"UMG",
			"DeveloperSettings",
			"Slate",
			"SlateCore"
		});

		// 主塔表现组件与导演浮空门户均引用 Niagara，由运行时模块公开导出该依赖。
		PublicDependencyModuleNames.Add("Niagara");
		// 独立运行在引擎切世界期间使用 MoviePlayer 的 Slate 加载线程。
		PrivateDependencyModuleNames.Add("MoviePlayer");
		// 几何身份在编辑器离线生成；正式游戏只读取目录，不依赖 MeshDescription 或 CPU 顶点。
		if (Target.bBuildEditor)
		{
			// 建筑配色需要读取作者源图并制作独立 mip 的纹理数组，ImageCore 只用于编辑器制作。
			PrivateDependencyModuleNames.AddRange(new string[] { "MeshDescription", "StaticMeshDescription", "Json", "UnrealEd", "AssetRegistry", "FBX", "UMGEditor", "Kismet", "AssetTools", "ImageCore" });
		}

		PublicIncludePaths.AddRange(new string[] {
			"Moving_Castle",
			"Moving_Castle/Units/Mass",
			"Moving_Castle/Units/Navigation",
			"Moving_Castle/Castle", // 城堡模块根路径，保留旧工程代码的公共头文件兼容性。
			"Moving_Castle/Gameplay/Characters",
			"Moving_Castle/Gameplay/Controllers",
			"Moving_Castle/Gameplay/GameModes",
			"Moving_Castle/Castle/Actors",
			"Moving_Castle/Castle/Components",
			"Moving_Castle/Castle/Data",
			"Moving_Castle/Castle/GameModes",
			"Moving_Castle/Castle/Controllers",
			"Moving_Castle/Castle/UI",
			"Moving_Castle/Castle/UI/Gacha",
            "Moving_Castle/Castle/UI/Inventory",
			"Moving_Castle/Castle/Automation",
			"Moving_Castle/Components/Animation",
			"Moving_Castle/Variant_Platforming",
			"Moving_Castle/Variant_Platforming/Animation",
			"Moving_Castle/Variant_Platforming/Characters",
			"Moving_Castle/Variant_Platforming/Controllers",
			"Moving_Castle/Variant_Platforming/GameModes",
			"Moving_Castle/Variant_Combat",
			"Moving_Castle/Variant_Combat/AI",
			"Moving_Castle/Variant_Combat/Animation",
			"Moving_Castle/Variant_Combat/Gameplay",
			"Moving_Castle/Variant_Combat/Interfaces",
			"Moving_Castle/Variant_Combat/UI",
			"Moving_Castle/Variant_Combat/Characters",
			"Moving_Castle/Variant_Combat/Controllers",
			"Moving_Castle/Variant_Combat/GameModes",
			"Moving_Castle/Variant_SideScrolling",
			"Moving_Castle/Variant_SideScrolling/AI",
			"Moving_Castle/Variant_SideScrolling/Gameplay",
			"Moving_Castle/Variant_SideScrolling/Interfaces",
			"Moving_Castle/Variant_SideScrolling/UI",
			"Moving_Castle/Variant_SideScrolling/Camera",
			"Moving_Castle/Variant_SideScrolling/Characters",
			"Moving_Castle/Variant_SideScrolling/Controllers",
			"Moving_Castle/Variant_SideScrolling/GameModes"
		});

		// Uncomment if you are using Slate UI
		// PrivateDependencyModuleNames.AddRange(new string[] { "Slate", "SlateCore" });

		// Uncomment if you are using online features
		// PrivateDependencyModuleNames.Add("OnlineSubsystem");

		// To include OnlineSubsystemSteam, add it to the plugins section in your uproject file with the Enabled attribute set to true
	}
}
