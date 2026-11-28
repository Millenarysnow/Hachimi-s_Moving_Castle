// Copyright Epic Games, Inc. All Rights Reserved.

#include "CastleClippedProgressBarWidget.h"

#include "CastleHUDControls.h"
#include "Components/Image.h"
#include "Components/ProgressBar.h"
#include "Components/TextBlock.h"
#include "Moving_Castle.h"

bool UCastleClippedProgressBarWidget::ValidatePresentation(const bool bMonster) const
{
	// Box 保留固定宽度的切角，Mask 用原始绘制尺寸裁切。Scale 会压缩整张填充图。
	if (!IsValid(Fill) || Fill->GetBarFillType() != EProgressBarFillType::LeftToRight
		|| Fill->GetBarFillStyle() != EProgressBarFillStyle::Mask || Fill->GetBorderPadding() != FVector2D::ZeroVector
		|| !CastleHUDControls::HasHUDKitBrush(Panel, bMonster ? TEXT("Monster_Panel") : TEXT("Panel_Ink"), 16, 160, 80)
		|| !CastleHUDControls::HasHUDKitBrush(Track, bMonster ? TEXT("Monster_Track") : TEXT("Health_Track"), 6, 160, 20)
		|| !CastleHUDControls::HasHUDKitBrush(Fill->GetWidgetStyle().FillImage,
			bMonster ? TEXT("Monster_Fill") : TEXT("Health_Fill"), 6, 160, 15)
		|| !CastleHUDControls::HasHUDFont(Label) || Label->GetText().IsEmpty()
		|| !CastleHUDControls::HasHUDFont(Readout)
		|| (bMonster && (!CastleHUDControls::HasHUDKitBrush(IconPlate, TEXT("Monster_IconPlate"))
			|| !CastleHUDControls::HasHUDKitBrush(Skull, TEXT("Monster_Skull")))))
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("进度条 %s 的面板、轨道、裁切填充、文字或徽托配置无效。"), *GetClass()->GetPathName());
		return false;
	}
	return true;
}

bool UCastleClippedProgressBarWidget::SetProgress(const float Fraction, const int64 Current, const int64 Total)
{
	if (!IsValid(Fill) || !IsValid(Readout) || !FMath::IsFinite(Fraction) || Fraction < 0.f || Fraction > 1.f
		|| Current < 0 || Total < Current)
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("进度条 %s 无法显示 %lld / %lld（比例 %g，检查绑定及数值）。"),
			*GetClass()->GetPathName(), Current, Total, Fraction);
		return false;
	}
	// Slate 只在值改变时重绘，避免战斗 Tick 每帧重新创建 FText。
	if (Fill->GetPercent() != Fraction)
	{
		Fill->SetPercent(Fraction);
	}
	const FString Value = FString::Printf(TEXT("%lld / %lld"), Current, Total);
	if (Readout->GetText().ToString() != Value)
	{
		Readout->SetText(FText::FromString(Value));
	}
	return true;
}

float UCastleClippedProgressBarWidget::GetDisplayedFraction() const
{
	return Fill->GetPercent();
}

FText UCastleClippedProgressBarWidget::GetDisplayedReadout() const
{
	return Readout->GetText();
}
