#include "CastleFortressUIPublisher.h"
#include "Moving_Castle.h"

#if WITH_EDITOR
#include "Algo/Find.h"
#include "Blueprint/WidgetTree.h"
#include "Castle/Dialogue/CastleDialogueWidget.h"
#include "Castle/Guide/CastleGuideWidgets.h"
#include "Castle/Tutorial/CastleTutorialWidgets.h"
#include "Castle/UI/Common/CastleBuildingDemolishMenuWidget.h"
#include "Castle/UI/Common/CastleControlSettingsWidget.h"
#include "Castle/UI/Director/CastleDirectorWidgets.h"
#include "Castle/UI/Director/CastleTowerUpgradeRewardWidget.h"
#include "Castle/UI/Items/CastleBadgeReplaceModalWidget.h"
#include "Castle/UI/Items/CastleWildcardRoomPickerWidget.h"
#include "CastleShopWBPBuilderLibrary.h"
#include "Components/Border.h"
#include "Components/Button.h"
#include "Components/ButtonSlot.h"
#include "Components/CanvasPanel.h"
#include "Components/CanvasPanelSlot.h"
#include "Components/HorizontalBox.h"
#include "Components/HorizontalBoxSlot.h"
#include "Components/Image.h"
#include "Components/Overlay.h"
#include "Components/OverlaySlot.h"
#include "Components/ScaleBox.h"
#include "Components/ScaleBoxSlot.h"
#include "Components/ScrollBox.h"
#include "Components/SizeBox.h"
#include "Components/TextBlock.h"
#include "Components/VerticalBox.h"
#include "Components/VerticalBoxSlot.h"
#include "Components/WidgetSwitcher.h"
#include "Components/WrapBox.h"
#include "Engine/Font.h"
#include "Engine/Texture2D.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Misc/PackageName.h"
#include "UObject/SavePackage.h"
#include "WidgetBlueprint.h"

namespace CastleFortressUI
{
	const FLinearColor Ink(0.96f, 0.91f, 0.80f);
	const FLinearColor Gold(0.96f, 0.74f, 0.37f);
	const FLinearColor DarkInk(0.12f, 0.058f, 0.026f);
	const FMargin OuterSlice(0.08f, 0.12f, 0.08f, 0.12f);
	const FMargin RowSlice(0.14f, 0.30f, 0.14f, 0.30f);
	constexpr TCHAR RootPath[] = TEXT("/Game/MovingCastle/UI/");
	constexpr TCHAR HandbookKitPath[] = TEXT("/Game/MovingCastle/UI/ControlsHandbook/");

	/** 将设计稿中的 sRGB 8 位色值转换为 Slate 线性色，保持与预览图一致。 */
	FLinearColor SRGB(const uint8 R, const uint8 G, const uint8 B, const float Alpha = 1.0f)
	{
		const FLinearColor Linear = FLinearColor::FromSRGBColor(FColor(R, G, B, 255));
		return FLinearColor(Linear.R, Linear.G, Linear.B, Alpha);
	}

	/** 操作手册全套 21 张 @2x 切图清单与九宫格源像素边距（与拆件清单一致）。 */
	struct FHandbookAssetSpec
	{
		const TCHAR* Name;
		int32 SlicePx;
	};

	const FHandbookAssetSpec HandbookSpecs[] = {
		// 外框宽高比（2304×1440=1.60）与目标面板（1272×789=1.61）几乎一致，整图绘制避免切穿金色角花。
		{TEXT("Frame_Fill"), 0},
		{TEXT("Frame_Rim"), 0},
		{TEXT("Panel_Parchment"), 48},
		{TEXT("Title_Rule_Left"), 0},
		{TEXT("Title_Rule_Right"), 0},
		{TEXT("Scrim"), 0},
		{TEXT("Close_Normal"), 0},
		{TEXT("Close_Hover"), 0},
		{TEXT("Close_Pressed"), 0},
		{TEXT("Close_Icon"), 0},
		{TEXT("Tab_Normal"), 24},
		{TEXT("Tab_Hover"), 24},
		{TEXT("Tab_Pressed"), 24},
		{TEXT("Tab_Selected"), 24},
		{TEXT("Icon_guide"), 0},
		{TEXT("Icon_route"), 0},
		{TEXT("Icon_battle"), 0},
		{TEXT("Icon_shop"), 0},
		{TEXT("Icon_island"), 0},
		{TEXT("Keycap_Short"), 10},
		{TEXT("Keycap_Wide"), 10},
	};

	struct FHandbookPalette
	{
		TMap<FString, UTexture2D*> Textures;
		TMap<FString, int32> Slices;
		UFont* Font = nullptr;

		/** 加载并严格校验字体与全部 21 张操作手册切图的 UI 纹理属性，缺失即报错。 */
		bool Load()
		{
			constexpr TCHAR FontPath[] = TEXT("/Game/MovingCastle/Fonts/MicrosoftYaHei_Font.MicrosoftYaHei_Font");
			Font = LoadObject<UFont>(nullptr, FontPath);
			if (!Font)
			{
				UE_LOG(LogMoving_Castle, Error, TEXT("操作手册缺少字体 %s。"), FontPath);
				return false;
			}
			for (const FHandbookAssetSpec& Spec : HandbookSpecs)
			{
				const FString Package = FString(HandbookKitPath) + Spec.Name;
				const FString ObjectPath = Package + TEXT(".") + Spec.Name;
				UTexture2D* Texture = LoadObject<UTexture2D>(nullptr, *ObjectPath);
				if (!Texture || Texture->Source.GetSizeX() <= 0 || Texture->Source.GetSizeY() <= 0 || !Texture->SRGB
					|| !Texture->NeverStream || Texture->LODGroup != TEXTUREGROUP_UI
					|| Texture->CompressionSettings != TC_EditorIcon || Texture->MipGenSettings != TMGS_NoMipmaps)
				{
					UE_LOG(LogMoving_Castle, Error, TEXT("操作手册贴图 %s 缺失、尺寸或 UI 纹理导入设置无效。"), *ObjectPath);
					return false;
				}
				Textures.Add(Spec.Name, Texture);
				Slices.Add(Spec.Name, Spec.SlicePx);
			}
			return true;
		}

		FVector2D LogicalSize(const TCHAR* Key) const
		{
			const UTexture2D* Texture = Textures.FindChecked(Key);
			return FVector2D(Texture->Source.GetSizeX() * 0.5, Texture->Source.GetSizeY() * 0.5);
		}

		FSlateBrush Brush(const TCHAR* Key, const FVector2D* OverrideSize = nullptr) const
		{
			UTexture2D* Texture = Textures.FindChecked(Key);
			const int32 SlicePx = Slices.FindChecked(Key);
			const double SrcW = static_cast<double>(Texture->Source.GetSizeX());
			const double SrcH = static_cast<double>(Texture->Source.GetSizeY());
			FSlateBrush Result;
			Result.SetResourceObject(Texture);
			Result.SetImageSize(OverrideSize ? *OverrideSize : FVector2D(SrcW * 0.5, SrcH * 0.5));
			if (SlicePx > 0)
			{
				Result.DrawAs = ESlateBrushDrawType::Box;
				const float Horiz = static_cast<float>(SlicePx / SrcW);
				const float Vert = static_cast<float>(SlicePx / SrcH);
				Result.Margin = FMargin(Horiz, Vert, Horiz, Vert);
			}
			else
			{
				Result.DrawAs = ESlateBrushDrawType::Image;
			}
			Result.TintColor = FSlateColor(FLinearColor::White);
			return Result;
		}
	};

	// 先检查全套原图资产，任何缺图均在改动或保存蓝图前报错。
	const TCHAR* const TextureNames[] = {
		TEXT("Workshop/T_OuterFrameFill"),
		TEXT("Workshop/T_OuterFrameRim"),
		TEXT("Workshop/T_CardCrest"),
		TEXT("Workshop/T_ParchmentPanel"),
		TEXT("Workshop/T_PreviewPanel"),
		TEXT("Workshop/T_PreviewCorners"),
		TEXT("Workshop/T_PreviewDiagram"),
		TEXT("Workshop/T_LeafTopRight"),
		TEXT("Workshop/T_LeafBottomLeft"),
		TEXT("Workshop/T_TitleRule"),
		TEXT("Workshop/T_FooterDivider"),
		TEXT("Workshop/T_Cancel_Normal"),
		TEXT("Workshop/T_Cancel_Hover"),
		TEXT("Workshop/T_Cancel_Pressed"),
		TEXT("Workshop/T_Confirm_Normal"),
		TEXT("Workshop/T_Confirm_Hover"),
		TEXT("Workshop/T_Confirm_Pressed"),
		TEXT("Workshop/T_Close_Normal"),
		TEXT("Workshop/T_Close_Hover"),
		TEXT("Workshop/T_Close_Pressed"),
		TEXT("Workshop/T_Step_Normal"),
		TEXT("Workshop/T_Step_Hover"),
		TEXT("Workshop/T_Step_Pressed"),
		TEXT("Workshop/T_ColorChip_Normal"),
		TEXT("Workshop/T_ColorChip_Hover"),
		TEXT("Workshop/T_ColorChip_Selected"),
		TEXT("Workshop/T_ArrowLeft"),
		TEXT("Workshop/T_ArrowRight"),
		TEXT("Workshop/T_Close"),
		TEXT("Settings/T_MainFrameBase"),
		TEXT("Settings/T_SectionPanel"),
		TEXT("Settings/T_GearCrest"),
		TEXT("Settings/T_TitleRuleLeft"),
		TEXT("Settings/T_TitleRuleRight"),
		TEXT("Settings/T_SectionHeaderRule"),
		TEXT("Settings/T_FooterRule"),
		TEXT("Settings/T_ButtonPrimary"),
		TEXT("Settings/T_ButtonSecondary"),
		TEXT("Resources/T_MainFrame"),
		TEXT("Resources/T_RowNormal"),
		TEXT("Resources/T_RowHighlighted"),
		TEXT("Resources/T_TooltipBody"),
		TEXT("Resources/T_CastleWatermark"),
		TEXT("Resources/T_CastleCrest"),
		TEXT("Resources/T_GoldCoins"),
		TEXT("Resources/T_TowerBalloons"),
		TEXT("Resources/T_RoomHouse"),
	};

	struct FPalette
	{
		TMap<FString, UTexture2D*> Textures;
		UFont* Font = nullptr;

		bool Load()
		{
			constexpr TCHAR FontPath[] = TEXT("/Game/MovingCastle/Fonts/MicrosoftYaHei_Font.MicrosoftYaHei_Font");
			Font = LoadObject<UFont>(nullptr, FontPath);
			if (!Font)
			{
				UE_LOG(LogMoving_Castle, Error, TEXT("堡垒弹窗缺少字体 %s。"), FontPath);
				return false;
			}
			for (const TCHAR* Key : TextureNames)
			{
				const FString Path = FString(RootPath) + TEXT("FortressKit/") + Key;
				const FString ObjectPath = Path + TEXT(".") + FPackageName::GetShortName(Path);
				auto* Texture = LoadObject<UTexture2D>(nullptr, *ObjectPath);
				// 离线生成读取 PNG 源尺寸，避免无头运行时目标平台的纹理派生数据尚未就绪。
				if (!Texture || Texture->Source.GetSizeX() <= 0 || Texture->Source.GetSizeY() <= 0 || !Texture->SRGB
					|| !Texture->NeverStream || Texture->LODGroup != TEXTUREGROUP_UI || Texture->MipGenSettings != TMGS_NoMipmaps)
				{
					UE_LOG(LogMoving_Castle, Error, TEXT("堡垒贴图 %s 缺失、尺寸或纹理设置无效。"), *ObjectPath);
					return false;
				}
				Textures.Add(Key, Texture);
			}
			return true;
		}

