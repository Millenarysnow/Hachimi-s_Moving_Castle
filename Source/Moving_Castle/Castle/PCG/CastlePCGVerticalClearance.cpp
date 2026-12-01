#include "CastlePCGVerticalClearance.h"

#include "CastleBuildingPCGRule.h"
#include "CastleLegacyPCGAdapter.h"
#include "CastlePCGSemantics.h"
#include "Engine/StaticMesh.h"
#include "HachimisV4/CastleHachimisV4Layout.h"

namespace
{
	// 与城堡 Recast AgentRadius 一致。水平外扩之后的边界也属于不可落脚区域。
	constexpr double ClearanceRadius = 35.0;
	constexpr int32 QuarterCount = 4;
	constexpr int32 Unreachable = MAX_int32;

	struct FLanding
	{
		FVector BottomStand;
		FVector LadderBottom;
	};

	struct FStairGeometry
	{
		FLanding Landing;
		FBox Clearance;
	};

	struct FInternalCell
	{
		const UCastleHachimisV4Layout* Layout;
		TOptional<FBox> Clearance;
		TOptional<FLanding> Landing;
	};

	struct FInternalOwners
	{
		TOptional<FIntVector> Opening;
		TOptional<FIntVector> Bottom;
	};

	struct FCandidate
	{
		FStairGeometry Geometry;
		double Yaw = 0.0;
		bool bAllowed = false;
		int32 Cost = Unreachable;
	};

	struct FStair
	{
		FIntVector Cell;
		FString Asset;
		FCandidate Candidates[QuarterCount];
	};

	bool ValidBox(const FBox& Box)
	{
		return Box.IsValid && !Box.Min.ContainsNaN() && !Box.Max.ContainsNaN()
			&& Box.Min.X <= Box.Max.X && Box.Min.Y <= Box.Max.Y && Box.Min.Z <= Box.Max.Z;
	}

	bool ValidHatch(const FCastleV4Hatch& Hatch)
	{
		return ValidBox(Hatch.Opening) && !Hatch.BottomStand.ContainsNaN() && !Hatch.LadderBottom.ContainsNaN()
			&& !Hatch.TopStand.ContainsNaN() && !Hatch.LadderTop.ContainsNaN();
	}

	FBox ExpandOpening(const FBox& Opening)
	{
		return Opening.ExpandBy(FVector(ClearanceRadius, ClearanceRadius, 0.0));
	}

	bool ClearsOpening(const FBox& Clearance, const FLanding& Landing)
	{
		return !Clearance.IsInsideOrOnXY(Landing.BottomStand) && !Clearance.IsInsideOrOnXY(Landing.LadderBottom);
	}

