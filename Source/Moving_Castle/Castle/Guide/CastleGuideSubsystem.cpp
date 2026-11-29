#include "CastleGuideSubsystem.h"
#include "Audio/CastleAudioSubsystem.h"
#include "Blueprint/GameViewportSubsystem.h"

#include "Castle/Controllers/CastlePlayerController.h"
#include "Castle/Dialogue/CastleDialogueSubsystem.h"
#include "Castle/GameModes/CastleGameMode.h"
#include "Castle/GameModes/CastleRuntimeAssetsDataAsset.h"
#include "Castle/Guide/CastleGuideDataAsset.h"
#include "Castle/Guide/CastleGuideWidgets.h"
#include "Components/Border.h"
#include "Components/Button.h"
#include "Components/Image.h"
#include "Components/TextBlock.h"
#include "Components/WidgetSwitcher.h"
#include "Engine/World.h"
#include "Engine/Texture2D.h"
#include "Input/Events.h"
#include "Input/Reply.h"
#include "Moving_Castle.h"

namespace
{
	/** 可选图像槽与词条文案独立，空贴图不占任何版面。 */
	void SetGuideIllustration(UImage& Image, UTexture2D* Texture)
	{
		Image.SetBrushFromTexture(Texture);
		Image.SetVisibility(Texture ? ESlateVisibility::HitTestInvisible : ESlateVisibility::Collapsed);
	}
}

bool UCastleGuideSubsystem::ShowEntryPopup(const FName EntryId, ACastlePlayerController* Controller, FText& OutReason)
{
	OutReason = FText::GetEmpty();
	const UCastleRuntimeAssetsDataAsset* RuntimeAssets = nullptr;
	if (ActivePopup || ActiveBook || !IsValid(Controller) || Controller->GetWorld() != GetWorld())
	{
		OutReason = FText::FromString(FString::Printf(TEXT("百科弹窗 %s 无法打开：已有百科模态，或当前玩家控制器无效。"), *EntryId.ToString()));
	}
	else
	{
		RuntimeAssets = EnsureGuideData(Controller->GetWorld(), OutReason);
	}
	const FCastleGuideEntry* Entry = OutReason.IsEmpty() ? GuideData->FindEntry(EntryId) : nullptr;
	if (OutReason.IsEmpty() && !Entry)
	{
		OutReason = FText::FromString(FString::Printf(TEXT("百科资产 %s 不包含必需条目 %s。"),
			*GetPathNameSafe(GuideData), *EntryId.ToString()));
	}
	UClass* WidgetClass = OutReason.IsEmpty() && RuntimeAssets
		? ValidateRequiredWidgetClass(*RuntimeAssets, RuntimeAssets->GuidePopupWidgetClass.Get(), TEXT("GuidePopupWidgetClass"), OutReason)
		: nullptr;
	UCastleGuidePopupWidget* Widget = WidgetClass ? CreateWidget<UCastleGuidePopupWidget>(Controller, WidgetClass) : nullptr;
	// 百科与对话共用 Viewport 层，百科弹窗保持在同层对话的上方。
	auto* Viewport = UGameViewportSubsystem::Get();
	FGameViewportWidgetSlot Slot;
	Slot.ZOrder = 71;
	if (OutReason.IsEmpty() && (!IsValid(Widget) || !Widget->Configure(this, *Entry)
		|| !Viewport || !Viewport->AddWidget(Widget, Slot)))
	{
		OutReason = FText::FromString(FString::Printf(TEXT("百科条目 %s 的界面 %s 创建、绑定或挂载 Viewport 层失败。"),
			*EntryId.ToString(), *GetPathNameSafe(WidgetClass)));
	}
	if (!OutReason.IsEmpty())
	{
		if (IsValid(Widget)) { Widget->RemoveFromParent(); }
		UE_LOG(LogMoving_Castle, Error, TEXT("%s"), *OutReason.ToString());
		return false;
	}
	ActivePopup = Widget;
	BindModalController(*Controller);
	PendingEntryId = EntryId;
	Controller->SetPresentationModalState(true, Widget);
	Widget->SetKeyboardFocus();
	return true;
}