		FVector2D SourceSize(const TCHAR* Key) const
		{
			const auto* Texture = Textures.FindChecked(Key);
			return FVector2D(Texture->Source.GetSizeX(), Texture->Source.GetSizeY());
		}

		FSlateBrush Brush(const TCHAR* Key, FVector2D Size, FMargin Slice = FMargin(0)) const
		{
			FSlateBrush Brush;
			Brush.SetResourceObject(Textures.FindChecked(Key));
			Brush.SetImageSize(Size);
			Brush.DrawAs = Slice == FMargin(0) ? ESlateBrushDrawType::Image : ESlateBrushDrawType::Box;
			Brush.Margin = Slice;
			Brush.TintColor = FSlateColor(FLinearColor::White);
			return Brush;
		}
	};

	/** 布局使用逻辑像素，主画布整体等比缩放。小装饰单独使用透明留边的原图尺寸。 */
	struct FLayout
	{
		UWidgetTree& Tree;
		const FPalette& Palette;

		template<class T>
		T* Add(FName Name = NAME_None)
		{
			return Tree.ConstructWidget<T>(T::StaticClass(), Name);
		}

		void Place(UCanvasPanel& Canvas, UWidget& Child, FVector2D Position, FVector2D Size)
		{
			auto* Slot = Canvas.AddChildToCanvas(&Child);
			Slot->SetPosition(Position);
			Slot->SetSize(Size);
		}

		void Anchor(UCanvasPanel& Canvas, UWidget& Child, FAnchors Anchors)
		{
			auto* Slot = Canvas.AddChildToCanvas(&Child);
			Slot->SetAnchors(Anchors);
			Slot->SetOffsets(FMargin(0));
		}

		UCanvasPanel& Root()
		{
			auto* Root = Add<UCanvasPanel>();
			Root->SetVisibility(ESlateVisibility::SelfHitTestInvisible);
			Tree.RootWidget = Root;
			return *Root;
		}

		UCanvasPanel& Modal(FVector2D DesignSize, FName ShellName, const FAnchors& Bounds)
		{
			auto& Screen = Root();
			auto* Scale = Add<UScaleBox>();
			Scale->SetStretch(EStretch::ScaleToFit);
			Scale->SetStretchDirection(EStretchDirection::DownOnly);
			Scale->SetVisibility(ESlateVisibility::SelfHitTestInvisible);
			Anchor(Screen, *Scale, Bounds);
			auto* Shell = Add<UBorder>(ShellName);
			Shell->SetPadding(FMargin(0));
			FSlateBrush Empty;
			Empty.DrawAs = ESlateBrushDrawType::NoDrawType;
			Shell->SetBrush(Empty);
			auto* Size = Add<USizeBox>();
			Size->SetWidthOverride(DesignSize.X);
			Size->SetHeightOverride(DesignSize.Y);
			auto* Canvas = Add<UCanvasPanel>();
			Canvas->SetVisibility(ESlateVisibility::SelfHitTestInvisible);
			Size->SetContent(Canvas);
			Shell->SetContent(Size);
			auto* Slot = CastChecked<UScaleBoxSlot>(Scale->AddChild(Shell));
			Slot->SetHorizontalAlignment(HAlign_Center);
			Slot->SetVerticalAlignment(VAlign_Center);
			return *Canvas;
		}

		UTextBlock* Text(FName Name, int32 Size, const TCHAR* Value = TEXT(""), FLinearColor Color = Ink)
		{
			auto* Label = Add<UTextBlock>(Name);
			Label->SetText(FText::FromString(Value));
			Label->SetFont(FSlateFontInfo(Palette.Font, Size));
			Label->SetColorAndOpacity(FSlateColor(Color));
			Label->SetAutoWrapText(true);
			Label->SetVisibility(ESlateVisibility::HitTestInvisible);
			return Label;
		}

		UTextBlock* Centered(FName Name, int32 Size, const TCHAR* Value = TEXT(""), FLinearColor Color = Ink)
		{
			auto* Label = Text(Name, Size, Value, Color);
			Label->SetJustification(ETextJustify::Center);
			return Label;
		}

		UImage* Image(const TCHAR* Key, FVector2D Size, FName Name = NAME_None, FMargin Slice = FMargin(0))
		{
			auto* Widget = Add<UImage>(Name);
			Widget->SetBrush(Palette.Brush(Key, Size, Slice));
			Widget->SetVisibility(ESlateVisibility::HitTestInvisible);
			return Widget;
		}

		void Art(UCanvasPanel& Canvas, const TCHAR* Key, FVector2D Position, FVector2D Size, FMargin Slice = FMargin(0))
		{
			Place(Canvas, *Image(Key, Size, NAME_None, Slice), Position, Size);
		}

		void WorkshopArt(UCanvasPanel& Canvas, const TCHAR* Key, FVector2D ContentPosition)
		{
			// 原始工坊切图每边有六逻辑像素的透明影边。
			Art(Canvas, Key, ContentPosition - FVector2D(6, 6), Palette.SourceSize(Key) / 2.0);
		}

		void Style(UButton& Button, const TCHAR* Normal, const TCHAR* Hover, const TCHAR* Pressed,
			const TCHAR* Disabled, FVector2D NaturalSize, FMargin Slice, FMargin Padding = FMargin(0))
		{
			FButtonStyle Style = Button.GetStyle();
			Style.SetNormal(Palette.Brush(Normal, NaturalSize, Slice));
			Style.SetHovered(Palette.Brush(Hover, NaturalSize, Slice));
			Style.SetPressed(Palette.Brush(Pressed, NaturalSize, Slice));
			Style.SetDisabled(Palette.Brush(Disabled, NaturalSize, Slice));
			Style.SetNormalPadding(Padding);
			Style.SetPressedPadding(Padding);
			Button.SetBackgroundColor(FLinearColor::White);
			Button.SetStyle(Style);
		}

		void WorkshopStyle(UButton& Button, const FString& Set, FVector2D Size, FMargin Slice = FMargin(0))
		{
			const FString Path = FString(TEXT("Workshop/T_")) + Set;
			const FString Normal = Path + TEXT("_Normal");
			const FString Hover = Path + TEXT("_Hover");
			const FString Pressed = Path + TEXT("_Pressed");
			Style(Button, *Normal, *Hover, *Pressed, *Normal, Size, Slice);
		}

		UButton* Footer(FName Name, const TCHAR* Label, bool bPrimary)
		{
			auto* Button = Add<UButton>(Name);
			WorkshopStyle(*Button, bPrimary ? TEXT("Confirm") : TEXT("Cancel"), {104, 48}, FMargin(.27f));
			Button->SetContent(Centered(NAME_None, 22, Label, bPrimary ? DarkInk : Ink));
			return Button;
		}

		UButton* IconButton(FName Name, const TCHAR* Set, const TCHAR* Key, FVector2D ButtonSize)
		{
			auto* Button = Add<UButton>(Name);
			WorkshopStyle(*Button, Set, ButtonSize);
			const FVector2D Source = Palette.SourceSize(Key);
			Button->SetContent(Image(Key, Source * (20.0 / Source.GetMax())));
			return Button;
		}

		void RowStyle(UButton& Button, FVector2D Size = {260, 60})
		{
			Style(Button, TEXT("Resources/T_RowNormal"), TEXT("Resources/T_RowHighlighted"), TEXT("Resources/T_RowHighlighted"),
				TEXT("Resources/T_RowNormal"), Size, RowSlice, FMargin(20, 4));
		}

		UWidgetSwitcher* IconStates(FName Name, const TCHAR* Key)
		{
			auto* States = Add<UWidgetSwitcher>(Name);
			const FVector2D Size = Palette.SourceSize(Key);
			for (const FLinearColor Tint : {FLinearColor::White, FLinearColor(0.74f, 0.74f, 0.74f)})
			{
				auto* Icon = Image(Key, Size * (58 / Size.GetMax()));
				Icon->SetColorAndOpacity(Tint);
				States->AddChild(Icon);
			}
			States->SetVisibility(ESlateVisibility::HitTestInvisible);
			return States;
		}

		UButton* Reward(FName Name, FName Label, const TCHAR* TextValue, UWidget& Icon)
		{
			auto* Row = Add<UButton>(Name);
			RowStyle(*Row, {250, 89});
			auto* Content = Add<UHorizontalBox>();
			auto* IconBox = Add<USizeBox>();
			IconBox->SetWidthOverride(76);
			auto* Scale = Add<UScaleBox>();
			Scale->SetStretch(EStretch::ScaleToFit);
			Scale->SetStretchDirection(EStretchDirection::DownOnly);
			Scale->SetContent(&Icon);
			IconBox->SetContent(Scale);
			Content->AddChildToHorizontalBox(IconBox)->SetVerticalAlignment(VAlign_Center);
			auto* Slot = Content->AddChildToHorizontalBox(Text(Label, 24, TextValue));
			Slot->SetPadding(FMargin(12, 0, 8, 0));
			Slot->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
			Slot->SetVerticalAlignment(VAlign_Center);
			auto* ButtonSlot = CastChecked<UButtonSlot>(Row->AddChild(Content));
			ButtonSlot->SetHorizontalAlignment(HAlign_Fill);
			return Row;
		}

		void WorkshopFrame(UCanvasPanel& Canvas, FVector2D Position, FVector2D Size, FMargin Slice = FMargin(0))
		{
			Art(Canvas, TEXT("Workshop/T_OuterFrameFill"), Position, Size, Slice);
			Art(Canvas, TEXT("Workshop/T_OuterFrameRim"), Position, Size, Slice);
		}

		UCanvasPanel& RewardFrame(const TCHAR* Title)
		{
			// 使用原始 605×793 纵框，顶部留够盾徽伸出框体的空间。
			auto& Canvas = Modal({605, 856}, TEXT("FortressPanel"), FAnchors(.05f, .035f, .95f, .965f));
			Art(Canvas, TEXT("Resources/T_MainFrame"), {0, 63}, {605, 793});
			Art(Canvas, TEXT("Resources/T_CastleCrest"), {254, 4}, {96, 110});
			Art(Canvas, TEXT("Resources/T_CastleWatermark"), {184, 710}, {237, 111});
			Place(Canvas, *Centered(NAME_None, 42, Title, Gold), {44, 129}, {517, 63});
			return Canvas;
		}
	};

