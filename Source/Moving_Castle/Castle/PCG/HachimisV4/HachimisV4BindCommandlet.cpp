#include "HachimisV4BindCommandlet.h"

#if WITH_EDITOR
#include "CastleHachimisV4Layout.h"
#include "CastleBuildingBase.h"
#include "Castle/PCG/CastleBuildingPCGRule.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "Components/Building/BuildingGameplayRootComponent.h"
#include "Components/Animation/Matching/BuildingPartCatalog.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "Engine/SCS_Node.h"
#include "Engine/SimpleConstructionScript.h"
#include "Engine/StaticMesh.h"
#include "HachimisV4MeshValidation.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Misc/PackageName.h"
#include "Misc/Parse.h"
#include "UObject/SavePackage.h"

DEFINE_LOG_CATEGORY_STATIC(LogHachimisV4Bind, Log, All);

namespace HachimisV4Bind
{
	constexpr TCHAR ContentRoot[] = TEXT("/Game/MovingCastle/Model/Buildings/HachimisV4");

	/** 绑定前保留原蓝图、目标装配和功能楼板的精确节点。 */
	struct FBinding
	{
		UBlueprint* Blueprint = nullptr;
		UCastleHachimisV4Layout* Layout = nullptr;
		USCS_Node* VisualGroup = nullptr;
		TArray<USCS_Node*> OldParts;
		TMap<FIntVector, USCS_Node*> Floors;
		TArray<USCS_Node*> OldFloorRemainders;
	};

	bool Error(const UObject& Object, const FString& Reason)
	{
		UE_LOG(LogHachimisV4Bind, Error, TEXT("%s：%s"), *Object.GetPathName(), *Reason);
		return false;
	}

	bool Save(UObject& Object)
	{
		UPackage* Package = Object.GetOutermost();
		FSavePackageArgs Args;
		Args.TopLevelFlags = RF_Public | RF_Standalone;
		const FString File = FPackageName::LongPackageNameToFilename(Package->GetName(), FPackageName::GetAssetPackageExtension());
		return UPackage::SavePackage(Package, &Object, *File, Args) || Error(Object, TEXT("无法保存资产"));
	}

	bool Inspect(UCastleHachimisV4Layout& Layout, FBinding& Out)
	{
		UBlueprint* BP = LoadObject<UBlueprint>(nullptr, *Layout.BlueprintPath);
		const ACastleBuildingBase* CDO = BP && BP->GeneratedClass ? BP->GeneratedClass->GetDefaultObject<ACastleBuildingBase>() : nullptr;
		if (!CDO || !BP->SimpleConstructionScript || !CDO->GameplayRoot)
		{
			return Error(Layout, Layout.BlueprintPath + TEXT(" 不是含 GameplayRoot 的原建筑蓝图"));
		}
		const FIntVector Grid = Layout.Grid;
		const int32 Count = Grid.X * Grid.Y * Grid.Z;
		if (ACastleBuildingBase::GetExpectedFootprintCellCount(CDO->GetBuildingLevel()) != Count)
		{
			return Error(*BP, TEXT("作者占格与原等级类不一致"));
		}
		Out.Blueprint = BP;
		Out.Layout = &Layout;
		for (USCS_Node* Node : BP->SimpleConstructionScript->GetAllNodes())
		{
			if (Node->GetVariableName() == TEXT("BuildingMeshGroup")) { Out.VisualGroup = Node; }
			if (Node->ParentComponentOrVariableName != CDO->GameplayRoot->GetFName()) { continue; }
			UStaticMeshComponent* Floor = Cast<UStaticMeshComponent>(Node->ComponentTemplate);
			if (!Floor || !Floor->GetStaticMesh() || !Floor->CanEverAffectNavigation()) { continue; }
			if (Floor->ComponentHasTag(TEXT("CastleV4FloorRemainder")))
			{
				Out.OldFloorRemainders.Add(Node);
				continue;
			}
			const FVector P = Floor->GetRelativeLocation();
			const FIntVector Cell(FMath::RoundToInt(P.X / Layout.CellPitch + (Grid.X - 1) * 0.5),
				FMath::RoundToInt(P.Y / Layout.CellPitch + (Grid.Y - 1) * 0.5), FMath::RoundToInt(P.Z / Layout.StoryRise));
			const FVector Expected = Layout.CellBottom(Cell);
			if (Cell.GetMin() < 0 || Cell.X >= Grid.X || Cell.Y >= Grid.Y || Cell.Z >= Grid.Z || Out.Floors.Contains(Cell)
				|| !P.Equals(Expected, 300.0))
			{
				return Error(*BP, Node->GetVariableName().ToString() + TEXT(" 不是唯一占格的原功能板"));
			}
			Out.Floors.Add(Cell, Node);
		}
		if (!Out.VisualGroup || Out.Floors.Num() != Count)
		{
			return Error(*BP, FString::Printf(TEXT("缺少 BuildingMeshGroup 或功能地板：期望 %d，实际 %d"), Count, Out.Floors.Num()));
		}
		for (USCS_Node* Node : Out.VisualGroup->GetChildNodes())
		{
			if (!Cast<UStaticMeshComponent>(Node->ComponentTemplate) || !Node->GetChildNodes().IsEmpty())
			{
				return Error(*BP, Node->GetVariableName().ToString() + TEXT(" 不是独立美术网格节点，需保护其功能挂接"));
			}
			Out.OldParts.Add(Node);
		}
		return true;
	}