bool UCastleGuideSubsystem::ShowGuideBook(ACastlePlayerController* Controller, FText& OutReason)
{
	OutReason = FText::GetEmpty();
	if (ActiveBook && ActiveController.Get() == Controller)
	{
		CloseGuideBook();
		return true;
	}
	const UCastleRuntimeAssetsDataAsset* RuntimeAssets = nullptr;
	if (ActivePopup || ActiveBook || !IsValid(Controller) || Controller->GetWorld() != GetWorld())
	{
		OutReason = INVTEXT("操作手册无法打开：已有百科模态，或当前玩家控制器无效。");
	}
	else
	{
		RuntimeAssets = ACastleGameMode::ResolveRuntimeAssets(Controller->GetWorld(), &OutReason);
	}
	UClass* WidgetClass = OutReason.IsEmpty() && RuntimeAssets
		? ValidateRequiredWidgetClass(*RuntimeAssets, RuntimeAssets->GuideBookWidgetClass.Get(), TEXT("GuideBookWidgetClass"), OutReason)
		: nullptr;
	UCastleGuideBookWidget* Widget = WidgetClass ? CreateWidget<UCastleGuideBookWidget>(Controller, WidgetClass) : nullptr;
	// 操作手册与一次性教学弹窗使用同一 Viewport 层优先级，确保位于主界面 HUD 与商店之上。
	auto* Viewport = UGameViewportSubsystem::Get();
	FGameViewportWidgetSlot Slot;
	Slot.ZOrder = 71;
	if (OutReason.IsEmpty() && (!IsValid(Widget) || !Widget->Configure(this, Controller)
		|| !Viewport || !Viewport->AddWidget(Widget, Slot)))
	{
		OutReason = FText::Format(INVTEXT("操作手册界面 {0} 创建、必需控件绑定或挂载 Viewport 层失败。"),
			FText::FromString(GetPathNameSafe(WidgetClass)));
	}
	if (!OutReason.IsEmpty())
	{
		if (IsValid(Widget)) { Widget->RemoveFromParent(); }
		UE_LOG(LogMoving_Castle, Error, TEXT("%s"), *OutReason.ToString());
		return false;
	}
	ActiveBook = Widget;
	Widget->SetVisibility(ESlateVisibility::SelfHitTestInvisible);
	BindModalController(*Controller);
	Controller->SetPresentationModalState(true, Widget);
	Widget->SetKeyboardFocus();
	OnGuideBookOpenStateChanged.Broadcast(true);
	return true;
}

bool UCastleGuideSubsystem::BeginTutorial(ACastlePlayerController& Controller, TConstArrayView<FName> RequiredIds, FText& OutReason)
{
	const UCastleRuntimeAssetsDataAsset* RuntimeAssets = EnsureGuideData(Controller.GetWorld(), OutReason);
	if (!RuntimeAssets) { return false; }
	for (const FName Id : RequiredIds)
	{
		if (!GuideData->FindEntry(Id))
		{
			OutReason = FText::Format(INVTEXT("百科资产 {0} 缺少必需教学词条 {1}。"),
				FText::FromString(GuideData->GetPathName()), FText::FromName(Id));
			return false;
		}
	}
	UClass* PopupClass = ValidateRequiredWidgetClass(*RuntimeAssets, RuntimeAssets->GuidePopupWidgetClass.Get(), TEXT("GuidePopupWidgetClass"), OutReason);
	if (!PopupClass) { return false; }
	UClass* BookClass = ValidateRequiredWidgetClass(*RuntimeAssets, RuntimeAssets->GuideBookWidgetClass.Get(), TEXT("GuideBookWidgetClass"), OutReason);
	if (!BookClass) { return false; }
	const auto* Popup = CreateWidget<UCastleGuidePopupWidget>(&Controller, PopupClass);
	const auto* Book = CreateWidget<UCastleGuideBookWidget>(&Controller, BookClass);
	if (!Popup || !Book || !Popup->HasRequiredBindings() || !Book->HasRequiredBindings())
	{
		OutReason = INVTEXT("教学百科弹窗或书册无法绑定必需控件。");
		return false;
	}
	TutorialController = &Controller;
	UnlockedEntryIds.Reset();
	return true;
}