	void BuildWorkshop(FLayout& L)
	{
		auto& Canvas = L.Modal({1060, 700}, TEXT("PickerPanel"), FAnchors(.02f, .02f, .98f, .98f));
		L.WorkshopFrame(Canvas, {0, 40}, {1060, 654.77});
		L.WorkshopArt(Canvas, TEXT("Workshop/T_CardCrest"), {496.5, 7});
		L.WorkshopArt(Canvas, TEXT("Workshop/T_TitleRule"), {250, 107});
		L.WorkshopArt(Canvas, TEXT("Workshop/T_TitleRule"), {724, 107});
		L.Place(Canvas, *L.Centered(TEXT("RewardTitle"), 28, TEXT("卡牌工坊"), Gold), {346, 89}, {368, 48});
		auto* Close = L.IconButton(TEXT("CloseButton"), TEXT("Close"), TEXT("Workshop/T_Close"), {46, 46});
		L.Place(Canvas, *Close, {972, 63}, {46, 46});
		L.WorkshopArt(Canvas, TEXT("Workshop/T_PreviewPanel"), {48, 157.77});
		L.WorkshopArt(Canvas, TEXT("Workshop/T_PreviewCorners"), {53, 162.77});
		L.WorkshopArt(Canvas, TEXT("Workshop/T_ParchmentPanel"), {622, 157.77});
		L.WorkshopArt(Canvas, TEXT("Workshop/T_LeafTopRight"), {967, 158.77});
		L.WorkshopArt(Canvas, TEXT("Workshop/T_LeafBottomLeft"), {621, 541.77});
		L.WorkshopArt(Canvas, TEXT("Workshop/T_FooterDivider"), {48, 598.77});

		auto* Placeholder = L.Add<UCanvasPanel>(TEXT("PreviewPlaceholder"));
		Placeholder->SetVisibility(ESlateVisibility::HitTestInvisible);
		L.Place(Canvas, *Placeholder, {0, 0}, {1060, 700});
		L.WorkshopArt(*Placeholder, TEXT("Workshop/T_PreviewDiagram"), {100, 168.27});
		L.Place(*Placeholder, *L.Centered(NAME_None, 20, TEXT("选齐房间属性后预览卡牌")), {77, 530}, {486, 35});
		L.Place(Canvas, *L.Centered(NAME_None, 20, TEXT("卡牌预览"), Gold), {77, 181}, {486, 35});

		auto* CardScale = L.Add<UScaleBox>();
		CardScale->SetStretch(EStretch::ScaleToFit);
		CardScale->SetVisibility(ESlateVisibility::SelfHitTestInvisible);
		auto* CardSlot = L.Add<USizeBox>(TEXT("PreviewCardSlot"));
		CardSlot->SetWidthOverride(162);
		CardSlot->SetHeightOverride(226);
		CardScale->SetContent(CardSlot);
		L.Place(Canvas, *CardScale, {188, 222}, {268, 312});

		L.Place(Canvas, *L.Text(NAME_None, 27, TEXT("配置房间"), DarkInk), {647, 177}, {280, 39});
		const auto Choices = [&](FName Name, const TCHAR* Caption, double Top, double Height, FName HeadingName = NAME_None)
		{
			L.Place(Canvas, *L.Text(HeadingName, 18, Caption, DarkInk), {647, Top}, {340, 27});
			auto* Wrap = L.Add<UWrapBox>(Name);
			Wrap->SetInnerSlotPadding({4, 4});
			auto* Scroll = L.Add<UScrollBox>();
			Scroll->AddChild(Wrap);
			L.Place(Canvas, *Scroll, {647, Top + 28}, {340, Height});
		};
		Choices(TEXT("DefinitionChoices"), TEXT("建筑类型"), 226, 108);
		Choices(TEXT("ColorChoices"), TEXT("颜色"), 369, 54);
		Choices(TEXT("RarityChoices"), TEXT("稀有度"), 460, 76, TEXT("RarityHeading"));
		L.Place(Canvas, *L.Text(TEXT("StatusText"), 18), {56, 613}, {682, 52});
		L.Place(Canvas, *L.Footer(TEXT("CancelButton"), TEXT("取消"), false), {744, 606}, {119, 54});
		L.Place(Canvas, *L.Footer(TEXT("ConfirmButton"), TEXT("确认"), true), {863, 606}, {157, 54});

		auto* Option = L.Add<UButton>(TEXT("OptionStyleTemplate"));
		L.Style(*Option, TEXT("Settings/T_ButtonSecondary"), TEXT("Settings/T_ButtonPrimary"), TEXT("Settings/T_ButtonPrimary"),
			TEXT("Settings/T_ButtonPrimary"), {32, 32}, FMargin(.25f), FMargin(9, 3));
		Option->SetVisibility(ESlateVisibility::Collapsed);
		Option->SetContent(L.Text(TEXT("OptionTextTemplate"), 16, TEXT(""), Ink));
		L.Place(Canvas, *Option, {0, 0}, {0, 0});
		auto* Color = L.Add<UButton>(TEXT("ColorStyleTemplate"));
		L.Style(*Color, TEXT("Workshop/T_ColorChip_Normal"), TEXT("Workshop/T_ColorChip_Hover"),
			TEXT("Workshop/T_ColorChip_Selected"), TEXT("Workshop/T_ColorChip_Selected"), {63, 42}, FMargin(.22f), FMargin(7, 4));
		Color->SetVisibility(ESlateVisibility::Collapsed);
		L.Place(Canvas, *Color, {0, 0}, {0, 0});

		// 常驻待获取按钮和工坊分别命中，隐藏其中一个不会改变另一方的定位。
		auto* Root = CastChecked<UCanvasPanel>(L.Tree.RootWidget);
		auto* Claim = L.Add<UButton>(TEXT("ClaimButton"));
		L.WorkshopStyle(*Claim, TEXT("Confirm"), {104, 48}, FMargin(.27f));
		Claim->SetContent(L.Centered(TEXT("ClaimLabel"), 19, TEXT("获取"), DarkInk));
		auto* ClaimSlot = Root->AddChildToCanvas(Claim);
		ClaimSlot->SetAnchors(FAnchors(.5f, .80f));
		ClaimSlot->SetAlignment({.5f, .5f});
		ClaimSlot->SetSize({300, 56});
	}

	void BuildSettings(FLayout& L)
	{
		auto& Canvas = L.Modal({1199, 813}, TEXT("FortressPanel"), FAnchors(.035f, .04f, .965f, .96f));
		L.Art(Canvas, TEXT("Settings/T_MainFrameBase"), {0, 0}, {1199, 813});
		L.Art(Canvas, TEXT("Settings/T_GearCrest"), {525, 0}, {147, 160});
		L.Art(Canvas, TEXT("Settings/T_TitleRuleLeft"), {364, 194}, {114, 14});
		L.Art(Canvas, TEXT("Settings/T_TitleRuleRight"), {720, 194}, {114, 14});
		L.Place(Canvas, *L.Centered(NAME_None, 43, TEXT("游戏设置"), Gold), {478, 164}, {242, 76});
		const auto Section = [&](double Left, FName Name, const TCHAR* Title, FName KeyName)
		{
			L.Art(Canvas, TEXT("Settings/T_SectionPanel"), {Left, 265}, {516, 387});
			L.Art(Canvas, TEXT("Settings/T_SectionHeaderRule"), {Left + 26, 374}, {465, 4});
			auto* Mode = L.Add<UButton>(Name);
			L.Style(*Mode, TEXT("Settings/T_ButtonSecondary"), TEXT("Settings/T_ButtonPrimary"), TEXT("Settings/T_ButtonPrimary"),
				TEXT("Settings/T_ButtonPrimary"), {365, 70}, FMargin(.25f));
			Mode->SetContent(L.Centered(NAME_None, 27, Title, Ink));
			L.Place(Canvas, *Mode, {Left + 54, 291}, {408, 66});
			L.Place(Canvas, *L.Centered(KeyName, 24), {Left + 39, 415}, {438, 171});
		};
		Section(66, TEXT("ClassicButton"), TEXT("经典模式（MC）"), TEXT("ClassicKeys"));
		Section(616, TEXT("DesignButton"), TEXT("设计模式（动物园之星）"), TEXT("DesignKeys"));
		L.Art(Canvas, TEXT("Settings/T_FooterRule"), {66, 677}, {1066, 6});
		L.Place(Canvas, *L.Footer(TEXT("CloseButton"), TEXT("返回游戏"), true), {472, 704}, {254, 66});
	}

	void BuildRewardChoice(FLayout& L)
	{
		auto& Canvas = L.RewardFrame(TEXT("战斗奖励"));
		const auto Icon = [&](const TCHAR* Key, FName Name = NAME_None)
		{
			const FVector2D Source = L.Palette.SourceSize(Key);
			return L.Image(Key, Source * (63.0 / Source.GetMax()), Name);
		};
		// 预览展示正式配置的基础金币，运行时标签读取导演配置。
		L.Place(Canvas, *L.Reward(TEXT("GoldButton"), TEXT("GoldLabel"), TEXT("金币 +60"),
			*Icon(TEXT("Resources/T_GoldCoins"))), {28, 205}, {549, 112});
		L.Place(Canvas, *L.Reward(TEXT("HealingButton"), TEXT("HealingLabel"), TEXT("主塔回血"),
			*Icon(TEXT("Resources/T_TowerBalloons"), TEXT("HealingIcon"))), {28, 331}, {549, 112});
		L.Place(Canvas, *L.Reward(TEXT("CopyButton"), TEXT("CopyLabel"), TEXT("随机复制 1 张场上功能建筑"),
			*L.IconStates(TEXT("CopyIconStates"), TEXT("Resources/T_RoomHouse"))), {28, 457}, {549, 112});
		L.Place(Canvas, *L.Centered(TEXT("FailureText"), 22), {45, 600}, {515, 96});
	}

	void BuildTutorialReward(FLayout& L)
	{
		auto& Canvas = L.RewardFrame(TEXT("战斗奖励"));
		auto* Choices = L.Add<UVerticalBox>(TEXT("Choices"));
		const auto Reward = [&](FName Name, const TCHAR* Label, const TCHAR* Key)
		{
			const FVector2D Source = L.Palette.SourceSize(Key);
			auto* Icon = L.Image(Key, Source * (62.0 / Source.GetMax()));
			auto* Slot = Choices->AddChildToVerticalBox(L.Reward(Name, NAME_None, Label, *Icon));
			Slot->SetPadding(FMargin(0, 0, 0, 12));
			Slot->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
		};
		// 教程第一项只显示基础金币，实际可领的复制奖励仍是第三项。
		Reward(TEXT("GoldButton"), TEXT("金币 +60"), TEXT("Resources/T_GoldCoins"));
		Reward(TEXT("HealingButton"), TEXT("主塔回血"), TEXT("Resources/T_TowerBalloons"));
		Reward(TEXT("CopyButton"), TEXT("获得复制的随机功能房间"), TEXT("Resources/T_RoomHouse"));
		L.Place(Canvas, *Choices, {28, 205}, {549, 375});
		auto* Card = L.Add<UButton>(TEXT("CardButton"));
		UCastleShopWBPBuilderLibrary::ConfigureTransparentButton(Card, false);
		Card->SetVisibility(ESlateVisibility::Collapsed);
		L.Place(Canvas, *Card, {176, 215}, {253, 370});
	}

	void BuildTowerReward(FLayout& L)
	{
		auto& Canvas = L.RewardFrame(TEXT("主塔升级奖励"));
		auto* Rows = L.Add<UScrollBox>(TEXT("RewardRows"));
		L.Place(Canvas, *Rows, {32, 212}, {541, 450});
		L.Place(Canvas, *L.Footer(TEXT("ContinueButton"), TEXT("继续"), true), {200, 680}, {205, 62});
		auto* Template = L.Add<UButton>(TEXT("RewardButtonTemplate"));
		L.RowStyle(*Template);
		Template->SetVisibility(ESlateVisibility::Collapsed);
		Template->SetContent(L.Centered(TEXT("RewardTextTemplate"), 23));
		L.Place(Canvas, *Template, {0, 0}, {0, 0});
		// 图标都由 WBP 提供，运行时行按奖励类型复用相应的透明插画。
		L.Place(Canvas, *L.Image(TEXT("Resources/T_GoldCoins"), {52, 41}, TEXT("PathRewardIcon")), {0, 0}, {0, 0});
		L.Place(Canvas, *L.Image(TEXT("Resources/T_CastleCrest"), {48, 55}, TEXT("NPCRewardIcon")), {0, 0}, {0, 0});
		L.Place(Canvas, *L.Image(TEXT("Resources/T_RoomHouse"), {53, 53}, TEXT("RoomRewardIcon")), {0, 0}, {0, 0});
	}

