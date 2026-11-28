#pragma once

#include "Styling/SlateBrush.h"
#include "Widgets/SCompoundWidget.h"

class UCastleLoadingScreenDataAsset;

/** 两个绘制环境使用相同的实时时钟，各持有自己的 Slate 控件与画刷。 */
class SCastleLoadingScreenWidget final : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SCastleLoadingScreenWidget) : _Config(nullptr), _StartedAt(0.0), _Progress(0.0f) {}
		SLATE_ARGUMENT(const UCastleLoadingScreenDataAsset*, Config)
		SLATE_ARGUMENT(double, StartedAt)
		SLATE_ARGUMENT(float, Progress)
	SLATE_END_ARGS()

	void Construct(const FArguments& Args);
	void SetProgress(float InProgress) { Progress = InProgress; }
	static int32 FrameAt(double Elapsed, double FramesPerSecond);
	static int32 DotsAt(double Elapsed);

	// 加载遮罩同时接管鼠标与键盘命中，阻止点击穿透到旧世界。
	virtual bool SupportsKeyboardFocus() const override { return true; }
	virtual FReply OnMouseButtonDown(const FGeometry&, const FPointerEvent&) override { return FReply::Handled(); }
	virtual FReply OnMouseButtonUp(const FGeometry&, const FPointerEvent&) override { return FReply::Handled(); }
	virtual FReply OnMouseButtonDoubleClick(const FGeometry&, const FPointerEvent&) override { return FReply::Handled(); }
	virtual FReply OnMouseWheel(const FGeometry&, const FPointerEvent&) override { return FReply::Handled(); }
	virtual FReply OnKeyDown(const FGeometry&, const FKeyEvent&) override { return FReply::Handled(); }
	virtual FReply OnKeyUp(const FGeometry&, const FKeyEvent&) override { return FReply::Handled(); }
	virtual FReply OnAnalogValueChanged(const FGeometry&, const FAnalogInputEvent&) override { return FReply::Handled(); }
	virtual void Tick(const FGeometry& AllottedGeometry, double CurrentTime, float DeltaTime) override;

#if WITH_DEV_AUTOMATION_TESTS
	int32 GetPaintedFrame() const { return CurrentFrame; }
	int32 GetDisplayedDotCount() const { return DotCount; }
	int32 GetTickCount() const { return TickCount; }
#endif

private:
	TArray<FSlateBrush> FrameBrushes;
	FSlateBrush PaperBrush;
	double StartedAt = 0;
	float FramesPerSecond = 24;
	float Progress = 0;
	int32 CurrentFrame = 0;
	int32 DotCount = 1;
#if WITH_DEV_AUTOMATION_TESTS
	int32 TickCount = 0;
#endif
};
