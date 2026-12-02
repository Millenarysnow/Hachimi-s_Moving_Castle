#include "CastleMiniPlacementBoard.h"
#include "CastleAffixTypes.h"

#include "CastleBackpackComponent.h"

namespace
{
	// 六个正交面的整数方向向量，供放置合法性检查遍历相邻房间。
	const FIntVector FaceDirections[] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};

	/** 有符号坐标边界处仍可检查存在的面，不执行溢出的加法。 */
	bool TryAdjacentCell(const FIntVector& Cell, const FIntVector& Face, FIntVector& OutCell)
	{
		for (int32 Axis = 0; Axis < 3; ++Axis)
		{
			const int64 Value = static_cast<int64>(Cell[Axis]) + Face[Axis];
			if (Value < MIN_int32 || Value > MAX_int32) { return false; }
			OutCell[Axis] = static_cast<int32>(Value);
		}
		return OutCell.Z >= 0;
	}

	bool MatchesCard(const FCastleBuildingDescriptor& A, const FCastleBuildingDescriptor& B)
	{
		// 微缩房之间与棋盘使用相同的颜色和功能规则。
		return CastlePlacementRules::MatchesBuildingAdjacency(A.Color, A.GetBuildingType(), B.Color, B.GetBuildingType());
	}
}

bool FCastleMiniPlacementBoard::InitializeGround(TConstArrayView<FCastleGroundCell> Cells, FIntPoint GridSize, FText& OutReason)
{
	if (!GroundCells.IsEmpty() || GridSize.X <= 0 || GridSize.Y <= 0 || Cells.Num() != int64(GridSize.X) * GridSize.Y)
	{
		OutReason = INVTEXT("微缩地面格数量错误或已经初始化。");
		return false;
	}
	TMap<FIntVector, FCastleGroundCell> Generated;
	for (const FCastleGroundCell& Cell : Cells)
	{
		const FIntVector& Position = Cell.Coordinate;
		if (Position.Z != 0 || Position.X < 0 || Position.X >= GridSize.X || Position.Y < 0 || Position.Y >= GridSize.Y
			|| !CastleTileColors::IsPlayable(Cell.Color)
			|| Generated.Contains(Position))
		{
			OutReason = FText::Format(INVTEXT("微缩地面格 {0} 重复、越界或颜色无效。"), FText::FromString(Position.ToString()));
			return false;
		}
		Generated.Add(Position, Cell);
	}
	GroundCells = MoveTemp(Generated);
	return true;
}

bool FCastleMiniPlacementBoard::CanPlace(const FCastleBuildingDescriptor& Card, const FIntVector& Cell, FText& OutReason,
	const FCastleGridCursorTarget* Target) const
{
	OutReason = FText::GetEmpty();
	if (Cell.Z < 0 || Occupied.Contains(Cell))
	{
		OutReason = INVTEXT("该微缩格在底板下方或已被占用。");
		return false;
	}
	if (Target)
	{
		// 真实射线的来源与落点一起校验。指向底板时无法借用邻房，指向房间时也只读该房。
		if (!Target->bValid || Target->AdjacentCell != Cell)
		{
			OutReason = INVTEXT("微缩盘的光标目标已失效。");
			return false;
		}
		if (Target->Surface == ECastleGridCursorSurface::Ground && Target->Cell == Cell && Target->Face == ECastleGridFace::Up)
		{
			const FCastleGroundCell* Ground = GroundCells.Find(Cell);
			if (Ground && CastlePlacementRules::MatchesColorOnlySurface(Ground->Color, Card.Color)) { return true; }
			OutReason = INVTEXT("房间须与指向的微缩底板格同色。");
			return false;
		}
		// 枚举顺序与格面定义一致，显式校验方向及源房占用。
		const FIntVector Offsets[] = {{0, 0, 1}, {0, 0, -1}, {1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}};
		const int32 Face = static_cast<int32>(Target->Face);
		FIntVector Neighbor;
		if (Target->Surface == ECastleGridCursorSurface::Building && Face < UE_ARRAY_COUNT(Offsets)
			&& TryAdjacentCell(Target->Cell, Offsets[Face], Neighbor) && Neighbor == Cell)
		{
			const int32* Source = Occupied.Find(Target->Cell);
			if (Source && MatchesCard(Card, Placements[*Source].Card)) { return true; }
			OutReason = INVTEXT("房间须与指向的已放房间同色或同功能。");
			return false;
		}
		OutReason = INVTEXT("微缩盘没有对应的可用格面。");
		return false;
	}
	// 地面格只支持自身正上方的首层房间；高层和悬挑只查询房间的六面邻居。
	if (const FCastleGroundCell* Ground = GroundCells.Find(Cell))
	{
		if (CastlePlacementRules::MatchesColorOnlySurface(Ground->Color, Card.Color)) { return true; }
	}
	for (const FIntVector& Face : FaceDirections)
	{
		FIntVector Neighbor;
		if (!TryAdjacentCell(Cell, Face, Neighbor)) { continue; }
		const int32* Index = Occupied.Find(Neighbor);
		if (Index && MatchesCard(Card, Placements[*Index].Card)) { return true; }
	}
	OutReason = INVTEXT("房间须与下方地面格同色，或与面相邻的已放房间同色或同功能。");
	return false;
}