	void BuildGuide(FLayout& L, bool bBook)
	{
		auto& Canvas = L.Modal({1060, 655}, TEXT("FortressPanel"), FAnchors(.045f, .05f, .955f, .95f));
		L.WorkshopFrame(Canvas, {0, 0}, {1060, 655});
		L.Place(Canvas, *L.Centered(TEXT("EntryTitle"), 35, TEXT(""), Gold), {89, 46}, {882, 64});
		auto* Picture = L.Add<UScaleBox>();
		Picture->SetStretch(EStretch::ScaleToFit);
		Picture->SetContent(L.Add<UImage>(TEXT("Illustration")));
		L.Place(Canvas, *Picture, {250, 124}, {560, 247});
		auto* Description = L.Add<UScrollBox>();
		Description->AddChild(L.Text(TEXT("EntryDescription"), 24));
		L.Place(Canvas, *Description, {87, 390}, {886, 143});
		if (bBook)
		{
			L.Place(Canvas, *L.Centered(TEXT("EmptyMessage"), 27, TEXT("尚未收录词条")), {230, 266}, {600, 55});
			L.Place(Canvas, *L.IconButton(TEXT("PreviousButton"), TEXT("Step"), TEXT("Workshop/T_ArrowLeft"), {55, 54}),
				{377, 556}, {55, 54});
			L.Place(Canvas, *L.Centered(TEXT("PageStatus"), 20), {441, 568}, {178, 40});
			L.Place(Canvas, *L.IconButton(TEXT("NextButton"), TEXT("Step"), TEXT("Workshop/T_ArrowRight"), {55, 54}),
				{628, 556}, {55, 54});
		}
		L.Place(Canvas, *L.IconButton(TEXT("CloseButton"), TEXT("Close"), TEXT("Workshop/T_Close"), {46, 46}),
			{972, 34}, {46, 46});
	}

	/** 操作手册布局辅助器，避免泛型 Lambda 语法在不同编译器下产生差异。 */
	struct FHandbookLayout
	{
		UWidgetTree& Tree;

		template<class T>
		T* Add(const FName Name = NAME_None)
		{
			return Tree.ConstructWidget<T>(T::StaticClass(), Name);
		}
	};

