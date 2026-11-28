#include "CastleMenuController.h"
#include "Audio/CastleAudioSubsystem.h"

#include "CastleMenuModel.h"
#include "CastleMenuStage.h"
#include "Castle/Input/CastleControlMode.h"
#include "Castle/Loading/CastleLoadingScreenSubsystem.h"
#include "Engine/GameInstance.h"
#include "Engine/Engine.h"
#include "Engine/Font.h"
#include "Engine/GameViewportClient.h"
#include "Engine/Texture2D.h"
#include "EngineUtils.h"
#include "Framework/Application/SlateApplication.h"
#include "Kismet/KismetSystemLibrary.h"
#include "Materials/MaterialInterface.h"
#include "Moving_Castle.h"
#include "Styling/CoreStyle.h"
#include "Widgets/Images/SImage.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/SOverlay.h"
#include "Widgets/Layout/SConstraintCanvas.h"
#include "Widgets/Layout/SScaleBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Text/STextBlock.h"
#if WITH_EDITOR
#include "Editor.h"
#endif

namespace
{
	// 顺序与舞台上的硬引用数组一一对应。尺寸和位置使用 layout.json 的设计像素。
	enum EMenuSprite { TitleTop, TitleBottom, AccentRed, AccentBlue, AccentGold, AccentGreen,
		TutorialLabel, TutorialMarker, StartLabel, StartMarker, ExitLabel, ExitMarker, FocusFill, FocusArrow };
	const FVector2D MenuCanvasSize(1594, 1034);
	const FVector2D SpriteSizes[] = {{463, 120}, {533, 138}, {14, 81}, {27, 14}, {30, 29}, {67, 13},
		{175, 42}, {12, 40}, {175, 42}, {12, 40}, {175, 42}, {12, 40}, {339, 66}, {25, 20}};
	const FVector2D TitlePositions[] = {{179, 224}, {181, 349}, {147, 231}, {145, 359}, {612, 207}, {651, 497}};
	constexpr const TCHAR* SpriteNames[] = {TEXT("TitleTop"), TEXT("TitleBottom"), TEXT("AccentRed"), TEXT("AccentBlue"),
		TEXT("AccentGold"), TEXT("AccentGreen"), TEXT("TutorialLabel"), TEXT("TutorialMarker"), TEXT("StartLabel"),
		TEXT("StartMarker"), TEXT("ExitLabel"), TEXT("ExitMarker"), TEXT("FocusFill"), TEXT("FocusArrow")};
	const FName MainMap(TEXT("/Game/MovingCastle/Maps/MainMap"));
	const FName TutorialMap(TEXT("/Game/MovingCastle/Maps/TutorialMap"));
	const FVector2D ModeDialogSize(1090, 596);
	const FLinearColor ModeInk = FLinearColor::FromSRGBColor(FColor(55, 42, 34));
	const FLinearColor ModeMutedInk = FLinearColor::FromSRGBColor(FColor(103, 81, 64));
	const FLinearColor ModeFrameInk = FLinearColor::FromSRGBColor(FColor(0x90, 0x7b, 0x60));
	const FLinearColor ClassicAccent = FLinearColor::FromSRGBColor(FColor(0xbc, 0x66, 0x57));
	const FLinearColor DesignAccent = FLinearColor::FromSRGBColor(FColor(0x6c, 0x8b, 0xa4));
	const FSlateBrush* WhiteBrush() { return FCoreStyle::Get().GetBrush("WhiteBrush"); }

	FMargin DesignRect(FVector2D Position, FVector2D Size)
	{
		// 固定锚点的 Slate 槽位用左上坐标和宽高表示；调用点显式采用左上对齐。
		return FMargin(Position.X, Position.Y, Size.X, Size.Y);
	}