	/** 将洞和落脚点分别归到内梯所在的两个空间格，保留每格的棋盘轴系。 */
	bool CollectInternal(const FCastlePCGBoardQuery& Query, TMap<FIntVector, FInternalCell>& Internal, FString& Error)
	{
		TMap<FIntVector, FInternalOwners> Owners;
		const double HalfPitch = Query.GetCellPitch() * 0.5;
		const auto InCell = [&](const FVector& Position)
		{
			return Position.X >= -HalfPitch && Position.X < HalfPitch
				&& Position.Y >= -HalfPitch && Position.Y < HalfPitch
				&& Position.Z >= 0.0 && Position.Z < Query.GetLayerHeight();
		};
		for (const FIntVector& Cell : Query.OrderedCells())
		{
			const FCastlePCGBoardCell& Data = *Query.Find(Cell);
			if (!Data.Layout || Data.Layout->Grid.Z != 2) { continue; }
			const FCastleV4Hatch& Hatch = Data.Layout->InternalHatch;
			// 先校验完整数据，再转换坐标，避免非法坐标绕过格归属和净空判定。
			if (!ValidHatch(Hatch) || !Data.CellInBuilding.IsValid()
				|| Data.CellInBuilding.GetScale3D().GetAbsMin() <= UE_SMALL_NUMBER)
			{
				Error = FString::Printf(TEXT("格 %s 的布局 %s 内梯开口、梯点或格底变换无效。"),
					*Cell.ToString(), *Data.Layout->GetPathName());
				return false;
			}
			FInternalOwners& Building = Owners.FindOrAdd(Data.BuildingRoot);
			const FVector OpeningCenter = Data.CellInBuilding.InverseTransformPosition(Hatch.Opening.GetCenter());
			const FVector BottomStand = Data.CellInBuilding.InverseTransformPosition(Hatch.BottomStand);
			const bool bOpening = InCell(OpeningCenter);
			const bool bBottom = InCell(BottomStand);
			if ((bOpening && Building.Opening.IsSet()) || (bBottom && Building.Bottom.IsSet()))
			{
				Error = FString::Printf(TEXT("格 %s 的布局 %s 内梯开口或下端归属于多个空间格。"),
					*Cell.ToString(), *Data.Layout->GetPathName());
				return false;
			}
			if (bOpening)
			{
				Building.Opening = Cell;
				const FBox Opening = Hatch.Opening.TransformBy(Data.CellInBuilding.ToInverseMatrixWithScale());
				Internal.Add(Cell, {Data.Layout, ExpandOpening(Opening), {}});
			}
			if (bBottom)
			{
				Building.Bottom = Cell;
				const FVector LadderBottom = Data.CellInBuilding.InverseTransformPosition(Hatch.LadderBottom);
				Internal.Add(Cell, {Data.Layout, {}, FLanding{BottomStand, LadderBottom}});
			}
		}
		for (const FIntVector& Cell : Query.OrderedCells())
		{
			const FInternalOwners* Building = Owners.Find(Cell);
			if (Building && (!Building->Opening.IsSet() || !Building->Bottom.IsSet()
				|| Building->Opening.GetValue() != Building->Bottom.GetValue() + Query.Up))
			{
				Error = FString::Printf(TEXT("格 %s 的布局 %s 内梯开口和下端未归属同列相邻格。"),
					*Cell.ToString(), *Query.Find(Cell)->Layout->GetPathName());
				return false;
			}
		}
		return true;
	}

	/** 正式套件与旧占位分别使用装配器对应的几何，缺正式套件立即拒绝。 */
	bool ReadExternal(const FCastlePCGBoardQuery& Query, const FIntVector& Cell, const FCastlePCGVerticalSpec& Spec,
		FCastleV4Hatch& Hatch, FString& Asset, FString& Error)
	{
		const UCastleHachimisV4Layout* Layout = Query.Find(Cell)->Layout;
		if (Layout)
		{
			if (!IsValid(Spec.Kit) || Spec.Kit->Family != Layout->Family)
			{
				Error = FString::Printf(TEXT("格 %s 的布局 %s 缺少有效本族外梯套件：%s。"),
					*Cell.ToString(), *Layout->GetPathName(), *GetPathNameSafe(Spec.Kit));
				return false;
			}
			Hatch = Spec.Kit->Hatch;
			Asset = Spec.Kit->GetPathName();
		}
		else
		{
			Hatch = CastleLegacyPCG::LadderHatch(Query.GetLayerHeight());
			Asset = GetPathNameSafe(Query.Config().VariantLV2ActorClass.Get());
		}
		if (!ValidHatch(Hatch) || !FMath::IsFinite(Spec.BoardYaw))
		{
			Error = FString::Printf(TEXT("格 %s 的外梯套件 %s 开口、梯点或朝向无效。"), *Cell.ToString(), *Asset);
			return false;
		}
		return true;
	}

	FStairGeometry ToCellGeometry(const FCastleV4Hatch& Hatch, double Yaw)
	{
		// 同列上下格共用 XY 原点，净空只比较 XY，因此楼层高度无须进入变换。
		const FQuat Rotation(FVector::UpVector, FMath::DegreesToRadians(Yaw));
		const FTransform Frame(Rotation);
		return {{Rotation.RotateVector(Hatch.BottomStand), Rotation.RotateVector(Hatch.LadderBottom)},
			ExpandOpening(Hatch.Opening.TransformBy(Frame.ToMatrixNoScale()))};
	}