	/** 按 1920×1080 操作手册切图与经 C++ 实测核对的键位表，构建五页纯表现 WBP_CastleGuideBook。 */
	void BuildControlsHandbook(UWidgetTree& Tree, const FHandbookPalette& Palette)
	{
		FHandbookLayout H{Tree};
		const FLinearColor TitleIvory = SRGB(248, 237, 212);
		const FLinearColor TabTextNormal = SRGB(226, 214, 188);
		const FLinearColor TabTextSelected = SRGB(255, 246, 222);
		const FLinearColor ParchmentHeading = SRGB(56, 38, 22);
		const FLinearColor ParchmentBody = SRGB(50, 35, 20);
		const FLinearColor ParchmentMuted = SRGB(122, 92, 60);
		const FLinearColor KeycapTextColor = SRGB(44, 32, 18);
		const FLinearColor ClassicTagColor = SRGB(148, 86, 22);
		const FLinearColor DesignTagColor = SRGB(34, 112, 118);
		const FLinearColor SectionRuleColor = SRGB(176, 134, 72, 0.80f);
		const FLinearColor RowRuleColor = SRGB(188, 152, 98, 0.45f);
		const FLinearColor TableHeaderTint = SRGB(222, 192, 136, 0.48f);

		auto Place = [](UCanvasPanel& Canvas, UWidget& Child, const FVector2D Pos, const FVector2D Size)
		{
			auto* Slot = Canvas.AddChildToCanvas(&Child);
			Slot->SetPosition(Pos);
			Slot->SetSize(Size);
		};
		auto AnchorFull = [](UCanvasPanel& Canvas, UWidget& Child, const FAnchors& Anchors)
		{
			auto* Slot = Canvas.AddChildToCanvas(&Child);
			Slot->SetAnchors(Anchors);
			Slot->SetOffsets(FMargin(0));
		};
		auto MakeText = [&](const FName Name, const int32 FontSize, const TCHAR* Value, const FLinearColor Color,
			const bool bAutoWrap = false, const ETextJustify::Type Justify = ETextJustify::Left) -> UTextBlock*
		{
			auto* Label = H.Add<UTextBlock>(Name);
			Label->SetText(FText::FromString(Value));
			Label->SetFont(FSlateFontInfo(Palette.Font, FontSize, TEXT("Regular")));
			Label->SetColorAndOpacity(FSlateColor(Color));
			Label->SetAutoWrapText(bAutoWrap);
			Label->SetJustification(Justify);
			Label->SetVisibility(ESlateVisibility::HitTestInvisible);
			return Label;
		};
		auto MakeImage = [&](const TCHAR* Key, const FName Name = NAME_None, const FVector2D* OverrideSize = nullptr) -> UImage*
		{
			auto* Widget = H.Add<UImage>(Name);
			Widget->SetBrush(Palette.Brush(Key, OverrideSize));
			Widget->SetVisibility(ESlateVisibility::HitTestInvisible);
			return Widget;
		};
		auto MakeRule = [&](const double Height, const FLinearColor Color) -> UWidget*
		{
			auto* Box = H.Add<USizeBox>();
			Box->SetHeightOverride(Height);
			auto* Line = H.Add<UBorder>();
			Line->SetPadding(FMargin(0));
			FSlateBrush Solid;
			Solid.DrawAs = ESlateBrushDrawType::Image;
			Solid.TintColor = FSlateColor(Color);
			Line->SetBrush(Solid);
			Line->SetVisibility(ESlateVisibility::HitTestInvisible);
			Box->SetContent(Line);
			return Box;
		};

		// 键位描述使用 "|" 分隔令牌：特殊标记 "/","+"、模式标记 "经典","设计"、说明文本 "+ 拖动" 分别渲染，其余生成键帽。
		auto MakeKeyStrip = [&](const TCHAR* TokenSpec, const bool bAlignRight) -> UHorizontalBox*
		{
			auto* Row = H.Add<UHorizontalBox>();
			Row->SetVisibility(ESlateVisibility::HitTestInvisible);
			TArray<FString> Tokens;
			FString(TokenSpec).ParseIntoArray(Tokens, TEXT("|"), true);
			for (int32 Index = 0; Index < Tokens.Num(); ++Index)
			{
				const FString& Token = Tokens[Index];
				UWidget* Item = nullptr;
				FMargin Pad(Index == 0 ? 0.0f : 4.0f, 0.0f, 0.0f, 0.0f);
				if (Token == TEXT("/") || Token == TEXT("+"))
				{
					Item = MakeText(NAME_None, 11, *Token, ParchmentMuted);
					Pad = FMargin(5.0f, 0.0f, 1.0f, 0.0f);
				}
				else if (Token == TEXT("经典") || Token == TEXT("设计"))
				{
					Item = MakeText(NAME_None, 10, *Token, Token == TEXT("经典") ? ClassicTagColor : DesignTagColor);
					Pad = FMargin(4.0f, 0.0f, 2.0f, 0.0f);
				}
				else if (Token.StartsWith(TEXT("+ ")) || Token == TEXT("移动鼠标"))
				{
					if (Token == TEXT("移动鼠标"))
					{
						auto* CapBox = H.Add<USizeBox>();
						CapBox->SetMinDesiredHeight(26.0f);
						auto* CapBorder = H.Add<UBorder>();
						CapBorder->SetBrush(Palette.Brush(TEXT("Keycap_Wide")));
						CapBorder->SetPadding(FMargin(10.0f, 3.0f, 10.0f, 6.0f));
						CapBorder->SetHorizontalAlignment(HAlign_Center);
						CapBorder->SetVerticalAlignment(VAlign_Center);
						CapBorder->SetContent(MakeText(NAME_None, 10, *Token, KeycapTextColor, false, ETextJustify::Center));
						CapBox->SetContent(CapBorder);
						Item = CapBox;
					}
					else
					{
						Item = MakeText(NAME_None, 11, *Token, ParchmentMuted);
						Pad = FMargin(5.0f, 0.0f, 0.0f, 0.0f);
					}
				}
				else
				{
					// 单字符（例如 W/A/S/D/E/Q/[/]/←/→/O/P/T/F/R/G/B/0）用短键帽，其余多字符或中文键名用长键帽。
					// 键帽底板底部含 5 逻辑像素立体阴影边，底部留白需更大以保证字形居中于米白顶面。
					const bool bShort = Token.Len() == 1 && Token[0] < 0x3000;
					auto* CapBox = H.Add<USizeBox>();
					CapBox->SetMinDesiredHeight(26.0f);
					if (bShort) { CapBox->SetMinDesiredWidth(28.0f); }
					auto* CapBorder = H.Add<UBorder>();
					CapBorder->SetBrush(Palette.Brush(bShort ? TEXT("Keycap_Short") : TEXT("Keycap_Wide")));
					CapBorder->SetPadding(bShort ? FMargin(7.0f, 3.0f, 7.0f, 6.0f) : FMargin(10.0f, 3.0f, 10.0f, 6.0f));
					CapBorder->SetHorizontalAlignment(HAlign_Center);
					CapBorder->SetVerticalAlignment(VAlign_Center);
					CapBorder->SetContent(MakeText(NAME_None, 10, *Token, KeycapTextColor, false, ETextJustify::Center));
					CapBox->SetContent(CapBorder);
					Item = CapBox;
				}
				auto* Slot = Row->AddChildToHorizontalBox(Item);
				Slot->SetVerticalAlignment(VAlign_Center);
				Slot->SetPadding(Pad);
			}
			(void)bAlignRight;
			return Row;
		};

		struct FControlRowSpec
		{
			const TCHAR* Action;
			const TCHAR* Keys;
			const TCHAR* Note;
		};
		auto MakeGroupColumn = [&](const TCHAR* GroupTitle, TConstArrayView<FControlRowSpec> Rows) -> UVerticalBox*
		{
			auto* Column = H.Add<UVerticalBox>();
			Column->SetVisibility(ESlateVisibility::HitTestInvisible);
			auto* TitleSlot = Column->AddChildToVerticalBox(MakeText(NAME_None, 15, GroupTitle, ParchmentHeading));
			TitleSlot->SetPadding(FMargin(0.0f, 0.0f, 0.0f, 6.0f));
			auto* RuleSlot = Column->AddChildToVerticalBox(MakeRule(1.5, SectionRuleColor));
			RuleSlot->SetPadding(FMargin(0.0f, 0.0f, 0.0f, 6.0f));

			for (int32 Index = 0; Index < Rows.Num(); ++Index)
			{
				const FControlRowSpec& Spec = Rows[Index];
				auto* ItemBox = H.Add<UVerticalBox>();
				ItemBox->SetVisibility(ESlateVisibility::HitTestInvisible);

				auto* TopLine = H.Add<UHorizontalBox>();
				TopLine->SetVisibility(ESlateVisibility::HitTestInvisible);
				auto* ActionSlot = TopLine->AddChildToHorizontalBox(MakeText(NAME_None, 13, Spec.Action, ParchmentBody, true));
				ActionSlot->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
				ActionSlot->SetVerticalAlignment(VAlign_Center);
				auto* KeysSlot = TopLine->AddChildToHorizontalBox(MakeKeyStrip(Spec.Keys, true));
				KeysSlot->SetVerticalAlignment(VAlign_Center);
				KeysSlot->SetHorizontalAlignment(HAlign_Right);
				KeysSlot->SetPadding(FMargin(8.0f, 0.0f, 0.0f, 0.0f));
				ItemBox->AddChildToVerticalBox(TopLine);

				if (Spec.Note && Spec.Note[0] != TEXT('\0'))
				{
					auto* NoteSlot = ItemBox->AddChildToVerticalBox(MakeText(NAME_None, 10, Spec.Note, ParchmentMuted, true));
					NoteSlot->SetPadding(FMargin(0.0f, 3.0f, 0.0f, 0.0f));
				}

				auto* RowSlot = Column->AddChildToVerticalBox(ItemBox);
				RowSlot->SetPadding(FMargin(0.0f, 5.0f, 0.0f, 6.0f));
				if (Index + 1 < Rows.Num())
				{
					Column->AddChildToVerticalBox(MakeRule(1.0, RowRuleColor));
				}
			}
			return Column;
		};

		auto MakeTwoColumnSection = [&](const TCHAR* LeftTitle, TConstArrayView<FControlRowSpec> LeftRows,
			const TCHAR* RightTitle, TConstArrayView<FControlRowSpec> RightRows) -> UHorizontalBox*
		{
			auto* Split = H.Add<UHorizontalBox>();
			Split->SetVisibility(ESlateVisibility::HitTestInvisible);
			auto* LeftSlot = Split->AddChildToHorizontalBox(MakeGroupColumn(LeftTitle, LeftRows));
			LeftSlot->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
			LeftSlot->SetPadding(FMargin(0.0f, 0.0f, 12.0f, 0.0f));
			auto* RightSlot = Split->AddChildToHorizontalBox(MakeGroupColumn(RightTitle, RightRows));
			RightSlot->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
			RightSlot->SetPadding(FMargin(12.0f, 0.0f, 0.0f, 0.0f));
			return Split;
		};

		// 1. 根画布、全屏暗色遮罩与外围点击关闭层。
		auto* Root = H.Add<UCanvasPanel>(TEXT("HandbookRoot"));
		Root->SetVisibility(ESlateVisibility::SelfHitTestInvisible);
		Tree.RootWidget = Root;

		auto* Scrim = MakeImage(TEXT("Scrim"), TEXT("ScrimBackdrop"));
		AnchorFull(*Root, *Scrim, FAnchors(0.0f, 0.0f, 1.0f, 1.0f));

		auto* BackdropClose = H.Add<UButton>(TEXT("BackdropCloseButton"));
		UCastleShopWBPBuilderLibrary::ConfigureTransparentButton(BackdropClose, false);
		AnchorFull(*Root, *BackdropClose, FAnchors(0.0f, 0.0f, 1.0f, 1.0f));

		// 2. 居中缩放框架（1920×1080 下为精确 1272×789，小视口自动等比缩小不裁切）。
		auto* Scale = H.Add<UScaleBox>();
		Scale->SetStretch(EStretch::ScaleToFit);
		Scale->SetStretchDirection(EStretchDirection::DownOnly);
		Scale->SetVisibility(ESlateVisibility::SelfHitTestInvisible);
		AnchorFull(*Root, *Scale, FAnchors(0.03f, 0.04f, 0.97f, 0.96f));

		auto* Shell = H.Add<UBorder>(TEXT("HandbookPanel"));
		Shell->SetPadding(FMargin(0));
		Shell->SetVisibility(ESlateVisibility::Visible);
		FSlateBrush EmptyBrush;
		EmptyBrush.DrawAs = ESlateBrushDrawType::NoDrawType;
		Shell->SetBrush(EmptyBrush);

		auto* FrameSize = H.Add<USizeBox>();
		FrameSize->SetWidthOverride(1272.0f);
		FrameSize->SetHeightOverride(789.0f);
		auto* Canvas = H.Add<UCanvasPanel>();
		Canvas->SetVisibility(ESlateVisibility::SelfHitTestInvisible);
		FrameSize->SetContent(Canvas);
		Shell->SetContent(FrameSize);
		auto* ScaleSlot = CastChecked<UScaleBoxSlot>(Scale->AddChild(Shell));
		ScaleSlot->SetHorizontalAlignment(HAlign_Center);
		ScaleSlot->SetVerticalAlignment(VAlign_Center);

		// 3. 深青底板、金属外框、标题装饰与关闭按钮（坐标相对面板左上角 324, 145.5）。
		Place(*Canvas, *MakeImage(TEXT("Frame_Fill")), {0.0, 0.0}, {1272.0, 789.0});
		Place(*Canvas, *MakeImage(TEXT("Frame_Rim")), {0.0, 0.0}, {1272.0, 789.0});
		Place(*Canvas, *MakeImage(TEXT("Title_Rule_Left")), {428.0, 52.0}, {113.0, 15.0});
		Place(*Canvas, *MakeText(TEXT("HandbookTitle"), 26, TEXT("操作手册"), TitleIvory, false, ETextJustify::Center),
			{541.0, 34.0}, {190.0, 48.0});
		Place(*Canvas, *MakeImage(TEXT("Title_Rule_Right")), {731.0, 52.0}, {113.0, 15.0});

		auto* CloseBtn = H.Add<UButton>(TEXT("CloseButton"));
		{
			FButtonStyle CloseStyle = CloseBtn->GetStyle();
			CloseStyle.SetNormal(Palette.Brush(TEXT("Close_Normal")));
			CloseStyle.SetHovered(Palette.Brush(TEXT("Close_Hover")));
			CloseStyle.SetPressed(Palette.Brush(TEXT("Close_Pressed")));
			CloseStyle.SetDisabled(Palette.Brush(TEXT("Close_Normal")));
			CloseStyle.SetNormalPadding(FMargin(0));
			CloseStyle.SetPressedPadding(FMargin(0));
			CloseBtn->SetBackgroundColor(FLinearColor::White);
			CloseBtn->SetStyle(CloseStyle);
			const FVector2D IconSize(28.0, 28.0);
			CloseBtn->SetContent(MakeImage(TEXT("Close_Icon"), NAME_None, &IconSize));
			CloseBtn->SetToolTipText(INVTEXT("关闭手册"));
		}
		Place(*Canvas, *CloseBtn, {1174.0, 38.0}, {46.0, 46.0});

		// 4. 隐藏的页签常态/选中态样式模板（供 C++ 切页签复用，同时将全部四态切图写入 WBP 强引用链）。
		auto MakeTabStyle = [&](const bool bSelected) -> FButtonStyle
		{
			FButtonStyle Style;
			if (bSelected)
			{
				const FSlateBrush SelectedBrush = Palette.Brush(TEXT("Tab_Selected"));
				Style.SetNormal(SelectedBrush);
				Style.SetHovered(SelectedBrush);
				Style.SetPressed(SelectedBrush);
				Style.SetDisabled(SelectedBrush);
			}
			else
			{
				Style.SetNormal(Palette.Brush(TEXT("Tab_Normal")));
				Style.SetHovered(Palette.Brush(TEXT("Tab_Hover")));
				Style.SetPressed(Palette.Brush(TEXT("Tab_Pressed")));
				Style.SetDisabled(Palette.Brush(TEXT("Tab_Normal")));
			}
			Style.SetNormalPadding(FMargin(14.0f, 0.0f, 10.0f, 0.0f));
			Style.SetPressedPadding(FMargin(14.0f, 1.0f, 10.0f, 0.0f));
			return Style;
		};
		const FButtonStyle NormalTabStyle = MakeTabStyle(false);
		const FButtonStyle SelectedTabStyle = MakeTabStyle(true);

		auto* NormalTemplate = H.Add<UButton>(TEXT("TabNormalStyleTemplate"));
		NormalTemplate->SetStyle(NormalTabStyle);
		NormalTemplate->SetVisibility(ESlateVisibility::Collapsed);
		Place(*Canvas, *NormalTemplate, {0.0, 0.0}, {0.0, 0.0});

		auto* SelectedTemplate = H.Add<UButton>(TEXT("TabSelectedStyleTemplate"));
		SelectedTemplate->SetStyle(SelectedTabStyle);
		SelectedTemplate->SetVisibility(ESlateVisibility::Collapsed);
		Place(*Canvas, *SelectedTemplate, {0.0, 0.0}, {0.0, 0.0});

		// 5. 左侧五个章节页签按钮。
		struct FTabSpec
		{
			const TCHAR* ButtonName;
			const TCHAR* LabelName;
			const TCHAR* IconKey;
			const TCHAR* Caption;
		};
		const FTabSpec TabSpecs[] = {
			{TEXT("TabBasicsButton"), TEXT("TabBasicsLabel"), TEXT("Icon_guide"), TEXT("基础操作")},
			{TEXT("TabBuildButton"), TEXT("TabBuildLabel"), TEXT("Icon_route"), TEXT("建造与巡逻")},
			{TEXT("TabBattleButton"), TEXT("TabBattleLabel"), TEXT("Icon_battle"), TEXT("战斗")},
			{TEXT("TabShopButton"), TEXT("TabShopLabel"), TEXT("Icon_shop"), TEXT("房间商店")},
			{TEXT("TabIslandsButton"), TEXT("TabIslandsLabel"), TEXT("Icon_island"), TEXT("空岛与教学")},
		};
		for (int32 Index = 0; Index < UE_ARRAY_COUNT(TabSpecs); ++Index)
		{
			const FTabSpec& Tab = TabSpecs[Index];
			auto* Button = H.Add<UButton>(Tab.ButtonName);
			Button->SetBackgroundColor(FLinearColor::White);
			Button->SetStyle(Index == 0 ? SelectedTabStyle : NormalTabStyle);
			auto* Content = H.Add<UHorizontalBox>();
			Content->SetVisibility(ESlateVisibility::HitTestInvisible);
			const FVector2D TabIconSize(24.0, 24.0);
			auto* IconSlot = Content->AddChildToHorizontalBox(MakeImage(Tab.IconKey, NAME_None, &TabIconSize));
			IconSlot->SetVerticalAlignment(VAlign_Center);
			auto* LabelSlot = Content->AddChildToHorizontalBox(MakeText(
				Tab.LabelName, 14, Tab.Caption, Index == 0 ? TabTextSelected : TabTextNormal));
			LabelSlot->SetVerticalAlignment(VAlign_Center);
			LabelSlot->SetPadding(FMargin(10.0f, 0.0f, 0.0f, 0.0f));
			auto* ButtonSlot = CastChecked<UButtonSlot>(Button->AddChild(Content));
			ButtonSlot->SetHorizontalAlignment(HAlign_Left);
			ButtonSlot->SetVerticalAlignment(VAlign_Center);
			Place(*Canvas, *Button, {43.0, 108.0 + Index * 61.0}, {196.0, 53.0});
		}

		// 6. 右侧羊皮纸底板与五页内容切换器。
		Place(*Canvas, *MakeImage(TEXT("Panel_Parchment")), {259.0, 106.0}, {970.0, 648.0});
		auto* Switcher = H.Add<UWidgetSwitcher>(TEXT("PageSwitcher"));
		Switcher->SetVisibility(ESlateVisibility::HitTestInvisible);
		Place(*Canvas, *Switcher, {308.0, 138.0}, {872.0, 584.0});

		// --- 第 1 页：基础操作（上方双模式对照表 + 下方两栏）---
		{
			auto* Page = H.Add<UVerticalBox>(TEXT("PageBasics"));
			Page->SetVisibility(ESlateVisibility::HitTestInvisible);

			// 对照表头
			auto* HeaderBg = H.Add<UBorder>();
			FSlateBrush HeaderBrush;
			HeaderBrush.DrawAs = ESlateBrushDrawType::Image;
			HeaderBrush.TintColor = FSlateColor(TableHeaderTint);
			HeaderBg->SetBrush(HeaderBrush);
			HeaderBg->SetPadding(FMargin(10.0f, 8.0f, 10.0f, 8.0f));
			auto* HeaderRow = H.Add<UHorizontalBox>();
			auto AddColBox = [&](UHorizontalBox& Parent, const double Width, UWidget* Child)
			{
				auto* Box = H.Add<USizeBox>();
				Box->SetWidthOverride(Width);
				Box->SetContent(Child);
				auto* Slot = Parent.AddChildToHorizontalBox(Box);
				Slot->SetVerticalAlignment(VAlign_Center);
			};
			AddColBox(*HeaderRow, 224.0, MakeText(NAME_None, 14, TEXT("操作"), ParchmentHeading));
			auto MakeModeHeader = [&](const TCHAR* Title, const FName SubName, const TCHAR* SubText) -> UVerticalBox*
			{
				auto* Stack = H.Add<UVerticalBox>();
				Stack->AddChildToVerticalBox(MakeText(NAME_None, 14, Title, ParchmentHeading));
				auto* SubSlot = Stack->AddChildToVerticalBox(MakeText(SubName, 10, SubText, ParchmentMuted));
				SubSlot->SetPadding(FMargin(0.0f, 2.0f, 0.0f, 0.0f));
				return Stack;
			};
			AddColBox(*HeaderRow, 314.0, MakeModeHeader(TEXT("经典模式"), TEXT("ClassicModeSubtitle"), TEXT("中心准星瞄准")));
			AddColBox(*HeaderRow, 314.0, MakeModeHeader(TEXT("设计模式"), TEXT("DesignModeSubtitle"), TEXT("自由光标瞄准")));
			HeaderBg->SetContent(HeaderRow);
			Page->AddChildToVerticalBox(HeaderBg);
			Page->AddChildToVerticalBox(MakeRule(1.5, SectionRuleColor));

			struct FCompareRowSpec
			{
				const TCHAR* Action;
				const TCHAR* ClassicKeys;
				const TCHAR* DesignKeys;
			};
			const FCompareRowSpec CompareRows[] = {
				{TEXT("水平飞行"), TEXT("W|A|S|D"), TEXT("W|A|S|D")},
				{TEXT("上升"), TEXT("空格"), TEXT("E")},
				{TEXT("下降"), TEXT("左 Ctrl"), TEXT("Q")},
				{TEXT("转动视角"), TEXT("移动鼠标"), TEXT("鼠标中键|+ 拖动")},
				{TEXT("放置与主交互"), TEXT("鼠标右键"), TEXT("鼠标左键")},
				{TEXT("打开建筑拆除菜单"), TEXT("鼠标左键"), TEXT("鼠标右键")},
			};
			for (int32 Index = 0; Index < UE_ARRAY_COUNT(CompareRows); ++Index)
			{
				const FCompareRowSpec& Row = CompareRows[Index];
				auto* Line = H.Add<UHorizontalBox>();
				Line->SetVisibility(ESlateVisibility::HitTestInvisible);
				auto* LineWrap = H.Add<UBorder>();
				LineWrap->SetBrush(EmptyBrush);
				LineWrap->SetPadding(FMargin(10.0f, 6.0f, 10.0f, 6.0f));
				AddColBox(*Line, 224.0, MakeText(NAME_None, 13, Row.Action, ParchmentBody));
				AddColBox(*Line, 314.0, MakeKeyStrip(Row.ClassicKeys, false));
				AddColBox(*Line, 314.0, MakeKeyStrip(Row.DesignKeys, false));
				LineWrap->SetContent(Line);
				Page->AddChildToVerticalBox(LineWrap);
				Page->AddChildToVerticalBox(MakeRule(1.0, RowRuleColor));
			}

			const FControlRowSpec FlightRows[] = {
				{TEXT("调节飞行速度"), TEXT("[|]"), TEXT("左中括号减速，右中括号加速。")},
				{TEXT("切换全屏"), TEXT("F11|/|Alt|+|Enter"), TEXT("适用于独立游戏窗口。")},
				{TEXT("开始前选择操作模式"), TEXT("←|→"), TEXT("Enter 或空格确认，Esc 返回。")},
			};
			const FControlRowSpec UIRows[] = {
				{TEXT("暂时显示 HUD 光标"), TEXT("左 Alt"), TEXT("经典模式按住时可点问号、齿轮、主菜单和卡槽。")},
				{TEXT("打开或关闭操作设置"), TEXT("O"), TEXT("也可点左下角齿轮切换操作模式。")},
				{TEXT("关闭弹窗"), TEXT("Esc"), TEXT("可关闭手册、操作设置或建筑拆除菜单。")},
			};
			auto* BottomSlot = Page->AddChildToVerticalBox(MakeTwoColumnSection(TEXT("飞行与窗口"), FlightRows, TEXT("界面"), UIRows));
			BottomSlot->SetPadding(FMargin(0.0f, 16.0f, 0.0f, 0.0f));
			Switcher->AddChild(Page);
		}

		// --- 第 2 页：建造与巡逻（已核对 CastlePatrolRoute：楼板或地面）---
		{
			const FControlRowSpec BuildRows[] = {
				{TEXT("选择建筑卡"), TEXT("1–9|0"), TEXT("对应建造栏第 1 到第 10 格；也可左键点有牌的卡槽。")},
				{TEXT("切换相邻建筑卡"), TEXT("滚轮↑|滚轮↓"), TEXT("向上选前一张，向下选后一张。")},
				{TEXT("放置选中的建筑卡"), TEXT("右键|经典|/|左键|设计"), TEXT("指向可放置的格子后点击。")},
				{TEXT("拆除并回收建筑"), TEXT("左键|经典|/|右键|设计"), TEXT("指向已建成建筑打开菜单，再点「拆除」。")},
			};
			const FControlRowSpec PatrolRows[] = {
				{TEXT("进入路径编辑"), TEXT("P"), TEXT("正式局再次按 P 取消草稿；教学中再次按 P 提交。")},
				{TEXT("添加路径点"), TEXT("右键|经典|/|左键|设计"), TEXT("指向可通行的建筑楼板或地面后点击。")},
				{TEXT("撤回最后一个路径点"), TEXT("Backspace"), TEXT("也可点击右下角撤回按钮。")},
				{TEXT("提交巡逻路线"), TEXT("Enter"), TEXT("")},
				{TEXT("清空路线"), TEXT("Delete"), TEXT("清空草稿和当前共享路线，NPC 停止巡逻。")},
			};
			auto* Page = MakeTwoColumnSection(TEXT("建造"), BuildRows, TEXT("巡逻路径"), PatrolRows);
			Switcher->AddChild(Page);
		}

		// --- 第 3 页：战斗 ---
		{
			const FControlRowSpec BattleRows[] = {
				{TEXT("暂停或继续战斗"), TEXT("T"), TEXT("再次按下恢复战斗。")},
				{TEXT("切换战斗速度"), TEXT("F"), TEXT("在 1× 和 2× 之间切换。")},
				{TEXT("重试"), TEXT("R"), TEXT("重开本局。")},
			};
			const FControlRowSpec TowerRows[] = {
				{TEXT("手动派兵"), TEXT("右键|经典|/|左键|设计"), TEXT("指向主塔点按派兵，按住可连续派兵。")},
				{TEXT("开启或关闭自动派兵"), TEXT("G"), TEXT("仅在主塔出兵会话期间可用。")},
				{TEXT("击破补给气球"), TEXT("右键|经典|/|左键|设计"), TEXT("指向气球点击，使它投下货箱。")},
			};
			auto* Page = MakeTwoColumnSection(TEXT("战斗控制"), BattleRows, TEXT("主塔与补给"), TowerRows);
			Switcher->AddChild(Page);
		}

		// --- 第 4 页：房间商店 ---
		{
			const FControlRowSpec ShopKeyRows[] = {
				{TEXT("打开或关闭房间商店"), TEXT("B"), TEXT("在允许交易的阶段使用。")},
				{TEXT("刷新商品"), TEXT("R"), TEXT("在商店内刷新货架。")},
				{TEXT("购买对应槽位的商品"), TEXT("1–6"), TEXT("从左到右对应六个商品槽。")},
				{TEXT("出售对应备战席的卡牌"), TEXT("Shift|+|1–9|0"), TEXT("数字 0 对应第 10 格。")},
			};
			const FControlRowSpec ShopMouseRows[] = {
				{TEXT("购买或查看商品"), TEXT("鼠标左键"), TEXT("短点商品卡购买，按住拖动可查看 3D 卡面。")},
				{TEXT("出售备战席卡牌"), TEXT("拖动左键|/|鼠标右键"), TEXT("左键拖入出售区，或右键点备战席卡牌。")},
				{TEXT("透视城堡"), TEXT("按住左键"), TEXT("按住「透视」按钮暂时收起商店操作台。")},
			};
			auto* Page = MakeTwoColumnSection(TEXT("商店快捷键"), ShopKeyRows, TEXT("鼠标操作"), ShopMouseRows);
			Switcher->AddChild(Page);
		}

		// --- 第 5 页：空岛与教学（已核对 CastleGambleSkyIsland::TryRetractLastIslandPlacement）---
		{
			const FControlRowSpec IslandRows[] = {
				{TEXT("与岛上物件或房间门交互"), TEXT("E|经典|/|左键|设计"), TEXT("可操作空岛设施、离岛台或进入可用的房间门。")},
				{TEXT("在空岛微缩盘放置房间"), TEXT("右键|经典|/|左键|设计"), TEXT("选牌后指向允许放置的位置。")},
				{TEXT("撤回空岛微缩盘的放置"), TEXT("左键|经典|/|右键|设计"), TEXT("退回微缩盘上最近放置的房间。")},
				{TEXT("关闭轮盘面板"), TEXT("Esc"), TEXT("开转后需等结算结束。")},
				{TEXT("补全或推进教程对话"), TEXT("Enter|/|空格|/|左键"), TEXT("文字逐步出现时先补全，再按一次继续。分支选项用鼠标点击。")},
			};
			const FControlRowSpec PinballRows[] = {
				{TEXT("左右移动发射器"), TEXT("A|D"), TEXT("")},
				{TEXT("调整发射角度"), TEXT("←|→"), TEXT("")},
				{TEXT("投币发射"), TEXT("空格"), TEXT("也可按经典模式右键或设计模式左键。")},
				{TEXT("退出瞄准"), TEXT("Tab|/|Esc"), TEXT("经典模式也可按 E 退出。")},
			};
			auto* Page = MakeTwoColumnSection(TEXT("空岛与传送"), IslandRows, TEXT("NPC 弹珠机 · 瞄准时"), PinballRows);
			Switcher->AddChild(Page);
		}
	}

