#pragma once

#include "CastlePCGSemanticField.h"

namespace CastlePCGVerticalClearance
{
	/** 拓扑阶段求整盘。结构阶段只重求含普通房互通梯的完整列，并对这些房间梯检查家具。 */
	bool OrientColumns(const FCastlePCGBoardQuery& Query, FCastlePCGSemanticField& Field, bool bRoomColumnsOnly, FString& Error);

	/** 用实际写入的朝向校验所有内外梯的落脚净空，不重新选择梯向。 */
	bool Validate(const FCastlePCGBoardQuery& Query, const FCastlePCGSemanticField& Field, FString& Error);
}