	void SetFloor(UStaticMeshComponent& Floor, const FVector& Low, const FVector& High, const FIntVector& Cell, bool bHatch)
	{
		// 原楼板使用 100 cm 立方网格。调整到作者铺面的 40.8 cm，并保留原功能碰撞通道。
		Floor.SetRelativeLocation((Low + High) * 0.5);
		Floor.SetRelativeScale3D((High - Low) / 100.0);
		Floor.ComponentTags.AddUnique(*FString::Printf(TEXT("CastleV4Floor=%d,%d,%d"), Cell.X, Cell.Y, Cell.Z));
		if (bHatch) { Floor.ComponentTags.AddUnique(TEXT("CastleV4FloorRemainder")); }
	}

	bool Bind(const FBinding& Binding)
	{
		UBlueprint& BP = *Binding.Blueprint;
		USimpleConstructionScript& Script = *BP.SimpleConstructionScript;
		UCastleHachimisV4Layout& Layout = *Binding.Layout;
		BP.Modify();
		Script.Modify();
		for (USCS_Node* Node : Binding.OldParts) { Script.RemoveNode(Node, false); }
		for (USCS_Node* Node : Binding.OldFloorRemainders) { Script.RemoveNode(Node, false); }
		if (!Binding.OldParts.IsEmpty() || !Binding.OldFloorRemainders.IsEmpty())
		{
			// 旧节点脱离 SCS 后，先编译释放骨架类中的旧变量名，避免 UE 为固定索引追加后缀。
			FKismetEditorUtilities::CompileBlueprint(&BP, EBlueprintCompileOptions::SkipGarbageCollection);
			if (BP.Status == BS_Error) { return Error(BP, TEXT("清除旧装配节点后蓝图编译失败")); }
		}
		// 编译会重新实例化 CDO，功能地板的父组件必须从当前类获取。
		const ACastleBuildingBase* CDO = BP.GeneratedClass ? BP.GeneratedClass->GetDefaultObject<ACastleBuildingBase>() : nullptr;
		if (!CDO || !CDO->GameplayRoot) { return Error(BP, TEXT("重绑前无法读取当前类的 GameplayRoot")); }
		for (int32 Index = 0; Index < Layout.Parts.Num(); ++Index)
		{
			const FCastleV4Part& Part = Layout.Parts[Index];
			const FName Name(*FString::Printf(TEXT("V4Part_%04d"), Index));
			USCS_Node* Node = Script.CreateNode(UStaticMeshComponent::StaticClass(), Name);
			if (Node->GetVariableName() != Name)
			{
				return Error(BP, Name.ToString() + TEXT(" 创建时发生变量名冲突：") + Node->GetVariableName().ToString());
			}
			UStaticMeshComponent* Mesh = CastChecked<UStaticMeshComponent>(Node->ComponentTemplate);
			Mesh->SetStaticMesh(Part.Mesh);
			Mesh->SetMobility(EComponentMobility::Movable);
			Mesh->SetRelativeTransform(Part.Local);
			Mesh->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
			Mesh->SetCollisionResponseToAllChannels(ECR_Ignore);
			Mesh->SetCollisionResponseToChannel(ECC_Visibility, ECR_Block);
			Mesh->SetCanEverAffectNavigation(false);
			Mesh->SetGenerateOverlapEvents(false);
			Mesh->ComponentTags.Add(*FString::Printf(TEXT("CastleV4Part=%d"), Index));
			Mesh->ComponentTags.Add(*FString::Printf(TEXT("SourceNode=%s"), *Part.Node.ToString()));
			Binding.VisualGroup->AddChildNode(Node);
		}
		for (const auto& Pair : Binding.Floors)
		{
			const FIntVector Cell = Pair.Key;
			UStaticMeshComponent* Floor = CastChecked<UStaticMeshComponent>(Pair.Value->ComponentTemplate);
			const FVector Center = Layout.CellBottom(Cell) + FVector(0.0, 0.0, Layout.StandingHeight);
			const FVector Low = Center - FVector(Layout.CellPitch * 0.5, Layout.CellPitch * 0.5, 5.0);
			const FVector High = Center + FVector(Layout.CellPitch * 0.5, Layout.CellPitch * 0.5, 0.0);
			const FBox& Hatch = Layout.InternalHatch.Opening;
			if (Cell.Z == 0 || !Hatch.IsValid || !FBox(Low, High).IntersectXY(Hatch))
			{
				SetFloor(*Floor, Low, High, Cell, false);
				continue;
			}
			if (Hatch.Min.X <= Low.X || Hatch.Max.X >= High.X || Hatch.Min.Y <= Low.Y || Hatch.Max.Y >= High.Y)
			{
				return Error(BP, TEXT("内置梯井没有完整落在一个上层格面内"));
			}
			// 保留原 SCS 地板节点作为左侧条。其余三条沿用相同的功能网格与碰撞配置。
			SetFloor(*Floor, Low, FVector(Hatch.Min.X, High.Y, High.Z), Cell, false);
			const FBox Rectangles[] = {
				FBox(FVector(Hatch.Max.X, Low.Y, Low.Z), High),
				FBox(FVector(Hatch.Min.X, Low.Y, Low.Z), FVector(Hatch.Max.X, Hatch.Min.Y, High.Z)),
				FBox(FVector(Hatch.Min.X, Hatch.Max.Y, Low.Z), FVector(Hatch.Max.X, High.Y, High.Z))};
			for (int32 Index = 0; Index < UE_ARRAY_COUNT(Rectangles); ++Index)
			{
				const FName Name(*FString::Printf(TEXT("V4InternalFloor_%d_%d_%d"), Cell.X, Cell.Y, Index));
				USCS_Node* Node = Script.CreateNode(UStaticMeshComponent::StaticClass(), Name);
				if (Node->GetVariableName() != Name)
				{
					return Error(BP, Name.ToString() + TEXT(" 创建时发生变量名冲突：") + Node->GetVariableName().ToString());
				}
				UStaticMeshComponent* Segment = CastChecked<UStaticMeshComponent>(Node->ComponentTemplate);
				Segment->SetStaticMesh(Floor->GetStaticMesh());
				Segment->SetMobility(Floor->Mobility);
				Segment->SetVisibility(Floor->IsVisible());
				Segment->SetHiddenInGame(Floor->bHiddenInGame);
				Segment->SetCollisionProfileName(Floor->GetCollisionProfileName());
				Segment->SetCollisionResponseToChannels(Floor->GetCollisionResponseToChannels());
				Segment->SetCollisionEnabled(Floor->GetCollisionEnabled());
				Segment->SetCanEverAffectNavigation(true);
				Segment->SetGenerateOverlapEvents(false);
				SetFloor(*Segment, Rectangles[Index].Min, Rectangles[Index].Max, Cell, true);
				Script.AddNode(Node);
				Node->SetParent(CDO->GameplayRoot);
			}
		}
		FKismetEditorUtilities::CompileBlueprint(&BP, EBlueprintCompileOptions::SkipGarbageCollection);
		ACastleBuildingBase* NewCDO = BP.GeneratedClass->GetDefaultObject<ACastleBuildingBase>();
		if (!NewCDO || BP.Status == BS_Error || Binding.VisualGroup->GetChildNodes().Num() != Layout.Parts.Num())
		{
			return Error(BP, TEXT("重新编译后缺少原类或作者节点"));
		}
		NewCDO->Modify();
		NewCDO->HachimisLayout = &Layout;
		BP.MarkPackageDirty();
		UE_LOG(LogHachimisV4Bind, Display, TEXT("%s：%d 个 V4 独立组件，%d 个占格功能面"),
			*BP.GetPathName(), Layout.Parts.Num(), Binding.Floors.Num());
		return true;
	}