	FString ValidateMenuAssets(const ACastleMenuStage& Stage)
	{
		if (!IsValid(Stage.MenuFont) || !IsValid(Stage.PaperMaterial))
		{
			return FString::Printf(TEXT("舞台 %s 的字体 %s 或纸纹 %s 无效。"), *Stage.GetPathName(),
				*GetPathNameSafe(Stage.MenuFont), *GetPathNameSafe(Stage.PaperMaterial));
		}
		if (Stage.MenuTextures.Num() != UE_ARRAY_COUNT(SpriteSizes))
		{
			return FString::Printf(TEXT("舞台 %s 需要 14 张 Hachimis 贴图，已绑定 %d 张。"), *Stage.GetPathName(), Stage.MenuTextures.Num());
		}
		for (int32 Index = 0; Index < Stage.MenuTextures.Num(); ++Index)
		{
			const UTexture2D* Texture = Stage.MenuTextures[Index];
			if (!IsValid(Texture) || Texture->GetSizeX() != SpriteSizes[Index].X * 2 || Texture->GetSizeY() != SpriteSizes[Index].Y * 2)
			{
				return FString::Printf(TEXT("舞台 %s 的 %s 贴图 %s 缺失或尺寸与 @2x 规格不符。"),
					*Stage.GetPathName(), SpriteNames[Index], *GetPathNameSafe(Texture));
			}
		}
		FString ModeError;
		Stage.ValidateControlModeTextures(ModeError);
		return ModeError;
	}

	/** 绘制层不参与命中，Slate 按钮整行接收鼠标、键盘和手柄输入。 */
	class SCastleMenuSpriteButton final : public SButton
	{
	public:
		void Construct(const FArguments& Args)
		{
			SButton::Construct(Args);
		}

		EVisibility FocusVisibility() const
		{
			return IsHovered() || HasKeyboardFocus() || IsPressed() ? EVisibility::HitTestInvisible : EVisibility::Hidden;
		}

		FSlateColor FillTint() const
		{
			return IsPressed() ? FLinearColor(0.79f, 0.67f, 0.65f) : FLinearColor::White;
		}

		virtual TOptional<bool> OnQueryShowFocus(EFocusCause) const override { return false; }
	};
}