void UCastleGuideSubsystem::BindModalController(ACastlePlayerController& Controller)
{
	// 只在当前百科窗口存活期间刷新，文本模板保留在控件中供重算。
	ActiveController = &Controller;
	ControlModeChangedHandle = Controller.OnControlModeChanged.AddUObject(this, &UCastleGuideSubsystem::RefreshModalText);
}

void UCastleGuideSubsystem::ReleaseModalController()
{
	if (auto* Controller = ActiveController.Get()) { Controller->OnControlModeChanged.Remove(ControlModeChangedHandle); }
	ControlModeChangedHandle.Reset();
	ActiveController.Reset();
}

void UCastleGuideSubsystem::RefreshModalText(const ECastleControlMode Mode)
{
	if (ActivePopup) { ActivePopup->RefreshDescription(); }
	if (ActiveBook) { ActiveBook->RefreshControlModeDisplay(Mode); }
}

void UCastleGuideSubsystem::CloseCurrentModal()
{
	if (ActivePopup) { CloseEntryPopup(); }
	else if (ActiveBook) { CloseGuideBook(); }
}

void UCastleGuideSubsystem::CancelForController(const ACastlePlayerController& Controller)
{
	if (TutorialController.Get() == &Controller) { TutorialController.Reset(); }
	if (ActiveController.Get() != &Controller) { return; }
	if (ActiveBook) { CloseGuideBook(); }
	if (ActivePopup)
	{
		// 关卡退出不是确认阅读，不能解锁词条或继续旧教程。
		ActivePopup->RemoveFromParent();
		ActivePopup = nullptr;
		PendingEntryId = NAME_None;
		ReleaseModalController();
	}
}

const UCastleRuntimeAssetsDataAsset* UCastleGuideSubsystem::EnsureGuideData(const UWorld* World, FText& OutReason)
{
	const UCastleRuntimeAssetsDataAsset* RuntimeAssets = ACastleGameMode::ResolveRuntimeAssets(World, &OutReason);
	if (!RuntimeAssets)
	{
		return nullptr;
	}
	GuideData = RuntimeAssets->GuideData.Get();
	if (!IsValid(GuideData))
	{
		OutReason = FText::FromString(FString::Printf(TEXT("全局资产配置 %s 未配置有效的图文百科资产 GuideData。"),
			*RuntimeAssets->GetPathName()));
		UE_LOG(LogMoving_Castle, Error, TEXT("%s"), *OutReason.ToString());
		return nullptr;
	}
	return GuideData->ValidateEntries(OutReason) ? RuntimeAssets : nullptr;
}

UClass* UCastleGuideSubsystem::ValidateRequiredWidgetClass(const UCastleRuntimeAssetsDataAsset& RuntimeAssets,
	UClass* WidgetClass, const TCHAR* FieldName, FText& OutReason) const
{
	if (!IsValid(WidgetClass) || WidgetClass->HasAnyClassFlags(CLASS_Abstract))
	{
		OutReason = FText::FromString(FString::Printf(TEXT("全局资产配置 %s 未配置有效的图文百科界面类 %s。"),
			*RuntimeAssets.GetPathName(), FieldName));
		UE_LOG(LogMoving_Castle, Error, TEXT("%s"), *OutReason.ToString());
		return nullptr;
	}
	return WidgetClass;
}

void UCastleGuideSubsystem::CloseEntryPopup()
{
	if (!ActivePopup) { return; }
	UCastleAudioSubsystem::PlaySFX(GetWorld(), ECastleSFXEvent::ClosePanel);
	const FName LearnedEntryId = PendingEntryId;
	if (ACastlePlayerController* Controller = ActiveController.Get())
	{
		Controller->SetPresentationModalState(false, ActivePopup);
	}
	ActivePopup->RemoveFromParent();
	ActivePopup = nullptr;
	ReleaseModalController();
	PendingEntryId = NAME_None;
	UnlockedEntryIds.Add(LearnedEntryId);
	UE_LOG(LogMoving_Castle, Display, TEXT("图文百科已解锁条目 %s。"), *LearnedEntryId.ToString());
	OnGuideEntryLearned.Broadcast(LearnedEntryId);
}