	/** 家具保留网格包围盒与棋盘变换，旋转到每个梯井候选的坐标系再检查。 */
	bool CollectFurniture(const FCastlePCGBoardQuery& Query, const FIntVector& Cell, const FCastlePCGRoomSample& Sample,
		TArray<TPair<FBox, FTransform>>& Furniture, FString& Error)
	{
		if (!IsValid(Sample.Layout))
		{
			Error = FString::Printf(TEXT("格 %s 的规则集 %s 缺少有效双层木构样例：%s。"),
				*Cell.ToString(), *Query.Config().GetPathName(), *GetPathNameSafe(Sample.Layout));
			return false;
		}
		const UCastleHachimisV4Layout& Layout = *Sample.Layout;
		const FTransform SampleFrame = FTransform(-Layout.CellBottom(FIntVector::ZeroValue))
			* FTransform(FQuat(FVector::UpVector, Sample.bTurn ? HALF_PI : 0.0), Query.CellBottom(Sample.Origin));
		for (const FCastleV4Part& Part : Layout.Parts)
		{
			if (Part.Group != TEXT("Furniture")) { continue; }
			if (!IsValid(Part.Mesh) || !Part.Local.IsValid() || Part.Local.GetScale3D().GetAbsMin() <= UE_SMALL_NUMBER
				|| !ValidBox(Part.Mesh->GetBoundingBox()))
			{
				Error = FString::Printf(TEXT("格 %s 的样例 %s 家具 %s（网格 %s）的网格、变换或包围盒无效。"),
					*Cell.ToString(), *Layout.GetPathName(), *Part.Node.ToString(), *GetPathNameSafe(Part.Mesh));
				return false;
			}
			// 在用包围盒中心计算归属之前校验资产，避免非法中心让家具漏检。
			if (CastlePCGSemantics::RoomFramePartOwner(Layout, Part) == Sample.Cell)
			{
				Furniture.Emplace(Part.Mesh->GetBoundingBox(), Part.Local * SampleFrame);
			}
		}
		return true;
	}

	bool IsRoomStair(const FCastlePCGBoardQuery& Query, const FIntVector& Cell)
	{
		return Query.Find(Cell)->bRoom && Query.FindOffset(Cell, Query.Up)->bRoom;
	}

	bool PrepareCandidates(const FCastlePCGBoardQuery& Query, const FCastlePCGSemanticField& Field,
		const TMap<FIntVector, FInternalCell>& Internal, bool bCheckFurniture, FStair& Stair, FString& Error)
	{
		const FIntVector Cell = Stair.Cell;
		const FIntVector Upper = Cell + Query.Up;
		const FCastlePCGVerticalSpec& Spec = Field.VerticalInterfaces.FindChecked(Cell);
		FCastleV4Hatch Hatch;
		if (!ReadExternal(Query, Cell, Spec, Hatch, Stair.Asset, Error)) { return false; }
		const FCastlePCGBoardCell& Lower = *Query.Find(Cell);
		// 阶段二仍从同一个原始朝向开始计代价，阶段一的中间解不改变决胜顺序。
		const double BaseYaw = Lower.Layout && !Lower.bRoom ? Lower.BoardYaw : 0.0;
		const FInternalCell* Below = Internal.Find(Cell);
		const FInternalCell* Above = Internal.Find(Upper);
		TArray<TPair<FBox, FTransform>> Furniture;
		FBox Shaft = Hatch.Opening;
		if (bCheckFurniture)
		{
			const FCastlePCGRoomSample& LowerFrame = Field.Cells.FindChecked(Cell).RoomFrame;
			const FCastlePCGRoomSample& UpperFrame = Field.Cells.FindChecked(Upper).RoomFrame;
			if (!CollectFurniture(Query, Cell, LowerFrame, Furniture, Error)
				|| !CollectFurniture(Query, Upper, UpperFrame, Furniture, Error)) { return false; }
			Stair.Asset += FString::Printf(TEXT("（木构 %s / %s）"),
				*LowerFrame.Layout->GetPathName(), *UpperFrame.Layout->GetPathName());
			// 沿用装配使用的梯井空间与上下层家具包围盒检查范围。
			Shaft += Hatch.BottomStand;
			Shaft += Hatch.TopStand;
			Shaft += Hatch.LadderBottom;
			Shaft.Min.Z = Hatch.BottomStand.Z;
			Shaft.Max.Z = Hatch.TopStand.Z + Query.GetLayerHeight();
		}
		for (int32 Quarter = 0; Quarter < QuarterCount; ++Quarter)
		{
			FCandidate& Candidate = Stair.Candidates[Quarter];
			Candidate.Yaw = BaseYaw + Quarter * 90.0;
			Candidate.Geometry = ToCellGeometry(Hatch, Candidate.Yaw);
			const FTransform Frame(FRotator(0.0, Candidate.Yaw, 0.0), Query.CellBottom(Cell));
			Candidate.bAllowed = (!Below || !Below->Clearance || ClearsOpening(*Below->Clearance, Candidate.Geometry.Landing))
				&& (!Above || !Above->Landing || ClearsOpening(Candidate.Geometry.Clearance, *Above->Landing))
				&& !Furniture.ContainsByPredicate([&](const TPair<FBox, FTransform>& Part)
				{
					return Part.Key.TransformBy(Part.Value.GetRelativeTransform(Frame).ToMatrixWithScale()).Intersect(Shaft);
				});
		}
		return true;
	}