class SCastleStartMenu final : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SCastleStartMenu) {}
		SLATE_ARGUMENT(ACastleMenuStage*, Stage)
		SLATE_ARGUMENT(ACastleMenuController*, Controller)
	SLATE_END_ARGS()

	void Construct(const FArguments& Args)
	{
		const ACastleMenuStage& Stage = *Args._Stage;
		Error = ValidateMenuAssets(Stage);
		const FSlateFontInfo ErrorFont = FCoreStyle::GetDefaultFontStyle("Regular", 16);
		const auto Root = SNew(SOverlay);
		ChildSlot[Root];
		Root->AddSlot(3).VAlign(VAlign_Bottom).Padding(24)
		[
			SAssignNew(ErrorText, STextBlock).Font(ErrorFont).Justification(ETextJustify::Center)
			.AutoWrapText(true).ColorAndOpacity(FLinearColor(0.35f, 0.035f, 0.02f))
		];
		if (!Error.IsEmpty()) { return; }

		for (int32 Index = 0; Index < UE_ARRAY_COUNT(Brushes); ++Index)
		{
			Brushes[Index].SetResourceObject(Stage.MenuTextures[Index]);
			Brushes[Index].ImageSize = SpriteSizes[Index];
		}
		const auto Canvas = SNew(SConstraintCanvas).Visibility(EVisibility::SelfHitTestInvisible);
		for (int32 Index = 0; Index < UE_ARRAY_COUNT(TitlePositions); ++Index)
		{
			Canvas->AddSlot().Alignment(FVector2D::ZeroVector).Offset(DesignRect(TitlePositions[Index], SpriteSizes[Index]))
			[ SNew(SImage).Image(&Brushes[Index]).Visibility(EVisibility::HitTestInvisible) ];
		}
		TutorialChoice = AddChoice(*Canvas, *Args._Controller, INVTEXT("新手教程"), ECastleMenuAction::Tutorial, 569, 34, TutorialLabel, TutorialMarker);
		FirstChoice = AddChoice(*Canvas, *Args._Controller, INVTEXT("开始游戏"), ECastleMenuAction::Play, 645, 33, StartLabel, StartMarker);
		AddChoice(*Canvas, *Args._Controller, INVTEXT("退出游戏"), ECastleMenuAction::Quit, 721, 33, ExitLabel, ExitMarker);
		Root->AddSlot(0)
		[
			SAssignNew(MenuLayer, SScaleBox).Stretch(EStretch::ScaleToFit).Visibility(EVisibility::SelfHitTestInvisible)
			[ SNew(SBox).WidthOverride(MenuCanvasSize.X).HeightOverride(MenuCanvasSize.Y).Visibility(EVisibility::SelfHitTestInvisible)[Canvas] ]
		];

		const auto Dialog = MakeModeDialog(Stage, *Args._Controller);
		Root->AddSlot(2)
		[
			SAssignNew(ModeLayer, SBorder).Visibility(EVisibility::Collapsed)
			.BorderImage(WhiteBrush()).BorderBackgroundColor(FLinearColor(0.04f, 0.026f, 0.02f, 0.44f))
			.Padding(0)
			[
				// 以原稿画布约束弹窗的最大面积。宽屏和窄窗口都保留窗框外的菜单画面。
				SNew(SScaleBox).Stretch(EStretch::ScaleToFit).Visibility(EVisibility::SelfHitTestInvisible)
				[
					SNew(SBox).WidthOverride(MenuCanvasSize.X).HeightOverride(MenuCanvasSize.Y)
					.HAlign(HAlign_Center).VAlign(VAlign_Center).Visibility(EVisibility::SelfHitTestInvisible)
					[ SNew(SBox).WidthOverride(ModeDialogSize.X).HeightOverride(ModeDialogSize.Y)
						.Visibility(EVisibility::SelfHitTestInvisible)[ Dialog ] ]
				]
			]
		];
	}

	void SetModeSelectionVisible(bool bVisible)
	{
		ModeLayer->SetVisibility(bVisible ? EVisibility::Visible : EVisibility::Collapsed);
		MenuLayer->SetEnabled(!bVisible);
		if (bVisible)
		{
			// 下一次 Slate 更新再聚焦已挂载的卡片。打开弹窗的鼠标抬起事件仍在旧按钮路径上收尾。
			RegisterActiveTimer(0.0f, FWidgetActiveTimerDelegate::CreateSP(this, &SCastleStartMenu::FocusOpenedDialog));
		}
	}

	virtual FReply OnPreviewKeyDown(const FGeometry&, const FKeyEvent& Event) override
	{
		if (!ModeLayer || ModeLayer->GetVisibility() != EVisibility::Visible) { return FReply::Unhandled(); }
		const FKey Key = Event.GetKey();
		if (Key == EKeys::Escape)
		{
			return CancelMode.Execute();
		}
		// 左右箭头始终在两张卡片之间切换，避开 Slate 的空间导航和底部返回键。
		if (Key == EKeys::Left || Key == EKeys::Right)
		{
			FSlateApplication::Get().SetKeyboardFocus(Key == EKeys::Left ? ClassicChoice : DesignChoice, EFocusCause::Navigation);
			return FReply::Handled();
		}
		return FReply::Unhandled();
	}

	FString Error;
	TSharedPtr<SWidget> TutorialChoice;
	TSharedPtr<SWidget> FirstChoice;
	TSharedPtr<SButton> ClassicChoice;
	TSharedPtr<SButton> DesignChoice;
	TSharedPtr<SButton> ModeReturn;
	TSharedPtr<STextBlock> ErrorText;