void UCastleGuideSubsystem::CloseGuideBook()
{
	if (!ActiveBook) { return; }
	UCastleAudioSubsystem::PlaySFX(GetWorld(), ECastleSFXEvent::ClosePanel);
	if (ACastlePlayerController* Controller = ActiveController.Get())
	{
		Controller->SetPresentationModalState(false, ActiveBook);
	}
	ActiveBook->RemoveFromParent();
	ActiveBook = nullptr;
	ReleaseModalController();
	OnGuideBookOpenStateChanged.Broadcast(false);
}

bool UCastleGuidePopupWidget::HasRequiredBindings() const
{
	const bool bValid = IsValid(Illustration) && IsValid(EntryTitle) && IsValid(EntryDescription) && IsValid(CloseButton);
	if (!bValid) { UE_LOG(LogMoving_Castle, Error, TEXT("百科弹窗 WBP %s 缺少插图、标题、说明或关闭按钮。"), *GetClass()->GetPathName()); }
	return bValid;
}

bool UCastleGuidePopupWidget::Configure(UCastleGuideSubsystem* InSubsystem, const FCastleGuideEntry& Entry)
{
	if (!HasRequiredBindings() || !IsValid(InSubsystem))
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("百科弹窗 WBP %s 无法绑定子系统或条目 %s。"),
			*GetClass()->GetPathName(), *Entry.EntryId.ToString());
		return false;
	}
	GuideSubsystem = InSubsystem;
	EntryId = Entry.EntryId;
	SetGuideIllustration(*Illustration, Entry.Illustration);
	EntryTitle->SetText(Entry.Title);
	DescriptionTemplate = Entry.Description;
	RefreshDescription();
	return true;
}

void UCastleGuidePopupWidget::RefreshDescription()
{
	const auto* Controller = GetOwningPlayer<ACastlePlayerController>();
	check(Controller);
	EntryDescription->SetText(UCastleDialogueSubsystem::ResolveInputText(DescriptionTemplate, *Controller));
}

void UCastleGuidePopupWidget::NativeOnInitialized()
{
	Super::NativeOnInitialized();
	// 统一模态输入将键盘焦点交给当前百科界面。
	SetIsFocusable(true);
	if (HasRequiredBindings()) { CloseButton->OnClicked.AddDynamic(this, &UCastleGuidePopupWidget::HandleCloseClicked); }
}

void UCastleGuidePopupWidget::HandleCloseClicked()
{
	UCastleAudioSubsystem::PlaySFX(GetWorld(), ECastleSFXEvent::Button);
	if (!IsValid(GuideSubsystem))
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("百科条目 %s 关闭失败：图文百科子系统已失效。"), *EntryId.ToString());
		return;
	}
	GuideSubsystem->CloseCurrentModal();
}

namespace
{
	/** 操作手册页签文字颜色（sRGB 转为 Slate 线性色）。 */
	FLinearColor MakeHandbookSRGBColor(const uint8 R, const uint8 G, const uint8 B, const float A = 1.0f)
	{
		const FLinearColor Linear = FLinearColor::FromSRGBColor(FColor(R, G, B, 255));
		return FLinearColor(Linear.R, Linear.G, Linear.B, A);
	}

	/** 校验贴图笔刷是否具备有效资源与正尺寸，防止缺图静默渲染空白。 */
	bool HasValidHandbookBrush(const FSlateBrush& Brush)
	{
		const FVector2D Size = Brush.GetImageSize();
		return IsValid(Brush.GetResourceObject()) && Brush.GetDrawType() != ESlateBrushDrawType::NoDrawType
			&& Size.X > 0.0 && Size.Y > 0.0;
	}
}

TStaticArray<UButton*, UCastleGuideBookWidget::FixedPageCount> UCastleGuideBookWidget::GetTabButtons() const
{
	return {TabBasicsButton, TabBuildButton, TabBattleButton, TabShopButton, TabIslandsButton};
}

TStaticArray<UTextBlock*, UCastleGuideBookWidget::FixedPageCount> UCastleGuideBookWidget::GetTabLabels() const
{
	return {TabBasicsLabel, TabBuildLabel, TabBattleLabel, TabShopLabel, TabIslandsLabel};
}