	/** 重载后逐个检查源节点索引、网格和变换，确保每块拆件仍可独立被 PCG 与合并动画找到。 */
	bool VerifyTemplates(const FBinding& Binding)
	{
		const UBlueprint& BP = *Binding.Blueprint;
		TSet<int32> Indices;
		for (USCS_Node* Node : Binding.OldParts)
		{
			int32 Index = INDEX_NONE;
			const FString Name = Node->GetVariableName().ToString();
			if (!Name.StartsWith(TEXT("V4Part_")) || !LexTryParseString(Index, *Name.Mid(7))
				|| !Binding.Layout->Parts.IsValidIndex(Index) || Indices.Contains(Index))
			{
				return Error(BP, Name + TEXT(" 的装配索引非法或重复"));
			}
			Indices.Add(Index);
			const FCastleV4Part& Part = Binding.Layout->Parts[Index];
			const UStaticMeshComponent* Mesh = CastChecked<UStaticMeshComponent>(Node->ComponentTemplate);
			if (Mesh->GetStaticMesh() != Part.Mesh || !Mesh->GetRelativeTransform().Equals(Part.Local, 0.01)
				|| !Mesh->ComponentHasTag(*FString::Printf(TEXT("CastleV4Part=%d"), Index)))
			{
				return Error(BP, Name + TEXT(" 的网格、变换或语义标签与装配不同"));
			}
		}
		return Indices.Num() == Binding.Layout->Parts.Num() || Error(BP, TEXT("装配索引不完整"));
	}