	bool Compatible(const FStair& Lower, const FCandidate& From, const FStair& Upper, const FCandidate& To)
	{
		// 列中隔层或封闭的层界没有共用落脚格，因此只约束相邻的两道外梯。
		return Upper.Cell.Z != Lower.Cell.Z + 1 || ClearsOpening(From.Geometry.Clearance, To.Geometry.Landing);
	}

	bool SolveColumn(TArray<FStair>& Stairs, FCastlePCGSemanticField& Field, FString& Error)
	{
		// 自顶向下计算固定本梯朝向时的最小后缀代价，每层至多检查 4×4 个相邻组合。
		for (int32 Index = Stairs.Num() - 1; Index >= 0; --Index)
		{
			FStair& Stair = Stairs[Index];
			for (int32 Quarter = 0; Quarter < QuarterCount; ++Quarter)
			{
				FCandidate& Candidate = Stair.Candidates[Quarter];
				if (!Candidate.bAllowed) { continue; }
				int32 SuffixCost = 0;
				if (Stairs.IsValidIndex(Index + 1))
				{
					const FStair& Upper = Stairs[Index + 1];
					SuffixCost = Unreachable;
					for (const FCandidate& Other : Upper.Candidates)
					{
						if (Compatible(Stair, Candidate, Upper, Other)) { SuffixCost = FMath::Min(SuffixCost, Other.Cost); }
					}
				}
				if (SuffixCost != Unreachable) { Candidate.Cost = SuffixCost + int32(Quarter != 0); }
			}
		}
		int32 Remaining = Unreachable;
		for (const FCandidate& Candidate : Stairs[0].Candidates) { Remaining = FMath::Min(Remaining, Candidate.Cost); }
		if (Remaining == Unreachable)
		{
			TArray<FString> Entries;
			for (const FStair& Stair : Stairs)
			{
				Entries.Add(FString::Printf(TEXT("%s %s"), *Stair.Cell.ToString(), *Stair.Asset));
			}
			Error = FString::Printf(TEXT("梯井列无满足净空和作者家具约束的正交朝向组合：%s。"),
				*FString::Join(Entries, TEXT("、")));
			return false;
		}
		// 反向回读时只选仍能达到最小总代价的首个 Quarter，平手即取自底向上的字典序。
		const FCandidate* Previous = nullptr;
		for (int32 Index = 0; Index < Stairs.Num(); ++Index)
		{
			const FStair& Stair = Stairs[Index];
			for (int32 Quarter = 0; Quarter < QuarterCount; ++Quarter)
			{
				const FCandidate& Candidate = Stair.Candidates[Quarter];
				if (Candidate.Cost != Remaining || (Previous && !Compatible(Stairs[Index - 1], *Previous, Stair, Candidate)))
				{
					continue;
				}
				Field.VerticalInterfaces.FindChecked(Stair.Cell).BoardYaw = Candidate.Yaw;
				Remaining -= int32(Quarter != 0);
				Previous = &Candidate;
				break;
			}
		}
		return true;
	}
}