	void BuildBadge(FLayout& L)
	{
		auto& Canvas = L.Modal({795, 538}, TEXT("FortressPanel"), FAnchors(.045f, .05f, .955f, .95f));
		L.WorkshopFrame(Canvas, {0, 0}, {795, 538}, OuterSlice);
		L.Place(Canvas, *L.Centered(NAME_None, 32, TEXT("徽章替换"), Gold), {58, 32}, {679, 49});
		L.Place(Canvas, *L.Centered(TEXT("PendingBadgeLabel"), 22), {63, 89}, {669, 77});
		auto* Rows = L.Add<UVerticalBox>(TEXT("ReplaceSlots"));
		for (int32 Index = 0; Index < 6; ++Index)
		{
			auto* Button = L.Add<UButton>();
			L.RowStyle(*Button, {250, 38});
			// 徽章表示层直接读取 UButton 的文本子节点。
			Button->SetContent(L.Centered(NAME_None, 20));
			auto* Slot = Rows->AddChildToVerticalBox(Button);
			Slot->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
			Slot->SetPadding(FMargin(0, 0, 0, 3));
		}
		L.Place(Canvas, *Rows, {55, 171}, {685, 259});
		L.Place(Canvas, *L.Footer(TEXT("DiscardButton"), TEXT("舍弃新徽章"), false), {275, 444}, {245, 55});
	}

