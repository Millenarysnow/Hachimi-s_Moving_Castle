// Copyright Epic Games, Inc. All Rights Reserved.

#include "CastleHUDControls.h"
#include "Audio/CastleAudioSubsystem.h"

#include "Components/Button.h"
#include "Components/Image.h"
#include "Components/TextBlock.h"
#include "Components/WidgetSwitcher.h"
#include "Engine/Texture2D.h"
#include "Moving_Castle.h"

namespace CastleHUDControls
{
	bool HasValidTextureBrush(const UImage* Image)
	{
		if (!IsValid(Image))
		{
			return false;
		}
		// 同时校验贴图资源、绘制方式和非零图像尺寸，避免出现隐形占位控件。
		const FSlateBrush& Brush = Image->GetBrush();
		const auto Size = Brush.GetImageSize();
		return IsValid(Brush.GetResourceObject())
			&& Brush.GetDrawType() != ESlateBrushDrawType::NoDrawType
			&& Size.X > 0.0f && Size.Y > 0.0f;
	}

	bool HasHUDKitBrush(const FSlateBrush& Brush, const TCHAR* Name, const int32 Slice, const int32 Width, const int32 Height)
	{
		const UTexture2D* Texture = Cast<UTexture2D>(Brush.GetResourceObject());
		const FVector2D Size = Brush.GetImageSize();
		if (!IsValid(Texture) || Texture->GetPathName() != FString::Printf(TEXT("/Game/MovingCastle/UI/HUDKit/%s.%s"), Name, Name)
			|| Texture->LODGroup != TEXTUREGROUP_UI || Texture->CompressionSettings != TC_EditorIcon
			|| !Texture->SRGB || !Texture->NeverStream || !(Size.X > 0 && Size.Y > 0)
#if WITH_EDITORONLY_DATA
			|| Texture->MipGenSettings != TMGS_NoMipmaps
#endif
		)
		{
			return false;
		}
		if (Slice == 0)
		{
			return Brush.DrawAs == ESlateBrushDrawType::Image;
		}
		// 源图和留边同时乘二，套用到 Slate 时仍以逻辑像素和归一化留边描述。
		const float Horizontal = static_cast<float>(Slice) / Width;
		const float Vertical = static_cast<float>(Slice) / Height;
		return Brush.DrawAs == ESlateBrushDrawType::Box
			&& FMath::IsNearlyEqual(Brush.Margin.Left, Horizontal) && FMath::IsNearlyEqual(Brush.Margin.Right, Horizontal)
			&& FMath::IsNearlyEqual(Brush.Margin.Top, Vertical) && FMath::IsNearlyEqual(Brush.Margin.Bottom, Vertical);
	}

	bool HasHUDKitBrush(const UImage* Image, const TCHAR* Name, const int32 Slice, const int32 Width, const int32 Height)
	{
		return IsValid(Image) && HasHUDKitBrush(Image->GetBrush(), Name, Slice, Width, Height);
	}

	bool HasHUDFont(const UTextBlock* Text)
	{
		return IsValid(Text) && Text->GetFont().Size > 0
			&& GetPathNameSafe(Text->GetFont().FontObject) == TEXT("/Game/MovingCastle/Fonts/MicrosoftYaHei_Font.MicrosoftYaHei_Font");
	}
}

namespace
{
	/** 根据展示模式返回 IconStates 必须具备的精确子项数量。 */
	int32 GetRequiredIconStateCount(const ECastleHUDButtonPresentationMode Mode)
	{
		switch (Mode)
		{
		case ECastleHUDButtonPresentationMode::Standard:
		case ECastleHUDButtonPresentationMode::WithDisabledState:
			return 1;
		case ECastleHUDButtonPresentationMode::TwoStateToggle:
			return 2;
		default:
			return 0;
		}
	}
}

bool UCastleIconBarSlotWidget::ValidatePresentation() const
{
	if (!IsValid(IconStates) || IconStates->GetNumWidgets() != 2)
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("图标进度槽 WBP %s 缺少 IconStates 或子项数不为 2（实际 %d）。"),
			*GetClass()->GetPathName(), IsValid(IconStates) ? IconStates->GetNumWidgets() : 0);
		return false;
	}
	for (int32 Index = 0; Index < 2; ++Index)
	{
		const UImage* StateImage = Cast<UImage>(IconStates->GetWidgetAtIndex(Index));
		if (!CastleHUDControls::HasValidTextureBrush(StateImage))
		{
			UE_LOG(LogMoving_Castle, Error, TEXT("图标进度槽 WBP %s 的 IconStates[%d] 不是有效贴图或尺寸为零。"),
				*GetClass()->GetPathName(), Index);
			return false;
		}
	}
	return true;
}

bool UCastleIconBarSlotWidget::SetFilled(const bool bInFilled)
{
	if (!IsValid(IconStates) || IconStates->GetNumWidgets() != 2)
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("图标进度槽 WBP %s 切换状态失败：IconStates 无效。"), *GetClass()->GetPathName());
		return false;
	}
	bFilled = bInFilled;
	IconStates->SetActiveWidgetIndex(bFilled ? 1 : 0);
	return true;
}

