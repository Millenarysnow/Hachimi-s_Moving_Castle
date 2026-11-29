#include "SCastleLoadingScreenWidget.h"

#include "CastleLoadingScreenDataAsset.h"
#include "Engine/Font.h"
#include "Engine/Texture2D.h"
#include "Styling/CoreStyle.h"
#include "Widgets/Images/SImage.h"
#include "Widgets/Notifications/SProgressBar.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SScaleBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/SOverlay.h"
#include "Widgets/Text/STextBlock.h"

int32 SCastleLoadingScreenWidget::FrameAt(double Elapsed, double Rate)
{
	return FMath::FloorToInt(FMath::Fmod(Elapsed * Rate, double(UCastleLoadingScreenDataAsset::FrameCount)));
}

int32 SCastleLoadingScreenWidget::DotsAt(double Elapsed)
{
	return 1 + FMath::FloorToInt(FMath::Fmod(Elapsed, 1.2) / 0.4);
}

void SCastleLoadingScreenWidget::Construct(const FArguments& Args)
{
	const UCastleLoadingScreenDataAsset& Config = *Args._Config;
	StartedAt = Args._StartedAt;
	FramesPerSecond = Config.FramesPerSecond;
	Progress = Args._Progress;
	// 构造瞬间即按共享时钟对齐帧号与省略号数，防止切入 MoviePlayer 的首帧回闪到第 0 帧。
	const double InitialElapsed = FMath::Max(0.0, FPlatformTime::Seconds() - StartedAt);
	CurrentFrame = FrameAt(InitialElapsed, FramesPerSecond);
	DotCount = DotsAt(InitialElapsed);
	// 只在游戏线程构建画刷、读取 UObject。随后两条渲染路径只操作各自的 Slate 状态。
	PaperBrush.SetResourceObject(Config.Paper);
	FrameBrushes.SetNum(Config.Frames.Num());
	for (int32 Index = 0; Index < Config.Frames.Num(); ++Index)
	{
		FrameBrushes[Index].SetResourceObject(Config.Frames[Index]);
	}
	const double AnimationHeight = 340.0;
	const double AnimationWidth = AnimationHeight * Config.Frames[0]->GetSizeX() / Config.Frames[0]->GetSizeY();
	const FSlateFontInfo Font(Config.Font.Get(), 26);
	const FSlateBrush* White = FCoreStyle::Get().GetBrush("WhiteBrush");
	const FLinearColor Ink(0.195f, 0.115f, 0.076f);
	const FLinearColor PaperTint(0.935f, 0.866f, 0.749f);
	const FLinearColor Gold(0.48f, 0.32f, 0.18f, 0.58f);

	// 固定点列宽度和左对齐方式，始终以最长文本组计算居中位置。
	ChildSlot
	[
		SNew(SOverlay)
		+ SOverlay::Slot()[ SNew(SImage).Image(White).ColorAndOpacity(PaperTint) ]
		+ SOverlay::Slot()[ SNew(SImage).Image(&PaperBrush).ColorAndOpacity(FLinearColor(1.0f, 0.94f, 0.83f, 0.26f)) ]
		+ SOverlay::Slot().Padding(21)
		[
			SNew(SBorder).BorderImage(White).BorderBackgroundColor(Gold).Padding(1)
			[ SNew(SBorder).BorderImage(White).BorderBackgroundColor(FLinearColor(0.97f, 0.916f, 0.816f)).Padding(0) ]
		]
		+ SOverlay::Slot().Padding(22)
		[ SNew(SImage).Image(&PaperBrush).ColorAndOpacity(FLinearColor(1.0f, 0.93f, 0.80f, 0.23f)) ]
		+ SOverlay::Slot().HAlign(HAlign_Center).VAlign(VAlign_Center).Padding(48)
		[
			SNew(SScaleBox).Stretch(EStretch::ScaleToFit).StretchDirection(EStretchDirection::DownOnly)
			[
				SNew(SVerticalBox)
				+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center)
				[
					SNew(SBox).WidthOverride(AnimationWidth).HeightOverride(AnimationHeight)
					[ SNew(SImage).Image_Lambda([this] { return &FrameBrushes[CurrentFrame]; }) ]
				]
				+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center).Padding(0, 10, 0, 0)
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot().AutoWidth()
					[ SNew(STextBlock).Text(INVTEXT("正在加载")).Font(Font).ColorAndOpacity(Ink) ]
					+ SHorizontalBox::Slot().AutoWidth()
					[
						SNew(SBox).WidthOverride(34)
						[
							SNew(STextBlock).Text_Lambda([this]
							{
								const FText Dots[] = { INVTEXT("."), INVTEXT(".."), INVTEXT("...") };
								return Dots[DotCount - 1];
							}).Font(Font).ColorAndOpacity(Ink)
						]
					]
				]
				+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center).Padding(0, 23, 0, 0)
				[
					SNew(SBox).WidthOverride(230).HeightOverride(3)
					[
						SNew(SProgressBar).Percent_Lambda([this] { return TOptional<float>(Progress); })
						.FillColorAndOpacity(FLinearColor(0.53f, 0.23f, 0.15f))
					]
				]
			]
		]
	];
	// 可见期间每帧更新，避免全局失效缓存停在同一张图。
	ForceVolatile(true);
}

void SCastleLoadingScreenWidget::Tick(const FGeometry& AllottedGeometry, double CurrentTime, float DeltaTime)
{
	SCompoundWidget::Tick(AllottedGeometry, CurrentTime, DeltaTime);
	const double Elapsed = FPlatformTime::Seconds() - StartedAt;
	CurrentFrame = FrameAt(Elapsed, FramesPerSecond);
	DotCount = DotsAt(Elapsed);
#if WITH_DEV_AUTOMATION_TESTS
	++TickCount;
#endif
}