bool FCastleMiniPlacementBoard::TryPlace(UCastleBackpackComponent& Backpack, const int32 BackpackIndex,
	const FIntVector& Cell, FText& OutReason, const FCastleGridCursorTarget* Target)
{
	if (bMutating)
	{
		OutReason = INVTEXT("微缩区正在处理房间卡。");
		return false;
	}
	TGuardValue<bool> Mutation(bMutating, true);
	FCastleBuildingDescriptor Card;
	if (!Backpack.TryGetItemAt(BackpackIndex, Card))
	{
		OutReason = INVTEXT("选中的背包槽位没有房间卡。");
		return false;
	}
	if (!CanPlace(Card, Cell, OutReason, Target)) { return false; }
	if (!Backpack.TryConsumeItemAt(BackpackIndex, Card, OutReason)) { return false; }
	Occupied.Add(Cell, Placements.Add(FCastleMiniPlacement{Cell, Card}));
	return true;
}

bool FCastleMiniPlacementBoard::TryReturnLast(UCastleBackpackComponent& Backpack, FText& OutReason)
{
	if (bMutating || Placements.IsEmpty())
	{
		OutReason = INVTEXT("微缩区没有可撤回的房间卡，或正在处理房间卡。");
		return false;
	}
	TGuardValue<bool> Mutation(bMutating, true);
	const FCastleMiniPlacement& Last = Placements.Last();
	if (!Backpack.TryAddItemsAllowOverflow(MakeArrayView(&Last.Card, 1), OutReason)) { return false; }
	Occupied.Remove(Last.Cell);
	Placements.Pop(EAllowShrinking::No);
	return true;
}

bool FCastleMiniPlacementBoard::CanSettle(const int32 Copies, FText& OutReason) const
{
	if (Copies < 0 || static_cast<int64>(Placements.Num()) * Copies > MAX_int32)
	{
		OutReason = INVTEXT("轮盘返还张数超出有效整数范围。");
		return false;
	}
	OutReason = FText::GetEmpty();
	return true;
}

bool FCastleMiniPlacementBoard::TrySettle(UCastleBackpackComponent& Backpack, const int32 Copies, FText& OutReason)
{
	if (bMutating)
	{
		OutReason = INVTEXT("微缩区正在处理房间卡。");
		return false;
	}
	if (!CanSettle(Copies, OutReason)) { return false; }
	TGuardValue<bool> Mutation(bMutating, true);
	const int32 Total = Placements.Num() * Copies;
	if (Total > 0)
	{
		TArray<FCastleBuildingDescriptor> Awards;
		Awards.Reserve(Total);
		// 第一轮返还原样卡，其余各轮保持相同顺序加入临时栏队尾。
		for (int32 Copy = 0; Copy < Copies; ++Copy)
		{
			for (const FCastleMiniPlacement& Placement : Placements) { Awards.Add(Placement.Card); }
		}
		if (!Backpack.TryAddItemsAllowOverflow(Awards, OutReason)) { return false; }
	}
	Placements.Reset();
	Occupied.Reset();
	return true;
}