TStaticArray<UCastleIconBarSlotWidget*, UCastleIconBarWidget::FixedIconCount> UCastleIconBarWidget::GetSlots() const
{
	return {
		Slot01, Slot02, Slot03, Slot04, Slot05,
		Slot06, Slot07, Slot08, Slot09, Slot10,
		Slot11, Slot12, Slot13, Slot14, Slot15,
		Slot16, Slot17, Slot18, Slot19, Slot20
	};
}

bool UCastleIconBarWidget::ValidatePresentation() const
{
	const auto Slots = GetSlots();
	for (int32 Index = 0; Index < Slots.Num(); ++Index)
	{
		if (!IsValid(Slots[Index]) || !Slots[Index]->ValidatePresentation())
		{
			UE_LOG(LogMoving_Castle, Error, TEXT("图标进度条 WBP %s 的 Slot%02d 缺失或贴图无效。"),
				*GetClass()->GetPathName(), Index + 1);
			return false;
		}
	}
	return true;
}

bool UCastleIconBarWidget::SetFilledCount(const int32 NewFilledCount)
{
	if (NewFilledCount < 0 || NewFilledCount > FixedIconCount)
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("图标进度条 WBP %s 收到非法点亮数 %d（合法范围 0～%d）。"),
			*GetClass()->GetPathName(), NewFilledCount, FixedIconCount);
		return false;
	}
	const auto Slots = GetSlots();
	for (int32 Index = 0; Index < Slots.Num(); ++Index)
	{
		if (!IsValid(Slots[Index]) || !Slots[Index]->SetFilled(Index < NewFilledCount))
		{
			UE_LOG(LogMoving_Castle, Error, TEXT("图标进度条 WBP %s 更新 Slot%02d 失败。"),
				*GetClass()->GetPathName(), Index + 1);
			return false;
		}
	}
	FilledCount = NewFilledCount;
	return true;
}

void UCastleHUDIconButtonWidget::NativeOnInitialized()
{
	Super::NativeOnInitialized();
	// 图标按钮不抢占视口键盘焦点，保证 WASD、数字键、P/B/T/F/R 等快捷键始终生效。
	SetIsFocusable(false);
	if (!IsValid(ActionButton))
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("HUD 图标按钮 WBP %s 缺少必需控件 ActionButton。"), *GetClass()->GetPathName());
		return;
	}
	ActionButton->OnClicked.AddUniqueDynamic(this, &UCastleHUDIconButtonWidget::HandleClicked);
	ActionButton->OnPressed.AddUniqueDynamic(this, &UCastleHUDIconButtonWidget::HandlePressed);
	ActionButton->OnReleased.AddUniqueDynamic(this, &UCastleHUDIconButtonWidget::HandleReleased);
	ActionButton->OnHovered.AddUniqueDynamic(this, &UCastleHUDIconButtonWidget::HandleHovered);
	ActionButton->OnUnhovered.AddUniqueDynamic(this, &UCastleHUDIconButtonWidget::HandleUnhovered);
	RefreshIconState();
}

bool UCastleHUDIconButtonWidget::ValidatePresentation(const ECastleHUDButtonPresentationMode ExpectedMode) const
{
	const int32 RequiredCount = GetRequiredIconStateCount(ExpectedMode);
	if (!IsValid(ActionButton) || !IsValid(IconStates) || RequiredCount <= 0 || IconStates->GetNumWidgets() != RequiredCount)
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("HUD 图标按钮 WBP %s 校验失败：ActionButton=%s，IconStates 子项数=%d（期望 %d）。"),
			*GetClass()->GetPathName(), IsValid(ActionButton) ? TEXT("有效") : TEXT("空"),
			IsValid(IconStates) ? IconStates->GetNumWidgets() : 0, RequiredCount);
		return false;
	}
	for (int32 Index = 0; Index < RequiredCount; ++Index)
	{
		const UWidget* Content = IconStates->GetWidgetAtIndex(Index);
		const UImage* StateImage = Cast<UImage>(Content);
		const UTextBlock* StateText = Cast<UTextBlock>(Content);
		if (!CastleHUDControls::HasValidTextureBrush(StateImage)
			&& !(ExpectedMode == ECastleHUDButtonPresentationMode::TwoStateToggle
				&& CastleHUDControls::HasHUDFont(StateText) && !StateText->GetText().IsEmpty()))
		{
			UE_LOG(LogMoving_Castle, Error, TEXT("HUD 图标按钮 WBP %s 的 IconStates[%d] 贴图资源或尺寸无效。"),
				*GetClass()->GetPathName(), Index);
			return false;
		}
	}
	// 主按钮前三态使用金色底板，激活与禁用沿用同套组件的对应切图。
	const TCHAR* Standard[] = {TEXT("Button_Normal"), TEXT("Button_Hover"), TEXT("Button_Pressed"),
		TEXT("Button_Active"), TEXT("Button_Disabled")};
	const TCHAR* Primary[] = {TEXT("Button_Primary"), TEXT("Button_PrimaryHover"), TEXT("Button_PrimaryPressed"),
		TEXT("Button_Active"), TEXT("Button_Disabled")};
	if (!IsValid(BackgroundStates) || BackgroundStates->GetNumWidgets() != UE_ARRAY_COUNT(Standard))
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("HUD 按钮 WBP %s 缺少五态底板。"), *GetClass()->GetPathName());
		return false;
	}
	const bool bPrimary = CastleHUDControls::HasHUDKitBrush(
		Cast<UImage>(BackgroundStates->GetWidgetAtIndex(0)), Primary[0], 12, 88, 54);
	for (int32 Index = 0; Index < UE_ARRAY_COUNT(Standard); ++Index)
	{
		const TCHAR* StateName = bPrimary ? Primary[Index] : Standard[Index];
		if (!CastleHUDControls::HasHUDKitBrush(Cast<UImage>(BackgroundStates->GetWidgetAtIndex(Index)), StateName, 12, 88, 54))
		{
			UE_LOG(LogMoving_Castle, Error, TEXT("HUD 按钮 WBP %s 缺少有效底板 %s。"), *GetClass()->GetPathName(), StateName);
			return false;
		}
	}
	return true;
}