bool CastlePCGVerticalClearance::OrientColumns(const FCastlePCGBoardQuery& Query, FCastlePCGSemanticField& Field,
	bool bRoomColumnsOnly, FString& Error)
{
	TMap<FIntVector, FInternalCell> Internal;
	if (!CollectInternal(Query, Internal, Error)) { return false; }
	// OrderedCells 已按 X、Y、Z 排序。保留首次出现的列顺序，避免散列表决定求解或报错次序。
	TMap<FIntPoint, TArray<FStair>> Columns;
	TArray<FIntPoint> ColumnOrder;
	TSet<FIntPoint> RoomColumns;
	for (const FIntVector& Cell : Query.OrderedCells())
	{
		const FCastlePCGVerticalSpec* Spec = Field.VerticalInterfaces.Find(Cell);
		if (!Spec || Spec->State != ECastlePCGVertical::Ladder) { continue; }
		const FIntPoint Key(Cell.X, Cell.Y);
		TArray<FStair>& Column = Columns.FindOrAdd(Key);
		if (Column.IsEmpty()) { ColumnOrder.Add(Key); }
		Column.AddDefaulted_GetRef().Cell = Cell;
		if (bRoomColumnsOnly && IsRoomStair(Query, Cell)) { RoomColumns.Add(Key); }
	}
	for (const FIntPoint& Key : ColumnOrder)
	{
		if (bRoomColumnsOnly && !RoomColumns.Contains(Key)) { continue; }
		TArray<FStair>& Column = Columns.FindChecked(Key);
		for (FStair& Stair : Column)
		{
			if (!PrepareCandidates(Query, Field, Internal, bRoomColumnsOnly && IsRoomStair(Query, Stair.Cell), Stair, Error))
			{
				return false;
			}
		}
		if (!SolveColumn(Column, Field, Error)) { return false; }
	}
	return true;
}

bool CastlePCGVerticalClearance::Validate(const FCastlePCGBoardQuery& Query, const FCastlePCGSemanticField& Field, FString& Error)
{
	TMap<FIntVector, FInternalCell> Internal;
	if (!CollectInternal(Query, Internal, Error)) { return false; }
	TMap<FIntVector, TPair<FBox, FString>> ExternalOpenings;
	for (const FIntVector& Cell : Query.OrderedCells())
	{
		const FCastlePCGVerticalSpec* Spec = Field.VerticalInterfaces.Find(Cell);
		if (!Spec || Spec->State != ECastlePCGVertical::Ladder) { continue; }
		FCastleV4Hatch Hatch;
		FString Asset;
		if (!ReadExternal(Query, Cell, *Spec, Hatch, Asset, Error)) { return false; }
		const FStairGeometry Geometry = ToCellGeometry(Hatch, Spec->BoardYaw);
		const FIntVector Upper = Cell + Query.Up;
		const auto Reject = [&](const FIntVector& LandingCell, const FString& OtherAsset)
		{
			Error = FString::Printf(TEXT("格 %s 的梯井 %s 与 %s 违反 35 cm 水平净空。"),
				*LandingCell.ToString(), *Asset, *OtherAsset);
			return false;
		};
		if (const auto* Below = ExternalOpenings.Find(Cell); Below && !ClearsOpening(Below->Key, Geometry.Landing))
		{
			return Reject(Cell, Below->Value);
		}
		if (const FInternalCell* Below = Internal.Find(Cell);
			Below && Below->Clearance && !ClearsOpening(*Below->Clearance, Geometry.Landing))
		{
			return Reject(Cell, Below->Layout->GetPathName());
		}
		if (const FInternalCell* Above = Internal.Find(Upper);
			Above && Above->Landing && !ClearsOpening(Geometry.Clearance, *Above->Landing))
		{
			return Reject(Upper, Above->Layout->GetPathName());
		}
		ExternalOpenings.Emplace(Upper, TPair<FBox, FString>(Geometry.Clearance, MoveTemp(Asset)));
	}
	return true;
}