	void BuildDemolish(FLayout& L)
	{
		auto& Root = L.Root();
		auto* Panel = L.Add<UBorder>(TEXT("PopupPanel"));
		Panel->SetBrush(L.Palette.Brush(TEXT("Resources/T_TooltipBody"), {208, 290}, FMargin(.18f, .30f)));
		Panel->SetPadding(FMargin(20, 16));
		Panel->SetHorizontalAlignment(HAlign_Center);
		auto* Column = L.Add<UVerticalBox>();
		auto* Card = L.Add<USizeBox>(TEXT("BuildingCardSlot"));
		Card->SetWidthOverride(162);
		Card->SetHeightOverride(226);
		Column->AddChildToVerticalBox(Card)->SetHorizontalAlignment(HAlign_Center);
		Column->AddChildToVerticalBox(L.Footer(TEXT("DemolishButton"), TEXT("拆除"), false))->SetPadding(FMargin(0, 8, 0, 0));
		Panel->SetContent(Column);
		Root.AddChildToCanvas(Panel)->SetAutoSize(true);
	}

	// 保留立绘、正文及选项锚点，继续按钮迁移到根画布覆盖整个视口。
	bool StyleDialogue(UWidgetBlueprint& Asset, const FPalette& Palette)
	{
		FLayout L{*Asset.WidgetTree, Palette};
		auto* Root = Cast<UCanvasPanel>(Asset.WidgetTree->RootWidget);
		auto* Panel = Cast<UOverlay>(Asset.WidgetTree->FindWidget(TEXT("DialoguePanel")));
		auto* Border = Panel ? Cast<UBorder>(Panel->GetChildAt(0)) : nullptr;
		auto* Continue = Cast<UButton>(Asset.WidgetTree->FindWidget(TEXT("ContinueButton")));
		auto* Choices = Cast<UVerticalBox>(Asset.WidgetTree->FindWidget(TEXT("ChoiceContainer")));
		auto* ChoiceSlot = Choices ? Cast<UCanvasPanelSlot>(Choices->Slot) : nullptr;
		if (!Root || !Border || !Continue || Continue->GetContent() || !ChoiceSlot || Choices->GetParent() != Root
			|| (Continue->GetParent() != Panel && Continue->GetParent() != Root))
		{
			UE_LOG(LogMoving_Castle, Error, TEXT("%s 的根画布、对话底栏、继续按钮或选项层级无效。"), *Asset.GetPathName());
			return false;
		}
		if (Continue->GetParent() == Panel)
		{
			Continue->RemoveFromParent();
			Root->AddChildToCanvas(Continue);
		}
		auto* ContinueSlot = CastChecked<UCanvasPanelSlot>(Continue->Slot);
		ContinueSlot->SetAnchors(FAnchors(0, 0, 1, 1));
		ContinueSlot->SetOffsets(FMargin(0));
		ContinueSlot->SetAlignment(FVector2D::ZeroVector);
		ContinueSlot->SetAutoSize(false);
		// 点击区覆盖立绘和底栏。分支容器在它上方保有选项热区，容器空隙仍交给继续按钮处理。
		int32 VisualZOrder = 0;
		for (UWidget* Child : Root->GetAllChildren())
		{
			if (Child != Continue && Child != Choices)
			{
				VisualZOrder = FMath::Max(VisualZOrder, CastChecked<UCanvasPanelSlot>(Child->Slot)->GetZOrder());
			}
		}
		ContinueSlot->SetZOrder(VisualZOrder + 1);
		ChoiceSlot->SetZOrder(VisualZOrder + 2);
		UCastleShopWBPBuilderLibrary::ConfigureTransparentButton(Continue, false);
		if (auto* Existing = Cast<UOverlay>(Border->GetContent()); Existing && Existing->GetFName() == TEXT("FortressDialogueSkin"))
		{
			// 再次生成时直接更新两层笔刷，保留原正文和标题组件。
			auto* Fill = Cast<UImage>(Existing->GetChildAt(0));
			auto* Rim = Cast<UImage>(Existing->GetChildAt(1));
			auto* Template = Cast<UButton>(Asset.WidgetTree->FindWidget(TEXT("ChoiceButtonTemplate")));
			if (!Fill || !Rim || !Template || !Existing->GetChildAt(2))
			{
				UE_LOG(LogMoving_Castle, Error, TEXT("%s 的堡垒对话底栏结构不完整。"), *Asset.GetPathName());
				return false;
			}
			Fill->SetBrush(Palette.Brush(TEXT("Workshop/T_OuterFrameFill"), {650, 90}, OuterSlice));
			Rim->SetBrush(Palette.Brush(TEXT("Workshop/T_OuterFrameRim"), {650, 90}, OuterSlice));
			L.RowStyle(*Template);
			return true;
		}
		auto* Skin = L.Add<UOverlay>(TEXT("FortressDialogueSkin"));
		for (const TCHAR* Key : {TEXT("Workshop/T_OuterFrameFill"), TEXT("Workshop/T_OuterFrameRim")})
		{
			auto* Slot = Skin->AddChildToOverlay(L.Image(Key, {650, 90}, NAME_None, OuterSlice));
			Slot->SetHorizontalAlignment(HAlign_Fill);
			Slot->SetVerticalAlignment(VAlign_Fill);
		}
		// 在旧底板内承载切图与原正文。
		UWidget* Body = Border->GetContent();
		if (!Body)
		{
			UE_LOG(LogMoving_Castle, Error, TEXT("%s 的对话正文不可用。"), *Asset.GetPathName());
			return false;
		}
		Border->ClearChildren();
		auto* BodySlot = Skin->AddChildToOverlay(Body);
		BodySlot->SetHorizontalAlignment(HAlign_Fill);
		BodySlot->SetVerticalAlignment(VAlign_Fill);
		BodySlot->SetPadding(FMargin(28, 10));
		FSlateBrush Empty;
		Empty.DrawAs = ESlateBrushDrawType::NoDrawType;
		Border->SetBrush(Empty);
		Border->SetPadding(FMargin(0));
		Border->SetContent(Skin);
		auto* Template = L.Add<UButton>(TEXT("ChoiceButtonTemplate"));
		Template->SetVisibility(ESlateVisibility::Collapsed);
		L.RowStyle(*Template);
		Panel->AddChildToOverlay(Template);
		return true;
	}

	bool StyleGameOver(UWidgetBlueprint& Asset, const FPalette& Palette)
	{
		// 结算保留现有骷髅和重试两张图标，替换其背景与按钮状态。
		const auto* SkullSource = Cast<UImage>(Asset.WidgetTree->FindWidget(TEXT("SkullIcon")));
		const auto* RestartSource = Cast<UWidgetSwitcher>(Asset.WidgetTree->FindWidget(TEXT("RestartIconStates")));
		const auto* Resting = RestartSource ? Cast<UImage>(RestartSource->GetWidgetAtIndex(0)) : nullptr;
		const auto* Pressed = RestartSource ? Cast<UImage>(RestartSource->GetWidgetAtIndex(1)) : nullptr;
		if (!SkullSource || !Resting || !Pressed || !SkullSource->GetBrush().GetResourceObject()
			|| !Resting->GetBrush().GetResourceObject() || !Pressed->GetBrush().GetResourceObject())
		{
			UE_LOG(LogMoving_Castle, Error, TEXT("%s 缺少结算骷髅或重试双态图标。"), *Asset.GetPathName());
			return false;
		}
		const FSlateBrush SkullBrush = SkullSource->GetBrush();
		const FSlateBrush RestartBrushes[] = {Resting->GetBrush(), Pressed->GetBrush()};
		if (!Asset.WidgetTree->Rename(nullptr, GetTransientPackage(), REN_DontCreateRedirectors | REN_NonTransactional))
		{
			UE_LOG(LogMoving_Castle, Error, TEXT("%s 无法释放旧结算组件树。"), *Asset.GetPathName());
			return false;
		}
		Asset.WidgetTree = NewObject<UWidgetTree>(&Asset, TEXT("WidgetTree"), RF_Transactional);
		FLayout L{*Asset.WidgetTree, Palette};
		auto& Canvas = L.Modal({795, 538}, TEXT("FortressPanel"), FAnchors(.045f, .05f, .955f, .95f));
		L.WorkshopFrame(Canvas, {0, 0}, {795, 538}, OuterSlice);
		auto* Skull = L.Add<UImage>(TEXT("SkullIcon"));
		Skull->SetBrush(SkullBrush);
		Skull->SetVisibility(ESlateVisibility::HitTestInvisible);
		auto* Scale = L.Add<UScaleBox>();
		Scale->SetStretch(EStretch::ScaleToFit);
		Scale->SetContent(Skull);
		L.Place(Canvas, *Scale, {335, 55}, {125, 96});
		L.Place(Canvas, *L.Centered(TEXT("SummaryText"), 35, TEXT(""), Gold), {65, 165}, {665, 69});
		L.Place(Canvas, *L.Centered(TEXT("FailureText"), 24), {65, 250}, {665, 109});
		auto* States = L.Add<UWidgetSwitcher>(TEXT("RestartIconStates"));
		for (FSlateBrush Brush : RestartBrushes)
		{
			const FVector2D OriginalSize(Brush.GetImageSize());
			Brush.SetImageSize(OriginalSize * (29.0 / OriginalSize.GetMax()));
			auto* Image = L.Add<UImage>();
			Image->SetBrush(Brush);
			States->AddChild(Image);
		}
		States->SetVisibility(ESlateVisibility::HitTestInvisible);
		auto* Restart = L.Add<UButton>(TEXT("RestartButton"));
		L.WorkshopStyle(*Restart, TEXT("Confirm"), {154, 54}, FMargin(.27f));
		auto* Action = L.Add<UHorizontalBox>();
		Action->AddChildToHorizontalBox(States)->SetVerticalAlignment(VAlign_Center);
		auto* Label = Action->AddChildToHorizontalBox(L.Text(NAME_None, 23, TEXT("重试"), DarkInk));
		Label->SetPadding(FMargin(10, 0, 0, 0));
		Label->SetVerticalAlignment(VAlign_Center);
		Restart->SetContent(Action);
		L.Place(Canvas, *Restart, {289, 391}, {217, 72});
		return true;
	}