bool UCastleHUDIconButtonWidget::ConfigurePresentationMode(const ECastleHUDButtonPresentationMode InMode)
{
	if (!ValidatePresentation(InMode))
	{
		return false;
	}
	PresentationMode = InMode;
	RefreshIconState();
	return true;
}

void UCastleHUDIconButtonWidget::SetActionTooltip(const FText& Tooltip)
{
	ActionButton->SetToolTipText(Tooltip);
}

void UCastleHUDIconButtonWidget::SetActionEnabled(const bool bInEnabled)
{
	bActionEnabled = bInEnabled;
	if (!bActionEnabled)
	{
		bPressed = false;
		bHovered = false;
	}
	if (IsValid(ActionButton))
	{
		ActionButton->SetIsEnabled(bActionEnabled);
	}
	RefreshIconState();
}

void UCastleHUDIconButtonWidget::SetAlternateState(const bool bInAlternate)
{
	if (PresentationMode != ECastleHUDButtonPresentationMode::TwoStateToggle)
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("HUD 图标按钮 WBP %s 不是双态模式，拒绝设置第二态。"), *GetClass()->GetPathName());
		return;
	}
	bAlternateState = bInAlternate;
	RefreshIconState();
}

void UCastleHUDIconButtonWidget::SetActiveHighlight(const bool bInActive)
{
	bActiveHighlight = bInActive;
	RefreshIconState();
}

int32 UCastleHUDIconButtonWidget::GetActiveIconIndex() const
{
	return IsValid(IconStates) ? IconStates->GetActiveWidgetIndex() : INDEX_NONE;
}

int32 UCastleHUDIconButtonWidget::GetActiveBackgroundIndex() const
{
	return IsValid(BackgroundStates) ? BackgroundStates->GetActiveWidgetIndex() : INDEX_NONE;
}

void UCastleHUDIconButtonWidget::HandleClicked()
{
	if (!bActionEnabled)
	{
		return;
	}
	// 共用图标按钮在动作派发前反馈，覆盖商店、出兵、图鉴和战斗控制等 HUD 入口。
	UCastleAudioSubsystem::PlaySFX(GetWorld(), ECastleSFXEvent::Button);
	OnButtonClicked.Broadcast();
}

void UCastleHUDIconButtonWidget::HandlePressed()
{
	if (!bActionEnabled)
	{
		return;
	}
	bPressed = true;
	RefreshIconState();
}

void UCastleHUDIconButtonWidget::HandleReleased()
{
	bPressed = false;
	RefreshIconState();
}

void UCastleHUDIconButtonWidget::HandleHovered()
{
	bHovered = true;
	RefreshIconState();
}

void UCastleHUDIconButtonWidget::HandleUnhovered()
{
	bHovered = false;
	RefreshIconState();
}

void UCastleHUDIconButtonWidget::RefreshIconState()
{
	if (!IsValid(IconStates) || !IsValid(BackgroundStates))
	{
		return;
	}
	// 禁用优先于按压，按压优先于悬停；指针离开后还原激活底板。
	const int32 Background = !bActionEnabled ? 4 : bPressed ? 2 : bHovered ? 1 : (bAlternateState || bActiveHighlight) ? 3 : 0;
	BackgroundStates->SetActiveWidgetIndex(Background);
	const int32 IconIndex = PresentationMode == ECastleHUDButtonPresentationMode::TwoStateToggle && bAlternateState ? 1 : 0;
	IconStates->SetActiveWidgetIndex(IconIndex);
}