private:
	EActiveTimerReturnType FocusOpenedDialog(double CurrentTime, float DeltaTime)
	{
		if (ModeLayer->GetVisibility() == EVisibility::Visible)
		{
			FSlateApplication::Get().SetKeyboardFocus(ClassicChoice, EFocusCause::SetDirectly);
		}
		return EActiveTimerReturnType::Stop;
	}

	TSharedRef<SWidget> AddChoice(SConstraintCanvas& Canvas, ACastleMenuController& Controller, const FText& Label,
		ECastleMenuAction Action, float Y, float LabelX, EMenuSprite TextSprite, EMenuSprite MarkerSprite)
	{
		const auto Button = SNew(SCastleMenuSpriteButton)
			.ButtonStyle(&FCoreStyle::Get().GetWidgetStyle<FButtonStyle>("NoBorder")).ContentPadding(FMargin(0))
			.HAlign(HAlign_Fill).VAlign(VAlign_Fill).Cursor(EMouseCursor::Hand)
			.OnClicked(FOnClicked::CreateUObject(&Controller, &ACastleMenuController::Choose, Action));
#if WITH_ACCESSIBILITY
		Button->SetAccessibleBehavior(EAccessibleBehavior::Custom, Label);
#endif
		const auto Art = SNew(SConstraintCanvas).Visibility(EVisibility::HitTestInvisible);
		const auto AddArt = [&](EMenuSprite Sprite, FVector2D Offset, bool bFocus, bool bTint)
		{
			const auto Image = SNew(SImage).Image(&Brushes[Sprite]).Visibility(EVisibility::HitTestInvisible);
			if (bFocus)
			{
				Image->SetVisibility(TAttribute<EVisibility>::CreateSP(&Button.Get(), &SCastleMenuSpriteButton::FocusVisibility));
			}
			if (bTint) { Image->SetColorAndOpacity(TAttribute<FSlateColor>::CreateSP(&Button.Get(), &SCastleMenuSpriteButton::FillTint)); }
			Art->AddSlot().Alignment(FVector2D::ZeroVector).Offset(DesignRect(Offset, SpriteSizes[Sprite]))[Image];
		};
		AddArt(FocusFill, {-3, -3}, true, true);
		AddArt(TextSprite, {LabelX, 9}, false, false);
		AddArt(MarkerSprite, {9, 10}, false, false);
		AddArt(FocusArrow, {289, 20}, true, false);
		Button->SetContent(Art);
		Canvas.AddSlot().Alignment(FVector2D::ZeroVector).Offset(DesignRect({183, Y}, {333, 60}))[Button];
		return Button;
	}

	const FSlateBrush* ModeBrush(ECastleControlModeArt Art) const
	{
		return &ModeBrushes[static_cast<int32>(Art)];
	}

	TSharedRef<SWidget> MakeModeDialog(const ACastleMenuStage& Stage, ACastleMenuController& Controller)
	{
		for (int32 Index = 0; Index < UE_ARRAY_COUNT(ModeBrushes); ++Index)
		{
			UTexture2D* Texture = Stage.ControlModeTextures[Index];
			ModeBrushes[Index].SetResourceObject(Texture);
			ModeBrushes[Index].ImageSize = FVector2D(Texture->GetSizeX(), Texture->GetSizeY());
		}
		// 选中贴图内含经典模式红边。取里面的完整纸面，由 Slate 统一绘制各自的描边与色条。
		ModeBrushes[static_cast<int32>(ECastleControlModeArt::CardSelected)].SetUVRegion(
			FBox2f(FVector2f(8.0f / 501, 3.0f / 388), FVector2f(498.0f / 501, 385.0f / 388)));

		UFont& Font = *Stage.MenuFont;
		ClassicChoice = MakeModeChoice(Controller, Font, ECastleControlMode::Classic);
		DesignChoice = MakeModeChoice(Controller, Font, ECastleControlMode::Design);
		CancelMode = FOnClicked::CreateUObject(&Controller, &ACastleMenuController::CancelControlMode);
		ModeReturn = SNew(SCastleMenuSpriteButton)
			.ButtonStyle(&FCoreStyle::Get().GetWidgetStyle<FButtonStyle>("NoBorder"))
			.HAlign(HAlign_Fill).VAlign(VAlign_Fill).ContentPadding(0).Cursor(EMouseCursor::Hand)
			.OnClicked(CancelMode);
		ModeReturn->SetContent(
			SNew(SBorder).BorderImage(WhiteBrush()).BorderBackgroundColor(ModeFrameInk).Padding(1)
			[
				SNew(SBorder).BorderImage(WhiteBrush()).Padding(0).HAlign(HAlign_Center).VAlign(VAlign_Center)
				.BorderBackgroundColor_Lambda([this]
				{
					return ModeReturn->IsHovered() || ModeReturn->HasKeyboardFocus()
						? FLinearColor(0.86f, 0.76f, 0.62f) : FLinearColor(0.96f, 0.92f, 0.83f);
				})
				[ SNew(STextBlock).Text(INVTEXT("返回")).Font(FSlateFontInfo(&Font, 20)).ColorAndOpacity(ModeInk) ]
			]);

		const auto Canvas = SNew(SConstraintCanvas).Visibility(EVisibility::SelfHitTestInvisible);
		// 以设计像素放置纸框、标题和卡片，保证选中态切换时位置与点击热区恒定。
		Canvas->AddSlot().Alignment(FVector2D::ZeroVector).Offset(DesignRect({0, 0}, ModeDialogSize))
		[ SNew(SImage).Image(ModeBrush(ECastleControlModeArt::Frame)).Visibility(EVisibility::HitTestInvisible) ];
		Canvas->AddSlot().Alignment(FVector2D::ZeroVector).Offset(DesignRect({36, 24}, {1018, 42}))
		[ SNew(STextBlock).Text(INVTEXT("选择操作模式")).Font(FSlateFontInfo(&Font, 34)).ColorAndOpacity(ModeInk) ];
		Canvas->AddSlot().Alignment(FVector2D::ZeroVector).Offset(DesignRect({36, 69}, {1018, 25}))
		[
			SNew(STextBlock).Text(INVTEXT("选择卡片即可开始 · 游戏内可随时切换"))
			.Font(FSlateFontInfo(&Font, 19)).ColorAndOpacity(ModeMutedInk)
		];
		Canvas->AddSlot().Alignment(FVector2D::ZeroVector).Offset(DesignRect({35, 118}, {501, 388}))[ ClassicChoice.ToSharedRef() ];
		Canvas->AddSlot().Alignment(FVector2D::ZeroVector).Offset(DesignRect({554, 118}, {501, 388}))[ DesignChoice.ToSharedRef() ];
		Canvas->AddSlot().Alignment(FVector2D::ZeroVector).Offset(DesignRect({955, 529}, {100, 44}))[ ModeReturn.ToSharedRef() ];
		return Canvas;
	}

	TSharedRef<SButton> MakeModeChoice(ACastleMenuController& Controller, UFont& Font, ECastleControlMode Mode)
	{
		const bool bClassic = Mode == ECastleControlMode::Classic;
		const FText Label = bClassic ? INVTEXT("经典模式") : INVTEXT("设计模式");
		const FLinearColor Accent = bClassic ? ClassicAccent : DesignAccent;
		const auto Choice = SNew(SCastleMenuSpriteButton)
			.ButtonStyle(&FCoreStyle::Get().GetWidgetStyle<FButtonStyle>("NoBorder"))
			.HAlign(HAlign_Fill).VAlign(VAlign_Fill).ContentPadding(0).Cursor(EMouseCursor::Hand)
			.OnClicked(FOnClicked::CreateUObject(&Controller, &ACastleMenuController::ConfirmControlMode, Mode))
			.OnHovered(FSimpleDelegate::CreateLambda([this, bClassic]
			{
				// 指针移入使卡片获得与键盘相同的焦点，界面始终只有一个高亮。
				FSlateApplication::Get().SetKeyboardFocus(bClassic ? ClassicChoice : DesignChoice, EFocusCause::Mouse);
			}));
#if WITH_ACCESSIBILITY
		Choice->SetAccessibleBehavior(EAccessibleBehavior::Custom, Label);
#endif
		const auto IsFocused = [this, bClassic]
		{
			return (bClassic ? ClassicChoice : DesignChoice)->HasKeyboardFocus();
		};
		Choice->SetContent(
			SNew(SOverlay).Visibility(EVisibility::HitTestInvisible)
			+ SOverlay::Slot()
			[
				SNew(SBorder).BorderImage(WhiteBrush()).Padding(2)
				.BorderBackgroundColor_Lambda([IsFocused, Accent] { return IsFocused() ? Accent : FLinearColor::Transparent; })
				[ SNew(SImage).Image(ModeBrush(ECastleControlModeArt::CardSelected)) ]
			]
			+ SOverlay::Slot()
			[
				SNew(SImage).Image(ModeBrush(ECastleControlModeArt::CardNormal))
				.Visibility_Lambda([IsFocused] { return IsFocused() ? EVisibility::Hidden : EVisibility::HitTestInvisible; })
			]
			+ SOverlay::Slot().HAlign(HAlign_Left).Padding(2, 2, 0, 2)
			[
				SNew(SBox).WidthOverride(5)
				[ SNew(SImage).Image(WhiteBrush()).ColorAndOpacity(Accent) ]
			]
			+ SOverlay::Slot().Padding(20, 16, 20, 12)
			[
				SNew(SVerticalBox)
				+ SVerticalBox::Slot().AutoHeight().Padding(0, 0, 0, 2)
				[ SNew(STextBlock).Text(Label).Font(FSlateFontInfo(&Font, 28)).ColorAndOpacity(ModeInk) ]
				+ SVerticalBox::Slot().AutoHeight().Padding(0, 0, 0, 8)
				[
					SNew(STextBlock).Text(bClassic ? INVTEXT("中心准星") : INVTEXT("自由光标与目标格"))
					.Font(FSlateFontInfo(&Font, 16)).ColorAndOpacity(ModeMutedInk)
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(0, 0, 0, 9)
				[
					SNew(SBox).HeightOverride(123)
					[ SNew(SImage).Image(ModeBrush(bClassic ? ECastleControlModeArt::ClassicPreview : ECastleControlModeArt::DesignPreview)) ]
				]
				+ SVerticalBox::Slot().AutoHeight()[ MakeModeBindings(Mode, Font) ]
			]
			+ SOverlay::Slot().HAlign(HAlign_Right).VAlign(VAlign_Top).Padding(0, 22, 20, 0)
			[
				SNew(SBorder).BorderImage(WhiteBrush()).BorderBackgroundColor(Accent).Padding(8, 3)
				.Visibility_Lambda([IsFocused] { return IsFocused() ? EVisibility::HitTestInvisible : EVisibility::Hidden; })
				[ SNew(STextBlock).Text(INVTEXT("已高亮")).Font(FSlateFontInfo(&Font, 15)).ColorAndOpacity(FLinearColor::White) ]
			]);
		return Choice;
	}

	TSharedRef<SWidget> MakeModeBindings(ECastleControlMode Mode, UFont& Font)
	{
		const bool bClassic = Mode == ECastleControlMode::Classic;
		const auto& Bindings = CastleControlInput::GetBindings(Mode);
		const auto Key = [&](ECastleWorldInputAction Action) { return CastleControlInput::GetKeyDisplayText(Bindings.Get(Action)); };
		const FText Look = bClassic ? INVTEXT("移动鼠标")
			: FText::Format(INVTEXT("按住{0}"), Key(ECastleWorldInputAction::HoldCameraLook));
		const FSlateFontInfo RowFont(&Font, 18);
		const auto Table = SNew(SVerticalBox);
		const auto AddRow = [&](const FText& Label, std::initializer_list<FText> Keys)
		{
			// 每行使用同一标签列和固定行高。键帽随文本宽度排版，映射标签变化不会挤动其他行。
			const auto Row = SNew(SHorizontalBox);
			Row->AddSlot().AutoWidth().VAlign(VAlign_Center)
			[
				SNew(SBox).WidthOverride(158)
				[ SNew(STextBlock).Text(Label).Font(RowFont).ColorAndOpacity(ModeMutedInk) ]
			];
			for (const FText& Text : Keys)
			{
				Row->AddSlot().AutoWidth().VAlign(VAlign_Center).Padding(0, 0, 5, 0)
				[
					SNew(SBorder).BorderImage(WhiteBrush()).BorderBackgroundColor(FLinearColor(0.77f, 0.69f, 0.58f)).Padding(1)
					[
						SNew(SBorder).BorderImage(WhiteBrush()).BorderBackgroundColor(FLinearColor(0.96f, 0.91f, 0.82f)).Padding(5, 0)
						[ SNew(STextBlock).Text(Text).Font(FSlateFontInfo(&Font, 16)).ColorAndOpacity(ModeInk) ]
					]
				];
			}
			Table->AddSlot().AutoHeight()
			[
				SNew(SBox).HeightOverride(30)
				[
					SNew(SOverlay)
					+ SOverlay::Slot()[ Row ]
					+ SOverlay::Slot().VAlign(VAlign_Bottom)
					[
						SNew(SBox).HeightOverride(1)
						[ SNew(SImage).Image(WhiteBrush()).ColorAndOpacity(FLinearColor(0.29f, 0.20f, 0.14f, 0.17f)) ]
					]
				]
			];
		};
		// 飞行键是项目固定说明，交互、拆除和设计模式相机由玩法映射实际提供。
		AddRow(INVTEXT("飞行"), {INVTEXT("W"), INVTEXT("A"), INVTEXT("S"), INVTEXT("D")});
		AddRow(INVTEXT("升降"), {bClassic ? INVTEXT("Space 上升") : INVTEXT("E 上升"),
			bClassic ? INVTEXT("Ctrl 下降") : INVTEXT("Q 下降")});
		AddRow(INVTEXT("相机"), {Look});
		AddRow(INVTEXT("放置 / 交互"), {Key(ECastleWorldInputAction::PrimaryInteract)});
		AddRow(INVTEXT("拆除"), {Key(ECastleWorldInputAction::Demolish)});
		return Table;
	}

	FSlateBrush Brushes[UE_ARRAY_COUNT(SpriteSizes)];
	FSlateBrush ModeBrushes[static_cast<int32>(ECastleControlModeArt::Count)];
	FOnClicked CancelMode;
	TSharedPtr<SScaleBox> MenuLayer;
	TSharedPtr<SBorder> ModeLayer;
};