	struct FTarget
	{
		const TCHAR* RelativePath;
		void (*Build)(FLayout&);
	};

	const FTarget RewardChoiceTarget{TEXT("Director/WBP_RewardChoice"), BuildRewardChoice};
	const FTarget TutorialRewardTarget{TEXT("Dialogue/WBP_CastleTutorialReward"), BuildTutorialReward};
	const FTarget GuideBookTarget{TEXT("Dialogue/WBP_CastleGuideBook"), nullptr};
	const FTarget Targets[] = {
		{TEXT("Items/WBP_WildcardRoomPicker"), BuildWorkshop},
		{TEXT("Common/WBP_ControlSettings"), BuildSettings},
		RewardChoiceTarget,
		TutorialRewardTarget,
		{TEXT("Director/WBP_TowerUpgradeRewards"), BuildTowerReward},
		{TEXT("Dialogue/WBP_CastleDialogue"), nullptr},
		{TEXT("Dialogue/WBP_CastleGuidePopup"), [](FLayout& L) { BuildGuide(L, false); }},
		GuideBookTarget,
		{TEXT("Common/WBP_BuildingDemolishMenu"), BuildDemolish},
		{TEXT("Items/WBP_BadgeReplaceModal"), BuildBadge},
		{TEXT("Director/WBP_GameOver"), nullptr},
	};

	bool Prepare(UWidgetBlueprint& Asset, const FTarget& Target, const FPalette* Palette, const FHandbookPalette* HandbookPalette)
	{
		TSet<FName> Previous;
		Asset.ForEachSourceWidget([&](UWidget* Widget) { Previous.Add(Widget->GetFName()); });
		if (Asset.GetFName() == TEXT("WBP_CastleGuideBook"))
		{
			if (!HandbookPalette)
			{
				UE_LOG(LogMoving_Castle, Error, TEXT("%s 缺少操作手册贴图集，无法生成。"), *Asset.GetPathName());
				return false;
			}
			if (!Asset.WidgetTree->Rename(nullptr, GetTransientPackage(), REN_DontCreateRedirectors | REN_NonTransactional))
			{
				UE_LOG(LogMoving_Castle, Error, TEXT("%s 无法释放旧组件树。"), *Asset.GetPathName());
				return false;
			}
			Asset.WidgetTree = NewObject<UWidgetTree>(&Asset, TEXT("WidgetTree"), RF_Transactional);
			BuildControlsHandbook(*Asset.WidgetTree, *HandbookPalette);
		}
		else if (Target.Build)
		{
			if (!Palette)
			{
				UE_LOG(LogMoving_Castle, Error, TEXT("%s 缺少堡垒贴图集，无法生成。"), *Asset.GetPathName());
				return false;
			}
			// 保留蓝图对象和原有同名变量的 GUID，重建 UI 树，不写入任何 Graph 逻辑。
			if (!Asset.WidgetTree->Rename(nullptr, GetTransientPackage(), REN_DontCreateRedirectors | REN_NonTransactional))
			{
				UE_LOG(LogMoving_Castle, Error, TEXT("%s 无法释放旧组件树。"), *Asset.GetPathName());
				return false;
			}
			Asset.WidgetTree = NewObject<UWidgetTree>(&Asset, TEXT("WidgetTree"), RF_Transactional);
			FLayout Layout{*Asset.WidgetTree, *Palette};
			Target.Build(Layout);
		}
		else if (!Palette || !(Asset.GetFName() == TEXT("WBP_CastleDialogue")
			? StyleDialogue(Asset, *Palette) : StyleGameOver(Asset, *Palette)))
		{
			return false;
		}
		Asset.ForEachSourceWidget([&](UWidget* Widget)
		{
			const FName Name = Widget->GetFName();
			Previous.Remove(Name);
			if (!Asset.WidgetVariableNameToGuidMap.Contains(Name)) { Asset.OnVariableAdded(Name); }
		});
		for (const FName Name : Previous) { Asset.OnVariableRemoved(Name); }
		FKismetEditorUtilities::CompileBlueprint(&Asset);
		if (Asset.Status == BS_Error || !Asset.GeneratedClass)
		{
			UE_LOG(LogMoving_Castle, Error, TEXT("堡垒弹窗 %s 编译失败。"), *Asset.GetPathName());
			return false;
		}
		return true;
	}

	UWidgetBlueprint* LoadTarget(const FTarget& Target)
	{
		const FString Path = FString(RootPath) + Target.RelativePath;
		auto* Asset = LoadObject<UWidgetBlueprint>(nullptr, *(Path + TEXT(".") + FPackageName::GetShortName(Path)));
		if (!Asset || !Asset->WidgetTree)
		{
			UE_LOG(LogMoving_Castle, Error, TEXT("堡垒弹窗 %s 或其组件树缺失。"), *Path);
			return nullptr;
		}
		return Asset;
	}

	bool Save(UWidgetBlueprint& Asset)
	{
		UPackage* Package = Asset.GetOutermost();
		const FString Filename = FPackageName::LongPackageNameToFilename(Package->GetName(), FPackageName::GetAssetPackageExtension());
		FSavePackageArgs Args;
		Args.TopLevelFlags = RF_Public | RF_Standalone;
		Asset.MarkPackageDirty();
		if (!UPackage::SavePackage(Package, &Asset, *Filename, Args))
		{
			UE_LOG(LogMoving_Castle, Error, TEXT("堡垒弹窗 %s 无法保存到 %s。"), *Asset.GetPathName(), *Filename);
			return false;
		}
		UE_LOG(LogMoving_Castle, Display, TEXT("堡垒弹窗已生成：%s"), *Asset.GetPathName());
		return true;
	}

	/** 整批准备和编译通过后才保存，编辑期专项发布与 Commandlet 共用这条路径。 */
	bool Publish(TConstArrayView<FTarget> Batch)
	{
		bool bNeedFortress = false;
		bool bNeedHandbook = false;
		for (const FTarget& Target : Batch)
		{
			if (FPackageName::GetShortName(Target.RelativePath) == TEXT("WBP_CastleGuideBook")) { bNeedHandbook = true; }
			else { bNeedFortress = true; }
		}
		FPalette Palette;
		if (bNeedFortress && !Palette.Load()) { return false; }
		FHandbookPalette HandbookPalette;
		if (bNeedHandbook && !HandbookPalette.Load()) { return false; }
		TArray<UWidgetBlueprint*> Assets;
		for (const FTarget& Target : Batch)
		{
			UWidgetBlueprint* Asset = LoadTarget(Target);
			if (!Asset) { return false; }
			Assets.Add(Asset);
		}
		for (int32 Index = 0; Index < Assets.Num(); ++Index)
		{
			if (!Prepare(*Assets[Index], Batch[Index], bNeedFortress ? &Palette : nullptr,
				bNeedHandbook ? &HandbookPalette : nullptr))
			{
				return false;
			}
		}
		for (UWidgetBlueprint* Asset : Assets)
		{
			if (!Save(*Asset)) { return false; }
		}
		return true;
	}
}

UClass* PublishCastleFortressTutorialPopup(FName Name)
{
	using namespace CastleFortressUI;
	// 只接受教程配置原本持有的面板，严禁误重生成其他 UI。
	const auto* Target = Algo::FindByPredicate(Targets, [Name](const FTarget& Candidate)
	{
		const FStringView Path(Candidate.RelativePath);
		return Path.StartsWith(TEXT("Dialogue/")) && FName(FPackageName::GetShortName(Candidate.RelativePath)) == Name;
	});
	if (!Target)
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("无法生成未知的教程弹窗 %s。"), *Name.ToString());
		return nullptr;
	}
	const bool bIsHandbook = (Name == TEXT("WBP_CastleGuideBook"));
	FPalette Palette;
	FHandbookPalette HandbookPalette;
	UWidgetBlueprint* Asset = LoadTarget(*Target);
	if (!Asset || (bIsHandbook ? !HandbookPalette.Load() : !Palette.Load())
		|| !Prepare(*Asset, *Target, bIsHandbook ? nullptr : &Palette, bIsHandbook ? &HandbookPalette : nullptr)
		|| !Save(*Asset))
	{
		return nullptr;
	}
	return Asset->GeneratedClass;
}
#endif

bool UCastleFortressUIPublisherLibrary::PublishDialogueWidget()
{
#if WITH_EDITOR
	return PublishCastleFortressTutorialPopup(TEXT("WBP_CastleDialogue")) != nullptr;
#else
	UE_LOG(LogMoving_Castle, Error, TEXT("对话 WBP 发布须在编辑器中执行。"));
	return false;
#endif
}

bool UCastleFortressUIPublisherLibrary::PublishWildcardRoomPicker()
{
#if WITH_EDITOR
	using namespace CastleFortressUI;
	const FTarget Target[] = {{TEXT("Items/WBP_WildcardRoomPicker"), BuildWorkshop}};
	return Publish(Target);
#else
	UE_LOG(LogMoving_Castle, Error, TEXT("万能卡选择器发布须在编辑器中执行。"));
	return false;
#endif
}

bool UCastleFortressUIPublisherLibrary::PublishGoldRewardWidgets()
{
#if WITH_EDITOR
	using namespace CastleFortressUI;
	const FTarget Batch[] = {RewardChoiceTarget, TutorialRewardTarget};
	return Publish(Batch);
#else
	UE_LOG(LogMoving_Castle, Error, TEXT("金币奖励 WBP 发布须在编辑器中执行。"));
	return false;
#endif
}

bool UCastleFortressUIPublisherLibrary::PublishControlsHandbookWidget()
{
#if WITH_EDITOR
	using namespace CastleFortressUI;
	const FTarget Batch[] = {GuideBookTarget};
	if (!Publish(Batch)) { return false; }

	// 同步左下角问号入口按钮 WBP_Btn_Guide 的提示文案为「操作手册」。
	constexpr TCHAR GuideBtnPath[] = TEXT("/Game/MovingCastle/UI/Common/WBP_Btn_Guide.WBP_Btn_Guide");
	auto* GuideBtnAsset = LoadObject<UWidgetBlueprint>(nullptr, GuideBtnPath);
	auto* ActionBtn = GuideBtnAsset && GuideBtnAsset->WidgetTree
		? Cast<UButton>(GuideBtnAsset->WidgetTree->FindWidget(TEXT("ActionButton"))) : nullptr;
	if (!ActionBtn)
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("左下角问号入口蓝图 %s 或其 ActionButton 缺失。"), GuideBtnPath);
		return false;
	}
	ActionBtn->SetToolTipText(INVTEXT("操作手册"));
	FKismetEditorUtilities::CompileBlueprint(GuideBtnAsset);
	if (GuideBtnAsset->Status == BS_Error || !Save(*GuideBtnAsset))
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("左下角问号入口蓝图 %s 编译或保存失败。"), GuideBtnPath);
		return false;
	}
	return true;
#else
	UE_LOG(LogMoving_Castle, Error, TEXT("操作手册 WBP 发布须在编辑器中执行。"));
	return false;
#endif
}

int32 UCastleFortressUIPublisherCommandlet::Main(const FString& Params)
{
#if WITH_EDITOR
	using namespace CastleFortressUI;
	return Publish(Targets) ? 0 : 1;
#else
	return 1;
#endif
}