bool UCastleGuideBookWidget::HasRequiredBindings() const
{
	bool bValid = IsValid(ScrimBackdrop) && HasValidHandbookBrush(ScrimBackdrop->GetBrush())
		&& IsValid(BackdropCloseButton) && IsValid(HandbookPanel)
		&& IsValid(TabNormalStyleTemplate) && IsValid(TabSelectedStyleTemplate)
		&& HasValidHandbookBrush(TabNormalStyleTemplate->GetStyle().Normal)
		&& HasValidHandbookBrush(TabNormalStyleTemplate->GetStyle().Hovered)
		&& HasValidHandbookBrush(TabNormalStyleTemplate->GetStyle().Pressed)
		&& HasValidHandbookBrush(TabSelectedStyleTemplate->GetStyle().Normal)
		&& IsValid(PageSwitcher) && PageSwitcher->GetNumWidgets() == FixedPageCount
		&& IsValid(ClassicModeSubtitle) && IsValid(DesignModeSubtitle)
		&& IsValid(CloseButton) && HasValidHandbookBrush(CloseButton->GetStyle().Normal);
	if (bValid)
	{
		const auto Buttons = GetTabButtons();
		const auto Labels = GetTabLabels();
		for (int32 Index = 0; Index < FixedPageCount; ++Index)
		{
			if (!IsValid(Buttons[Index]) || !IsValid(Labels[Index]))
			{
				bValid = false;
				break;
			}
		}
	}
	if (!bValid)
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("操作手册 WBP %s 缺少遮罩、页签、样式模板、五页切换器、模式副标题或关闭控件。"),
			*GetClass()->GetPathName());
	}
	return bValid;
}

bool UCastleGuideBookWidget::Configure(UCastleGuideSubsystem* InSubsystem, ACastlePlayerController* InController)
{
	if (!HasRequiredBindings() || !IsValid(InSubsystem) || !IsValid(InController))
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("操作手册 WBP %s 无法绑定百科子系统或玩家控制器。"), *GetClass()->GetPathName());
		return false;
	}
	GuideSubsystem = InSubsystem;
	RefreshControlModeDisplay(InController->GetControlMode());
	return SelectPage(0, false);
}

int32 UCastleGuideBookWidget::GetPageCount() const
{
	return IsValid(PageSwitcher) ? PageSwitcher->GetNumWidgets() : 0;
}

void UCastleGuideBookWidget::NativeOnInitialized()
{
	Super::NativeOnInitialized();
	SetIsFocusable(true);
	if (!HasRequiredBindings()) { return; }
	TabBasicsButton->OnClicked.AddUniqueDynamic(this, &UCastleGuideBookWidget::HandleBasicsTabClicked);
	TabBuildButton->OnClicked.AddUniqueDynamic(this, &UCastleGuideBookWidget::HandleBuildTabClicked);
	TabBattleButton->OnClicked.AddUniqueDynamic(this, &UCastleGuideBookWidget::HandleBattleTabClicked);
	TabShopButton->OnClicked.AddUniqueDynamic(this, &UCastleGuideBookWidget::HandleShopTabClicked);
	TabIslandsButton->OnClicked.AddUniqueDynamic(this, &UCastleGuideBookWidget::HandleIslandsTabClicked);
	CloseButton->OnClicked.AddUniqueDynamic(this, &UCastleGuideBookWidget::HandleCloseClicked);
	BackdropCloseButton->OnClicked.AddUniqueDynamic(this, &UCastleGuideBookWidget::HandleCloseClicked);
	SelectPage(0, false);
}

FReply UCastleGuideBookWidget::NativeOnKeyDown(const FGeometry& InGeometry, const FKeyEvent& InKeyEvent)
{
	if (InKeyEvent.GetKey() == EKeys::Escape && !InKeyEvent.IsRepeat())
	{
		HandleCloseClicked();
		return FReply::Handled();
	}
	return Super::NativeOnKeyDown(InGeometry, InKeyEvent);
}

