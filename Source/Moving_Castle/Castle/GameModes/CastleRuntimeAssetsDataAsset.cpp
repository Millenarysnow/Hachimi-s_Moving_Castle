// Copyright Epic Games, Inc. All Rights Reserved.

#include "Castle/GameModes/CastleRuntimeAssetsDataAsset.h"

#include "Castle/Dialogue/CastleDialogueWidget.h"
#include "Castle/Director/CastleDirectorConfigDataAsset.h"
#include "Castle/Guide/CastleGuideDataAsset.h"
#include "Castle/Guide/CastleGuideWidgets.h"
#include "Engine/StaticMesh.h"
#include "Materials/MaterialInterface.h"
#include "Moving_Castle.h"

bool UCastleRuntimeAssetsDataAsset::Validate(FText& OutReason) const
{
	OutReason = FText::GetEmpty();
	const FString AssetPath = GetPathName();
	const auto Reject = [&OutReason, &AssetPath](const TCHAR* FieldName)
	{
		OutReason = FText::FromString(FString::Printf(
			TEXT("全局运行时资产配置 %s 缺少有效的字段 %s。"), *AssetPath, FieldName));
		UE_LOG(LogMoving_Castle, Error, TEXT("%s"), *OutReason.ToString());
		return false;
	};
	const auto IsConcreteClass = [](const UClass* Class)
	{
		return IsValid(Class) && !Class->HasAnyClassFlags(CLASS_Abstract);
	};

	if (!IsValid(DirectorConfig)) { return Reject(TEXT("DirectorConfig")); }
	if (!IsConcreteClass(DialogueWidgetClass.Get())) { return Reject(TEXT("DialogueWidgetClass")); }
	if (!IsValid(GuideData)) { return Reject(TEXT("GuideData")); }
	if (!IsConcreteClass(GuidePopupWidgetClass.Get())) { return Reject(TEXT("GuidePopupWidgetClass")); }
	if (!IsConcreteClass(GuideBookWidgetClass.Get())) { return Reject(TEXT("GuideBookWidgetClass")); }
	if (!IsValid(HoverOutlineMaterial)) { return Reject(TEXT("HoverOutlineMaterial")); }
	if (!IsValid(PatrolLineMesh)) { return Reject(TEXT("PatrolLineMesh")); }
	if (!IsValid(PatrolLineMaterial)) { return Reject(TEXT("PatrolLineMaterial")); }
	if (MainMenuMap.IsNull() || MainMenuMap.ToSoftObjectPath().GetLongPackageName().IsEmpty())
	{
		return Reject(TEXT("MainMenuMap"));
	}
	return true;
}