	bool Run(bool bInspect, bool bRulesOnly, bool bShield)
	{
		if (bShield && bRulesOnly)
		{
			UE_LOG(LogHachimisV4Bind, Error, TEXT("盾塔以本族装配资产配置，不支持 -Shield -RulesOnly"));
			return false;
		}
		// 两次美术交付有各自的资产范围；重跑原批次不会重新编译或保存盾塔蓝图。
		const TArray<FString> Families = bShield ? TArray<FString>{TEXT("Shield")}
			: TArray<FString>{TEXT("Room"), TEXT("Archer"), TEXT("Cannon"), TEXT("Farm"), TEXT("Balloon"), TEXT("Hive")};
		IAssetRegistry& Registry = FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry")).Get();
		TArray<FString> Folders;
		for (const FString& Family : Families) { Folders.Add(FString(ContentRoot) / Family); }
		Registry.ScanPathsSynchronous(Folders, true);
		TArray<FAssetData> Found;
		for (const FString& Folder : Folders)
		{
			TArray<FAssetData> ScopedAssets;
			if (!Registry.GetAssetsByPath(*Folder, ScopedAssets, true, true))
			{
				UE_LOG(LogHachimisV4Bind, Error, TEXT("不能读取装配批次目录 %s"), *Folder);
				return false;
			}
			Found.Append(MoveTemp(ScopedAssets));
		}
		TArray<FBinding> Bindings;
		TSet<FString> Paths;
		TMap<FName, TObjectPtr<UCastleHachimisV4Layout>> Examples;
		TArray<UStaticMesh*> Meshes;
		TSet<FSoftObjectPath> MeshPaths;
		int32 LayoutCount = 0;
		for (const FAssetData& Data : Found)
		{
			if (Data.AssetClassPath == UStaticMesh::StaticClass()->GetClassPathName())
			{
				Meshes.Add(Cast<UStaticMesh>(Data.GetAsset()));
				MeshPaths.Add(Data.GetSoftObjectPath());
			}
			if (Data.AssetClassPath != UCastleHachimisV4Layout::StaticClass()->GetClassPathName()) { continue; }
			UCastleHachimisV4Layout* Layout = Cast<UCastleHachimisV4Layout>(Data.GetAsset());
			if (!Layout || Layout->Parts.IsEmpty() || !Families.Contains(Layout->Family.ToString()))
			{
				UE_LOG(LogHachimisV4Bind, Error, TEXT("%s 无有效装配或属于其他批次"), *Data.GetSoftObjectPath().ToString());
				return false;
			}
			++LayoutCount;
			if (Layout->Family == TEXT("Room"))
			{
				if (Examples.Contains(Layout->Form)) { return Error(*Layout, TEXT("普通房样例键重复")); }
				Examples.Add(Layout->Form, Layout);
			}
			if (Layout->Family == TEXT("Room") && Layout->Form != TEXT("L1")) { continue; }
			if (Paths.Contains(Layout->BlueprintPath)) { return Error(*Layout, TEXT("多个装配同时绑定同一蓝图")); }
			Paths.Add(Layout->BlueprintPath);
			FBinding& Binding = Bindings.AddDefaulted_GetRef();
			if (!Inspect(*Layout, Binding)) { return false; }
			if (bShield && Binding.Blueprint->GeneratedClass->GetDefaultObject<ACastleBuildingBase>()->GetBuildingType() != ECastleBuildingType::ShieldTower)
			{
				return Error(*Layout, Layout->BlueprintPath + TEXT(" 不是原盾塔玩法类"));
			}
		}
		const int32 ExpectedLayouts = bShield ? 7 : 39;
		const int32 ExpectedBlueprints = bShield ? 7 : 34;
		const int32 ExpectedExamples = bShield ? 0 : 6;
		if (LayoutCount != ExpectedLayouts || Bindings.Num() != ExpectedBlueprints || Examples.Num() != ExpectedExamples)
		{
			UE_LOG(LogHachimisV4Bind, Error, TEXT("%s 装配、蓝图和 Room 资产数为 %d/%d/%d，应为 %d/%d/%d。"),
				*FString::Join(Folders, TEXT(", ")), LayoutCount, Bindings.Num(), Examples.Num(), ExpectedLayouts, ExpectedBlueprints, ExpectedExamples);
			return false;
		}

		UBuildingPartCatalog* Catalog = LoadObject<UBuildingPartCatalog>(nullptr,
			TEXT("/Game/MovingCastle/Data/Animation/DA_BuildingPartCatalog.DA_BuildingPartCatalog"));
		if (!Catalog)
		{
			UE_LOG(LogHachimisV4Bind, Error, TEXT("DA_BuildingPartCatalog 缺失或无效"));
			return false;
		}
		// 以本批次的磁盘扫描结果核对软引用。目录边界包含斜杠，避免命中其他家族或同名前缀。
		TArray<TSoftObjectPtr<UStaticMesh>> StaleEntries;
		for (const auto& Entry : Catalog->Entries)
		{
			const FSoftObjectPath& Path = Entry.Key.ToSoftObjectPath();
			const FString PackageName = Path.GetLongPackageName();
			if (!MeshPaths.Contains(Path) && Folders.ContainsByPredicate([&PackageName](const FString& Folder)
				{ return PackageName.StartsWith(Folder + TEXT("/")); }))
			{
				StaleEntries.Add(Entry.Key);
			}
		}
		UCastlePCGRuleSetDataAsset* Rules = nullptr;
		UCastleV4WallKit* RoomL1Bay = nullptr;
		if (!bShield)
		{
			Rules = LoadObject<UCastlePCGRuleSetDataAsset>(nullptr, TEXT("/Game/MovingCastle/Data/DA_CastlePCGRuleSet.DA_CastlePCGRuleSet"));
			RoomL1Bay = LoadObject<UCastleV4WallKit>(nullptr,
				TEXT("/Game/MovingCastle/Model/Buildings/HachimisV4/Room/Walls/DA_Wall_Room_L1_Bay.DA_Wall_Room_L1_Bay"));
			if (!Rules || !RoomL1Bay || RoomL1Bay->WallKey != TEXT("Room_L1_Bay"))
			{
				UE_LOG(LogHachimisV4Bind, Error, TEXT("DA_CastlePCGRuleSet 或 Room_L1_Bay 缺失或无效"));
				return false;
			}
		}
		if (bInspect)
		{
			if (!StaleEntries.IsEmpty())
			{
				return Error(*Catalog, FString::Printf(TEXT("本批次仍有 %d 条悬空网格索引，首项为 %s"),
					StaleEntries.Num(), *StaleEntries[0].ToString()));
			}
			for (const FBinding& Binding : Bindings)
			{
				const ACastleBuildingBase* CDO = Binding.Blueprint->GeneratedClass->GetDefaultObject<ACastleBuildingBase>();
				if (CDO->HachimisLayout != Binding.Layout)
				{
					return Error(*Binding.Blueprint, TEXT("重新加载后的装配引用不同"));
				}
				if (!VerifyTemplates(Binding)) { return false; }
			}
			if (!bShield && (Rules->RoomL1Bay != RoomL1Bay || Rules->RoomExamples.Num() != ExpectedExamples))
			{
				return Error(*Rules, TEXT("重新加载后的普通房规则集不同"));
			}
			// 同一次审计报告全部异常资产，并让命令失败；不会忽略某个网格后报验收成功。
			bool bValidMeshes = true;
			for (UStaticMesh* Mesh : Meshes)
			{
				FString Reason;
				if (!Mesh || !HachimisV4MeshValidation::Verify(*Mesh, Reason) || !Catalog->FindGeometry(Mesh))
				{
					UE_LOG(LogHachimisV4Bind, Error, TEXT("%s 重载校验失败：%s"), *GetPathNameSafe(Mesh),
						Reason.IsEmpty() ? TEXT("未加载网格或缺少动画几何目录") : *Reason);
					bValidMeshes = false;
				}
			}
			if (!bValidMeshes) { return false; }
			UE_LOG(LogHachimisV4Bind, Display, TEXT("重新加载确认 %d 个装配、%d 个蓝图和 %d 个目录网格"), LayoutCount, Bindings.Num(), Meshes.Num());
			return true;
		}
		if (!bRulesOnly)
		{
			FString Failure;
			if (!Catalog->AppendExactGeometry(Meshes, Failure)) { return Error(*Catalog, Failure); }
			for (const FBinding& Binding : Bindings) { if (!Bind(Binding)) { return false; } }
			// 已完成整批绑定才移除失效索引，记录每条被删除的路径并保留其他批次目录。
			for (const auto& Entry : StaleEntries)
			{
				Catalog->Entries.Remove(Entry);
				UE_LOG(LogHachimisV4Bind, Display, TEXT("移除本批次已离盘的几何索引：%s"), *Entry.ToString());
			}
		}
		if (!bShield)
		{
			Rules->Modify();
			Rules->RoomL1Bay = RoomL1Bay;
			Rules->RoomExamples = MoveTemp(Examples);
			if (!Save(*Rules)) { return false; }
		}
		if (bRulesOnly) { return true; }
		if (!Save(*Catalog)) { return false; }
		for (const FBinding& Binding : Bindings) { if (!Save(*Binding.Blueprint)) { return false; } }
		return true;
	}
}
#endif

int32 UHachimisV4BindCommandlet::Main(const FString& Params)
{
#if WITH_EDITOR
	return HachimisV4Bind::Run(FParse::Param(*Params, TEXT("Verify")), FParse::Param(*Params, TEXT("RulesOnly")),
		FParse::Param(*Params, TEXT("Shield"))) ? 0 : 1;
#else
	return 1;
#endif
}