FReply UCastleGuideBookWidget::NativeOnMouseButtonDown(const FGeometry& InGeometry, const FPointerEvent& InMouseEvent)
{
	// 面板区域消费点击，避免空白羊皮纸点击穿透到世界射线或误触发关闭层。
	return FReply::Handled();
}

bool UCastleGuideBookWidget::SelectPage(const int32 PageIndex, const bool bPlaySound)
{
	if (!HasRequiredBindings()) { return false; }
	if (PageIndex < 0 || PageIndex >= FixedPageCount)
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("操作手册 WBP %s 拒绝非法章节索引 %d（合法范围 0～%d）。"),
			*GetClass()->GetPathName(), PageIndex, FixedPageCount - 1);
		return false;
	}
	const bool bChanged = ActivePageIndex != PageIndex;
	ActivePageIndex = PageIndex;
	PageSwitcher->SetActiveWidgetIndex(ActivePageIndex);
	ApplyTabVisualStates();
	if (bPlaySound)
	{
		UCastleAudioSubsystem::PlaySFX(GetWorld(), ECastleSFXEvent::Button);
		if (bChanged)
		{
			UCastleAudioSubsystem::PlaySFX(GetWorld(), ECastleSFXEvent::PageTurn);
		}
	}
	return true;
}

void UCastleGuideBookWidget::RefreshControlModeDisplay(const ECastleControlMode Mode)
{
	if (!IsValid(ClassicModeSubtitle) || !IsValid(DesignModeSubtitle)) { return; }
	const bool bClassic = Mode == ECastleControlMode::Classic;
	ClassicModeSubtitle->SetText(bClassic ? INVTEXT("中心准星瞄准 · 当前") : INVTEXT("中心准星瞄准"));
	DesignModeSubtitle->SetText(!bClassic ? INVTEXT("自由光标瞄准 · 当前") : INVTEXT("自由光标瞄准"));
	const FLinearColor ActiveColor = MakeHandbookSRGBColor(148, 86, 22);
	const FLinearColor MutedColor = MakeHandbookSRGBColor(122, 92, 60);
	ClassicModeSubtitle->SetColorAndOpacity(FSlateColor(bClassic ? ActiveColor : MutedColor));
	DesignModeSubtitle->SetColorAndOpacity(FSlateColor(!bClassic ? ActiveColor : MutedColor));
}

void UCastleGuideBookWidget::HandleBasicsTabClicked() { SelectPage(0, true); }
void UCastleGuideBookWidget::HandleBuildTabClicked() { SelectPage(1, true); }
void UCastleGuideBookWidget::HandleBattleTabClicked() { SelectPage(2, true); }
void UCastleGuideBookWidget::HandleShopTabClicked() { SelectPage(3, true); }
void UCastleGuideBookWidget::HandleIslandsTabClicked() { SelectPage(4, true); }

void UCastleGuideBookWidget::HandleCloseClicked()
{
	UCastleAudioSubsystem::PlaySFX(GetWorld(), ECastleSFXEvent::Button);
	if (!IsValid(GuideSubsystem))
	{
		UE_LOG(LogMoving_Castle, Error, TEXT("操作手册面板 %s 关闭失败：百科子系统已失效。"), *GetPathName());
		return;
	}
	GuideSubsystem->CloseCurrentModal();
}

void UCastleGuideBookWidget::ApplyTabVisualStates()
{
	const auto Buttons = GetTabButtons();
	const auto Labels = GetTabLabels();
	const FButtonStyle& NormalStyle = TabNormalStyleTemplate->GetStyle();
	const FButtonStyle& SelectedStyle = TabSelectedStyleTemplate->GetStyle();
	const FSlateColor NormalTextColor(MakeHandbookSRGBColor(226, 214, 188));
	const FSlateColor SelectedTextColor(MakeHandbookSRGBColor(255, 246, 222));
	for (int32 Index = 0; Index < FixedPageCount; ++Index)
	{
		const bool bSelected = (Index == ActivePageIndex);
		Buttons[Index]->SetStyle(bSelected ? SelectedStyle : NormalStyle);
		Labels[Index]->SetColorAndOpacity(bSelected ? SelectedTextColor : NormalTextColor);
	}
}