ACastleMenuGameMode::ACastleMenuGameMode()
{
	PlayerControllerClass = ACastleMenuController::StaticClass();
	DefaultPawnClass = nullptr;
	HUDClass = nullptr;
	// 展示摄影由固定舞台负责，GameMode 无须给玩家寻找出生点。
	bStartPlayersAsSpectators = true;
	SpectatorClass = nullptr;
}

ACastleMenuController::ACastleMenuController()
{
	bAutoManageActiveCameraTarget = false;
	bShowMouseCursor = true;
}

bool ACastleMenuController::IsMenuReady() const
{
	return Menu.IsValid() && Menu->Error.IsEmpty();
}

#if WITH_DEV_AUTOMATION_TESTS
TSharedPtr<SWidget> ACastleMenuController::GetPlayButtonForAutomation() const
{
	return Menu->FirstChoice;
}

TSharedPtr<SWidget> ACastleMenuController::GetModeButtonForAutomation(ECastleControlMode Mode) const
{
	return Mode == ECastleControlMode::Classic ? Menu->ClassicChoice : Menu->DesignChoice;
}

TSharedPtr<SWidget> ACastleMenuController::GetModeReturnForAutomation() const
{
	return Menu->ModeReturn;
}
#endif

void ACastleMenuController::BeginPlay()
{
	Super::BeginPlay();
	if (!IsLocalController()) { return; }
	ACastleMenuStage* Stage = nullptr;
	int32 Count = 0;
	for (TActorIterator<ACastleMenuStage> It(GetWorld()); It; ++It) { Stage = *It; ++Count; }
	if (Count != 1 || !GetWorld()->GetGameViewport())
	{
		Report(FString::Printf(TEXT("开始地图 %s 需要本地游戏视口和唯一菜单舞台，当前舞台数 %d。"), *GetWorld()->GetPathName(), Count));
		return;
	}
	SetViewTarget(Stage);
	Menu = SNew(SCastleStartMenu).Stage(Stage).Controller(this);
	GetWorld()->GetGameViewport()->AddViewportWidgetContent(Menu.ToSharedRef(), 10);
	if (!Menu->Error.IsEmpty()) { Report(Menu->Error); return; }
	// 进入菜单时设置一次视口的输入模式。弹窗内切换焦点时只操作 Slate 焦点路径。
	FInputModeUIOnly Input;
	Input.SetLockMouseToViewportBehavior(EMouseLockMode::DoNotLock);
	SetInputMode(Input);
	FocusMenuWidget(Menu->FirstChoice);
	FString Error;
	const UCastleMenuModel* Model = UCastleMenuModel::LoadForMenu(this, Error);
	if (!Model || !Stage->ShowModel(*Model, Error)) { Report(Error); return; }
	UCastleAudioSubsystem::SetBGM(GetWorld(), ECastleBGMTrack::MainMenu);
	UE_LOG(LogMoving_Castle, Display, TEXT("开始界面已就绪：主塔 %d 组、房间 %d 组，城堡每秒旋转 2 度。"), Model->Tower.Num(), Model->Rooms.Num());
}

FReply ACastleMenuController::Choose(const ECastleMenuAction Action)
{
	// 同一帧的触摸和确认事件只派发一次旅行；旅行失败后恢复显式选择。
	if (!Menu || !Menu->Error.IsEmpty() || bLeaving || bModeSelectionOpen) { return FReply::Handled(); }
	// 新的菜单操作开始后，移除上一条已展示的旅行错误。
	Menu->ErrorText->SetText(FText::GetEmpty());
	UCastleAudioSubsystem::PlaySFX(GetWorld(), ECastleSFXEvent::Button);
	if (Action == ECastleMenuAction::Quit)
	{
		bLeaving = true;
#if WITH_EDITOR
		// PIE 与编辑器共享进程，显式结束本次试玩。独立运行的游戏仍由平台退出接口关闭。
		if (GetWorld()->WorldType == EWorldType::PIE)
		{
			GEditor->RequestEndPlayMap();
			return FReply::Handled();
		}
#endif
		UKismetSystemLibrary::QuitGame(this, this, EQuitPreference::Quit, false);
		return FReply::Handled();
	}
	if (Action == ECastleMenuAction::Tutorial) { return TravelTo(TutorialMap); }
	const auto* Session = GetGameInstance()->GetSubsystem<UCastleMenuSessionSubsystem>();
	if (!Session)
	{
		Report(TEXT("无法开始游戏，当前 GameInstance 缺少菜单会话。"));
		return FReply::Handled();
	}
	if (Session->bHasChosenControlModeThisSession) { return TravelTo(MainMap); }
	bModeSelectionOpen = true;
	Menu->SetModeSelectionVisible(true);
	return FReply::Handled();
}

FReply ACastleMenuController::ConfirmControlMode(ECastleControlMode Mode)
{
	if (!bModeSelectionOpen || bLeaving) { return FReply::Handled(); }
	return TravelTo(MainMap, Mode);
}

FReply ACastleMenuController::CancelControlMode()
{
	if (bModeSelectionOpen && !bLeaving)
	{
		bModeSelectionOpen = false;
		Menu->SetModeSelectionVisible(false);
		FocusMenuWidget(Menu->FirstChoice);
	}
	return FReply::Handled();
}

void ACastleMenuController::FocusMenuWidget(const TSharedPtr<SWidget>& Widget)
{
	// 卡片与返回按钮已经在 Slate 路径中处理输入。直接更新键盘焦点，
	// 避免把焦点请求写进此事件不会处理的 LocalPlayer 视口回复。
	FSlateApplication::Get().SetKeyboardFocus(Widget, EFocusCause::SetDirectly);
}

FReply ACastleMenuController::TravelTo(FName Map, TOptional<ECastleControlMode> NewMode)
{
	auto* Loading = UCastleLoadingScreenSubsystem::Get(GetWorld());
	if (!Loading)
	{
		Report(FString::Printf(TEXT("无法进入地图 %s，缺少加载子系统。"), *Map.ToString()));
		return FReply::Handled();
	}
	auto* Session = GetGameInstance()->GetSubsystem<UCastleMenuSessionSubsystem>();
	if (NewMode.IsSet() && !Session)
	{
		Report(TEXT("无法确认操作模式，当前 GameInstance 缺少菜单会话。"));
		return FReply::Handled();
	}
	FString Error;
	Loading->TravelToMap(Map, Error, FSimpleDelegate::CreateLambda([this, Map, NewMode, Session]
	{
		// 旅行通过校验后才保存模式、收起卡片并播放进入音效。
		if (NewMode.IsSet())
		{
			CastleControlInput::SaveMode(NewMode.GetValue());
			Session->bHasChosenControlModeThisSession = true;
			UE_LOG(LogMoving_Castle, Display, TEXT("开始菜单已确认操作模式：%s。"),
				NewMode.GetValue() == ECastleControlMode::Classic ? TEXT("经典") : TEXT("设计"));
			CancelControlMode();
		}
		bLeaving = true;
		Menu->ErrorText->SetText(FText::GetEmpty());
		UCastleAudioSubsystem::PlaySFX(GetWorld(), ECastleSFXEvent::EnterGame);
		UE_LOG(LogMoving_Castle, Display, TEXT("开始菜单请求进入地图 %s。"), *Map.ToString());
	}), FCastleLoadingFailure::CreateUObject(this, &ThisClass::TravelFailed));
	if (!Error.IsEmpty())
	{
		TravelFailed(Error);
	}
	return FReply::Handled();
}

void ACastleMenuController::TravelFailed(const FString& Detail)
{
	// 加载层记录原始原因，菜单恢复输入并保留错误提示。
	bLeaving = false;
	Menu->ErrorText->SetText(FText::FromString(Detail));
}

void ACastleMenuController::Report(const FString& Error)
{
	UE_LOG(LogMoving_Castle, Error, TEXT("开始界面：%s"), *Error);
	if (Menu) { Menu->ErrorText->SetText(FText::FromString(Error)); }
}

void ACastleMenuController::EndPlay(const EEndPlayReason::Type Reason)
{
	if (Menu && GetWorld()->GetGameViewport()) { GetWorld()->GetGameViewport()->RemoveViewportWidgetContent(Menu.ToSharedRef()); }
	Menu.Reset();
	Super::EndPlay(Reason);
}
